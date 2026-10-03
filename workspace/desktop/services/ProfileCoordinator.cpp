/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "ProfileCoordinator.hpp"
#include "JsonSupport.hpp"
#include <QDateTime>
#include <QThread>
#include <QRegularExpression>
#include <QRunnable>
#include <array>
#include <limits>

namespace aime::desktop {
namespace {
using runtime::detail::Json;
constexpr std::array<const char *, 7> basicKeys = {"target", "game_sensitivity", "tracking_strength",
    "hotkey_pause", "hotkey_ct_head", "hotkey_t_head", "hotkey_resume"};
constexpr std::array<const char *, 4> clearKeys = {"hotkey_pause", "hotkey_ct_head", "hotkey_t_head", "hotkey_resume"};
constexpr int basicSteps = static_cast<int>(clearKeys.size() + basicKeys.size());
const char *keyFor(int index) { return index < 4 ? clearKeys.at(index) : basicKeys.at(index - 4); }
QString commandFor(int index) { return QStringLiteral("set_") + QString::fromLatin1(keyFor(index)); }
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
        if (state_ == State::Applying && command == QStringLiteral("apply_tracking_parameters")) {
            transition(State::Confirming); // ControlClient reads the full revision; never resubmit CAS.
        } else if (state_ == State::Basics && command == commandFor(basic_index_)) {
            fail(QStringLiteral("PROFILE_BASIC_UNCERTAIN"));
        }
    });
    connect(&client, &ControlClient::commandCancelled, this, [this](const QString &command, const QString &) {
        if ((state_ == State::Applying && command == QStringLiteral("apply_tracking_parameters"))
                || (state_ == State::Basics && command == commandFor(basic_index_)))
            fail(QStringLiteral("PROFILE_COMMAND_CANCELLED"));
    });
    connect(&client, &ControlClient::operationFailed, this, [this](const QString &) {
        if (isBusy() && state_ != State::Loading && state_ != State::Saving)
            fail(QStringLiteral("PROFILE_CONNECTION_LOST"));
        else emit changed();
    });
    files(FileJob::Load);
}
ProfileCoordinator::State ProfileCoordinator::state() const { return state_; }
bool ProfileCoordinator::isBusy() const {
    return file_running_ || state_ == State::Loading || state_ == State::Preparing
        || state_ == State::Applying || state_ == State::Confirming || state_ == State::Basics || state_ == State::Saving;
}
bool ProfileCoordinator::isLoaded() const { return loaded_; }
bool ProfileCoordinator::canApply() const {
    return loaded_ && !isBusy() && state_ != State::RecoveryRequired && state_ != State::AppliedUnsaved
        && client_ && client_->canWrite() && model_.runtimeConnected() && !model_.runtimeLocked()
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
    return state_ == State::AppliedUnsaved && !isBusy() && prepared_ && matchingRuntime();
}
bool ProfileCoordinator::canResume() const {
    return loaded_ && state_ == State::Idle && !isBusy() && client_ && client_->canWrite()
        && model_.runtimeConnected() && !model_.runtimeLocked() && !model_.dirtyCount()
        && !model_.hasActiveEditor() && !model_.hasConflicts() && model_.validateDraft().ok();
}
QByteArray ProfileCoordinator::preferences() const { return QByteArray::fromStdString(preferences_); }
QString ProfileCoordinator::stateText() const {
    switch (state_) {
    case State::Loading: return tr("正在校验已提交设置");
    case State::Idle: return saved_ ? tr("已保存 · 提交 %1").arg(saved_->settings.commit_sequence) : tr("默认设置 · 尚未保存");
    case State::Preparing: return tr("正在校验并准备 Profile");
    case State::Applying: return tr("Pending · 等待 Core 参数确认");
    case State::Confirming: return tr("正在重读并核对 Core 配置");
    case State::Basics: return tr("Pending · 等待基础设置确认");
    case State::Saving: return tr("Core 已确认 · 正在保存设置");
    case State::AppliedUnsaved: return tr("AppliedUnsaved · Core 已应用，保存失败：%1；可重试保存").arg(error_);
    case State::Conflict: return tr("配置未确认：%1；请刷新并核对").arg(error_);
    case State::RecoveryRequired: return tr("设置恢复冲突：%1；Core 保持暂停").arg(error_);
    }
    return {};
}
void ProfileCoordinator::transition(State state) { state_ = state; emit changed(); }
void ProfileCoordinator::fail(const QString &code, State state) {
    error_ = code; deadline_->stop(); saving_confirmed_ = false;
    const bool startup = startup_; startup_ = false;
    transition(state);
    if (startup) emit startupFinished(false);
}
void ProfileCoordinator::files(FileJob job) {
    requireThread();
    if (!context_ || file_running_) throw std::logic_error("PROFILE_FILE_JOB");
    file_job_ = job;
    file_running_ = true;
    const auto context = *context_;
    const auto values = submitted_;
    const auto preferences = submitted_preferences_;
    const auto reference = prepared_;
    const auto expected = saved_ ? saved_->document_sha256 : std::string{};
    const auto observer = observer_;
    pool_->start(QRunnable::create([this, context, values, preferences, reference, expected, observer, job] {
        FileResult result;
        try {
            const aimer::TrackingConfig config;
            SettingsStore store(context, config, observer);
            ProfileService profiles(context, config, observer);
            if (job == FileJob::Load) {
                const auto recovery = store.inspect();
                if (!recovery.current_error.empty()) throw std::runtime_error(recovery.current_error);
                result.settings = recovery.current;
                if (result.settings) result.values = profiles.load(result.settings->settings.profile).parameters;
                else result.values = config.defaultValues();
            } else if (job == FileJob::Prepare) {
                auto profile = aimer::ProfileCodec::defaults(config,
                    QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs).toStdString());
                profile.parameters = values; profile.profileSha256 = config.profileSha256(values);
                const auto document = aimer::ProfileCodec::encode(profile, config);
                (void)SettingsStore::validateValues(preferences);
                result.reference = profiles.prepare(document);
                result.parameters = QByteArray::fromStdString(Json::parse(document).at("parameters").dump());
            } else {
                if (!reference) throw std::runtime_error("PROFILE_NOT_PREPARED");
                result.settings = store.commit(*reference, preferences, expected);
            }
        } catch (const std::exception &e) {
            // Existing file/codec exceptions use stable codes. Do not surface parser input bytes.
            const auto code = QString::fromLatin1(e.what());
            result.error = code.contains(QRegularExpression(QStringLiteral("^[A-Z][A-Z0-9_]+$")))
                ? code : QStringLiteral("PROFILE_FILE_FAILED");
        }
        QMetaObject::invokeMethod(this, [this, result = std::move(result)] { fileFinished(result); }, Qt::QueuedConnection);
    }));
}
void ProfileCoordinator::fileFinished(const FileResult &result) {
    file_running_ = false;
    if (file_job_ == FileJob::Load) {
        loaded_ = true;
        if (!result.error.isEmpty()) { fail(result.error, State::RecoveryRequired); emit loaded(false); return; }
        saved_ = result.settings; saved_values_ = result.values;
        if (saved_) preferences_ = saved_->settings.values_json;
        transition(State::Idle); emit loaded(true); return;
    }
    if (file_job_ == FileJob::Prepare) {
        if (state_ != State::Preparing) { emit changed(); return; }
        if (!result.error.isEmpty()) { fail(result.error); return; }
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
        transition(State::Applying);
        if (!client_->applyParameters(base_revision_, parameters_)) fail(QStringLiteral("PROFILE_CAS_UNAVAILABLE"));
        return;
    }
    if (!result.error.isEmpty()) { fail(result.error, State::AppliedUnsaved); return; }
    saved_ = result.settings; saved_values_ = submitted_; preferences_ = submitted_preferences_;
    // Saving can take longer than a telemetry interval. Reconfirm the live complete
    // configuration after publication before declaring the operation settled or resuming.
    if (!matchingRuntime()) { fail(QStringLiteral("PROFILE_EXTERNAL_REVISION")); return; }
    post_save_ = true; saving_confirmed_ = true; snapshot_confirmed_ = false;
    transition(State::Confirming); deadline_->start(30000);
    if (!client_->refreshParameters()) fail(QStringLiteral("PROFILE_POST_SAVE_DISCONNECTED"));
}
bool ProfileCoordinator::begin(const aimer::TrackingConfig::Values &values, const std::string &preferences, bool basics) {
    if (!loaded_ || isBusy() || state_ == State::RecoveryRequired || !client_ || !client_->canWrite()
            || !model_.runtimeConnected() || model_.runtimeLocked() || !model_.currentRevision()
            || !config_.validate(values).ok()) return false;
    try { submitted_preferences_ = SettingsStore::validateValues(preferences); }
    catch (const std::exception &) { fail(QStringLiteral("PROFILE_PREFERENCES_INVALID")); return false; }
    instance_ = model_.currentInstanceId(); base_revision_ = *model_.currentRevision(); expected_revision_ = base_revision_;
    if (!model_.currentValues()) return false;
    original_ = *model_.currentValues(); submitted_ = values; prepared_.reset(); error_.clear();
    apply_basics_ = basics; saving_confirmed_ = false; snapshot_confirmed_ = false; post_save_ = false;
    transition(State::Preparing); deadline_->start(30000); files(FileJob::Prepare); return true;
}
bool ProfileCoordinator::applyDraft() {
    requireThread();
    if (!canApply()) return false;
    try {
        auto preferences = Json::parse(preferences_);
        const auto status = Json::parse(client_->statusJson().toStdString());
        for (const auto *key : basicKeys) preferences[key] = status.at(key);
        return begin(model_.draftValues(), preferences.dump(), false);
    } catch (const std::exception &) { fail(QStringLiteral("PROFILE_STATUS_INCOMPLETE")); return false; }
}
bool ProfileCoordinator::applyPreferences(const QByteArray &values) {
    requireThread();
    return canApply() && model_.currentValues() && begin(*model_.currentValues(), values.toStdString(), true);
}
bool ProfileCoordinator::restoreSaved() {
    requireThread();
    if (isBusy() || !loaded_ || state_ == State::RecoveryRequired || !model_.runtimeConnected() || model_.hasActiveEditor()) return false;
    // Explicit recovery uses the latest revision, never the revision of the original failed save.
    return begin(saved_values_, saved_ ? saved_->settings.values_json : SettingsStore::defaultValues(), true);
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
    if (state_ == State::Applying && command == QStringLiteral("apply_tracking_parameters")) {
        try {
            const auto value = Json::parse(response.toStdString());
            if (!accepted) { fail(QStringLiteral("PROFILE_CAS_REJECTED")); return; }
            if (!prepared_ || revision(value) != expected_revision_ || value.at("manifest_sha256") != prepared_->manifest_sha256
                    || value.at("profile_sha256") != prepared_->profile_sha256 || value.at("locked") != false)
                throw std::runtime_error("PROFILE_ACK_MISMATCH");
            transition(State::Confirming); client_->refreshParameters();
        } catch (const std::exception &) { fail(QStringLiteral("PROFILE_ACK_MISMATCH")); }
    } else if (state_ == State::Basics && command == commandFor(basic_index_)) {
        if (!accepted) { fail(QStringLiteral("PROFILE_BASIC_REJECTED")); return; }
        try {
            const auto value = Json::parse(response.toStdString());
            const auto desired = Json::parse(submitted_preferences_);
            const auto key = keyFor(basic_index_);
            const auto expected = basic_index_ < 4 ? Json("none") : desired.at(key);
            // Core stores these numeric preferences as float. Compare their original float value.
            const bool equal = expected.is_number()
                ? value.at(key).get<float>() == expected.get<float>() : value.at(key) == expected;
            if (!equal || (startup_ && value.at("paused") != true)) throw std::runtime_error("PROFILE_BASIC_ACK");
            if (++basic_index_ < basicSteps) sendBasic();
            else { saving_confirmed_ = true; snapshot_confirmed_ = false; transition(State::Confirming); client_->refreshParameters(); }
        } catch (const std::exception &) { fail(QStringLiteral("PROFILE_BASIC_ACK_MISMATCH")); }
    }
}
void ProfileCoordinator::parameters(const QByteArray &response) {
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
    const auto desired = Json::parse(submitted_preferences_);
    const auto value = basic_index_ < 4 ? Json("none") : desired.at(keyFor(basic_index_));
    const auto variant = value.is_string() ? QVariant(QString::fromStdString(value.get<std::string>())) : QVariant(value.get<double>());
    if (!client_ || !client_->sendCommand(commandFor(basic_index_), variant)) fail(QStringLiteral("PROFILE_BASIC_UNAVAILABLE"));
}
bool ProfileCoordinator::matchingPreferences(const QByteArray &response) const {
    try {
        const auto value = Json::parse(response.toStdString());
        const auto desired = Json::parse(submitted_preferences_);
        for (const auto *key : basicKeys) {
            if (desired.at(key).is_number()) { if (value.at(key).get<float>() != desired.at(key).get<float>()) return false; }
            else if (value.at(key) != desired.at(key)) return false;
        }
        return !startup_ || value.at("paused") == true;
    } catch (const std::exception &) { return false; }
}
void ProfileCoordinator::status(const QByteArray &response) {
    if (state_ == State::Confirming && saving_confirmed_ && snapshot_confirmed_) {
        if (!matchingRuntime() || !matchingPreferences(response)) {
            fail(QStringLiteral("PROFILE_CONFIGURATION_CHANGED")); return;
        }
        if (post_save_) {
            post_save_ = false; const bool startup = startup_; startup_ = false; deadline_->stop();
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
