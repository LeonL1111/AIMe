/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "ProfileCoordinator.hpp"
#include "ErrorPresenter.hpp"
#include "ConfigurationService.hpp"
#include "JsonSupport.hpp"
#include "ErrorCode.hpp"
#include "HotkeyCodec.hpp"
#include <QDateTime>
#include <QThread>
#include <QRunnable>
#include <array>
#include <limits>

namespace aime::desktop {
namespace {
using runtime::detail::Json;
constexpr std::array<const char *, 12> basicKeys = {"target", "game_sensitivity", "tracking_strength",
    "hotkey_pause", "hotkey_ct_head", "hotkey_t_head", "hotkey_resume", "hotkey_head_body_adaptive",
    "hotkey_key_tracking_toggle", "key_tracking_enabled", "hotkey_tracking_trigger", "hotkey_voice_enabled"};
constexpr std::array<const char *, 6> clearKeys = {"hotkey_pause", "hotkey_ct_head", "hotkey_t_head", "hotkey_resume", "hotkey_head_body_adaptive", "hotkey_key_tracking_toggle"};
constexpr int clearEnd = 2 + static_cast<int>(clearKeys.size());
constexpr int modeStep = clearEnd + 3 + static_cast<int>(clearKeys.size());
constexpr int voiceStep = modeStep + 1;
constexpr int basicSteps = voiceStep + 1;
const char *keyFor(int index) {
    if (index == 0 || index == voiceStep) return "hotkey_voice_enabled";
    if (index == 1 || index == modeStep) return "key_tracking_enabled";
    return index < clearEnd ? clearKeys.at(index - 2) : basicKeys.at(index - clearEnd);
}
QString commandFor(int index) {
    return index == 1 || index == modeStep ? QStringLiteral("configure_key_tracking")
        : QStringLiteral("set_") + QString::fromLatin1(keyFor(index));
}
Json expectedBasicValue(int index, const Json &desired) {
    if (index < 2) return false;
    return index < clearEnd ? Json("none") : desired.at(keyFor(index));
}
bool confirmsBasic(int index, const Json &value, const Json &desired) {
    const auto expected = expectedBasicValue(index, desired);
    const auto key = keyFor(index);
    const bool equal = expected.is_number()
        ? value.at(key).get<float>() == expected.get<float>() : value.at(key) == expected;
    if (!equal || ((index == 1 || index == modeStep) &&
        value.at("hotkey_tracking_trigger") != (index == 1 ? Json("none") : desired.at("hotkey_tracking_trigger")))) return false;
    if (index == modeStep)
        for (const auto *key : clearKeys) if (value.value(key, Json("none")) != desired.at(key)) return false;
    return true;
}
bool pausedStatus(const QByteArray &response) {
    try { return Json::parse(response.toStdString()).at("paused").get<bool>(); }
    catch (const std::exception &) { return false; }
}
std::uint64_t revision(const Json &value) {
    const auto &r = value.at("revision");
    if (!r.is_number_unsigned() || r == 0) throw std::runtime_error("PROFILE_REVISION");
    return r.get<std::uint64_t>();
}
}
ProfileCoordinator::ProfileCoordinator(ParameterEditModel &model, const aimer::TrackingConfig &config,
        QObject *parent, storage::WriteObserver observer) : QObject(parent), model_(model), config_(config),
        observer_(std::move(observer)), pool_(new QThreadPool(this)), deadline_(new QTimer(this)),
        preferences_(SettingsStore::defaultValues()) {
    deadline_->setSingleShot(true);
    pool_->setMaxThreadCount(1);
    connect(deadline_, &QTimer::timeout, this, [this] { fail(QStringLiteral("PROFILE_CONFIRM_TIMEOUT")); });
    connect(&model_, &ParameterEditModel::changed, this, &ProfileCoordinator::changed);
}
ProfileCoordinator::~ProfileCoordinator() {
    // Normal window close defers while a transaction is active. At application teardown the
    // bounded file operation owns only value captures and must finish before its receiver dies.
    if (file_cancelled_) file_cancelled_->store(true);
    pool_->waitForDone();
}
void ProfileCoordinator::requireThread() const {
    if (thread() != QThread::currentThread()) throw std::logic_error("PROFILE_COORDINATOR_THREAD");
}
void ProfileCoordinator::bind(ControlClient &client, const runtime::RuntimeContext &context) {
    requireThread();
    if (context_) throw std::logic_error("PROFILE_COORDINATOR_BOUND");
    client_ = &client; context_ = context;
    connect(&client, &ControlClient::commandAck, this, &ProfileCoordinator::ack);
    connect(&client, &ControlClient::parametersReady, this, &ProfileCoordinator::parameters);
    connect(&client, &ControlClient::statusReady, this, &ProfileCoordinator::status);
    connect(&client, &ControlClient::commandUncertain, this, [this](const QString &command) {
        if ((state_ == State::Guarding || state_ == State::Releasing) &&
            command == QStringLiteral("set_configuration_applying")) {
            configuration_uncertain_ = true;
            return;
        }
        if (state_ == State::Applying && command == QStringLiteral("apply_tracking_parameters")) {
            transition(State::Confirming); // ControlClient reads the full revision; never resubmit CAS.
        } else if ((state_ == State::Basics || state_ == State::RollingBack) && command == commandFor(basic_index_)) {
            basic_uncertain_ = true; // ControlClient performs an authoritative status read, never replays the mutation.
        }
    });
    connect(&client, &ControlClient::commandCancelled, this, [this](const QString &command, const QString &) {
        if ((state_ == State::Applying && command == QStringLiteral("apply_tracking_parameters"))
                || ((state_ == State::Basics || state_ == State::RollingBack) && command == commandFor(basic_index_)))
            fail(QStringLiteral("PROFILE_COMMAND_CANCELLED"));
    });
    connect(&client, &ControlClient::operationFailed, this, [this](const QString &) {
        if (isBusy() && state_ != State::Loading && state_ != State::Saving
                && !(file_running_ && (file_job_ == FileJob::TrackingImport || file_job_ == FileJob::Export)))
            fail(QStringLiteral("PROFILE_CONNECTION_LOST"));
        else emit changed();
    });
    files(FileJob::Load);
}
ProfileCoordinator::State ProfileCoordinator::state() const { return state_; }
bool ProfileCoordinator::isBusy() const {
    return file_running_ || state_ == State::Loading || state_ == State::Refreshing || state_ == State::Preparing
        || state_ == State::Guarding || state_ == State::Applying || state_ == State::Confirming
        || state_ == State::Basics || state_ == State::RollingBack || state_ == State::Releasing || state_ == State::Saving;
}
bool ProfileCoordinator::isLoaded() const { return loaded_; }
bool ProfileCoordinator::canApply() const {
    return loaded_ && !default_adoption_ && !isBusy() && state_ != State::RecoveryRequired && state_ != State::AppliedUnsaved && state_ != State::DraftUnsaved
        && client_ && client_->canWrite() && !client_->benchmarkProtected() && model_.runtimeConnected() && !model_.runtimeLocked()
        && model_.currentRevision() && model_.baseRevision() == model_.currentRevision()
        && model_.baseInstanceId() == model_.currentInstanceId() && !model_.hasConflicts()
        && !model_.hasActiveEditor() && model_.validateDraft().ok();
}
bool ProfileCoordinator::matchingRuntime() const {
    return client_ && client_->isConnected() && model_.runtimeConnected()
        && model_.currentInstanceId() == instance_ && model_.currentRevision() == expected_revision_
        && model_.currentValues() && *model_.currentValues() == submitted_;
}
bool ProfileCoordinator::canRetrySave() const {
    return state_ == State::AppliedUnsaved && !isBusy() && prepared_ && matchingRuntime()
        && (!default_adoption_ || pausedStatus(client_->statusJson()));
}
bool ProfileCoordinator::canRestoreSaved() const {
    return loaded_ && !isBusy() && state_ != State::RecoveryRequired && (saved_ || load_notice_.isEmpty())
        && model_.runtimeConnected() && !model_.hasActiveEditor()
        && (!default_adoption_ || (client_ && pausedStatus(client_->statusJson())));
}
bool ProfileCoordinator::canResume() const {
    return loaded_ && !default_adoption_ && state_ == State::Idle && !isBusy() && client_ && client_->canWrite() && !client_->benchmarkProtected()
        && model_.runtimeConnected() && !model_.runtimeLocked() && !model_.hasDraft()
        && !model_.hasActiveEditor() && !model_.hasConflicts() && model_.validateDraft().ok();
}
bool ProfileCoordinator::canAdoptDefaultConfiguration() const {
    return needsDefaultConfigurationChoice()
        && client_ && client_->canWrite() && !client_->benchmarkProtected()
        && model_.runtimeConnected() && !model_.runtimeLocked() && !model_.hasDraft()
        && !model_.hasActiveEditor() && !model_.hasConflicts()
        && model_.baseRevision() == model_.currentRevision()
        && model_.baseInstanceId() == model_.currentInstanceId() && model_.validateDraft().ok()
        && pausedStatus(client_->statusJson());
}
bool ProfileCoordinator::needsDefaultConfigurationChoice() const {
    return loaded_ && !saved_ && state_ == State::RecoveryRequired && !load_notice_.isEmpty() && !isBusy();
}
bool ProfileCoordinator::adoptDefaultConfiguration() {
    requireThread();
    if (!canAdoptDefaultConfiguration()) return false;
    state_ = State::Idle;
    if (begin(config_.defaultValues(), SettingsStore::defaultValues(), true)) { default_adoption_ = true; return true; }
    transition(State::RecoveryRequired); return false;
}
QByteArray ProfileCoordinator::preferences() const { return QByteArray::fromStdString(preferences_); }
bool ProfileCoordinator::canImport() const { return canApply() && !model_.hasDraft(); }
bool ProfileCoordinator::canLoadTrackingDraft() const {
    requireThread();
    return loaded_ && !default_adoption_ && context_ && !isBusy() && (state_ == State::Idle || state_ == State::Conflict)
        && !model_.hasDraft() && !model_.hasActiveEditor() && !model_.hasConflicts()
        && model_.validateDraft().ok() && !model_.runtimeLocked()
        && (!client_ || !client_->benchmarkProtected());
}
bool ProfileCoordinator::canExportSavedProfile() const {
    requireThread();
    return loaded_ && context_ && saved_ && !isBusy() && state_ != State::RecoveryRequired;
}
bool ProfileCoordinator::canCancelTrackingImport() const {
    requireThread();
    return file_running_ && file_job_ == FileJob::TrackingImport && file_cancelled_ && !file_cancelled_->load();
}
QString ProfileCoordinator::stateText() const {
    switch (state_) {
    case State::Loading: return tr("正在校验已提交设置");
    case State::Idle: {
        const auto saved = saved_ ? tr("已保存 · 提交 %1").arg(saved_->settings.commit_sequence) : tr("默认设置 · 尚未保存");
        auto result = saved;
        if (!load_notice_.isEmpty()) result += tr(" · 已采用默认模板，继承原因：%1").arg(load_notice_);
        if (!notice_.isEmpty()) result += tr(" · 配置索引提示：%1").arg(notice_);
        return result;
    }
    case State::Preparing:
        if (file_job_ == FileJob::TrackingImport)
            return file_cancelled_ && file_cancelled_->load()
                ? tr("正在取消导入，等待文件读取结束") : tr("正在校验跟踪配置，准备草稿");
        if (file_job_ == FileJob::Export) return tr("正在导出已保存的跟踪配置");
        return tr("正在校验并准备 Profile");
    case State::Refreshing: return tr("正在读取完整配置，准备单项调整");
    case State::Applying: return tr("Pending · 等待 Core 参数确认");
    case State::Guarding: return tr("正在确认配置修改期间的辅助输出保护");
    case State::RollingBack: return tr("正在恢复事务开始前的基础偏好；辅助输出保持保护");
    case State::Releasing: return tr("完整配置已保存，正在解除事务输出保护");
    case State::Confirming: return tr("正在重读并核对 Core 配置");
    case State::Basics: return tr("Pending · 等待基础设置确认");
    case State::Saving: return tr("Core 已确认 · 正在保存设置");
    case State::AppliedUnsaved: return tr("AppliedUnsaved · Core 已应用，保存失败：%1；可重试保存").arg(ErrorPresenter::text(ErrorPresenter::describe(error_, QStringLiteral("settings-save"))));
    case State::DraftUnsaved: return tr("Benchmark 草稿保存失败：%1；草稿已保留，可重新保存").arg(ErrorPresenter::text(ErrorPresenter::describe(error_, QStringLiteral("settings-save"))));
    case State::Conflict: return ErrorPresenter::text(ErrorPresenter::describe(error_, QStringLiteral("profile-confirm")));
    case State::RecoveryRequired: return tr("配置未确认，禁止自动继续。\n%1").arg(ErrorPresenter::text(ErrorPresenter::describe(error_, QStringLiteral("settings-load"))));
    }
    return {};
}
void ProfileCoordinator::transition(State state) { state_ = state; emit changed(); }
void ProfileCoordinator::fail(const QString &code, State state) {
    QPointer<ProfileCoordinator> guard(this);
    if (file_cancelled_) file_cancelled_->store(true);
    if (configuration_guarded_ && mutation_started_ && !restoring_basics_ && state != State::AppliedUnsaved
        && !post_save_ && client_ && client_->canWrite() && !client_->benchmarkProtected()
        && !original_preferences_.empty()) {
        restoring_basics_ = true; rollback_error_ = code;
        submitted_preferences_ = original_preferences_; basic_index_ = 0;
        basic_uncertain_ = false; deadline_->start(30000); transition(State::RollingBack); sendBasic();
        return;
    }
    if (default_adoption_ && state == State::Conflict && !saved_) state = State::RecoveryRequired;
    error_ = code; deadline_->stop(); saving_confirmed_ = false; quick_change_.reset();
    const bool startup = startup_; startup_ = false;
    transition(state);
    if (guard && startup) emit startupFinished(false);
    if (guard) emit errorOccurred(code, state == State::AppliedUnsaved || state == State::DraftUnsaved
        ? QStringLiteral("settings-save") : state == State::RecoveryRequired ? QStringLiteral("settings-load") : QStringLiteral("profile-confirm"));
}
void ProfileCoordinator::files(FileJob job) {
    requireThread();
    if (!context_ || file_running_) throw std::logic_error("PROFILE_FILE_JOB");
    file_job_ = job;
    file_running_ = true;
    file_cancelled_ = job == FileJob::TrackingImport ? std::make_shared<std::atomic_bool>(false) : nullptr;
    const auto cancelled = file_cancelled_;
    const auto context = *context_;
    const auto values = submitted_;
    const auto preferences = submitted_preferences_;
    const auto reference = prepared_;
    const auto expected = saved_ ? saved_->document_sha256 : std::string{};
    const auto observer = observer_;
    const auto importFile = import_file_;
    const auto importedDocument = imported_document_;
    pool_->start(QRunnable::create([this, context, values, preferences, reference, expected, observer, job, importFile, importedDocument, cancelled] {
        FileResult result;
        try {
            const aimer::TrackingConfig config;
            SettingsStore store(context, config, observer);
            ProfileService profiles(context, config, observer);
            ConfigurationService configuration(context, config, observer);
            if (job == FileJob::Load) {
                const auto loaded = configuration.initialize();
                result.settings = loaded.current;
                if (loaded.current) result.notice = QString::fromStdString(loaded.notice);
                else result.load_notice = QString::fromStdString(loaded.notice);
                if (result.settings) result.values = profiles.load(result.settings->settings.profile).parameters;
                else result.values = config.defaultValues();
            } else if (job == FileJob::Prepare) {
                auto profile = aimer::ProfileCodec::defaults(config,
                    QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs).toStdString());
                profile.parameters = values; profile.profileSha256 = config.profileSha256(values);
                const auto document = importedDocument.empty() ? aimer::ProfileCodec::encode(profile, config) : importedDocument;
                (void)SettingsStore::validateValues(preferences);
                result.reference = profiles.prepare(document);
                result.parameters = QByteArray::fromStdString(Json::parse(document).at("parameters").dump());
            } else if (job == FileJob::BenchmarkDraft) {
                const auto loaded = store.inspect();
                if (expected.empty()) {
                    if (loaded.current || !loaded.current_error.empty()) throw std::runtime_error("PROFILE_DRAFT_SETTINGS_CONFLICT");
                    const auto profile = aimer::ProfileCodec::defaults(config,
                        QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs).toStdString());
                    result.settings = store.commit(profiles.prepare(aimer::ProfileCodec::encode(profile, config)), preferences, "");
                } else {
                    if (!loaded.current || loaded.current->document_sha256 != expected)
                        throw std::runtime_error("PROFILE_DRAFT_SETTINGS_CONFLICT");
                    result.settings = store.commit(loaded.current->settings.profile, preferences, expected);
                }
                try { configuration.recordCommitted(*result.settings); }
                catch (const std::runtime_error &error) { result.notice = QString::fromLatin1(error.what()); }
            } else if (job == FileJob::Export) {
                result.reference = profiles.exportSaved(importFile);
            } else if (job == FileJob::Import || job == FileJob::TrackingImport) {
                std::string document;
                if (job == FileJob::Import) {
                    const auto imported = configuration.readV1(importFile);
                    document = imported.profile_document;
                    result.preferences = imported.values_json;
                } else document = profiles.readImport(importFile, [cancelled] { return cancelled->load(); }).document;
                const auto source = aimer::ProfileCodec::decodeCompatible(document, config);
                const auto target = aimer::ProfileCodec::convertForApplication(
                    document, config,
                    QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs).toStdString());
                const bool converted = source.manifestSha256 != target.manifestSha256;
                result.profile_document = converted
                    ? aimer::ProfileCodec::encode(target, config) : document;
                if (converted) {
                    result.notice = QString::fromStdString(
                        "validated source_raw=" + runtime::sha256Text(document) +
                        " source_manifest=" + source.manifestSha256 + " source_profile=" + source.profileSha256 +
                        " target_raw=" + runtime::sha256Text(result.profile_document) +
                        " target_manifest=" + target.manifestSha256 + " target_profile=" + target.profileSha256);
                }
                result.values = target.parameters;
            } else {
                if (!reference) throw std::runtime_error("PROFILE_NOT_PREPARED");
                result.settings = store.commit(*reference, preferences, expected);
                try { configuration.recordCommitted(*result.settings); }
                catch (const std::runtime_error &error) { result.notice = QString::fromLatin1(error.what()); }
            }
        } catch (const std::exception &e) {
            // Existing file/codec exceptions use stable codes. Do not surface parser input bytes.
            result.error = QString::fromStdString(runtime::stableErrorCode(e.what(), "PROFILE_FILE_FAILED"));
        }
        QMetaObject::invokeMethod(this, [this, result = std::move(result)] { fileFinished(result); }, Qt::QueuedConnection);
    }));
}
void ProfileCoordinator::fileFinished(const FileResult &result) {
    file_running_ = false;
    const bool cancelled = file_cancelled_ && file_cancelled_->load();
    file_cancelled_.reset();
    if (file_job_ == FileJob::Export) {
        const auto path = QString::fromStdWString(import_file_.native());
        QPointer<ProfileCoordinator> guard(this);
        transition(file_return_state_);
        if (!guard) return;
        if (!result.error.isEmpty()) emit errorOccurred(result.error, QStringLiteral("profile-export"));
        else emit trackingProfileExported(path, QString::fromStdString(result.reference->document_sha256));
        return;
    }
    if (file_job_ == FileJob::TrackingImport) {
        if (state_ != State::Preparing) { emit changed(); return; }
        const auto path = QString::fromStdWString(import_file_.native());
        deadline_->stop();
        if (cancelled) {
            QPointer<ProfileCoordinator> guard(this);
            transition(file_return_state_);
            if (guard) emit trackingImportCancelled();
            return;
        }
        if (!result.error.isEmpty()) { fail(result.error); return; }
        if (model_.currentInstanceId() != instance_ || model_.currentRevision().value_or(0) != base_revision_
                || model_.draftValues() != original_ || model_.hasDraft() || model_.hasActiveEditor()
                || model_.runtimeLocked() || (client_ && client_->benchmarkProtected())) {
            fail(QStringLiteral("PROFILE_IMPORT_EDIT_CONFLICT")); return;
        }
        QPointer<ProfileCoordinator> guard(this);
        if (!model_.loadSavedDraft(result.values, true)) {
            if (guard) fail(QStringLiteral("PROFILE_IMPORT_EDIT_CONFLICT"));
            return;
        }
        if (!guard) return;
        error_.clear(); transition(State::Idle);
        if (guard && !result.notice.isEmpty()) emit profileConverted(result.notice);
        if (guard) emit trackingDraftLoaded(path);
        return;
    }
    if (file_job_ == FileJob::BenchmarkDraft) {
        if (!result.error.isEmpty()) { fail(result.error, State::DraftUnsaved); return; }
        saved_ = result.settings; preferences_ = submitted_preferences_; notice_ = result.notice;
        transition(State::Idle); return;
    }
    if (file_job_ == FileJob::Import) {
        if (state_ != State::Preparing) { emit changed(); return; }
        if (!result.error.isEmpty()) { fail(result.error); return; }
        if (!client_ || !client_->canWrite() || model_.currentInstanceId() != instance_
                || model_.currentRevision() != base_revision_ || !model_.currentValues()
                || *model_.currentValues() != original_ || model_.hasDraft() || model_.hasActiveEditor()
                || model_.runtimeLocked()) { fail(QStringLiteral("PROFILE_IMPORT_EDIT_CONFLICT")); return; }
        state_ = State::Idle;
        if (!begin(result.values, result.preferences, true, result.profile_document)) fail(QStringLiteral("PROFILE_IMPORT_UNAVAILABLE"));
        else if (!result.notice.isEmpty()) emit profileConverted(result.notice);
        return;
    }
    if (file_job_ == FileJob::Load) {
        loaded_ = true;
        if (!result.error.isEmpty()) { fail(result.error, State::RecoveryRequired); emit loaded(false); return; }
        saved_ = result.settings; saved_values_ = result.values;
        notice_ = result.notice;
        load_notice_ = result.load_notice;
        if (saved_) preferences_ = saved_->settings.values_json;
        if (!saved_ && !load_notice_.isEmpty()) {
            fail(load_notice_, State::RecoveryRequired); emit loaded(false); return;
        }
        transition(State::Idle); emit loaded(true); return;
    }
    if (file_job_ == FileJob::Prepare) {
        if (state_ != State::Preparing) { emit changed(); return; }
        if (!result.error.isEmpty()) { fail(result.error); return; }
        if (default_adoption_ && (!client_ || !pausedStatus(client_->statusJson()))) {
            fail(QStringLiteral("PROFILE_DEFAULT_RECOVERY_NOT_PAUSED")); return;
        }
        if (!client_ || !client_->canWrite() || !model_.runtimeConnected() || model_.currentInstanceId() != instance_
                || model_.currentRevision() != base_revision_ || !model_.currentValues()
                || *model_.currentValues() != original_ || model_.runtimeLocked()) {
            fail(QStringLiteral("PROFILE_REVISION_CHANGED")); return;
        }
        prepared_ = result.reference; parameters_ = result.parameters;
        const bool changed = *model_.currentValues() != submitted_;
        if (changed && base_revision_ == (std::numeric_limits<std::uint64_t>::max)()) {
            fail(QStringLiteral("PROFILE_REVISION_OVERFLOW")); return;
        }
        expected_revision_ = base_revision_ + (changed ? 1 : 0);
        if (apply_basics_ && client_->supportsKeyTracking()) {
            transition(State::Guarding);
            if (!client_->sendCommand(QStringLiteral("set_configuration_applying"), true)) fail(QStringLiteral("PROFILE_GUARD_UNAVAILABLE"));
            return;
        }
        transition(State::Applying); mutation_started_ = true;
        if (!client_->applyParameters(base_revision_, parameters_)) fail(QStringLiteral("PROFILE_CAS_UNAVAILABLE"));
        return;
    }
    if (!result.error.isEmpty()) { fail(result.error, State::AppliedUnsaved); return; }
    saved_ = result.settings; saved_values_ = submitted_; preferences_ = submitted_preferences_;
    notice_ = result.notice;
    // Saving can take longer than a telemetry interval. Reconfirm the live complete
    // configuration after publication before declaring the operation settled or resuming.
    if (!matchingRuntime()) { fail(QStringLiteral("PROFILE_EXTERNAL_REVISION")); return; }
    post_save_ = true; saving_confirmed_ = true; snapshot_confirmed_ = false;
    transition(State::Confirming); deadline_->start(30000);
    if (!client_->refreshParameters()) fail(QStringLiteral("PROFILE_POST_SAVE_DISCONNECTED"));
}
bool ProfileCoordinator::begin(const aimer::TrackingConfig::Values &values, const std::string &preferences, bool basics,
        const std::string &profileDocument) {
    if (!loaded_ || isBusy() || state_ == State::RecoveryRequired || !client_ || !client_->canWrite() || client_->benchmarkProtected()
            || !model_.runtimeConnected() || model_.runtimeLocked() || !model_.currentRevision()
            || !config_.validate(values).ok()) return false;
    try { submitted_preferences_ = SettingsStore::validateValues(preferences); }
    catch (const std::exception &) { fail(QStringLiteral("PROFILE_PREFERENCES_INVALID")); return false; }
    try {
        auto proposed = Json::parse(submitted_preferences_);
        HotkeyValues hotkeys;
        for (std::size_t i = 0; i < hotkeyOptions.size(); ++i)
            hotkeys[i] = QString::fromStdString(proposed.at(hotkeyOptions[i].field).get<std::string>());
        hotkeys = normalizeHotkeySet(hotkeys);
        for (std::size_t i = 0; i < hotkeyOptions.size(); ++i)
            proposed[hotkeyOptions[i].field] = hotkeys[i].toStdString();
        if (proposed.at("key_tracking_enabled") == true && proposed.at("hotkey_tracking_trigger") == "none")
            throw std::runtime_error("HOTKEY_TRIGGER_REQUIRED");
        if ((!client_->supportsKeyTracking() && (proposed.at("key_tracking_enabled") != false || proposed.at("hotkey_tracking_trigger") != "none"))
            || (!client_->supportsKeyTrackingToggle() && proposed.at("hotkey_key_tracking_toggle") != "none")
            || (!client_->supportsHotkeyVoice() && proposed.at("hotkey_voice_enabled") != false))
            throw std::runtime_error("CONTROL_CAPABILITY_UNAVAILABLE");
        submitted_preferences_ = proposed.dump();
    } catch (const std::exception &) { fail(QStringLiteral("PROFILE_PREFERENCES_INVALID")); return false; }
    try {
        auto original = Json::parse(preferences_);
        const auto status = Json::parse(client_->statusJson().toStdString());
        for (const auto *key : basicKeys) if (status.contains(key)) original[key] = status.at(key);
        original_preferences_ = SettingsStore::validateValues(original.dump());
    } catch (const std::exception &) { fail(QStringLiteral("PROFILE_STATUS_INCOMPLETE")); return false; }
    restoring_basics_ = false; mutation_started_ = false; configuration_uncertain_ = false;
    instance_ = model_.currentInstanceId(); base_revision_ = *model_.currentRevision(); expected_revision_ = base_revision_;
    if (!model_.currentValues()) return false;
    original_ = *model_.currentValues(); submitted_ = values; prepared_.reset(); error_.clear(); default_adoption_ = false;
    imported_document_ = profileDocument;
    apply_basics_ = basics; saving_confirmed_ = false; snapshot_confirmed_ = false; post_save_ = false; basic_uncertain_ = false;
    file_job_ = FileJob::Prepare;
    transition(State::Preparing); deadline_->start(30000); files(FileJob::Prepare); return true;
}
bool ProfileCoordinator::applyDraft() {
    requireThread();
    return canApply() && applyValues(model_.draftValues());
}
bool ProfileCoordinator::applyDraftAndPreferences(const QByteArray &values) {
    requireThread();
    return canApply() && begin(model_.draftValues(), values.toStdString(), true);
}
bool ProfileCoordinator::applySingleParameter(std::string_view name, aimer::TrackingParameterValue value) {
    requireThread();
    if (!canApply() || model_.hasDraft() || model_.isReadOnly(name) || !model_.currentValue(name)) return false;
    auto values = *model_.currentValues(); values[std::string(name)] = value;
    if (!config_.validate(values).ok()) return false;
    quick_change_ = std::make_pair(std::string(name), std::move(value));
    instance_ = model_.currentInstanceId(); quick_refresh_started_ = std::chrono::steady_clock::now();
    QPointer<ProfileCoordinator> guard(this);
    deadline_->start(30000); transition(State::Refreshing);
    if (!guard) return false;
    if (!client_ || !client_->refreshParameters()) { fail(QStringLiteral("PROFILE_QUICK_DISCONNECTED")); return false; }
    return true;
}
bool ProfileCoordinator::applyValues(const aimer::TrackingConfig::Values &values) {
    try {
        auto preferences = Json::parse(preferences_);
        const auto status = Json::parse(client_->statusJson().toStdString());
        for (const auto *key : basicKeys) {
            if (status.contains(key)) preferences[key] = status.at(key);
            else if (std::string_view(key) == "hotkey_voice_enabled" && !client_->supportsHotkeyVoice()) preferences[key] = false;
            else if (std::string_view(key) == "key_tracking_enabled" && !client_->supportsKeyTracking()) preferences[key] = false;
            else if (std::string_view(key) == "hotkey_tracking_trigger" && !client_->supportsKeyTracking()) preferences[key] = "none";
            else if (std::string_view(key) == "hotkey_key_tracking_toggle" && !client_->supportsKeyTrackingToggle()) preferences[key] = "none";
            else throw std::runtime_error("PROFILE_STATUS_INCOMPLETE");
        }
        return begin(values, preferences.dump(), false);
    } catch (const std::exception &) { fail(QStringLiteral("PROFILE_STATUS_INCOMPLETE")); return false; }
}
bool ProfileCoordinator::applyPreferences(const QByteArray &values) {
    requireThread();
    return canApply() && !model_.hasDraft() && model_.currentValues() && begin(*model_.currentValues(), values.toStdString(), true);
}
bool ProfileCoordinator::saveBenchmarkDraft(const QByteArray &draft) {
    requireThread();
    if (!loaded_ || isBusy() || (state_ != State::Idle && state_ != State::DraftUnsaved)) return false;
    try {
        auto values = runtime::detail::objectFromJson(preferences_);
        values["benchmark_draft"] = runtime::detail::objectFromJson(draft.toStdString());
        submitted_preferences_ = SettingsStore::validateValues(values.dump());
        error_.clear(); transition(State::Saving); files(FileJob::BenchmarkDraft); return true;
    } catch (const std::exception &) { fail(QStringLiteral("PROFILE_DRAFT_INVALID"), State::DraftUnsaved); return false; }
}
bool ProfileCoordinator::restoreSaved() {
    requireThread();
    if (!canRestoreSaved()) return false;
    // Explicit recovery uses the latest revision, never the revision of the original failed save.
    const bool defaultAdoption = default_adoption_;
    const bool accepted = begin(saved_values_, saved_ ? saved_->settings.values_json : SettingsStore::defaultValues(), true);
    if (accepted) default_adoption_ = defaultAdoption;
    return accepted;
}
bool ProfileCoordinator::importV1(const runtime::fs::path &settingsFile) {
    requireThread();
    if (!canImport() || !model_.currentValues()) return false;
    import_file_ = settingsFile;
    instance_ = model_.currentInstanceId(); base_revision_ = *model_.currentRevision(); original_ = *model_.currentValues();
    file_job_ = FileJob::Import;
    transition(State::Preparing); deadline_->start(30000); files(FileJob::Import);
    return true;
}
bool ProfileCoordinator::importTrackingDraft(const runtime::fs::path &profileFile) {
    requireThread();
    if (!canLoadTrackingDraft() || profileFile.empty()) return false;
    import_file_ = profileFile;
    instance_ = model_.currentInstanceId(); base_revision_ = model_.currentRevision().value_or(0);
    original_ = model_.draftValues(); file_job_ = FileJob::TrackingImport;
    file_return_state_ = state_;
    QPointer<ProfileCoordinator> guard(this);
    deadline_->start(30000); transition(State::Preparing);
    if (!guard) return false;
    files(FileJob::TrackingImport);
    return true;
}
bool ProfileCoordinator::restoreTrackingDefaults() {
    requireThread();
    if (!canLoadTrackingDraft()) return false;
    QPointer<ProfileCoordinator> guard(this);
    const auto previous = state_;
    file_job_ = FileJob::TrackingImport; transition(State::Preparing);
    if (!guard) return false;
    if (!model_.loadSavedDraft(config_.defaultValues(), true)) {
        if (guard) transition(previous);
        return false;
    }
    if (!guard) return true;
    error_.clear(); transition(State::Idle);
    return true;
}
bool ProfileCoordinator::cancelTrackingImport() {
    requireThread();
    if (!file_running_ || file_job_ != FileJob::TrackingImport || !file_cancelled_) return false;
    file_cancelled_->store(true); deadline_->stop();
    emit changed();
    return true;
}
bool ProfileCoordinator::exportSavedProfile(const runtime::fs::path &destination) {
    requireThread();
    if (!canExportSavedProfile() || destination.empty()) return false;
    import_file_ = destination; file_return_state_ = state_; file_job_ = FileJob::Export;
    QPointer<ProfileCoordinator> guard(this);
    transition(State::Preparing);
    if (!guard) return false;
    files(FileJob::Export);
    return true;
}
bool ProfileCoordinator::configureStartup(const runtime::RuntimeContext &context) {
    requireThread();
    if (!loaded_ || !context_ || context.data_root != context_->data_root || isBusy()
            || state_ == State::RecoveryRequired || !client_ || !client_->isConnected()) return false;
    try {
        const auto status = Json::parse(client_->statusJson().toStdString());
        if (!status.at("paused").get<bool>() || model_.currentInstanceId().toStdString() != context.instance_id
                || !model_.loadSavedDraft(saved_values_)) {
            fail(QStringLiteral("PROFILE_START_EDIT_CONFLICT")); return false;
        }
    } catch (const std::exception &) { fail(QStringLiteral("PROFILE_START_NOT_PAUSED")); return false; }
    context_ = context; startup_ = true;
    if (!begin(saved_values_, preferences_, true)) { startup_ = false; return false; }
    return true;
}
void ProfileCoordinator::ack(const QString &command, const QByteArray &response, bool accepted) {
    if (state_ == State::Guarding && command == QStringLiteral("set_configuration_applying")) {
        configuration_uncertain_ = false;
        try {
            if (!accepted || Json::parse(response.toStdString()).at("configuration_applying") != true)
                throw std::runtime_error("PROFILE_GUARD_REJECTED");
            configuration_guarded_ = true; mutation_started_ = true; transition(State::Applying);
            if (!client_->applyParameters(base_revision_, parameters_)) fail(QStringLiteral("PROFILE_CAS_UNAVAILABLE"));
        } catch (const std::exception &) { fail(QStringLiteral("PROFILE_GUARD_REJECTED")); }
        return;
    }
    if (state_ == State::Releasing && command == QStringLiteral("set_configuration_applying")) {
        configuration_uncertain_ = false;
        try {
            if (!accepted || Json::parse(response.toStdString()).at("configuration_applying") != false)
                throw std::runtime_error("PROFILE_RELEASE_REJECTED");
            configuration_guarded_ = false; mutation_started_ = false; deadline_->stop();
            const bool startup = startup_; startup_ = false; default_adoption_ = false; transition(State::Idle);
            if (startup) emit startupFinished(canResume());
        } catch (const std::exception &) { fail(QStringLiteral("PROFILE_RELEASE_REJECTED")); }
        return;
    }
    if (state_ == State::Applying && command == QStringLiteral("apply_tracking_parameters")) {
        try {
            const auto value = Json::parse(response.toStdString());
            if (!accepted) { fail(QStringLiteral("PROFILE_CAS_REJECTED")); return; }
            if (!prepared_ || revision(value) != expected_revision_ || value.at("manifest_sha256") != prepared_->manifest_sha256
                    || value.at("profile_sha256") != prepared_->profile_sha256 || value.at("locked") != false)
                throw std::runtime_error("PROFILE_ACK_MISMATCH");
            transition(State::Confirming); client_->refreshParameters();
        } catch (const std::exception &) { fail(QStringLiteral("PROFILE_ACK_MISMATCH")); }
    } else if ((state_ == State::Basics || state_ == State::RollingBack) && command == commandFor(basic_index_)) {
        if (!accepted) { fail(QStringLiteral("PROFILE_BASIC_REJECTED")); return; }
        try {
            const auto value = Json::parse(response.toStdString());
            const auto desired = Json::parse(submitted_preferences_);
            const bool equal = confirmsBasic(basic_index_, value, desired);
            if (!equal || ((startup_ || default_adoption_) && value.at("paused") != true)) throw std::runtime_error("PROFILE_BASIC_ACK");
            ++basic_index_; sendBasic();
        } catch (const std::exception &) { fail(QStringLiteral("PROFILE_BASIC_ACK_MISMATCH")); }
    }
}
void ProfileCoordinator::parameters(const QByteArray &response) {
    if (state_ == State::Refreshing) {
        // A reply requested before the click cannot authorize a quick configuration change.
        if (!client_ || client_->parametersRequestedAt() <= quick_refresh_started_) return;
        if (!quick_change_ || model_.currentInstanceId() != instance_ || !model_.currentValues()
                || !model_.runtimeConnected() || model_.runtimeLocked() || model_.hasDraft()
                || model_.hasActiveEditor() || !model_.validateDraft().ok()) {
            fail(QStringLiteral("PROFILE_QUICK_EDIT_CONFLICT")); return;
        }
        try {
            const auto snapshot = Json::parse(response.toStdString());
            if (snapshot.at("instance_id") != instance_.toStdString() || snapshot.at("locked") != false
                    || revision(snapshot) != model_.currentRevision()
                    || snapshot.at("manifest_sha256") != config_.snapshot()->manifestSha256()
                    || snapshot.at("profile_sha256") != config_.profileSha256(*model_.currentValues())
                    || aimer::ProfileCodec::decodeParameters(snapshot.at("parameters").dump(), config_) != *model_.currentValues()) {
                fail(QStringLiteral("PROFILE_QUICK_SNAPSHOT_CHANGED")); return;
            }
        } catch (const std::exception &) { fail(QStringLiteral("PROFILE_QUICK_SNAPSHOT_INVALID")); return; }
        auto values = *model_.currentValues(); values[quick_change_->first] = quick_change_->second;
        quick_change_.reset(); state_ = State::Idle;
        if (!canApply() || !applyValues(values)) fail(QStringLiteral("PROFILE_QUICK_UNAVAILABLE"));
        return;
    }
    if (state_ != State::Confirming) { emit changed(); return; }
    try {
        const auto value = Json::parse(response.toStdString());
        const auto values = aimer::ProfileCodec::decodeParameters(value.at("parameters").dump(), config_);
        if (!prepared_ || value.at("instance_id") != instance_.toStdString() || revision(value) != expected_revision_
                || value.at("manifest_sha256") != prepared_->manifest_sha256 || value.at("profile_sha256") != prepared_->profile_sha256
                || value.at("locked") != false || values != submitted_
                || !model_.acknowledgeApplied(instance_, expected_revision_, submitted_)) {
            fail(QStringLiteral("PROFILE_EXTERNAL_REVISION")); return;
        }
        snapshot_confirmed_ = true;
        if (apply_basics_ && !saving_confirmed_) { basic_index_ = 0; transition(State::Basics); sendBasic(); }
        else { saving_confirmed_ = true; client_->refreshStatus(); }
    } catch (const std::exception &) { fail(QStringLiteral("PROFILE_CONFIRM_INVALID")); }
}
void ProfileCoordinator::sendBasic() {
    while (basic_index_ < basicSteps && (((basic_index_ == 0 || basic_index_ == voiceStep) && !client_->supportsHotkeyVoice())
        || ((basic_index_ == 1 || basic_index_ == modeStep) && !client_->supportsKeyTracking())
        || (std::string_view(keyFor(basic_index_)) == "hotkey_key_tracking_toggle" && !client_->supportsKeyTrackingToggle())
        || (client_->supportsKeyTracking() && ((basic_index_ >= 1 && basic_index_ < clearEnd)
            || (basic_index_ >= clearEnd + 3 && basic_index_ < modeStep))))) ++basic_index_;
    if (basic_index_ == basicSteps) {
        if (restoring_basics_) {
            mutation_started_ = false; error_ = rollback_error_; deadline_->stop();
            const bool startup = startup_; startup_ = false;
            transition(State::Conflict); emit errorOccurred(error_, QStringLiteral("profile-confirm"));
            if (startup) emit startupFinished(false);
            return;
        }
        saving_confirmed_ = true; snapshot_confirmed_ = false; transition(State::Confirming); client_->refreshParameters();
        return;
    }
    const auto desired = Json::parse(submitted_preferences_);
    const auto value = expectedBasicValue(basic_index_, desired);
    if (basic_index_ == 1 || basic_index_ == modeStep) {
        const auto trigger = basic_index_ == 1 ? QStringLiteral("none")
            : QString::fromStdString(desired.at("hotkey_tracking_trigger").get<std::string>());
        Json keys;
        if (basic_index_ == modeStep) {
            for (const auto *key : clearKeys) {
                if (std::string_view(key) == "hotkey_key_tracking_toggle" && !client_->supportsKeyTrackingToggle()) continue;
                keys[std::string(key).substr(7)] = desired.at(key);
            }
        }
        if (!client_ || !client_->configureKeyTracking(value.get<bool>(), trigger,
            basic_index_ == modeStep ? QByteArray::fromStdString(keys.dump()) : QByteArray{})) fail(QStringLiteral("PROFILE_BASIC_UNAVAILABLE"));
        return;
    }
    const auto variant = value.is_string() ? QVariant(QString::fromStdString(value.get<std::string>()))
        : value.is_boolean() ? QVariant(value.get<bool>()) : QVariant(value.get<double>());
    if (!client_ || !client_->sendCommand(commandFor(basic_index_), variant)) fail(QStringLiteral("PROFILE_BASIC_UNAVAILABLE"));
}
bool ProfileCoordinator::matchingPreferences(const QByteArray &response) const {
    try {
        const auto value = Json::parse(response.toStdString());
        const auto desired = Json::parse(submitted_preferences_);
        for (const auto *key : basicKeys) {
            if (!value.contains(key)) {
                if ((std::string_view(key) == "hotkey_voice_enabled" && !client_->supportsHotkeyVoice() && desired.at(key) == false)
                    || (std::string_view(key) == "key_tracking_enabled" && !client_->supportsKeyTracking() && desired.at(key) == false)
                    || (std::string_view(key) == "hotkey_tracking_trigger" && !client_->supportsKeyTracking() && desired.at(key) == "none")
                    || (std::string_view(key) == "hotkey_key_tracking_toggle" && !client_->supportsKeyTrackingToggle() && desired.at(key) == "none")) continue;
                return false;
            }
            if (desired.at(key).is_number()) { if (value.at(key).get<float>() != desired.at(key).get<float>()) return false; }
            else if (value.at(key) != desired.at(key)) return false;
        }
        return !(startup_ || default_adoption_) || value.at("paused") == true;
    } catch (const std::exception &) { return false; }
}
void ProfileCoordinator::status(const QByteArray &response) {
    if (configuration_uncertain_ && (state_ == State::Guarding || state_ == State::Releasing)) {
        ack(QStringLiteral("set_configuration_applying"), response, true);
        return;
    }
    if ((state_ == State::Basics || state_ == State::RollingBack) && basic_uncertain_) {
        basic_uncertain_ = false;
        ack(commandFor(basic_index_), response, true);
        return;
    }
    if (state_ == State::Confirming && saving_confirmed_ && snapshot_confirmed_) {
        if (!matchingRuntime() || !matchingPreferences(response)) {
            fail(QStringLiteral("PROFILE_CONFIGURATION_CHANGED")); return;
        }
        if (post_save_) {
            if (configuration_guarded_) {
                post_save_ = false; transition(State::Releasing); deadline_->start(30000);
                if (!client_->sendCommand(QStringLiteral("set_configuration_applying"), false)) fail(QStringLiteral("PROFILE_RELEASE_UNAVAILABLE"));
                return;
            }
            post_save_ = false; const bool startup = startup_; startup_ = false; default_adoption_ = false; deadline_->stop();
            transition(State::Idle);
            if (startup) emit startupFinished(canResume());
            return;
        }
        transition(State::Saving); deadline_->stop(); files(FileJob::Save);
    }
}
bool ProfileCoordinator::retrySave() {
    requireThread();
    if (!canRetrySave()) return false;
    // Refresh both current parameter revision and basic preferences before a save-only retry.
    saving_confirmed_ = true; snapshot_confirmed_ = false; transition(State::Confirming); deadline_->start(30000);
    if (!client_->refreshParameters()) { fail(QStringLiteral("PROFILE_RETRY_DISCONNECTED"), State::AppliedUnsaved); return false; }
    return true;
}
}
