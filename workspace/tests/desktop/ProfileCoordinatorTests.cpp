/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "ProfileCoordinator.hpp"
#include "BenchmarkCoordinator.hpp"
#include "ConfigurationService.hpp"
#include "PreviewOptions.hpp"
#include "HotkeyCodec.hpp"
#include "../../desktop/ui/HotkeyEditor.hpp"
#include "../../desktop/ui/BenchmarkPage.hpp"
#include "../../desktop/ui/BenchmarkResultsView.hpp"
#include "../../desktop/ui/Theme.hpp"
#include "../../desktop/app/MainWindow.hpp"
#include "../../desktop/app/AppController.hpp"
#include "../../desktop/models/LogModel.hpp"
#include "CoreInstance.hpp"
#include "JsonSupport.hpp"
#include <QFile>
#include <QFileDialog>
#include <QHostAddress>
#include <QSignalSpy>
#include <QLineEdit>
#include <QListView>
#include <QItemSelectionModel>
#include <QComboBox>
#include <QCheckBox>
#include <QLabel>
#include <QMessageBox>
#include <QTimer>
#include <QScreen>
#include <QAbstractScrollArea>
#include <QAbstractItemView>
#include <QScrollArea>
#include <QScrollBar>
#include <QGroupBox>
#include <QSlider>
#include <QSpinBox>
#include <QTabWidget>
#include <QPushButton>
#include <QProgressBar>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QScopeGuard>
#include <QTest>
#include <QUuid>
#include <atomic>
#include <fstream>
#include <memory>
#include <windows.h>

namespace dt = aime::desktop;
namespace rt = aime::runtime;
using rt::detail::Json;
class ProfileCoordinatorTests final : public QObject {
    Q_OBJECT
    QTemporaryDir root_;
    QTcpServer server_;
    rt::RuntimeContext context_;
    std::unique_ptr<rt::CoreInstance> core_;
    std::unique_ptr<aimer::TrackingConfig> runtime_;
    Json preferences_;
    bool recording_ = false;
    std::uint64_t key_revision_ = 1;
    bool configuration_applying_ = false;
    Json preview_;
    QStringList commands_;
    QString scenario_;
    int recovery_status_count_ = 0;
    bool paused_ = true;
    bool locked_ = false;
    QString protection_;
    QByteArray frame(const Json &value) const { return QByteArray::fromStdString(value.dump()); }
    Json parameterResult(bool full = true) const {
        const auto snapshot = runtime_->snapshot();
        Json result = {{"ok", true}, {"revision", snapshot->revision()}, {"locked", locked_},
            {"manifest_sha256", snapshot->manifestSha256()}, {"profile_sha256", snapshot->profileSha256()}};
        if (full) {
            auto profile = aimer::ProfileCodec::defaults(*runtime_, "2026-10-03T00:00:00Z");
            profile.parameters = snapshot->values(); profile.profileSha256 = snapshot->profileSha256();
            result["parameters"] = Json::parse(aimer::ProfileCodec::encode(profile, *runtime_)).at("parameters");
        }
        return result;
    }
    Json statusResult() const {
        auto result = preferences_;
        result["ok"] = true; result["running"] = true; result["paused"] = paused_;
        result["aim_anchor_revision"] = std::uint64_t{1};
        result["hotkey_recording"] = recording_;
        result["key_tracking_revision"] = key_revision_;
        result["configuration_applying"] = configuration_applying_;
        result.update(preview_);
        result["tracking_trace_recording"] = protection_ == "tracking";
        result["benchmark_session_active"] = protection_ == "benchmark";
        return result;
    }
    void reply(QTcpSocket *socket, const QByteArray &request) {
        try {
            const auto route = core_->authorize(request.toStdString());
            const auto payload = Json::parse(route.payload_json);
            const auto command = payload.at("command").get<std::string>();
            commands_.append(QString::fromStdString(command));
            Json result;
            if (command == "get_identity") result = {{"ok", true}, {"identity", Json::parse(core_->identityJson())}};
            else if (command == "set_configuration_applying") {
                QVERIFY(payload.at("value").is_boolean());
                configuration_applying_ = payload.at("value").get<bool>();
                result = statusResult();
                if (scenario_ == "guard-lost-ack" || scenario_ == "release-lost-ack") {
                    if ((scenario_ == "guard-lost-ack" && configuration_applying_)
                        || (scenario_ == "release-lost-ack" && !configuration_applying_)) return;
                }
            }
            else if (command == "set_hotkey_recording") {
                QVERIFY(payload.at("value").is_boolean());
                recording_ = payload.at("value").get<bool>();
                result = statusResult();
            }
            else if (command == "configure_key_tracking") {
                QVERIFY(payload.at("enabled").is_boolean());
                QVERIFY(payload.at("trigger").is_string());
                auto proposed = preferences_;
                proposed["key_tracking_enabled"] = payload.at("enabled");
                proposed["hotkey_tracking_trigger"] = payload.at("trigger");
                if (payload.contains("hotkeys")) {
                    for (const auto &[key, value] : payload.at("hotkeys").items()) proposed["hotkey_" + key] = value;
                }
                bool valid = !locked_ && payload.at("base_revision") == key_revision_
                    && (payload.at("enabled") == false || payload.at("trigger") != "none");
                if (scenario_ == "hotkey-reject" && proposed.at("hotkey_pause") != "none") valid = false;
                if (scenario_ == "trigger-reject" && payload.at("enabled") == true) valid = false;
                if (valid) { preferences_ = proposed; ++key_revision_; }
                result = statusResult(); result["ok"] = valid;
                if (scenario_ == "trigger-lost-ack" && payload.at("enabled") == true) return;
                if (scenario_ == "trigger-mismatch" && payload.at("enabled") == true) result["hotkey_tracking_trigger"] = "F12";
            }
            else if (command == "get_tracking_parameters") {
                if (scenario_ == "close-save-timeout") return;
                result = parameterResult();
            }
            else if (command == "apply_tracking_parameters") {
                if (scenario_ == "external-before-cas") {
                    auto external = runtime_->snapshot()->values(); external["motion.ocm_history_capacity"] = std::int64_t{12};
                    (void)runtime_->replaceAll(external, runtime_->snapshot()->revision());
                }
                const auto values = aimer::ProfileCodec::decodeParameters(payload.at("parameters").dump(), *runtime_);
                const auto applied = runtime_->replaceAll(values, payload.at("base_revision").get<std::uint64_t>());
                result = parameterResult(false); result["ok"] = applied.ok() && !locked_;
                if (scenario_ == "bad-ack") result["profile_sha256"] = std::string(64, 'A');
                if (scenario_ == "external-after-cas") {
                    auto external = runtime_->snapshot()->values(); external["motion.ocm_history_capacity"] = std::int64_t{14};
                    (void)runtime_->replaceAll(external, runtime_->snapshot()->revision());
                }
                if (scenario_ == "lost-ack" || scenario_ == "lost-ack-external") {
                    if (scenario_ == "lost-ack-external") {
                        auto external = runtime_->snapshot()->values(); external["motion.ocm_history_capacity"] = std::int64_t{16};
                        (void)runtime_->replaceAll(external, runtime_->snapshot()->revision());
                    }
                    return;
                }
            } else if (const auto *option = dt::previewOption(command)) {
                const bool accepted = scenario_ != "preview-reject";
                if (!payload.at("value").is_boolean()) throw std::runtime_error("PREVIEW_BOOL_REQUIRED");
                if (accepted) preview_[option->field] = payload.at("value");
                preview_["preview_state"] = preview_.at("preview_enabled").get<bool>() ? "waiting_frame" : "disabled";
                result = statusResult(); result["ok"] = accepted;
                if (!accepted) result["message"] = "controlled preview rejection";
                if (scenario_ == "preview-lost-ack") return;
            } else {
                bool valid = true;
                if (command.starts_with("set_")) {
                    auto proposed = preferences_; proposed[command.substr(4)] = payload.at("value");
                    try { (void)dt::SettingsStore::validateValues(proposed.dump()); }
                    catch (const std::exception &) { valid = false; }
                    if (scenario_ == "hotkey-reject" && command == "set_hotkey_pause" && payload.at("value") != "none") valid = false;
                    if (valid) preferences_ = proposed;
                }
                if (command == "pause") paused_ = true;
                if (command == "resume") paused_ = false;
                if ((scenario_ == "defaults-resume-basic" && command == "set_target")
                        || (scenario_ == "defaults-resume-confirm" && command == "get_status")
                        || (scenario_ == "defaults-resume-postsave" && command == "get_status" && ++recovery_status_count_ == 2)) {
                    paused_ = false; scenario_.clear();
                }
                result = statusResult();
                result["ok"] = valid;
                if (scenario_ == "basic-reject" && command == "set_game_sensitivity") result["ok"] = false;
                if (scenario_ == "basic-mismatch" && command == "set_tracking_strength") result["tracking_strength"] = 1.5;
            }
            if (scenario_ == "quick-bad-hash" && command == "get_tracking_parameters")
                result["profile_sha256"] = std::string(64, 'A');
            auto document = Json::parse(core_->response(route.request_id, result.dump()));
            if (scenario_ == "quick-identity-change" && command == "get_tracking_parameters")
                document["instance_id"] = QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
            auto bytes = frame(document) + '\n';
            if (scenario_ == "delayed-parameters" && command == "get_tracking_parameters") {
                scenario_.clear();
                QTimer::singleShot(150, socket, [socket, bytes] { socket->write(bytes); socket->disconnectFromHost(); });
                return;
            }
            socket->write(bytes); socket->disconnectFromHost();
        } catch (const std::exception &) { socket->abort(); }
    }
    void createCore() {
        QVERIFY(root_.isValid());
        runtime_ = std::make_unique<aimer::TrackingConfig>();
        preferences_ = Json::parse(dt::SettingsStore::defaultValues()); paused_ = true; locked_ = false; recovery_status_count_ = 0; recording_ = false; key_revision_ = 1; configuration_applying_ = false;
        preview_ = {{"preview_state", "disabled"}, {"preview_error", ""}, {"preview_fps", 0.0},
            {"preview_publish_count", 0}, {"preview_overwrite_count", 0}, {"preview_clone_count", 0}};
        for (const auto &option : dt::previewOptions) preview_[option.field] = false;
        context_ = {};
        context_.mode = "dev"; context_.artifact_origin = "dev"; context_.application_id = "AIMe2";
        context_.app_version = "v2.1"; context_.runtime_id = "r2"; context_.workspace_id = "controlled-workspace";
        context_.dev_channel = "profile-tests"; context_.instance_id = QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
        context_.namespace_id = "dev:controlled-workspace:profile-tests";
        context_.build_id = rt::sha256Text("profile tests"); context_.settings_schema = std::string(dt::desktopSettingsSchema);
        context_.core_exe = rt::currentExecutable(); context_.package_root = context_.core_exe.parent_path();
        context_.data_root = rt::fs::path(root_.path().toStdWString()) / context_.instance_id;
        context_.state_root = context_.data_root / "state/instances" / context_.instance_id;
        context_.temp_root = context_.data_root / "temp"; context_.credentials_file = context_.state_root / "credentials.json";
        context_.contracts_dir = context_.data_root / "contracts"; context_.model_file = context_.data_root / "model.bin";
        context_.components["core"] = {rt::sha256Text("controlled Core"), rt::sha256File(context_.core_exe), context_.core_exe};
        context_.components["desktop"] = {rt::sha256Text("controlled GUI"), "unused", context_.core_exe};
        for (const auto &file : {context_.model_file, context_.contracts_dir / "MODEL_CONTRACT.json", context_.contracts_dir / "TRACKING_PARAMETERS.json"}) {
            rt::requireWritablePath(context_, file); rt::fs::create_directories(file.parent_path());
            std::ofstream stream(file, std::ios::binary); stream << "{}";
            if (!stream) throw std::runtime_error("FIXTURE_WRITE");
        }
        do { server_.close(); QVERIFY(server_.listen(QHostAddress::LocalHost, 0)); } while (server_.serverPort() == 47639);
        core_ = std::make_unique<rt::CoreInstance>(context_, context_.components.at("core").component_id,
            R"({"schema":"aime.v2.capture-capabilities.v1","features":["key_tracking_hold.v1","key_tracking_toggle.v1","hotkey_voice.v1"]})");
        core_->publish("ready", server_.serverPort());
    }
    void attach(dt::ControlClient &client, dt::ParameterEditModel &model) {
        connect(&client, &dt::ControlClient::parametersReady, &model, [this, &model](const QByteArray &bytes) {
            const auto accepted = model.acceptRuntimeResponse(bytes, QString::fromStdString(context_.instance_id));
            if (scenario_ == "quick-bad-hash") QVERIFY(!accepted);
            else QVERIFY(accepted);
        });
        QVERIFY(client.attach(context_));
        QTRY_VERIFY(client.isConnected());
        QVERIFY(client.refreshParameters());
        QTRY_VERIFY(model.runtimeConnected());
    }
    void saved(const aimer::TrackingConfig &config, const aimer::TrackingConfig::Values &values, const Json &preferences) {
        auto profile = aimer::ProfileCodec::defaults(config, "2026-10-03T00:00:00Z");
        profile.parameters = values; profile.profileSha256 = config.profileSha256(values);
        dt::ProfileService profiles(context_, config);
        const auto reference = profiles.prepare(aimer::ProfileCodec::encode(profile, config));
        (void)dt::SettingsStore(context_, config).commit(reference, preferences.dump(), "");
    }
private slots:
    void initTestCase() {
        connect(&server_, &QTcpServer::newConnection, this, [this] {
            while (auto *socket = server_.nextPendingConnection()) {
                auto request = std::make_shared<QByteArray>();
                connect(socket, &QTcpSocket::readyRead, this, [this, socket, request] {
                    request->append(socket->readAll());
                    if (request->contains('\n')) { auto bytes = *request; request->clear(); reply(socket, bytes); }
                });
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            }
        });
    }
    void init() { scenario_.clear(); protection_.clear(); commands_.clear(); createCore(); }
    void cleanup() { server_.close(); core_.reset(); }
    void representativeConnectedPages() {
        aimer::TrackingConfig config; saved(config, config.defaultValues(), preferences_);
        const auto settingsSha = rt::sha256File(context_.data_root / "settings.json");
        preview_["capture_config_valid"] = true;
        preview_["capture_requested_mode"] = "primary-center";
        preview_["capture_effective_mode"] = "primary-center";
        preview_["capture_fallback_reason"] = "none";
        dt::ControlClient client; dt::MainWindow window;
        window.bindRuntime(client, context_, true, QString::fromStdWString((context_.state_root / "launch-context.json").wstring())); window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto *operation = window.findChild<dt::ProfileCoordinator *>(); QVERIFY(operation);
        QTRY_VERIFY(operation->isLoaded() && window.parameterEditModel()->hasRuntimeSnapshot());
        QTRY_VERIFY(window.findChild<QPushButton *>(QStringLiteral("resumeCoreButton"))->isEnabled());
        QTRY_VERIFY(window.findChild<QLabel *>(QStringLiteral("benchmarkStartReadiness"))->text().contains(QStringLiteral("Core 已暂停")));
        auto *tabs = window.findChild<QTabWidget *>(QStringLiteral("pageTabs")); QVERIFY(tabs);
        const auto limit = window.screen()->availableGeometry().size() - (window.frameGeometry().size() - window.size());
        for (const auto &[size, name] : {std::pair{QSize(1200, 1000), QStringLiteral("wide")},
                std::pair{QSize(760, 460), QStringLiteral("narrow")}}) {
            window.resize(size.boundedTo(limit));
            for (int index = 0; index < tabs->count(); ++index) {
                tabs->setCurrentIndex(index); QCoreApplication::processEvents();
                QTRY_COMPARE(window.findChild<QScrollArea *>(QStringLiteral("summaryArea"))->verticalScrollBar()->maximum(), 0);
                auto *page = qobject_cast<QScrollArea *>(tabs->widget(index)); QVERIFY(page);
                page->verticalScrollBar()->setValue(0); page->horizontalScrollBar()->setValue(0);
                QCoreApplication::processEvents();
                QVERIFY(window.grab().save(QCoreApplication::applicationDirPath()
                    + QStringLiteral("/UI-connected-%1-page%2-dpr%3.png").arg(name).arg(index).arg(window.devicePixelRatioF())));
                if (qEnvironmentVariableIsSet("AIME_UI_FULL_CAPTURE")) {
                    auto scrollers = page->findChildren<QAbstractScrollArea *>(); scrollers.prepend(page);
                    for (auto *scroll : scrollers) {
                        if (!scroll->isVisibleTo(&window)) continue;
                        auto *vertical = scroll->verticalScrollBar(); auto *horizontal = scroll->horizontalScrollBar();
                        if (vertical->maximum() == 0 && horizontal->maximum() == 0) continue;
                        QVERIFY(!scroll->objectName().isEmpty());
                        const auto oldVertical = vertical->value(); const auto oldHorizontal = horizontal->value();
                        const auto restoreScroll = qScopeGuard([=] { vertical->setValue(oldVertical); horizontal->setValue(oldHorizontal); });
                        const auto vMax = vertical->maximum(); const auto hMax = horizontal->maximum();
                        const auto vStep = name == QStringLiteral("narrow") && qobject_cast<QAbstractItemView *>(scroll)
                            ? (std::max)(1, vMax) : (std::max)(1, vertical->pageStep() * 9 / 10);
                        const auto hStep = (std::max)(1, horizontal->pageStep() * 9 / 10);
                        QVERIFY((vMax / vStep + 2) * (hMax / hStep + 2) <= 128);
                        for (int y = 0;; y = (std::min)(vMax, y + vStep)) {
                            for (int x = 0;; x = (std::min)(hMax, x + hStep)) {
                                vertical->setValue(y); horizontal->setValue(x); QCoreApplication::processEvents();
                                QVERIFY(window.grab().save(QCoreApplication::applicationDirPath()
                                    + QStringLiteral("/UI-connected-%1-page%2-%3-v%4-h%5-dpr%6.png")
                                        .arg(name).arg(index).arg(scroll->objectName()).arg(y).arg(x).arg(window.devicePixelRatioF())));
                                if (x == hMax) break;
                            }
                            if (y == vMax) break;
                        }
                        qInfo() << "UI full scroll" << name << index << scroll->objectName() << "range" << vMax << hMax << "step" << vStep << hStep;
                    }
                }
                if (index == 4) {
                    auto *body = window.findChild<QScrollArea *>(QStringLiteral("benchmarkTestScroll")); QVERIFY(body);
                    QLabel *hint = nullptr;
                    for (auto *label : window.findChild<QGroupBox *>(QStringLiteral("benchmarkConfiguration"))->findChildren<QLabel *>())
                        if (label->text().startsWith(QStringLiteral("测试前确认"))) hint = label;
                    QVERIFY(hint);
                    const auto center = hint->mapTo(body->widget(), hint->rect().center());
                    body->ensureVisible(center.x(), center.y(), hint->width() / 2 + 4, hint->height() / 2 + 4);
                    QCoreApplication::processEvents();
                    QTRY_VERIFY2(body->viewport()->rect().contains(QRect(hint->mapTo(body->viewport(), QPoint{}), hint->size())),
                        qPrintable(QStringLiteral("hint [%1,%2 %3x%4] viewport %5x%6 horizontal %7")
                            .arg(hint->mapTo(body->viewport(), QPoint{}).x()).arg(hint->mapTo(body->viewport(), QPoint{}).y())
                            .arg(hint->width()).arg(hint->height()).arg(body->viewport()->width()).arg(body->viewport()->height())
                            .arg(body->horizontalScrollBar()->maximum())));
                    QVERIFY(window.grab().save(QCoreApplication::applicationDirPath()
                        + QStringLiteral("/UI-connected-%1-page4-config-dpr%2.png").arg(name).arg(window.devicePixelRatioF())));
                }
                if (index == 3 || index == 4) {
                    auto *body = index == 4 ? window.findChild<QScrollArea *>(QStringLiteral("benchmarkTestScroll")) : page;
                    QVERIFY(body);
                    body->verticalScrollBar()->setValue(body->verticalScrollBar()->maximum());
                    QCoreApplication::processEvents();
                    QVERIFY(window.grab().save(QCoreApplication::applicationDirPath()
                        + QStringLiteral("/UI-connected-%1-page%2-bottom-dpr%3.png").arg(name).arg(index).arg(window.devicePixelRatioF())));
                }
            }
            qInfo() << "UI connected" << name << "DPR" << window.devicePixelRatioF()
                    << "client" << window.size() << "work area" << window.screen()->availableGeometry()
                    << "body pt" << window.font().pointSizeF() << "paused" << paused_;
        }
        QVERIFY(paused_); QCOMPARE(commands_.count("resume"), 0);
        QCOMPARE(commands_.count("apply_tracking_parameters"), 0);
        QCOMPARE(rt::sha256File(context_.data_root / "settings.json"), settingsSha);
        if (qEnvironmentVariableIsSet("AIME_UI_CAPTURE_MS")) {
            window.setWindowTitle(QStringLiteral("AIMe v2.1 UI 截图"));
            tabs->setCurrentIndex(4);
            QTest::qWait((std::min)(30000, (std::max)(0, qEnvironmentVariableIntValue("AIME_UI_CAPTURE_MS"))));
        }
    }
    void trackingImportStagesCompleteDraftWithoutApplying_data() {
        QTest::addColumn<QString>("kind");
        QTest::addColumn<bool>("offline");
        for (const auto *kind : {"current-json", "legacy-json", "current-zip"})
            for (const bool offline : {false, true})
                QTest::newRow((QString::fromLatin1(kind) + (offline ? "-offline" : "-online")).toUtf8().constData())
                    << QString::fromLatin1(kind) << offline;
    }
    void trackingImportStagesCompleteDraftWithoutApplying() {
        QFETCH(QString, kind); QFETCH(bool, offline);
        aimer::TrackingConfig config;
        preferences_["target"] = "t_head"; preferences_["hotkey_pause"] = "F9";
        preferences_["benchmark_draft"]["map_name"] = "saved draft";
        saved(config, config.defaultValues(), preferences_);
        auto current = runtime_->snapshot()->values(); current["motion.ocm_history_capacity"] = std::int64_t{14};
        QVERIFY(runtime_->replaceAll(current, runtime_->snapshot()->revision()).ok());
        dt::ParameterEditModel model(config); dt::ControlClient client;
        if (!offline) attach(client, model);
        dt::ProfileCoordinator operation(model, config); operation.bind(client, context_);
        QTRY_VERIFY(operation.isLoaded());
        QSignalSpy conversions(&operation, &dt::ProfileCoordinator::profileConverted);
        const auto before = dt::SettingsStore(context_, config).inspect().current->document_sha256;
        const auto preferences = operation.preferences();
        auto expected = config.defaultValues();
        auto path = context_.data_root / "tracking.json";
        std::string bytes;
        if (kind == "current-json") {
            auto profile = aimer::ProfileCodec::defaults(config, "2026-10-03T00:00:00Z");
            expected["motion.ocm_history_capacity"] = std::int64_t{11};
            profile.parameters = expected; profile.profileSha256 = config.profileSha256(expected);
            bytes = aimer::ProfileCodec::encode(profile, config);
        } else if (kind == "legacy-json") {
            QFile file(QString::fromUtf8(AIME_LEGACY_PROFILE));
            if (!file.open(QIODevice::ReadOnly)) QFAIL("Legacy Profile open failed");
            bytes = file.readAll().toStdString();
        } else path = rt::pathFromUtf8(AIME_ARCHIVE_FIXTURES) / "valid-method-8.zip";
        if (!bytes.empty()) dt::storage::atomicWrite(context_, path, QByteArray::fromStdString(bytes), "fixture");
        const auto sourceHash = rt::sha256File(path);
        QVERIFY(operation.canLoadTrackingDraft());
        QVERIFY(operation.importTrackingDraft(path));
        QVERIFY(!operation.importTrackingDraft(path));
        QTRY_VERIFY(!operation.isBusy());
        QCOMPARE(operation.state(), dt::ProfileCoordinator::State::Idle);
        QCOMPARE(model.draftValues(), expected);
        QCOMPARE(operation.preferences(), preferences);
        QCOMPARE(dt::SettingsStore(context_, config).inspect().current->document_sha256, before);
        QCOMPARE(rt::sha256File(path), sourceHash);
        QCOMPARE(commands_.count("apply_tracking_parameters"), 0);
        QCOMPARE(runtime_->snapshot()->values(), current);
        QCOMPARE(conversions.size(), kind == "legacy-json" ? 1 : 0);
        if (offline) {
            QVERIFY(!operation.canApply()); QVERIFY(model.hasDraft());
            attach(client, model);
            QCOMPARE(model.draftValues(), expected);
            QVERIFY(model.hasConflicts()); QVERIFY(!operation.canApply());
            model.discardDraft(); QVERIFY(!model.hasDraft());
            QVERIFY(operation.importTrackingDraft(path)); QTRY_VERIFY(!operation.isBusy());
            QCOMPARE(model.draftValues(), expected); QVERIFY(operation.canApply());
        }
        else {
            QVERIFY(operation.applyDraft());
            QTRY_COMPARE(operation.state(), dt::ProfileCoordinator::State::Idle);
            QCOMPARE(runtime_->snapshot()->values(), expected);
            QCOMPARE(Json::parse(operation.preferences().toStdString()), preferences_);
            QCOMPARE(commands_.count("apply_tracking_parameters"), 1);
            QCOMPARE(rt::sha256File(path), sourceHash);
        }
    }
    void trackingDefaultsAreOnlyDraftAndPreservePreferences() {
        aimer::TrackingConfig config;
        preferences_["target"] = "t_head"; preferences_["hotkey_pause"] = "F9";
        preferences_["benchmark_draft"]["map_name"] = "keep";
        auto current = runtime_->snapshot()->values(); current["motion.ocm_history_capacity"] = std::int64_t{14};
        QVERIFY(runtime_->replaceAll(current, runtime_->snapshot()->revision()).ok());
        saved(config, current, preferences_);
        dt::ParameterEditModel model(config); dt::ControlClient client; attach(client, model);
        dt::ProfileCoordinator operation(model, config); operation.bind(client, context_); QTRY_VERIFY(operation.isLoaded());
        const auto before = dt::SettingsStore(context_, config).inspect().current->document_sha256;
        const auto preferences = operation.preferences();
        QVERIFY(operation.restoreTrackingDefaults());
        QCOMPARE(model.draftValues(), config.defaultValues());
        QCOMPARE(runtime_->snapshot()->values(), current);
        QCOMPARE(operation.preferences(), preferences);
        QCOMPARE(dt::SettingsStore(context_, config).inspect().current->document_sha256, before);
        QCOMPARE(commands_.count("apply_tracking_parameters"), 0);
        QVERIFY(!operation.restoreTrackingDefaults());
        QVERIFY(!operation.importTrackingDraft(context_.data_root / "not-read.json"));
        model.discardDraft();
        QVERIFY(model.beginEditing("motion.ocm_history_capacity"));
        QVERIFY(!operation.restoreTrackingDefaults());
        model.endEditing("motion.ocm_history_capacity");
        client.setBenchmarkProtected(true);
        QVERIFY(!operation.restoreTrackingDefaults());
        QVERIFY(!operation.importTrackingDraft(context_.data_root / "not-read.json"));
        client.setBenchmarkProtected(false);
        locked_ = true;
        QVERIFY(client.refreshParameters()); QTRY_VERIFY(model.runtimeLocked());
        QVERIFY(!operation.restoreTrackingDefaults());
        QVERIFY(!operation.importTrackingDraft(context_.data_root / "not-read.json"));
        QCOMPARE(commands_.count("apply_tracking_parameters"), 0);
    }
    void trackingImportRejectsChangedDraftAndBadSource() {
        aimer::TrackingConfig config; dt::ParameterEditModel model(config); dt::ControlClient client; attach(client, model);
        dt::ProfileCoordinator operation(model, config); operation.bind(client, context_); QTRY_VERIFY(operation.isLoaded());
        QVERIFY(!operation.canExportSavedProfile());
        QVERIFY(!operation.exportSavedProfile(context_.data_root / "not-written.json"));
        auto profile = aimer::ProfileCodec::defaults(config, "2026-10-03T00:00:00Z");
        profile.parameters["motion.ocm_history_capacity"] = std::int64_t{11};
        profile.profileSha256 = config.profileSha256(profile.parameters);
        const auto path = context_.data_root / "tracking.json";
        dt::storage::atomicWrite(context_, path, QByteArray::fromStdString(aimer::ProfileCodec::encode(profile, config)), "fixture");
        QSignalSpy errors(&operation, &dt::ProfileCoordinator::errorOccurred);
        QVERIFY(!operation.importTrackingDraft({}));
        QVERIFY(operation.importTrackingDraft(path));
        QVERIFY(model.setDraftValue("motion.ocm_history_capacity", std::int64_t{10}));
        QTRY_VERIFY(!operation.isBusy());
        QCOMPARE(operation.state(), dt::ProfileCoordinator::State::Conflict);
        QCOMPARE(std::get<std::int64_t>(*model.draftValue("motion.ocm_history_capacity")), std::int64_t{10});
        QVERIFY(!errors.isEmpty());
        QCOMPARE(errors.last().at(0).toString(), QStringLiteral("PROFILE_IMPORT_EDIT_CONFLICT"));
        model.discardDraft();
        auto bad = Json::parse(aimer::ProfileCodec::encode(profile, config)); bad["profile_sha256"] = std::string(64, 'A');
        for (const auto &bytes : {QByteArray::fromStdString(bad.dump()), QByteArray(1024 * 1024 + 1, 'x')}) {
            dt::storage::atomicWrite(context_, path, bytes.left(1024 * 1024), "fixture");
            if (bytes.size() > 1024 * 1024) {
                QFile file(dt::storage::name(path));
                if (!file.open(QIODevice::Append)) QFAIL("Oversize Profile fixture open failed");
                QCOMPARE(file.write("x", 1), qint64{1}); file.close();
            }
            QVERIFY(operation.importTrackingDraft(path)); QTRY_VERIFY(!operation.isBusy());
            QCOMPARE(operation.state(), dt::ProfileCoordinator::State::Conflict);
            QCOMPARE(model.dirtyCount(), 0);
        }
        QCOMPARE(commands_.count("apply_tracking_parameters"), 0);
        QVERIFY(!dt::SettingsStore(context_, config).inspect().current);
    }
    void trackingImportCancellationAndTimeoutReleaseWorker() {
        aimer::TrackingConfig config; dt::ParameterEditModel model(config); dt::ControlClient client;
        dt::ProfileCoordinator operation(model, config); operation.bind(client, context_); QTRY_VERIFY(operation.isLoaded());
        QSignalSpy errors(&operation, &dt::ProfileCoordinator::errorOccurred);
        QSignalSpy cancelled(&operation, &dt::ProfileCoordinator::trackingImportCancelled);
        const auto input = rt::pathFromUtf8(AIME_ARCHIVE_FIXTURES) / "valid-stream.zip";
        QVERIFY(operation.importTrackingDraft(input));
        QVERIFY(operation.cancelTrackingImport()); QVERIFY(operation.isBusy());
        QTRY_VERIFY(!operation.isBusy());
        QCOMPARE(operation.state(), dt::ProfileCoordinator::State::Idle);
        QCOMPARE(cancelled.size(), 1); QVERIFY(errors.isEmpty());
        QVERIFY(!model.hasDraft()); QVERIFY(!operation.cancelTrackingImport());
        QVERIFY(operation.importTrackingDraft(input));
        const auto timers = operation.findChildren<QTimer *>(QString{}, Qt::FindDirectChildrenOnly);
        QCOMPARE(timers.size(), 1);
        QVERIFY(QMetaObject::invokeMethod(timers.front(), "timeout", Qt::DirectConnection));
        QTRY_VERIFY(!operation.isBusy());
        QCOMPARE(operation.state(), dt::ProfileCoordinator::State::Conflict);
        QCOMPARE(errors.last().at(0).toString(), QStringLiteral("PROFILE_CONFIRM_TIMEOUT"));
        QVERIFY(!model.hasDraft()); QCOMPARE(commands_.count("apply_tracking_parameters"), 0);
    }
    void completeTrackingDraftBlocksSeparateBasicSettings() {
        aimer::TrackingConfig config;
        saved(config, config.defaultValues(), preferences_);
        dt::MainWindow window; dt::ControlClient client;
        window.show(); window.bindRuntime(client, context_);
        auto *operation = window.findChild<dt::ProfileCoordinator *>(); QVERIFY(operation);
        QTRY_VERIFY(operation->isLoaded() && operation->canApply() && !operation->isBusy());
        auto *model = window.parameterEditModel(); QVERIFY(model);
        const auto current = *model->currentValues();
        const auto disk = dt::SettingsStore(context_, config).inspect().current;
        QVERIFY(disk);
        const auto before = disk->document_sha256;
        QVERIFY(model->loadSavedDraft(current, true));
        QCOMPARE(model->dirtyCount(), 0); QVERIFY(model->hasDraft());
        auto values = Json::parse(operation->preferences().toStdString()); values["target"] = "t_head";
        QVERIFY(!operation->applyPreferences(frame(values)));
        for (const auto *name : {"targetEditor", "gameSensitivityEditor", "trackingStrengthEditor", "restoreDefaultsButton"})
            QVERIFY(!window.findChild<QWidget *>(QString::fromLatin1(name))->isEnabled());
        QVERIFY(model->hasDraft()); QCOMPARE(model->draftValues(), current);
        QCOMPARE(dt::SettingsStore(context_, config).inspect().current->document_sha256, before);
        const auto count = commands_.count("apply_tracking_parameters");
        QVERIFY(operation->applyDraft()); QTRY_VERIFY(!operation->isBusy());
        QCOMPARE(operation->state(), dt::ProfileCoordinator::State::Idle);
        QVERIFY(!model->hasDraft());
        QCOMPARE(commands_.count("apply_tracking_parameters"), count + 1);
        QTRY_VERIFY(window.findChild<QWidget *>(QStringLiteral("targetEditor"))->isEnabled());
    }
    void trackingFileButtonsUseDialogsAndConfirmedBoundaries_data() {
        QTest::addColumn<QString>("kind");
        for (const auto *kind : {"defaults", "import-current", "import-legacy", "import-bad", "import-protected",
                "cancel-import", "cancel-active-import", "export", "export-existing", "export-busy", "cancel-export"})
            QTest::newRow(kind) << QString::fromLatin1(kind);
    }
    void trackingFileButtonsUseDialogsAndConfirmedBoundaries() {
        QFETCH(QString, kind);
        const bool previous = QCoreApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
        QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
        const auto dialogMode = qScopeGuard([previous] {
            QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs, previous);
        });
        aimer::TrackingConfig config; saved(config, config.defaultValues(), preferences_);
        const auto disk = dt::SettingsStore(context_, config).inspect().current; QVERIFY(disk);
        auto current = runtime_->snapshot()->values(); current["motion.ocm_history_capacity"] = std::int64_t{14};
        QVERIFY(runtime_->replaceAll(current, runtime_->snapshot()->revision()).ok());
        dt::MainWindow window; dt::ControlClient client; window.show(); window.bindRuntime(client, context_);
        auto *operation = window.findChild<dt::ProfileCoordinator *>(); QVERIFY(operation);
        QTRY_VERIFY(operation->canApply() && operation->canLoadTrackingDraft());
        QSignalSpy errors(operation, &dt::ProfileCoordinator::errorOccurred);
        auto *model = window.parameterEditModel();
        window.findChild<QTabWidget *>(QStringLiteral("pageTabs"))->setCurrentWidget(
            window.findChild<QWidget *>(QStringLiteral("trackingPage")));
        const auto preferences = operation->preferences();
        const auto beforeCas = commands_.count("apply_tracking_parameters");
        auto *status = window.findChild<QLabel *>(QStringLiteral("trackingFileStatus")); QVERIFY(status);
        const bool exporting = kind.startsWith("export") || kind == QStringLiteral("cancel-export");
        auto selected = exporting
            ? rt::fs::path(root_.path().toStdWString()) / (context_.instance_id + "-ui-export.json")
            : context_.data_root / L"完整 跟踪配置.json";
        auto expected = config.defaultValues();
        if (!exporting && kind != QStringLiteral("defaults") && kind != QStringLiteral("cancel-import")) {
            if (kind == QStringLiteral("cancel-active-import"))
                selected = rt::pathFromUtf8(AIME_ARCHIVE_FIXTURES) / "valid-stream.zip";
            else {
                std::string bytes;
                if (kind == QStringLiteral("import-legacy")) {
                    QFile fixture(QString::fromUtf8(AIME_LEGACY_PROFILE));
                    if (!fixture.open(QIODevice::ReadOnly)) QFAIL("Legacy tracking fixture open failed");
                    bytes = fixture.readAll().toStdString();
                } else {
                    auto profile = aimer::ProfileCodec::defaults(config, "2026-10-03T00:00:00Z");
                    expected["motion.ocm_history_capacity"] = std::int64_t{11};
                    profile.parameters = expected; profile.profileSha256 = config.profileSha256(expected);
                    bytes = aimer::ProfileCodec::encode(profile, config);
                    if (kind == QStringLiteral("import-bad")) {
                        auto bad = Json::parse(bytes); bad["profile_sha256"] = std::string(64, 'A'); bytes = bad.dump();
                    }
                }
                dt::storage::atomicWrite(context_, selected, QByteArray::fromStdString(bytes), "fixture");
            }
        }
        const auto sourceHash = QFile::exists(dt::storage::name(selected)) ? rt::sha256File(selected) : std::string{};
        if (exporting) {
            QVERIFY(model->setDraftValue("motion.ocm_history_capacity", std::int64_t{10}));
            client.setBenchmarkProtected(true);
            if (kind == QStringLiteral("export-existing")) {
                auto output = context_; output.data_root = selected.parent_path();
                dt::storage::atomicWrite(output, selected, QByteArrayLiteral("existing bytes"), "fixture");
            }
        }
        auto *button = window.findChild<QPushButton *>(exporting ? QStringLiteral("exportSavedProfileButton")
            : kind == QStringLiteral("defaults") ? QStringLiteral("restoreTrackingDefaultsButton")
            : QStringLiteral("importTrackingProfileButton"));
        QVERIFY(button); QVERIFY(button->isEnabled());
        QTimer picker; QTimer watchdog; watchdog.setSingleShot(true);
        bool dialogVisited = false;
        if (kind != QStringLiteral("defaults")) {
            connect(&picker, &QTimer::timeout, &window, [&] {
                auto *dialog = window.findChild<QFileDialog *>();
                if (!dialog) return;
                picker.stop(); dialogVisited = true;
                if (kind == QStringLiteral("cancel-import") || kind == QStringLiteral("cancel-export")) dialog->reject();
                else {
                    if (kind == QStringLiteral("import-protected")) client.setBenchmarkProtected(true);
                    if (kind == QStringLiteral("export-busy"))
                        QVERIFY(operation->exportSavedProfile(selected.parent_path() / L"background-export.json"));
                    dialog->selectFile(dt::storage::name(selected));
                    if (!QMetaObject::invokeMethod(dialog, "accept", Qt::DirectConnection)) dialog->reject();
                }
            });
            connect(&watchdog, &QTimer::timeout, &window, [&] {
                if (auto *dialog = window.findChild<QFileDialog *>()) dialog->reject();
            });
            picker.start(10); watchdog.start(5000);
        }
        button->setFocus(); QTest::keyClick(button, Qt::Key_Space);
        picker.stop(); watchdog.stop();
        if (kind != QStringLiteral("defaults")) QVERIFY(dialogVisited);
        if (kind == QStringLiteral("import-protected") || kind == QStringLiteral("export-busy")) {
            QVERIFY(status->isVisible()); QVERIFY(status->text().contains(QStringLiteral("当前状态已变化")));
            QVERIFY(!status->property("pending").toBool());
        }
        if (kind == QStringLiteral("cancel-active-import")) {
            auto *cancel = window.findChild<QPushButton *>(QStringLiteral("cancelTrackingImportButton")); QVERIFY(cancel);
            QVERIFY(cancel->isVisible()); QVERIFY(cancel->isEnabled());
            cancel->setFocus(); QTest::keyClick(cancel, Qt::Key_Space);
        }
        QTRY_VERIFY(!operation->isBusy());
        QCOMPARE(runtime_->snapshot()->values(), current);
        QCOMPARE(operation->preferences(), preferences);
        QCOMPARE(commands_.count("apply_tracking_parameters"), beforeCas);
        QCOMPARE(dt::SettingsStore(context_, config).inspect().current->document_sha256, disk->document_sha256);
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        const auto expectedDpr = qEnvironmentVariable("AIME_EXPECT_DPR");
        if (!expectedDpr.isEmpty()) QCOMPARE(window.devicePixelRatioF(), expectedDpr.toDouble());
        QVERIFY(window.grab().save(QCoreApplication::applicationDirPath()
            + QStringLiteral("/S2c-tracking-file-%1-dpr%2.png").arg(kind).arg(window.devicePixelRatioF())));
        if (kind == QStringLiteral("defaults") || kind == QStringLiteral("import-current") || kind == QStringLiteral("import-legacy")) {
            QCOMPARE(model->draftValues(), expected); QVERIFY(model->hasDraft());
            QVERIFY(status->isVisible()); QVERIFY(status->property("draftMessage").toBool());
            QCOMPARE(window.findChild<QPushButton *>(QStringLiteral("importTrackingProfileButton"))->isEnabled(), false);
            QVERIFY(!window.findChild<QPushButton *>(QStringLiteral("restoreTrackingDefaultsButton"))->isEnabled());
            model->discardDraft(); QVERIFY(!status->isVisible());
        } else if (kind == QStringLiteral("export")) {
            QCOMPARE(dt::ProfileService(context_, config).readImport(selected).profile.parameters, config.defaultValues());
            QVERIFY(model->hasDraft()); QVERIFY(status->text().contains(QStringLiteral("成功保存")));
        } else if (kind == QStringLiteral("export-busy")) {
            QVERIFY(!QFile::exists(dt::storage::name(selected)));
            QCOMPARE(dt::ProfileService(context_, config).readImport(selected.parent_path() / L"background-export.json")
                .profile.parameters, config.defaultValues());
        } else if (kind == QStringLiteral("export-existing")) {
            QCOMPARE(rt::sha256File(selected), rt::sha256Text("existing bytes"));
            QVERIFY(status->isVisible()); QVERIFY(!status->text().isEmpty());
            QVERIFY(!errors.isEmpty());
            QCOMPARE(errors.last().at(0).toString(), QStringLiteral("STORE_IMMUTABLE_CHANGED"));
        } else if (kind == QStringLiteral("import-bad") || kind == QStringLiteral("cancel-active-import")
                || kind == QStringLiteral("import-protected")) {
            QVERIFY(!model->hasDraft()); QVERIFY(!status->property("pending").toBool());
            QVERIFY(status->isVisible());
        } else {
            QVERIFY(!status->isVisible());
            if (!exporting) QVERIFY(!model->hasDraft());
        }
        if (!sourceHash.empty()) QCOMPARE(rt::sha256File(selected), sourceHash);
    }
    void trackingExportKeepsAppliedUnsavedStateAndSavedIdentity() {
        aimer::TrackingConfig config; saved(config, config.defaultValues(), preferences_);
        const auto savedState = *dt::SettingsStore(context_, config).inspect().current;
        dt::ParameterEditModel model(config); dt::ControlClient client; attach(client, model);
        bool failExport = false;
        dt::ProfileCoordinator operation(model, config, nullptr, [&](std::string_view phase, QSaveFile *) {
            if (phase == "settings_opened") throw std::runtime_error("STORE_INJECTED_WRITE");
            if (failExport && phase == "profile_export_partial") throw std::runtime_error("STORE_WRITE_OPEN:13");
        });
        operation.bind(client, context_); QTRY_VERIFY(operation.isLoaded());
        QVERIFY(model.setDraftValue("motion.ocm_history_capacity", std::int64_t{10}));
        QVERIFY(operation.applyDraft());
        QTRY_COMPARE(operation.state(), dt::ProfileCoordinator::State::AppliedUnsaved);
        const auto text = operation.stateText();
        QSignalSpy exported(&operation, &dt::ProfileCoordinator::trackingProfileExported);
        QSignalSpy errors(&operation, &dt::ProfileCoordinator::errorOccurred);
        const auto destination = rt::fs::path(root_.path().toStdWString()) / (context_.instance_id + "-export.json");
        QVERIFY(operation.canExportSavedProfile()); QVERIFY(operation.exportSavedProfile(destination));
        QVERIFY(!operation.exportSavedProfile(destination));
        QTRY_VERIFY(!operation.isBusy());
        QCOMPARE(operation.state(), dt::ProfileCoordinator::State::AppliedUnsaved);
        QCOMPARE(operation.stateText(), text); QVERIFY(operation.canRetrySave());
        QCOMPARE(exported.size(), 1);
        QCOMPARE(exported.at(0).at(1).toString(), QString::fromStdString(savedState.settings.profile.document_sha256));
        QCOMPARE(dt::ProfileService(context_, config).readImport(destination).profile.parameters, config.defaultValues());
        failExport = true;
        const auto failed = destination.parent_path() / (context_.instance_id + "-failed.json");
        QVERIFY(operation.exportSavedProfile(failed)); QTRY_VERIFY(!operation.isBusy());
        QCOMPARE(operation.state(), dt::ProfileCoordinator::State::AppliedUnsaved);
        QCOMPARE(operation.stateText(), text); QVERIFY(operation.canRetrySave());
        QCOMPARE(errors.last().at(1).toString(), QStringLiteral("profile-export"));
        QCOMPARE(errors.last().at(0).toString(), QStringLiteral("STORE_WRITE_OPEN:13"));
        QVERIFY(!QFile::exists(dt::storage::name(failed)));
        QCOMPARE(dt::SettingsStore(context_, config).inspect().current->document_sha256, savedState.document_sha256);
        QCOMPARE(commands_.count("apply_tracking_parameters"), 1);
    }
    void newPreferenceControlsPersistAndRecordingIsProtected() {
        aimer::TrackingConfig config; saved(config, config.defaultValues(), preferences_);
        dt::MainWindow window; dt::ControlClient client;
        window.show(); window.activateWindow(); window.bindRuntime(client, context_);
        auto *operation = window.findChild<dt::ProfileCoordinator *>(); QVERIFY(operation);
        QTRY_VERIFY(operation->isLoaded()); QTRY_VERIFY(client.canWrite());
        auto *voice = window.findChild<QCheckBox *>(QStringLiteral("hotkeyVoiceCheck")); QVERIFY(voice);
        auto *hold = window.findChild<QCheckBox *>(QStringLiteral("keyTrackingCheck")); QVERIFY(hold);
        auto *trigger = window.findChild<dt::HotkeyEditor *>(QStringLiteral("hotkey_tracking_triggerEditor")); QVERIFY(trigger);
        auto *tabs = window.findChild<QTabWidget *>(QStringLiteral("pageTabs"));
        tabs->setCurrentWidget(window.findChild<QWidget *>(QStringLiteral("hotkeysPage")));
        QTRY_VERIFY(voice->isEnabled()); QVERIFY(!voice->isChecked()); QVERIFY(!hold->isChecked());
        auto *record = window.findChild<QPushButton *>(QStringLiteral("hotkey_tracking_triggerRecordButton"));
        QTRY_VERIFY(record->isEnabled()); record->click();
        QTRY_VERIFY(trigger->isCapturing()); QVERIFY(recording_);
        QTest::keyClick(trigger, Qt::Key_Escape);
        QTRY_VERIFY(!trigger->isCapturing()); QTRY_VERIFY(!recording_);
        trigger->setFocus(); trigger->setText(QStringLiteral("Ctrl+Mouse2")); trigger->setProperty("draftDirty", true);
        tabs->setCurrentWidget(window.findChild<QWidget *>(QStringLiteral("otherFeaturesPage")));
        voice->click();
        QTRY_VERIFY(!operation->isBusy()); QTRY_VERIFY(voice->isChecked());
        QCOMPARE(preferences_.at("hotkey_tracking_trigger"), Json("none"));
        QCOMPARE(trigger->text(), QStringLiteral("Ctrl+Mouse2")); QVERIFY(trigger->property("draftDirty").toBool());
        tabs->setCurrentWidget(window.findChild<QWidget *>(QStringLiteral("hotkeysPage")));
        auto *apply = window.findChild<QPushButton *>(QStringLiteral("applyHotkeysButton"));
        QTRY_VERIFY(apply->isEnabled()); apply->click();
        QTRY_VERIFY(!operation->isBusy()); QTRY_VERIFY(!voice->property("draftDirty").toBool());
        QCOMPARE(preferences_.at("hotkey_voice_enabled"), Json(true));
        QCOMPARE(preferences_.at("hotkey_tracking_trigger"), Json("Ctrl+Mouse2"));
        tabs->setCurrentWidget(window.findChild<QWidget *>(QStringLiteral("otherFeaturesPage")));
        hold->setFocus(); window.findChild<QLabel *>(QStringLiteral("keyTrackingState"))->setFocus();
        QTRY_VERIFY(hold->isEnabled()); hold->click();
        QTRY_VERIFY(operation->isBusy()); QTRY_VERIFY(!operation->isBusy());
        QTRY_VERIFY(hold->isChecked()); QCOMPARE(preferences_.at("key_tracking_enabled"), Json(true));
        const auto current = dt::SettingsStore(context_, config).inspect().current; QVERIFY(current);
        QCOMPARE(Json::parse(current->settings.values_json).at("key_tracking_enabled"), Json(true));
        QCOMPARE(runtime_->snapshot()->values(), config.defaultValues());
        QVERIFY(paused_);
        tabs->setCurrentWidget(window.findChild<QWidget *>(QStringLiteral("hotkeysPage")));
        auto *clear = window.findChild<QPushButton *>(QStringLiteral("hotkey_tracking_triggerClearButton"));
        QTRY_VERIFY(clear->isEnabled()); clear->click();
        QTRY_VERIFY(apply->isEnabled()); apply->click();
        QTRY_VERIFY(!operation->isBusy());
        QTRY_COMPARE(preferences_.at("key_tracking_enabled"), Json(false));
        QCOMPARE(preferences_.at("hotkey_tracking_trigger"), Json("none"));
        trigger->setText(QStringLiteral("Mouse1")); trigger->setProperty("draftDirty", true);
        QTRY_VERIFY(apply->isEnabled()); apply->click(); QTRY_VERIFY(!operation->isBusy());
        tabs->setCurrentWidget(window.findChild<QWidget *>(QStringLiteral("otherFeaturesPage")));
        QTRY_VERIFY(hold->isEnabled()); hold->click(); QTRY_VERIFY(!operation->isBusy()); QTRY_VERIFY(hold->isChecked());
        dt::MainWindow reopened; dt::ControlClient reopenedClient; reopened.show(); reopened.bindRuntime(reopenedClient, context_);
        QTRY_VERIFY(reopened.findChild<dt::ProfileCoordinator *>()->isLoaded());
        QTRY_VERIFY(reopened.findChild<QCheckBox *>(QStringLiteral("hotkeyVoiceCheck"))->isChecked());
        QTRY_VERIFY(reopened.findChild<QCheckBox *>(QStringLiteral("keyTrackingCheck"))->isChecked());
        QTRY_COMPARE(reopened.findChild<dt::HotkeyEditor *>(QStringLiteral("hotkey_tracking_triggerEditor"))->text(), QStringLiteral("Mouse1"));
    }
    void voicePreferencePreservesDraftsAndRetriesSave_data() {
        QTest::addColumn<bool>("saveFails");
        QTest::newRow("saved") << false;
        QTest::newRow("save-retry") << true;
    }
    void voicePreferencePreservesDraftsAndRetriesSave() {
        QFETCH(bool, saveFails);
        aimer::TrackingConfig config;
        preferences_["hotkey_tracking_trigger"] = "Mouse1";
        preferences_["key_tracking_enabled"] = true;
        if (!saveFails) saved(config, config.defaultValues(), preferences_);
        dt::MainWindow window; dt::ControlClient client; window.show();
        window.bindRuntime(client, context_);
        auto *operation = window.findChild<dt::ProfileCoordinator *>(); QVERIFY(operation);
        auto *voice = window.findChild<QCheckBox *>("hotkeyVoiceCheck"); QVERIFY(voice);
        auto *pause = window.findChild<dt::HotkeyEditor *>("hotkey_pauseEditor"); QVERIFY(pause);
        auto *tabs = window.findChild<QTabWidget *>("pageTabs");
        tabs->setCurrentWidget(window.findChild<QWidget *>("hotkeysPage"));
        QTRY_VERIFY(voice->isEnabled() && pause->isEnabled());
        pause->setText(QStringLiteral("F17")); pause->setProperty("draftDirty", true);
        auto *model = window.parameterEditModel();
        QVERIFY(model->setDraftValue("motion.ocm_history_capacity", std::int64_t{12}));
        tabs->setCurrentWidget(window.findChild<QWidget *>("otherFeaturesPage"));
        QTRY_VERIFY(!voice->isEnabled()); QVERIFY(model->hasDraft());
        QCOMPARE(pause->text(), QStringLiteral("F17")); QCOMPARE(preferences_.at("hotkey_voice_enabled"), Json(false));
        model->discardDraft(); QTRY_VERIFY(voice->isEnabled());
        const auto blocked = context_.data_root / "settings.json";
        auto injected = std::make_shared<bool>(false);
        connect(operation, &dt::ProfileCoordinator::changed, &window, [operation, blocked, injected, saveFails] {
            if (saveFails && !*injected && operation->state() == dt::ProfileCoordinator::State::Saving) {
                *injected = true; QVERIFY(rt::fs::create_directory(blocked));
            }
        });
        voice->click();
        QTRY_COMPARE(operation->state(), saveFails ? dt::ProfileCoordinator::State::AppliedUnsaved : dt::ProfileCoordinator::State::Idle);
        QTRY_VERIFY(voice->isChecked());
        QCOMPARE(preferences_.at("hotkey_pause"), Json("none"));
        QCOMPARE(preferences_.at("key_tracking_enabled"), Json(true));
        QCOMPARE(pause->text(), QStringLiteral("F17")); QVERIFY(pause->property("draftDirty").toBool());
        if (saveFails) {
            QVERIFY(!voice->isEnabled()); QVERIFY(operation->canRetrySave());
            QVERIFY(window.findChild<QLabel *>("hotkeyVoiceState")->text().contains(QStringLiteral("保存失败")));
            QVERIFY(rt::fs::remove(blocked));
            window.findChild<QPushButton *>("retrySettingsButton")->click();
            QTRY_COMPARE(operation->state(), dt::ProfileCoordinator::State::Idle);
        }
        const auto stored = dt::SettingsStore(context_, config).inspect().current; QVERIFY(stored);
        QCOMPARE(Json::parse(stored->settings.values_json).at("hotkey_voice_enabled"), Json(true));
        QCOMPARE(Json::parse(stored->settings.values_json).at("hotkey_pause"), Json("none"));
        QCOMPARE(runtime_->snapshot()->values(), config.defaultValues()); QVERIFY(paused_);
        tabs->setCurrentWidget(window.findChild<QWidget *>("hotkeysPage"));
        window.findChild<QPushButton *>("cancelHotkeysButton")->click();
        QVERIFY(voice->isChecked()); QVERIFY(!pause->property("draftDirty").toBool());
        dt::MainWindow reopened; dt::ControlClient next; reopened.show(); reopened.bindRuntime(next, context_);
        QTRY_VERIFY(reopened.findChild<QCheckBox *>("hotkeyVoiceCheck")->isChecked());
    }
    void modeBindingPersistsAndRuntimeToggleDoesNotAutoSave() {
        aimer::TrackingConfig config;
        preferences_["hotkey_tracking_trigger"] = "Mouse1";
        saved(config, config.defaultValues(), preferences_);
        dt::MainWindow window; dt::ControlClient client;
        window.show(); window.bindRuntime(client, context_);
        auto *operation = window.findChild<dt::ProfileCoordinator *>(); QVERIFY(operation);
        auto *toggle = window.findChild<dt::HotkeyEditor *>("hotkey_key_tracking_toggleEditor"); QVERIFY(toggle);
        auto *apply = window.findChild<QPushButton *>("applyHotkeysButton"); QVERIFY(apply);
        auto *tabs = window.findChild<QTabWidget *>("pageTabs");
        tabs->setCurrentWidget(window.findChild<QWidget *>("hotkeysPage"));
        QTRY_VERIFY(operation->isLoaded() && toggle->isEnabled() && operation->canApply());
        QCOMPARE(toggle->accessibleName(), QStringLiteral("切换按键跟踪热键"));
        toggle->setFocus(); toggle->setText(QStringLiteral("F20")); toggle->setProperty("draftDirty", true);
        QTRY_VERIFY(apply->isEnabled()); apply->click();
        QTRY_VERIFY(!operation->isBusy()); QTRY_VERIFY(!toggle->property("draftDirty").toBool());
        QCOMPARE(preferences_.at("hotkey_key_tracking_toggle"), Json("F20"));
        const auto confirmed = dt::SettingsStore(context_, config).inspect().current; QVERIFY(confirmed);
        QCOMPARE(Json::parse(confirmed->settings.values_json).at("key_tracking_enabled"), Json(false));
        preferences_["key_tracking_enabled"] = true; ++key_revision_;
        QVERIFY(client.refreshStatus());
        QTRY_VERIFY(window.findChild<QCheckBox *>("keyTrackingCheck")->isChecked());
        QTest::qWait(100);
        QCOMPARE(dt::SettingsStore(context_, config).inspect().current->document_sha256, confirmed->document_sha256);
        tabs->setCurrentWidget(window.findChild<QWidget *>("otherFeaturesPage"));
        auto *hold = window.findChild<QCheckBox *>("keyTrackingCheck");
        QTRY_VERIFY(hold->isEnabled()); hold->click();
        QTRY_VERIFY(!operation->isBusy()); QTRY_VERIFY(!hold->isChecked());
        QCOMPARE(preferences_.at("hotkey_key_tracking_toggle"), Json("F20"));
        dt::MainWindow reopened; dt::ControlClient next; reopened.show(); reopened.bindRuntime(next, context_);
        QTRY_COMPARE(reopened.findChild<dt::HotkeyEditor *>("hotkey_key_tracking_toggleEditor")->text(), QStringLiteral("F20"));
    }
    void hotkeyDraftValidationApplyAndReload() {
        aimer::TrackingConfig config; saved(config, config.snapshot()->values(), preferences_);
        dt::MainWindow window; dt::ControlClient client; window.show(); window.bindRuntime(client, context_);
        auto *operation = window.findChild<dt::ProfileCoordinator *>(); QVERIFY(operation);
        auto *apply = window.findChild<QPushButton *>("applyHotkeysButton"); QVERIFY(apply);
        auto *pause = window.findChild<dt::HotkeyEditor *>("hotkey_pauseEditor"); QVERIFY(pause);
        auto *resume = window.findChild<dt::HotkeyEditor *>("hotkey_resumeEditor"); QVERIFY(resume);
        window.findChild<QTabWidget *>("pageTabs")->setCurrentWidget(window.findChild<QWidget *>("hotkeysPage"));
        QTRY_VERIFY(operation->isLoaded() && pause->isEnabled() && operation->canApply());
        const auto before = dt::SettingsStore(context_, config).inspect().current->document_sha256;
        pause->setFocus(); pause->selectAll(); QTest::keyClicks(pause, "ctrl+f9");
        QTRY_VERIFY(apply->isEnabled()); QCOMPARE(commands_.count("set_hotkey_pause"), 0);
        QVERIFY(client.refreshStatus()); QTest::qWait(80); QCOMPARE(pause->text(), QStringLiteral("ctrl+f9"));
        resume->setFocus(); resume->selectAll(); QTest::keyClicks(resume, "Alt+F9");
        QVERIFY(!apply->isEnabled()); QVERIFY(window.findChild<QLabel *>("hotkeyDraftState")->text().contains(QStringLiteral("主键")));
        QVERIFY(QMetaObject::invokeMethod(apply, "clicked", Qt::DirectConnection));
        QTest::qWait(30); QCOMPARE(commands_.count("set_hotkey_pause"), 0);
        resume->selectAll(); QTest::keyClicks(resume, "F10"); QTRY_VERIFY(apply->isEnabled());
        QTest::keyClick(resume, Qt::Key_Return);
        QTRY_VERIFY(operation->isBusy()); QTRY_VERIFY(!operation->isBusy());
        QTRY_VERIFY(!pause->property("draftDirty").toBool()); QCOMPARE(pause->text(), QStringLiteral("Ctrl+F9"));
        QCOMPARE(preferences_.at("hotkey_pause").get<std::string>(), std::string("Ctrl+F9"));
        QCOMPARE(preferences_.at("hotkey_resume").get<std::string>(), std::string("F10"));
        const auto stored = dt::SettingsStore(context_, config).inspect().current; QVERIFY(stored);
        QVERIFY(stored->document_sha256 != before); QCOMPARE(Json::parse(stored->settings.values_json), preferences_);
        dt::MainWindow reopened; dt::ControlClient next; reopened.show(); reopened.bindRuntime(next, context_);
        QTRY_COMPARE(reopened.findChild<dt::HotkeyEditor *>("hotkey_pauseEditor")->text(), QStringLiteral("Ctrl+F9"));
    }
    void hotkeyCaptureCancelAndCloseAreLocal() {
        dt::MainWindow window; dt::ControlClient client; window.show(); window.activateWindow(); window.bindRuntime(client, context_);
        window.findChild<QTabWidget *>("pageTabs")->setCurrentWidget(window.findChild<QWidget *>("hotkeysPage"));
        auto *editor = window.findChild<dt::HotkeyEditor *>("hotkey_pauseEditor"); QVERIFY(editor);
        QTRY_VERIFY(editor->isEnabled()); QTRY_VERIFY(window.isActiveWindow());
        auto *record = window.findChild<QPushButton *>("hotkey_pauseRecordButton"); QVERIFY(record);
        const auto before = commands_.size(); record->click(); QTRY_VERIFY(editor->isCapturing()); QVERIFY(recording_);
        QTest::keyClick(editor, Qt::Key_Escape); QVERIFY(!editor->isCapturing()); QCOMPARE(editor->text(), QStringLiteral("未设置"));
        record->click(); QTRY_VERIFY(editor->isCapturing()); QVERIFY(recording_);
        window.close(); QVERIFY(window.isVisible()); QVERIFY(!editor->isCapturing());
        QVERIFY(!commands_.mid(before).contains("shutdown")); QVERIFY(!commands_.mid(before).contains("resume"));
        record->click(); QTRY_VERIFY(editor->isCapturing()); QVERIFY(recording_);
        QTest::keyClick(editor, Qt::Key_F9, Qt::ControlModifier);
        QCOMPARE(editor->text(), QStringLiteral("Ctrl+F9")); QVERIFY(editor->property("draftDirty").toBool());
        QCOMPARE(commands_.count("set_hotkey_pause"), 0);
        window.findChild<QPushButton *>("cancelHotkeysButton")->click();
        QVERIFY(!editor->property("draftDirty").toBool()); QCOMPARE(editor->text(), QStringLiteral("未设置"));
    }
    void headBodyHotkeyCaptureApplyAndReload() {
        aimer::TrackingConfig config; saved(config, config.snapshot()->values(), preferences_);
        dt::MainWindow window; dt::ControlClient client; window.show(); window.activateWindow(); window.bindRuntime(client, context_);
        window.findChild<QTabWidget *>(QStringLiteral("pageTabs"))->setCurrentWidget(window.findChild<QWidget *>(QStringLiteral("hotkeysPage")));
        auto *editor = window.findChild<dt::HotkeyEditor *>(QStringLiteral("hotkey_head_body_adaptiveEditor")); QVERIFY(editor);
        auto *operation = window.findChild<dt::ProfileCoordinator *>(); QVERIFY(operation);
        QTRY_VERIFY(editor->isEnabled()); QTRY_VERIFY(window.isActiveWindow());
        window.findChild<QPushButton *>(QStringLiteral("hotkey_head_body_adaptiveRecordButton"))->click();
        QTRY_VERIFY(editor->isCapturing()); QVERIFY(recording_);
        QTest::keyClick(editor, Qt::Key_F11, Qt::ControlModifier);
        QCOMPARE(editor->text(), QStringLiteral("Ctrl+F11"));
        QCOMPARE(preferences_.at("hotkey_head_body_adaptive").get<std::string>(), std::string("none"));
        auto *apply = window.findChild<QPushButton *>(QStringLiteral("applyHotkeysButton")); QTRY_VERIFY(apply->isEnabled()); apply->click();
        QTRY_COMPARE(operation->state(), dt::ProfileCoordinator::State::Idle);
        QCOMPARE(preferences_.at("hotkey_head_body_adaptive").get<std::string>(), std::string("Ctrl+F11"));
        const auto stored = dt::SettingsStore(context_, config).inspect().current; QVERIFY(stored);
        QCOMPARE(Json::parse(stored->settings.values_json).at("hotkey_head_body_adaptive").get<std::string>(), std::string("Ctrl+F11"));
        dt::MainWindow reopened; dt::ControlClient next; reopened.bindRuntime(next, context_);
        QTRY_COMPARE(reopened.findChild<dt::HotkeyEditor *>(QStringLiteral("hotkey_head_body_adaptiveEditor"))->text(), QStringLiteral("Ctrl+F11"));
        window.findChild<QPushButton *>(QStringLiteral("hotkey_head_body_adaptiveClearButton"))->click();
        QTRY_VERIFY(apply->isEnabled()); apply->click(); QTRY_COMPARE(operation->state(), dt::ProfileCoordinator::State::Idle);
        QCOMPARE(preferences_.at("hotkey_head_body_adaptive").get<std::string>(), std::string("none"));
    }
    void targetDisplayNamesKeepProtocolAndSavedValues() {
        aimer::TrackingConfig config; saved(config, config.defaultValues(), preferences_);
        dt::MainWindow window; dt::ControlClient client; window.show(); window.bindRuntime(client, context_);
        auto *operation = window.findChild<dt::ProfileCoordinator *>(); QVERIFY(operation);
        auto *target = window.findChild<QComboBox *>(QStringLiteral("targetEditor")); QVERIFY(target);
        QTRY_VERIFY(target->isEnabled() && operation->canApply());
        QTRY_COMPARE(target->currentData().toString(), QStringLiteral("ct_head"));
        QCOMPARE(target->currentText(), QStringLiteral("CT 头部"));
        for (const auto &[value, label] : {std::pair{"ct", "CT 身体"}, std::pair{"t", "T 身体"},
                std::pair{"t_head", "T 头部"}, std::pair{"ct_head", "CT 头部"}}) {
            QTRY_VERIFY(target->isEnabled() && operation->canApply());
            const int index = target->findData(QString::fromLatin1(value)); QVERIFY(index >= 0);
            target->setCurrentIndex(index);
            QVERIFY(QMetaObject::invokeMethod(target, "activated", Qt::DirectConnection, Q_ARG(int, index)));
            QTRY_VERIFY2(preferences_.at("target") == value && operation->state() == dt::ProfileCoordinator::State::Idle,
                         qPrintable(operation->stateText() + QString::fromStdString(preferences_.at("target").get<std::string>())));
            QCOMPARE(target->currentText(), QString::fromUtf8(label));
            const auto stored = dt::SettingsStore(context_, config).inspect().current; QVERIFY(stored);
            QCOMPARE(Json::parse(stored->settings.values_json).at("target").get<std::string>(), std::string(value));
        }
    }
    void benchmarkTargetDisplayPreservesLegacyDraft_data() {
        QTest::addColumn<QString>("storedValue"); QTest::addColumn<QString>("label");
        QTest::newRow("legacy-ct-label") << QStringLiteral("CT Head") << QStringLiteral("CT 头部");
        QTest::newRow("legacy-t-label") << QStringLiteral("T Head") << QStringLiteral("T 头部");
        QTest::newRow("legacy-ct-id") << QStringLiteral("ct_head") << QStringLiteral("CT 头部");
        QTest::newRow("legacy-t-id") << QStringLiteral("t_head") << QStringLiteral("T 头部");
    }
    void benchmarkTargetDisplayPreservesLegacyDraft() {
        QFETCH(QString, storedValue); QFETCH(QString, label);
        preferences_["benchmark_draft"]["target"] = storedValue.toStdString();
        aimer::TrackingConfig config; saved(config, config.defaultValues(), preferences_);
        dt::MainWindow window; dt::ControlClient client; window.show(); window.bindRuntime(client, context_);
        auto *operation = window.findChild<dt::ProfileCoordinator *>(); QVERIFY(operation);
        QTRY_VERIFY(operation->isLoaded());
        auto *tabs = window.findChild<QTabWidget *>(QStringLiteral("pageTabs")); tabs->setCurrentIndex(4);
        auto *target = window.findChild<QComboBox *>(QStringLiteral("benchmark_target")); QVERIFY(target);
        QTRY_COMPARE(target->currentText(), label);
        QCOMPARE(target->currentData().toString(), storedValue);
        auto *scenario = window.findChild<QLineEdit *>(QStringLiteral("benchmark_scenario")); QVERIFY(scenario);
        QTRY_VERIFY(scenario->isEnabled()); scenario->setFocus(); QTest::keyClicks(scenario, " saved");
        QVERIFY(window.findChild<dt::BenchmarkPage *>()->saveDraft());
        QTRY_COMPARE(operation->state(), dt::ProfileCoordinator::State::Idle);
        const auto stored = dt::SettingsStore(context_, config).inspect().current; QVERIFY(stored);
        const auto draft = Json::parse(stored->settings.values_json).at("benchmark_draft");
        QCOMPARE(draft.at("target").get<std::string>(), storedValue.toStdString());
        QCOMPARE(dt::BenchmarkCoordinator::configuration(frame(draft)).arguments.at(3),
                 storedValue.startsWith(QLatin1Char('T')) || storedValue.startsWith(QLatin1Char('t')) ? QStringLiteral("t_head") : QStringLiteral("ct_head"));
    }
    void basicPreferencePreservesCurrentAdaptiveHotkey() {
        aimer::TrackingConfig config; saved(config, config.snapshot()->values(), preferences_);
        dt::MainWindow window; dt::ControlClient client; window.show(); window.bindRuntime(client, context_);
        auto *operation = window.findChild<dt::ProfileCoordinator *>(); QVERIFY(operation);
        QTRY_VERIFY(operation->canApply());
        QCOMPARE(Json::parse(operation->preferences().toStdString()).at("hotkey_head_body_adaptive").get<std::string>(), std::string("none"));
        preferences_["hotkey_head_body_adaptive"] = "F12";
        QVERIFY(client.refreshStatus());
        QTRY_COMPARE(window.findChild<dt::HotkeyEditor *>(QStringLiteral("hotkey_head_body_adaptiveEditor"))->text(), QStringLiteral("F12"));
        auto *editor = window.findChild<QLineEdit *>(QStringLiteral("gameSensitivityEditor")); QVERIFY(editor);
        editor->setFocus(); editor->selectAll(); QTest::keyClicks(editor, "1.25"); QTest::keyClick(editor, Qt::Key_Return);
        QTRY_VERIFY(preferences_.at("game_sensitivity") == 1.25 && operation->state() == dt::ProfileCoordinator::State::Idle);
        QCOMPARE(preferences_.at("hotkey_head_body_adaptive").get<std::string>(), std::string("F12"));
        const auto stored = dt::SettingsStore(context_, config).inspect().current; QVERIFY(stored);
        QCOMPARE(Json::parse(stored->settings.values_json).at("hotkey_head_body_adaptive").get<std::string>(), std::string("F12"));
    }
    void hotkeyRejectPreservesDraftAndSavedFile() {
        aimer::TrackingConfig config; saved(config, config.snapshot()->values(), preferences_);
        dt::MainWindow window; dt::ControlClient client; window.show(); window.bindRuntime(client, context_);
        window.findChild<QTabWidget *>("pageTabs")->setCurrentWidget(window.findChild<QWidget *>("hotkeysPage"));
        auto *operation = window.findChild<dt::ProfileCoordinator *>(); QVERIFY(operation);
        auto *editor = window.findChild<dt::HotkeyEditor *>("hotkey_pauseEditor"); QVERIFY(editor);
        QTRY_VERIFY(operation->canApply() && editor->isEnabled());
        const auto before = dt::SettingsStore(context_, config).inspect().current->document_sha256;
        editor->setFocus(); editor->selectAll(); QTest::keyClicks(editor, "F9"); scenario_ = "hotkey-reject";
        auto *apply = window.findChild<QPushButton *>("applyHotkeysButton"); QTRY_VERIFY(apply->isEnabled()); apply->click();
        QTRY_VERIFY(operation->isBusy()); QTRY_VERIFY(!operation->isBusy());
        QVERIFY(editor->property("draftDirty").toBool()); QCOMPARE(editor->text(), QStringLiteral("F9"));
        QCOMPARE(dt::SettingsStore(context_, config).inspect().current->document_sha256, before);
        QCOMPARE(preferences_.at("hotkey_pause").get<std::string>(), std::string("none"));
        scenario_.clear();
        auto nextPreferences = preferences_; nextPreferences["target"] = "t_head";
        QVERIFY(operation->applyPreferences(frame(nextPreferences))); QTRY_VERIFY(!operation->isBusy());
        QCOMPARE(operation->state(), dt::ProfileCoordinator::State::Idle);
        QVERIFY(editor->property("draftDirty").toBool()); QCOMPARE(editor->text(), QStringLiteral("F9"));
        QVERIFY(!window.findChild<QLabel *>("hotkeyDraftState")->text().contains(QStringLiteral("热键已确认并保存")));
    }
    void hotkeyApplyRechecksFreshnessAndParameterDraft() {
        dt::MainWindow window; dt::ControlClient client; window.show(); window.bindRuntime(client, context_);
        window.findChild<QTabWidget *>("pageTabs")->setCurrentWidget(window.findChild<QWidget *>("hotkeysPage"));
        auto *operation = window.findChild<dt::ProfileCoordinator *>(); QVERIFY(operation);
        auto *editor = window.findChild<dt::HotkeyEditor *>("hotkey_pauseEditor"); QVERIFY(editor);
        QTRY_VERIFY(operation->canApply() && editor->isEnabled());
        editor->setFocus(); editor->selectAll(); QTest::keyClicks(editor, "F9");
        auto *apply = window.findChild<QPushButton *>("applyHotkeysButton"); QTRY_VERIFY(apply->isEnabled());
        QVERIFY(window.parameterEditModel()->setDraftValue("motion.ocm_history_capacity", std::int64_t{12}));
        QVERIFY(!apply->isEnabled()); QVERIFY(QMetaObject::invokeMethod(apply, "clicked", Qt::DirectConnection));
        QTest::qWait(30); QCOMPARE(commands_.count("set_hotkey_pause"), 0);
        window.runtimeState()->setFreshnessBudget(std::chrono::milliseconds(1)); QTest::qSleep(5);
        QVERIFY(QMetaObject::invokeMethod(apply, "clicked", Qt::DirectConnection)); QTest::qWait(30);
        QCOMPARE(commands_.count("set_hotkey_pause"), 0); QVERIFY(editor->property("draftDirty").toBool());
    }
    void trackingApplyRechecksFreshnessAndPreservesDraft_data() {
        QTest::addColumn<bool>("renderStale");
        QTest::newRow("expired-before-refresh") << false;
        QTest::newRow("expired-rendered") << true;
    }
    void trackingApplyRechecksFreshnessAndPreservesDraft() {
        QFETCH(bool, renderStale);
        aimer::TrackingConfig config; saved(config, config.defaultValues(), preferences_);
        dt::MainWindow window; dt::ControlClient client; window.show();
        window.bindRuntime(client, context_);
        auto *operation = window.findChild<dt::ProfileCoordinator *>(); QVERIFY(operation);
        QTRY_VERIFY(operation->canApply() && window.runtimeState()->isFresh());
        auto *model = window.parameterEditModel();
        QVERIFY(model->setDraftValue("motion.ocm_history_capacity", std::int64_t{12}));
        auto *apply = window.findChild<QPushButton *>(QStringLiteral("applyParameterDraftButton")); QVERIFY(apply);
        QTRY_VERIFY(apply->isEnabled());
        for (auto *timer : window.findChildren<QTimer *>(QString{}, Qt::FindDirectChildrenOnly)) timer->stop();
        QSignalSpy status(&client, &dt::ControlClient::statusReady);
        QVERIFY(client.refreshStatus()); QTRY_VERIFY(status.size() > 0);
        for (auto *timer : window.findChildren<QTimer *>(QString{}, Qt::FindDirectChildrenOnly)) timer->stop();
        const auto draft = model->draftValues();
        const auto before = dt::SettingsStore(context_, config).inspect().current->document_sha256;
        const auto beforeRevision = runtime_->snapshot()->revision();
        QTest::qSleep(3100);
        QVERIFY(!window.runtimeState()->isFresh());
        if (renderStale) { window.runtimeState()->refreshFreshness(); QVERIFY(!apply->isEnabled()); }
        else QVERIFY(apply->isEnabled());
        QVERIFY(QMetaObject::invokeMethod(apply, "clicked", Qt::DirectConnection)); QTest::qWait(30);
        QVERIFY(!apply->isEnabled()); QVERIFY(apply->accessibleDescription().contains(QStringLiteral("新鲜")));
        QVERIFY(!operation->isBusy()); QVERIFY(operation->canApply());
        QCOMPARE(commands_.count(QStringLiteral("apply_tracking_parameters")), 0);
        QCOMPARE(runtime_->snapshot()->revision(), beforeRevision); QVERIFY(model->draftValues() == draft); QVERIFY(model->hasDraft());
        QCOMPARE(dt::SettingsStore(context_, config).inspect().current->document_sha256, before);
        QVERIFY(client.refreshStatus()); QTRY_VERIFY(apply->isEnabled());
        apply->click(); QTRY_VERIFY(!operation->isBusy()); QCOMPARE(operation->state(), dt::ProfileCoordinator::State::Idle);
        QCOMPARE(commands_.count(QStringLiteral("apply_tracking_parameters")), 1); QVERIFY(!model->hasDraft());
        QCOMPARE(std::get<std::int64_t>(*model->currentValue("motion.ocm_history_capacity")), std::int64_t{12});
    }
    void hotkeyCaptureExpiryCancelsConsistently() {
        dt::MainWindow window; dt::ControlClient client; window.show(); window.activateWindow(); window.bindRuntime(client, context_);
        window.findChild<QTabWidget *>("pageTabs")->setCurrentWidget(window.findChild<QWidget *>("hotkeysPage"));
        auto *editor = window.findChild<dt::HotkeyEditor *>("hotkey_pauseEditor"); QVERIFY(editor);
        QTRY_VERIFY(editor->isEnabled()); QTRY_VERIFY(window.isActiveWindow());
        QVERIFY(editor->beginCapture());
        QTest::qSleep(3100);
        window.runtimeState()->refreshFreshness();
        QVERIFY(!editor->isCapturing());
        QVERIFY(!window.findChild<QLabel *>("hotkeyDraftState")->text().contains(QStringLiteral("正在录制")));
        QVERIFY(!window.findChild<QPushButton *>("cancelHotkeysButton")->isEnabled());
    }
    void previewConfirmedMatrixAndProtection_data() {
        QTest::addColumn<QString>("protection");
        QTest::newRow("tracking-trace") << QStringLiteral("tracking");
        QTest::newRow("benchmark-session") << QStringLiteral("benchmark");
    }
    void previewConfirmedMatrixAndProtection() {
        QFETCH(QString, protection); protection_ = protection;
        dt::MainWindow window; dt::ControlClient client;
        window.bindRuntime(client, context_, false, {}, {}, false);
        QVERIFY(client.attach(context_)); QTRY_VERIFY(window.runtimeState()->isFresh());
        locked_ = true; QVERIFY(client.refreshParameters()); QTRY_VERIFY(window.parameterEditModel()->runtimeLocked());
        for (const auto &option : dt::previewOptions) {
            auto *check = window.findChild<QCheckBox *>(QString::fromLatin1(option.field)); QVERIFY(check);
            for (bool desired : {true, false}) {
                QVERIFY(check->isEnabled()); QCOMPARE(check->isChecked(), !desired);
                if (desired) QTest::keyClick(check, Qt::Key_Space);
                else check->click();
                QCOMPARE(check->isChecked(), !desired); QVERIFY(!check->isEnabled());
                QTRY_COMPARE(check->isChecked(), desired); QTRY_VERIFY(check->isEnabled());
                QCOMPARE(preview_.at(option.field).get<bool>(), desired);
            }
            QCOMPARE(commands_.count(QString::fromLatin1(option.command)), 2);
        }
        QVERIFY(window.parameterEditModel()->runtimeLocked());
        QVERIFY(!commands_.contains("apply_tracking_parameters"));
        QVERIFY(!commands_.contains("resume"));
        auto *open = window.findChild<QPushButton *>("openPreviewButton");
        auto *close = window.findChild<QPushButton *>("closePreviewButton"); QVERIFY(open && close);
        QVERIFY(open->isEnabled()); QVERIFY(!close->isEnabled()); open->click();
        QTRY_VERIFY(close->isEnabled()); QVERIFY(!open->isEnabled());
        preview_["preview_enabled"] = false; preview_["preview_state"] = "disabled";
        QVERIFY(client.refreshStatus()); QTRY_VERIFY(open->isEnabled()); QVERIFY(!close->isEnabled());
        open->click(); QTRY_VERIFY(close->isEnabled()); close->click(); QTRY_VERIFY(open->isEnabled());
    }
    void operationFeedbackRetainsPendingAndErrorsWithoutNormalHistory() {
        dt::MainWindow window; dt::ControlClient client;
        window.bindRuntime(client, context_, false, {}, {}, false);
        QVERIFY(client.attach(context_)); QTRY_VERIFY(window.runtimeState()->isFresh());
        auto *operation = window.findChild<QLabel *>(QStringLiteral("operationState")); QVERIFY(operation);
        client.commandPending(QStringLiteral("pause"));
        QVERIFY(operation->text().contains(QStringLiteral("待确认")));
        QVERIFY(!operation->text().contains(QStringLiteral("最近结果")));
        QVERIFY(operation->property("pending").toBool());
        client.commandAck(QStringLiteral("pause"), QByteArray("{}"), true);
        QVERIFY(operation->text().isEmpty()); QVERIFY(operation->isHidden());
        QVERIFY(!operation->property("pending").toBool());
        client.operationFailed(QStringLiteral("CORE_PROCESS_EXITED:7"));
        window.runtimeState()->setConnection(dt::RuntimeStateModel::Connection::ConnectionLost, QStringLiteral("CONTROL_TIMEOUT"));
        QVERIFY(!operation->text().contains(QStringLiteral("最近结果")));
        auto *view = window.findChild<QListView *>(QStringLiteral("logView")); QVERIFY(view);
        QModelIndex source;
        const auto selectError = [&] {
            for (int row = 0; row < view->model()->rowCount(); ++row) {
                const auto index = view->model()->index(row, 0);
                if (index.data(dt::LogModel::ErrorCodeRole).toString() == QStringLiteral("CORE_PROCESS_EXITED")) {
                    source = index; return true;
                }
            }
            return false;
        };
        QTRY_VERIFY(selectError());
        view->selectionModel()->select(source, QItemSelectionModel::ClearAndSelect);
        window.findChild<QPushButton *>(QStringLiteral("errorDetailsButton"))->click();
        auto *error = window.findChild<QLabel *>(QStringLiteral("diagnosticErrorDetails")); QVERIFY(error);
        QVERIFY(error->text().contains(QStringLiteral("CORE_PROCESS_EXITED")));
        QVERIFY(error->text().contains(QStringLiteral("ExitStatus:7")));
    }
    void previewDraftAndRejectedAck() {
        dt::MainWindow window; dt::ControlClient client;
        window.bindRuntime(client, context_, false, {}, {}, false);
        QVERIFY(client.attach(context_)); QTRY_VERIFY(window.parameterEditModel()->runtimeConnected());
        QVERIFY(window.parameterEditModel()->setDraftValue("motion.ocm_history_capacity", std::int64_t{12}));
        auto *check = window.findChild<QCheckBox *>("preview_show_detections"); QVERIFY(check && check->isEnabled());
        scenario_ = "preview-reject"; QSignalSpy ack(&client, &dt::ControlClient::commandAck); check->click();
        QTRY_COMPARE(ack.size(), 1); QVERIFY(!ack.last().at(2).toBool());
        QVERIFY(!check->isChecked()); QTRY_VERIFY(check->isEnabled());
        QCOMPARE(std::get<std::int64_t>(window.parameterEditModel()->draftValues().at("motion.ocm_history_capacity")), std::int64_t{12});
    }
    void previewLostAckRetainsConfirmedStateAndReconciles() {
        dt::MainWindow window; dt::ControlClient client; client.setTimeouts(std::chrono::milliseconds(100), std::chrono::seconds(2));
        window.bindRuntime(client, context_, false, {}, {}, false);
        QVERIFY(client.attach(context_)); QTRY_VERIFY(window.runtimeState()->isFresh());
        auto *check = window.findChild<QCheckBox *>("preview_enabled"); QVERIFY(check && check->isEnabled());
        scenario_ = "preview-lost-ack"; QSignalSpy uncertain(&client, &dt::ControlClient::commandUncertain);
        check->click(); QVERIFY(!check->isChecked()); QVERIFY(!check->isEnabled());
        QTRY_COMPARE(uncertain.size(), 1); QTRY_VERIFY(check->isChecked()); QTRY_VERIFY(check->isEnabled());
        QCOMPARE(commands_.count("set_preview_enabled"), 1); QCOMPARE(commands_.last(), QStringLiteral("get_status"));
    }
    void previewExpiredAtClickRejectsWithoutTimerRefresh() {
        dt::MainWindow window; dt::ControlClient client;
        window.bindRuntime(client, context_, false, {}, {}, false);
        QVERIFY(client.attach(context_)); QTRY_VERIFY(window.runtimeState()->isFresh());
        auto *check = window.findChild<QCheckBox *>("preview_enabled"); QVERIFY(check && check->isEnabled());
        QTest::qSleep(3100); QVERIFY(!window.runtimeState()->isFresh()); QVERIFY(check->isEnabled());
        check->click(); QVERIFY(!check->isEnabled()); QCOMPARE(check->checkState(), Qt::PartiallyChecked);
        QCoreApplication::processEvents(); QCOMPARE(commands_.count("set_preview_enabled"), 0);
    }
    void previewUnknownMalformedStaleAndDisconnected() {
        dt::MainWindow window; dt::ControlClient client;
        window.bindRuntime(client, context_, false, {}, {}, false);
        QVERIFY(client.attach(context_)); QTRY_VERIFY(window.runtimeState()->isFresh());
        auto *check = window.findChild<QCheckBox *>("preview_show_raw_aim"); QVERIFY(check);
        preview_.erase("preview_show_raw_aim"); preview_["preview_state"] = "error"; preview_["preview_error"] = "WINDOW_CREATE_FAILED";
        preview_["preview_fps"] = -1.0; preview_["preview_publish_count"] = "invalid";
        QVERIFY(client.refreshStatus()); QTRY_COMPARE(check->checkState(), Qt::PartiallyChecked); QVERIFY(!check->isEnabled());
        auto *label = window.findChild<QLabel *>("previewFeedback"); QVERIFY(label);
        QVERIFY(label->text().contains("WINDOW_CREATE_FAILED")); QVERIFY(!label->text().contains(QStringLiteral("帧率")));
        auto *counters = window.findChild<QLabel *>("previewCounters"); QVERIFY(counters);
        QVERIFY(counters->text().contains(QStringLiteral("发布 未知")));
        QVERIFY(!label->text().contains(QStringLiteral("发布")));
        preview_["preview_show_raw_aim"] = 1; QVERIFY(client.refreshStatus()); QTest::qWait(50);
        QCOMPARE(check->checkState(), Qt::PartiallyChecked); QVERIFY(!check->isEnabled());
        auto *known = window.findChild<QCheckBox *>("preview_enabled"); QVERIFY(known->isEnabled());
        QTest::qWait(3100); window.runtimeState()->refreshFreshness();
        QCOMPARE(known->checkState(), Qt::PartiallyChecked); QVERIFY(!known->isEnabled());
        QVERIFY(label->text().contains(QStringLiteral("已过期")));
        client.disconnectCore(); QVERIFY(!window.findChild<QPushButton *>("openPreviewButton")->isEnabled());
    }
    void previewCaptureFallbackIsVisibleAndClears() {
        dt::MainWindow window; dt::ControlClient client;
        window.bindRuntime(client, context_, false, {}, {}, false);
        preview_["preview_state"] = "rendering"; preview_["preview_error"] = "";
        preview_["capture_config_valid"] = false; preview_["capture_fallback_reason"] = "cs2_window_not_found_or_invalid";
        QVERIFY(client.attach(context_)); QTRY_VERIFY(window.runtimeState()->isFresh());
        auto *label = window.findChild<QLabel *>(QStringLiteral("previewFeedback")); QVERIFY(label);
        auto *details = window.findChild<QWidget *>(QStringLiteral("previewDetails")); QVERIFY(details && details->isHidden());
        QVERIFY(label->text().contains(QStringLiteral("捕获配置无效")));
        QVERIFY(label->text().contains(QStringLiteral("核对目标窗口")));
        QVERIFY(!label->text().contains(QStringLiteral("cs2_window_not_found_or_invalid")));
        preview_["capture_config_valid"] = true; QVERIFY(client.refreshStatus());
        QTRY_VERIFY(!label->text().contains(QStringLiteral("捕获配置无效")));
        preview_["capture_config_valid"] = "invalid"; QVERIFY(client.refreshStatus()); QTest::qWait(50);
        QVERIFY(!label->text().contains(QStringLiteral("捕获配置无效")));
        preview_["capture_config_valid"] = false; QVERIFY(client.refreshStatus());
        QTRY_VERIFY(label->text().contains(QStringLiteral("捕获配置无效")));
        QTest::qWait(3100); window.runtimeState()->refreshFreshness();
        QVERIFY(label->text().contains(QStringLiteral("已过期")));
        QVERIFY(!label->text().contains(QStringLiteral("捕获配置无效")));
        QVERIFY(!commands_.contains(QStringLiteral("set_preview_enabled")));
    }
    void applyWaitsForConfirmationAndCommits() {
        aimer::TrackingConfig config; dt::ParameterEditModel model(config); dt::ControlClient client;
        attach(client, model);
        dt::ProfileCoordinator operation(model, config); operation.bind(client, context_);
        QTRY_VERIFY(operation.isLoaded());
        QVERIFY(model.setDraftValue("motion.ocm_history_capacity", std::int64_t{10}));
        QVERIFY(operation.applyDraft());
        QCOMPARE(std::get<std::int64_t>(*model.currentValue("motion.ocm_history_capacity")), std::int64_t{8});
        QTRY_COMPARE(operation.state(), dt::ProfileCoordinator::State::Idle);
        QCOMPARE(std::get<std::int64_t>(*model.currentValue("motion.ocm_history_capacity")), std::int64_t{10});
        QCOMPARE(model.dirtyCount(), 0);
        const auto disk = dt::SettingsStore(context_, config).inspect(); QVERIFY(disk.current);
        QCOMPARE(dt::ProfileService(context_, config).load(disk.current->settings.profile).parameters, *model.currentValues());
        QCOMPARE(commands_.count("apply_tracking_parameters"), 1);
    }
    void modernSettingsImportPublishesOnlyAfterConfirmation_data() {
        QTest::addColumn<bool>("saveFails");
        QTest::newRow("complete import") << false;
        QTest::newRow("interrupted save") << true;
    }
    void modernSettingsImportPublishesOnlyAfterConfirmation() {
        QFETCH(bool, saveFails);
        aimer::TrackingConfig config; dt::ParameterEditModel model(config); dt::ControlClient client; attach(client, model);
        auto source = context_; source.data_root /= "selected-old-slot";
        auto profile = aimer::ProfileCodec::defaults(config, "2026-10-03T00:00:00Z");
        profile.parameters["control.x_enabled"] = true; profile.parameters["control.y_enabled"] = false;
        profile.parameters["control.x_tracking_ratio"] = 0.65;
        profile.parameters["control.y_tracking_ratio"] = 1.35;
        profile.parameters["control.cs2_jacobian_calibration_x"] = 2.0;
        profile.parameters["selection.body_first_head_fallback_enabled"] = true;
        profile.profileSha256 = config.profileSha256(profile.parameters);
        const auto bytes = aimer::ProfileCodec::encode(profile, config);
        const auto reference = dt::ProfileService(source, config).prepare(bytes);
        auto values = Json::parse(dt::SettingsStore::defaultValues());
        values["target"] = "t_head"; values["hotkey_head_body_adaptive"] = "Alt+C";
        (void)dt::SettingsStore(source, config).commit(reference, values.dump(), "");
        auto document = Json::parse(dt::storage::read(source, source.data_root / "settings.json").toStdString());
        document["data_contract"]["settings_definition_sha256"] =
            "30f7ba7480163880a47dfbfa5a226b0a82b225225af8c6fd6787e80fbb99fb4e";
        for (const auto *key : {"hotkey_voice_enabled", "key_tracking_enabled", "hotkey_tracking_trigger", "hotkey_key_tracking_toggle"})
            document["values"].erase(key);
        dt::storage::atomicWrite(source, source.data_root / "settings.json", frame(document), "fixture");
        const auto sourceHash = rt::sha256File(source.data_root / "settings.json");
        const auto observer = [saveFails](std::string_view phase, QSaveFile *file) {
            if (saveFails && phase == "settings_partial") file->cancelWriting();
        };
        dt::ProfileCoordinator operation(model, config, nullptr, observer);
        operation.bind(client, context_); QTRY_VERIFY(operation.isLoaded());
        QVERIFY(operation.importV1(source.data_root / "settings.json"));
        QVERIFY(!dt::SettingsStore(context_, config).inspect().current);
        QTRY_COMPARE(operation.state(), saveFails ? dt::ProfileCoordinator::State::AppliedUnsaved
                                                  : dt::ProfileCoordinator::State::Idle);
        QCOMPARE(*model.currentValues(), profile.parameters);
        QCOMPARE(runtime_->snapshot()->values(), profile.parameters);
        QCOMPARE(preferences_, values);
        const auto result = dt::SettingsStore(context_, config).inspect().current;
        if (saveFails) { QVERIFY(!result); QVERIFY(operation.canRetrySave()); }
        else { QVERIFY(result); QCOMPARE(Json::parse(result->settings.values_json), values); }
        QCOMPARE(rt::sha256File(source.data_root / "settings.json"), sourceHash);
        QCOMPARE(rt::sha256File(source.data_root / rt::pathFromUtf8(reference.relative_profile_path)),
            rt::sha256Text(bytes));
    }
    void v1ImportIsConfirmedBeforeSavingAndKeepsSource_data() {
        QTest::addColumn<QString>("sourceKind");
        QTest::addColumn<bool>("saveFails");
        QTest::addColumn<bool>("badSourceHash");
        QTest::newRow("current") << QStringLiteral("current") << false << false;
        QTest::newRow("legacy-default") << QStringLiteral("legacy") << false << false;
        QTest::newRow("legacy-head-body") << QStringLiteral("head-body") << false << false;
        QTest::newRow("legacy-save-failure") << QStringLiteral("head-body") << true << false;
        QTest::newRow("legacy-source-hash-failure") << QStringLiteral("legacy") << false << true;
    }
    void v1ImportIsConfirmedBeforeSavingAndKeepsSource() {
        QFETCH(QString, sourceKind); QFETCH(bool, saveFails); QFETCH(bool, badSourceHash);
        aimer::TrackingConfig config; dt::ParameterEditModel model(config); dt::ControlClient client; attach(client, model);
        auto profile = aimer::ProfileCodec::defaults(config, "2026-10-03T00:00:00Z");
        profile.parameters["motion.ocm_history_capacity"] = std::int64_t{11}; profile.profileSha256 = config.profileSha256(profile.parameters);
        auto bytes = aimer::ProfileCodec::encode(profile, config);
        if (sourceKind != QStringLiteral("current")) {
            QFile fixture(QString::fromUtf8(AIME_LEGACY_PROFILE));
            if (!fixture.open(QIODevice::ReadOnly)) QFAIL("Legacy fixture read failed");
            bytes = fixture.readAll().toStdString();
            QCOMPARE(fixture.error(), QFileDevice::NoError);
            if (sourceKind == QStringLiteral("head-body")) {
                auto document = Json::parse(bytes);
                document["parameters"]["selection.body_first_head_fallback_enabled"] = true;
                document["parameters"]["control.body_anchor_offset_ratio"] = 0.2;
                document["profile_sha256"] = "72D3C137CD0D04F60CF238255FFC3336F5622730AA0963F86FBA9FE03A16DA7C";
                bytes = document.dump();
            }
            profile = aimer::ProfileCodec::decodeCompatible(bytes, config);
        }
        const auto target = aimer::ProfileCodec::convertForApplication(bytes, config, "2026-10-10T09:00:00Z");
        const auto old = context_.data_root / "v1"; dt::storage::directory(context_, old);
        dt::storage::atomicWrite(context_, old / "profile.json", QByteArray::fromStdString(bytes), "fixture");
        const auto legacy = Json{{"target", "t_head"}, {"game_sensitivity", 1.23456789},
            {"hotkey_pause", "F8"}, {"tracking_profile_path", "profile.json"},
            {"tracking_profile_sha256", badSourceHash ? std::string(64, '0') : profile.profileSha256}}.dump();
        dt::storage::atomicWrite(context_, old / "settings.json", QByteArray::fromStdString(legacy), "fixture");
        const auto oldHash = rt::sha256File(old / "settings.json");
        const auto observer = [saveFails](std::string_view phase, QSaveFile *file) {
            if (saveFails && phase == "settings_partial") file->cancelWriting();
        };
        dt::ProfileCoordinator operation(model, config, nullptr, observer);
        QSignalSpy conversions(&operation, &dt::ProfileCoordinator::profileConverted);
        operation.bind(client, context_); QTRY_VERIFY(operation.isLoaded());
        QVERIFY(operation.canImport()); QVERIFY(operation.importV1(old / "settings.json"));
        QCOMPARE(std::get<std::int64_t>(*model.currentValue("motion.ocm_history_capacity")), std::int64_t{8});
        QVERIFY(!dt::SettingsStore(context_, config).inspect().current);
        if (badSourceHash) {
            QTRY_COMPARE(operation.state(), dt::ProfileCoordinator::State::Conflict);
            QCOMPARE(commands_.count("apply_tracking_parameters"), 0);
            QCOMPARE(conversions.size(), 0);
            QVERIFY(!dt::SettingsStore(context_, config).inspect().current);
            QCOMPARE(rt::sha256File(old / "settings.json"), oldHash);
            QCOMPARE(rt::sha256File(old / "profile.json"), rt::sha256Text(bytes));
            return;
        }
        QTRY_COMPARE(operation.state(), saveFails ? dt::ProfileCoordinator::State::AppliedUnsaved
                                                  : dt::ProfileCoordinator::State::Idle);
        const auto saved = dt::SettingsStore(context_, config).inspect().current;
        if (saveFails) {
            QVERIFY(!saved); QVERIFY(operation.canRetrySave()); QVERIFY(!operation.canResume());
        } else {
            QVERIFY(saved);
            QCOMPARE(saved->settings.profile.manifest_sha256, config.snapshot()->manifestSha256());
            QCOMPARE(saved->settings.profile.profile_sha256, target.profileSha256);
            if (sourceKind == QStringLiteral("current"))
                QCOMPARE(saved->settings.profile.document_sha256, rt::sha256Text(bytes));
            else QVERIFY(saved->settings.profile.document_sha256 != rt::sha256Text(bytes));
            QCOMPARE(dt::ProfileService(context_, config).load(saved->settings.profile).parameters, target.parameters);
        }
        QCOMPARE(*model.currentValues(), target.parameters);
        QCOMPARE(runtime_->snapshot()->values().size(), std::size_t{133});
        QCOMPARE(runtime_->snapshot()->values(), target.parameters);
        QCOMPARE(conversions.size(), sourceKind == QStringLiteral("current") ? 0 : 1);
        if (!conversions.isEmpty()) {
            const auto identity = conversions.at(0).at(0).toString();
            QVERIFY(identity.contains(QString::fromStdString(rt::sha256Text(bytes))));
            QVERIFY(identity.contains(QString::fromStdString(profile.manifestSha256)));
            QVERIFY(identity.contains(QString::fromStdString(profile.profileSha256)));
            QVERIFY(identity.contains(QString::fromStdString(target.profileSha256)));
            if (saved) QVERIFY(identity.contains(QString::fromStdString(saved->settings.profile.document_sha256)));
        }
        QCOMPARE(model.dirtyCount(), 0); QCOMPARE(preferences_.at("target").get<std::string>(), std::string("t_head"));
        QCOMPARE(rt::sha256File(old / "settings.json"), oldHash); QCOMPARE(rt::sha256File(old / "profile.json"), rt::sha256Text(bytes));
        QCOMPARE(commands_.count("apply_tracking_parameters"), 1); QVERIFY(paused_);
    }
    void v1ImportRefusesProtectedRuntimeBeforeReading() {
        aimer::TrackingConfig config; dt::ParameterEditModel model(config); dt::ControlClient client; attach(client, model);
        dt::ProfileCoordinator operation(model, config); operation.bind(client, context_); QTRY_VERIFY(operation.isLoaded());
        QSignalSpy conversions(&operation, &dt::ProfileCoordinator::profileConverted);
        const auto notRead = context_.data_root / "legacy-settings.json";
        client.setBenchmarkProtected(true);
        QVERIFY(!operation.canImport()); QVERIFY(!operation.importV1(notRead));
        client.setBenchmarkProtected(false);
        locked_ = true; QVERIFY(client.refreshParameters()); QTRY_VERIFY(model.runtimeLocked());
        QVERIFY(!operation.canImport()); QVERIFY(!operation.importV1(notRead));
        QCOMPARE(commands_.count("apply_tracking_parameters"), 0);
        QCOMPARE(conversions.size(), 0);
        QVERIFY(!dt::SettingsStore(context_, config).inspect().current);
    }
    void v1ImportRejectsDraftsAndBadInputWithoutCas() {
        aimer::TrackingConfig config; dt::ParameterEditModel model(config); dt::ControlClient client; attach(client, model);
        dt::ProfileCoordinator operation(model, config); operation.bind(client, context_); QTRY_VERIFY(operation.isLoaded());
        QVERIFY(model.setDraftValue("motion.ocm_history_capacity", std::int64_t{10}));
        QVERIFY(!operation.canImport()); QVERIFY(!operation.importV1(context_.data_root / "bad.json"));
        model.discardDraft(); QVERIFY(operation.canImport());
        dt::storage::atomicWrite(context_, context_.data_root / "bad.json", QByteArray("{\"tracking_strength\":false}"), "fixture");
        QVERIFY(operation.importV1(context_.data_root / "bad.json"));
        QTRY_COMPARE(operation.state(), dt::ProfileCoordinator::State::Conflict);
        QCOMPARE(commands_.count("apply_tracking_parameters"), 0); QVERIFY(!dt::SettingsStore(context_, config).inspect().current);
    }
    void inheritanceFailureRequiresExplicitDefaults_data() {
        QTest::addColumn<QString>("kind");
        for (const auto *kind : {"adopt", "editor", "locked", "running", "benchmark", "save-failure",
                "basic-resume", "confirm-resume", "retry-running", "post-save-resume"})
            QTest::newRow(kind) << QString::fromLatin1(kind);
    }
    void inheritanceFailureRequiresExplicitDefaults() {
        QFETCH(QString, kind);
        aimer::TrackingConfig config; dt::ParameterEditModel model(config); dt::ControlClient client; attach(client, model);
        auto release = context_; release.mode = "release"; release.namespace_id = "default";
        release.release_id = "new-release-" + kind.toStdString();
        release.data_root = rt::fs::path(root_.path().toStdWString()) / "user/AIMe2/releases" / rt::pathFromUtf8(release.release_id);
        auto catalog = release; catalog.data_root = release.data_root.parent_path().parent_path();
        dt::storage::directory(catalog, catalog.data_root);
        const auto document = Json{{"schema", "aime.v2.configuration-catalog.v1"}, {"latest_release_id", "old-release"},
            {"releases", {{"old-release", {{"settings_document_sha256", rt::sha256Text("missing committed settings")},
                {"data_contract", Json::parse(dt::dataContractsJson(dt::SettingsStore::contracts(config)))}}}}}}.dump();
        dt::storage::atomicWrite(catalog, catalog.data_root / "catalog.json", QByteArray::fromStdString(document), "fixture");
        auto failSave = std::make_shared<std::atomic_bool>(kind == QStringLiteral("save-failure") || kind == QStringLiteral("retry-running"));
        dt::ProfileCoordinator operation(model, config, nullptr, [failSave](std::string_view phase, QSaveFile *) {
            if (*failSave && phase == "settings_written") throw std::runtime_error("INJECTED_DEFAULT_FAILURE");
        });
        operation.bind(client, release); QTRY_VERIFY(operation.isLoaded());
        QCOMPARE(operation.state(), dt::ProfileCoordinator::State::RecoveryRequired);
        QVERIFY(operation.stateText().contains(QStringLiteral("STORE_READ")));
        QVERIFY(!operation.configureStartup(release)); QVERIFY(!operation.canResume()); QVERIFY(!operation.applyDraft());
        QCOMPARE(commands_.count("apply_tracking_parameters"), 0);
        QVERIFY(!dt::SettingsStore(release, config).inspect().current);
        QVERIFY(operation.needsDefaultConfigurationChoice());
        if (kind == QStringLiteral("editor")) {
            QVERIFY(model.beginEditing("motion.ocm_history_capacity"));
            QVERIFY(!operation.adoptDefaultConfiguration()); model.endEditing("motion.ocm_history_capacity");
        } else if (kind == QStringLiteral("locked")) {
            locked_ = true; QVERIFY(client.refreshParameters()); QTRY_VERIFY(model.runtimeLocked());
            QVERIFY(!operation.adoptDefaultConfiguration());
            locked_ = false; QVERIFY(client.refreshParameters()); QTRY_VERIFY(!model.runtimeLocked());
        } else if (kind == QStringLiteral("running")) {
            paused_ = false; QVERIFY(client.refreshStatus());
            QTRY_VERIFY(!Json::parse(client.statusJson().toStdString()).at("paused").get<bool>());
            QVERIFY(!operation.adoptDefaultConfiguration());
            paused_ = true; QVERIFY(client.refreshStatus());
            QTRY_VERIFY(Json::parse(client.statusJson().toStdString()).at("paused").get<bool>());
        } else if (kind == QStringLiteral("benchmark")) {
            client.setBenchmarkProtected(true); QVERIFY(!operation.adoptDefaultConfiguration());
            client.setBenchmarkProtected(false);
        }
        if (kind == QStringLiteral("basic-resume")) scenario_ = "defaults-resume-basic";
        if (kind == QStringLiteral("confirm-resume")) scenario_ = "defaults-resume-confirm";
        if (kind == QStringLiteral("post-save-resume")) scenario_ = "defaults-resume-postsave";
        QVERIFY(operation.canAdoptDefaultConfiguration()); QVERIFY(operation.adoptDefaultConfiguration());
        QVERIFY(!operation.adoptDefaultConfiguration());
        if (kind == QStringLiteral("basic-resume") || kind == QStringLiteral("confirm-resume")) {
            QTRY_COMPARE(operation.state(), dt::ProfileCoordinator::State::RecoveryRequired);
            QVERIFY(!dt::SettingsStore(release, config).inspect().current);
            QVERIFY(!operation.canResume()); QVERIFY(!paused_);
            paused_ = true; QVERIFY(client.refreshStatus());
            QTRY_VERIFY(operation.canAdoptDefaultConfiguration()); QVERIFY(operation.adoptDefaultConfiguration());
        }
        if (kind == QStringLiteral("post-save-resume")) {
            QTRY_COMPARE(operation.state(), dt::ProfileCoordinator::State::Conflict);
            QVERIFY(dt::SettingsStore(release, config).inspect().current);
            QVERIFY(!operation.canResume()); QVERIFY(!operation.canApply());
            QVERIFY(!operation.canLoadTrackingDraft()); QVERIFY(!operation.restoreTrackingDefaults());
            model.discardDraft(); QVERIFY(!operation.canResume());
            QVERIFY(!operation.canRestoreSaved()); QVERIFY(!operation.restoreSaved());
            paused_ = true; QVERIFY(client.refreshStatus()); QTRY_VERIFY(operation.canRestoreSaved());
            scenario_ = "defaults-resume-basic"; QVERIFY(operation.restoreSaved());
            QTRY_COMPARE(operation.state(), dt::ProfileCoordinator::State::Conflict);
            QVERIFY(!paused_); QVERIFY(!operation.canApply()); QVERIFY(!operation.canRestoreSaved());
            paused_ = true; QVERIFY(client.refreshStatus()); QTRY_VERIFY(operation.canRestoreSaved());
            QVERIFY(operation.restoreSaved());
        }
        if (*failSave) {
            QTRY_COMPARE(operation.state(), dt::ProfileCoordinator::State::AppliedUnsaved);
            QVERIFY(!dt::SettingsStore(release, config).inspect().current); QVERIFY(paused_);
            const auto casCount = commands_.count("apply_tracking_parameters");
            if (kind == QStringLiteral("retry-running")) {
                paused_ = false; QVERIFY(client.refreshStatus());
                QTRY_VERIFY(!Json::parse(client.statusJson().toStdString()).at("paused").get<bool>());
                QVERIFY(!operation.canRetrySave()); QVERIFY(!operation.retrySave());
                QVERIFY(!operation.canRestoreSaved()); QVERIFY(!operation.restoreSaved());
                QCOMPARE(commands_.count("apply_tracking_parameters"), casCount);
                QVERIFY(!dt::SettingsStore(release, config).inspect().current);
                paused_ = true; QVERIFY(client.refreshStatus()); QTRY_VERIFY(operation.canRetrySave());
            }
            *failSave = false; QVERIFY(operation.retrySave());
            QTRY_COMPARE(operation.state(), dt::ProfileCoordinator::State::Idle);
            QCOMPARE(commands_.count("apply_tracking_parameters"), casCount);
        } else QTRY_COMPARE(operation.state(), dt::ProfileCoordinator::State::Idle);
        QVERIFY(dt::SettingsStore(release, config).inspect().current);
        QVERIFY(operation.stateText().contains(QStringLiteral("STORE_READ")));
        QVERIFY(operation.stateText().contains(QStringLiteral("默认模板")));
        QVERIFY(paused_); QVERIFY(!commands_.contains("resume"));
        QCOMPARE(Json::parse(operation.preferences().toStdString()), Json::parse(dt::SettingsStore::defaultValues()));
        QVERIFY(!operation.canAdoptDefaultConfiguration());
    }
    void inheritanceRecoveryButtonIsExplicitAndKeepsPaused() {
        aimer::TrackingConfig config; dt::MainWindow window; dt::ControlClient client;
        auto release = context_; release.mode = "release"; release.namespace_id = "default"; release.release_id = "new-release-keyboard";
        release.data_root = rt::fs::path(root_.path().toStdWString()) / "user/AIMe2/releases/new-release-keyboard";
        release.state_root = release.data_root / "state/instances" / release.instance_id;
        release.credentials_file = release.state_root / "credentials.json";
        auto catalog = release; catalog.data_root = release.data_root.parent_path().parent_path();
        dt::storage::directory(catalog, catalog.data_root);
        const auto document = Json{{"schema", "aime.v2.configuration-catalog.v1"}, {"latest_release_id", "old-release"},
            {"releases", {{"old-release", {{"settings_document_sha256", rt::sha256Text("missing committed settings")},
                {"data_contract", Json::parse(dt::dataContractsJson(dt::SettingsStore::contracts(config)))}}}}}}.dump();
        dt::storage::atomicWrite(catalog, catalog.data_root / "catalog.json", QByteArray::fromStdString(document), "fixture");
        window.bindRuntime(client, release, true, dt::storage::name(release.data_root / "runtime-context.json"));
        auto *operation = window.findChild<dt::ProfileCoordinator *>(); QVERIFY(operation);
        QTRY_COMPARE(operation->state(), dt::ProfileCoordinator::State::RecoveryRequired);
        QTRY_VERIFY(window.findChild<QPushButton *>(QStringLiteral("startCoreButton"))->isEnabled());
        QVERIFY(operation->needsDefaultConfigurationChoice()); QVERIFY(!operation->canAdoptDefaultConfiguration());
        QVERIFY(!commands_.contains("resume")); QVERIFY(!commands_.contains("apply_tracking_parameters"));
        core_.reset(); context_ = release;
        core_ = std::make_unique<rt::CoreInstance>(context_, context_.components.at("core").component_id,
            R"({"schema":"aime.v2.capture-capabilities.v1"})");
        core_->publish("ready", server_.serverPort());
        window.runtimeState()->beginConnecting(QString::fromStdString(context_.instance_id));
        attach(client, *window.parameterEditModel());
        QTRY_VERIFY2(window.runtimeState()->isFresh(), qPrintable(window.runtimeState()->connectionText()));
        const auto available = QGuiApplication::primaryScreen()->availableGeometry();
        window.resize((std::min)(840, available.width()), (std::min)(620, available.height())); window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        window.findChild<QTabWidget *>(QStringLiteral("pageTabs"))->setCurrentWidget(
            window.findChild<QWidget *>(QStringLiteral("trackingPage")));
        QTRY_COMPARE(operation->state(), dt::ProfileCoordinator::State::RecoveryRequired);
        auto *button = window.findChild<QPushButton *>(QStringLiteral("adoptDefaultConfigurationButton")); QVERIFY(button);
        QTRY_VERIFY(button->isVisible()); QTRY_VERIFY(operation->canAdoptDefaultConfiguration());
        QTRY_VERIFY2(button->isEnabled(), qPrintable(QStringLiteral("sensitivity=%1/%2/%3 strength=%4/%5/%6")
            .arg(window.findChild<QLineEdit *>(QStringLiteral("gameSensitivityEditor"))->text())
            .arg(window.findChild<QLineEdit *>(QStringLiteral("gameSensitivityEditor"))->hasAcceptableInput())
            .arg(window.findChild<QLineEdit *>(QStringLiteral("gameSensitivityEditor"))->property("draftDirty").toBool())
            .arg(window.findChild<QLineEdit *>(QStringLiteral("trackingStrengthEditor"))->text())
            .arg(window.findChild<QLineEdit *>(QStringLiteral("trackingStrengthEditor"))->hasAcceptableInput())
            .arg(window.findChild<QLineEdit *>(QStringLiteral("trackingStrengthEditor"))->property("draftDirty").toBool())));
        QVERIFY(!button->accessibleDescription().isEmpty());
        auto *page = window.findChild<QScrollArea *>(QStringLiteral("trackingContentScroll")); QVERIFY(page);
        const auto revealButton = [&] {
            const auto center = button->mapTo(page->widget(), button->rect().center());
            page->ensureVisible(center.x(), center.y(), button->width() / 2 + 4, button->height() / 2 + 4);
            return page->viewport()->rect().contains(QRect(button->mapTo(page->viewport(), QPoint{}), button->size()));
        };
        QTRY_VERIFY2(revealButton(), qPrintable(QStringLiteral("button=%1,%2 %3x%4 viewport=%5x%6")
            .arg(button->mapTo(page->viewport(), QPoint{}).x()).arg(button->mapTo(page->viewport(), QPoint{}).y())
            .arg(button->width()).arg(button->height()).arg(page->viewport()->width()).arg(page->viewport()->height())));
        const auto expectedDpr = qEnvironmentVariable("AIME_EXPECT_DPR");
        if (!expectedDpr.isEmpty()) QCOMPARE(window.devicePixelRatioF(), expectedDpr.toDouble());
        QVERIFY(window.grab().save(QCoreApplication::applicationDirPath()
            + QStringLiteral("/C3b-recovery-dpr%1.png").arg(window.devicePixelRatioF())));
        QVERIFY(!dt::SettingsStore(release, config).inspect().current);
        QVERIFY(!commands_.contains("apply_tracking_parameters"));
        auto *sensitivity = window.findChild<QLineEdit *>(QStringLiteral("gameSensitivityEditor"));
        sensitivity->setProperty("draftDirty", true);
        QVERIFY(QMetaObject::invokeMethod(sensitivity, "textEdited", Qt::DirectConnection, Q_ARG(QString, QString{})));
        QVERIFY(!button->isEnabled());
        QVERIFY(QMetaObject::invokeMethod(button, "clicked", Qt::DirectConnection));
        QCOMPARE(commands_.count("apply_tracking_parameters"), 0);
        QCOMPARE(operation->state(), dt::ProfileCoordinator::State::RecoveryRequired);
        sensitivity->setProperty("draftDirty", false);
        QVERIFY(QMetaObject::invokeMethod(operation, "changed", Qt::DirectConnection));
        QTRY_VERIFY(button->isEnabled());
        button->setFocus(); QTest::keyClick(button, Qt::Key_Space);
        QTRY_COMPARE(operation->state(), dt::ProfileCoordinator::State::Idle);
        QVERIFY(dt::SettingsStore(release, config).inspect().current);
        QVERIFY(button->isHidden()); QVERIFY(paused_); QVERIFY(!commands_.contains("resume"));
    }
    void saveFailureRetriesWithoutCasOrRollback_data() {
        QTest::addColumn<bool>("quick");
        QTest::newRow("parameter draft") << false;
        QTest::newRow("single parameter") << true;
    }
    void saveFailureRetriesWithoutCasOrRollback() {
        QFETCH(bool, quick);
        aimer::TrackingConfig config; dt::ParameterEditModel model(config); dt::ControlClient client; attach(client, model);
        auto failSave = std::make_shared<std::atomic_bool>(true);
        dt::ProfileCoordinator operation(model, config, nullptr, [failSave](std::string_view phase, QSaveFile *) {
            if (*failSave && phase == "settings_opened") throw std::runtime_error("STORE_INJECTED_WRITE");
        });
        operation.bind(client, context_); QTRY_VERIFY(operation.isLoaded());
        if (quick) QVERIFY(operation.applySingleParameter("selection.body_first_head_fallback_enabled", true));
        else { QVERIFY(model.setDraftValue("motion.ocm_history_capacity", std::int64_t{10})); QVERIFY(operation.applyDraft()); }
        QTRY_COMPARE(operation.state(), dt::ProfileCoordinator::State::AppliedUnsaved);
        QVERIFY(operation.canRetrySave()); QVERIFY(operation.stateText().contains("AppliedUnsaved"));
        if (quick) QVERIFY(std::get<bool>(*model.currentValue("selection.body_first_head_fallback_enabled")));
        QVERIFY(!dt::SettingsStore(context_, config).inspect().current);
        *failSave = false; QVERIFY(operation.retrySave()); QTRY_COMPARE(operation.state(), dt::ProfileCoordinator::State::Idle);
        QCOMPARE(commands_.count("apply_tracking_parameters"), 1);
    }
    void benchmarkDraftSavePreservesProfileAndCore() {
        aimer::TrackingConfig config; saved(config, config.snapshot()->values(), preferences_);
        dt::ParameterEditModel model(config); dt::ControlClient client; attach(client, model);
        dt::ProfileCoordinator operation(model, config); operation.bind(client, context_);
        QTRY_VERIFY(operation.isLoaded());
        const auto before = dt::SettingsStore(context_, config).inspect().current;
        const auto profileSha = runtime_->snapshot()->profileSha256(); const auto revision = runtime_->snapshot()->revision();
        const auto commandCount = commands_.size();
        auto draft = preferences_.at("benchmark_draft"); draft["scenario"] = "自定义采集"; draft["duration_minutes"] = "";
        QVERIFY(operation.saveBenchmarkDraft(frame(draft))); QTRY_COMPARE(operation.state(), dt::ProfileCoordinator::State::Idle);
        const auto after = dt::SettingsStore(context_, config).inspect().current;
        QVERIFY(after); QVERIFY(before->document_sha256 != after->document_sha256);
        QCOMPARE(after->settings.profile.document_sha256, before->settings.profile.document_sha256);
        QCOMPARE(Json::parse(after->settings.values_json).at("benchmark_draft").dump(), draft.dump());
        QCOMPARE(runtime_->snapshot()->profileSha256(), profileSha); QCOMPARE(runtime_->snapshot()->revision(), revision);
        QCOMPARE(commands_.size(), commandCount);
        client.setBenchmarkProtected(true); QVERIFY(!operation.applyDraft()); QVERIFY(!operation.canResume());
    }
    void benchmarkDraftOfflineSaveAndRetry() {
        aimer::TrackingConfig config; dt::ParameterEditModel model(config); dt::ControlClient client;
        auto rejectWrite = std::make_shared<std::atomic_bool>(true);
        dt::ProfileCoordinator operation(model, config, nullptr, [rejectWrite](std::string_view phase, QSaveFile *) {
            if (*rejectWrite && phase == "settings_opened") throw std::runtime_error("STORE_INJECTED_WRITE");
        });
        operation.bind(client, context_); QTRY_VERIFY(operation.isLoaded());
        auto draft = preferences_.at("benchmark_draft"); draft["duration_minutes"] = "";
        QVERIFY(operation.saveBenchmarkDraft(frame(draft))); QTRY_COMPARE(operation.state(), dt::ProfileCoordinator::State::DraftUnsaved);
        QVERIFY(!operation.canApply()); QVERIFY(!operation.canResume());
        *rejectWrite = false;
        QVERIFY(operation.saveBenchmarkDraft(frame(draft))); QTRY_COMPARE(operation.state(), dt::ProfileCoordinator::State::Idle);
        const auto saved = dt::SettingsStore(context_, config).inspect().current; QVERIFY(saved);
        QCOMPARE(Json::parse(saved->settings.values_json).at("benchmark_draft").dump(), draft.dump());
        QCOMPARE(dt::ProfileService(context_, config).load(saved->settings.profile).parameters, config.defaultValues());
        QVERIFY(commands_.isEmpty());
    }
    void benchmarkCloseSaveFailureRequiresExplicitRetry_data() {
        QTest::addColumn<bool>("background");
        QTest::addColumn<bool>("discard");
        QTest::newRow("ordinary-close") << false << false;
        QTest::newRow("background-close") << true << false;
        QTest::newRow("discard-unsaved") << false << true;
    }
    void benchmarkCloseSaveFailureRequiresExplicitRetry() {
        QFETCH(bool, background);
        QFETCH(bool, discard);
        aimer::TrackingConfig config; saved(config, config.defaultValues(), preferences_);
        dt::ControlClient client; dt::MainWindow window;
        window.bindRuntime(client, context_); window.show();
        auto *operation = window.findChild<dt::ProfileCoordinator *>(); QVERIFY(operation);
        QTRY_VERIFY(operation->isLoaded());
        // Initial parameter delivery is independent of the saved-configuration load.
        QTRY_VERIFY(window.parameterEditModel()->hasRuntimeSnapshot());
        window.findChild<QTabWidget *>(QStringLiteral("pageTabs"))->setCurrentWidget(window.findChild<QWidget *>("benchmarkPage"));
        auto *scenario = window.findChild<QLineEdit *>(QStringLiteral("benchmark_scenario"));
        QVERIFY(scenario); scenario->setFocus(); QTest::keyClicks(scenario, " local draft");
        auto *page = window.findChild<dt::BenchmarkPage *>(); QVERIFY(page->hasUnsavedDraft());
        const auto current = dt::SettingsStore(context_, config).inspect().current; QVERIFY(current);
        auto external = preferences_; external["benchmark_draft"]["scenario"] = "external saved value";
        const auto competing = dt::SettingsStore(context_, config).commit(current->settings.profile, external.dump(), current->document_sha256);
        QSignalSpy changed(operation, &dt::ProfileCoordinator::changed);
        QSignalSpy modelChanges(window.parameterEditModel(), &dt::ParameterEditModel::changed);
        if (background) {
            // Inject the close intent into this isolated peer fixture; process ownership is tested by the harness.
            auto *button = window.findChild<QPushButton *>(QStringLiteral("closeBackgroundButton")); QVERIFY(button);
            QVERIFY(QMetaObject::invokeMethod(button, "clicked", Qt::DirectConnection));
        } else QVERIFY(!window.close());
        QTRY_COMPARE(operation->state(), dt::ProfileCoordinator::State::DraftUnsaved);
        const auto settled = changed.size(); const auto modelSettled = modelChanges.size(); QTest::qWait(350);
        QVERIFY2(changed.size() == settled, qPrintable(QStringLiteral("Coordinator notifications %1 -> %2, model delta %3, state %4")
            .arg(settled).arg(changed.size()).arg(modelChanges.size() - modelSettled).arg(operation->stateText())));
        QVERIFY(window.isVisible()); QVERIFY(page->hasUnsavedDraft());
        QVERIFY(window.findChild<QLabel *>(QStringLiteral("operationState"))->text().contains(QStringLiteral("关闭已取消")));
        QVERIFY(!window.close());
        auto *dialog = window.findChild<QMessageBox *>(QStringLiteral("unsavedCloseDialog")); QVERIFY(dialog);
        if (discard) {
            dialog->findChild<QPushButton *>(QStringLiteral("discardBeforeCloseButton"))->click();
            QTRY_VERIFY(!window.isVisible());
            QCOMPARE(rt::sha256File(context_.data_root / "settings.json"), competing.document_sha256);
            QVERIFY(commands_.count("apply_tracking_parameters") == 0); QVERIFY(!commands_.contains("shutdown"));
            return;
        }
        QPointer<QMessageBox> pendingDialog = dialog;
        auto *saveButton = dialog->findChild<QPushButton *>(QStringLiteral("saveBeforeCloseButton")); QVERIFY(saveButton->isEnabled());
        saveButton->click(); QTRY_VERIFY(pendingDialog.isNull());
        QTRY_COMPARE(operation->state(), dt::ProfileCoordinator::State::DraftUnsaved);
        QVERIFY(changed.size() > settled);
        QVERIFY(window.isVisible()); QCOMPARE(rt::sha256File(context_.data_root / "settings.json"), competing.document_sha256);
        QVERIFY(!window.close());
        window.findChild<QPushButton *>(QStringLiteral("cancelCloseButton"))->click();
        QTRY_VERIFY(!window.findChild<QMessageBox *>(QStringLiteral("unsavedCloseDialog")));
        QVERIFY(window.isVisible());
        (void)dt::SettingsStore(context_, config).restore(current->document_sha256, competing.document_sha256);
        QVERIFY(!window.close());
        window.findChild<QPushButton *>(QStringLiteral("saveBeforeCloseButton"))->click();
        QTRY_COMPARE(operation->state(), dt::ProfileCoordinator::State::Idle);
        QTRY_VERIFY(!page->hasUnsavedDraft());
        QTRY_VERIFY(!window.isVisible());
    }
    void benchmarkStartReadinessUsesCurrentRuntimeWithoutResuming() {
        preferences_["benchmark_draft"]["scenario"] = "synthetic readiness";
        preferences_["benchmark_draft"]["duration_minutes"] = "1";
        preferences_["benchmark_draft"]["resolution"] = "1920x1080";
        preferences_["benchmark_draft"]["game_fps_cap"] = "200";
        aimer::TrackingConfig config; saved(config, config.defaultValues(), preferences_);
        dt::ControlClient client; dt::MainWindow window;
        window.bindRuntime(client, context_, true, QString::fromStdWString((context_.state_root / "launch-context.json").wstring()));
        window.show();
        window.findChild<QTabWidget *>(QStringLiteral("pageTabs"))->setCurrentWidget(window.findChild<QWidget *>("benchmarkPage"));
        auto *start = window.findChild<QPushButton *>(QStringLiteral("startBenchmarkButton")); QVERIFY(start);
        auto *readiness = window.findChild<QLabel *>(QStringLiteral("benchmarkStartReadiness")); QVERIFY(readiness);
        QTRY_VERIFY(readiness->text().contains(QStringLiteral("Core 已暂停")));
        QVERIFY(!start->isEnabled()); QVERIFY(readiness->isVisible());
        QCOMPARE(readiness->textFormat(), Qt::PlainText);
        QCOMPARE(start->accessibleDescription(), readiness->text());
        QTest::mouseClick(start, Qt::LeftButton);
        QVERIFY(paused_); QVERIFY(!window.findChild<dt::BenchmarkCoordinator *>()->protectedSession());
        QVERIFY(!commands_.contains(QStringLiteral("resume")));
        paused_ = false; QVERIFY(client.refreshStatus());
        QTRY_VERIFY(start->isEnabled());
        QVERIFY(readiness->text().contains(QStringLiteral("可开始测试")));
        protection_ = "tracking"; QVERIFY(client.refreshStatus());
        QTRY_VERIFY(readiness->text().contains(QStringLiteral("已有轨迹")));
        QVERIFY(!start->isEnabled());
        protection_.clear(); preferences_["game_sensitivity"] = 1.25; QVERIFY(client.refreshStatus());
        QTRY_VERIFY(readiness->text().contains(QStringLiteral("1.000")));
        QVERIFY(!start->isEnabled());
        preferences_["game_sensitivity"] = 1.0; QVERIFY(client.refreshStatus());
        QTRY_VERIFY(start->isEnabled());
        auto *duration = window.findChild<QLineEdit *>(QStringLiteral("benchmark_duration_minutes")); QVERIFY(duration);
        duration->setFocus(); duration->selectAll(); QTest::keyClick(duration, Qt::Key_Backspace);
        QTRY_VERIFY(readiness->text().contains(QStringLiteral("有效测试配置")));
        QVERIFY(!start->isEnabled());
        QTest::keyClicks(duration, "1"); QTRY_VERIFY(start->isEnabled());
        auto *message = window.findChild<QLabel *>(QStringLiteral("benchmarkMessage")); QVERIFY(message);
        QVERIFY(message->isHidden());
        auto *profiles = window.findChild<dt::ProfileCoordinator *>(); QVERIFY(profiles);
        QVERIFY(profiles->saveBenchmarkDraft(frame(preferences_.at("benchmark_draft"))));
        QVERIFY(!window.findChild<dt::BenchmarkPage *>()->saveDraft());
        QVERIFY(message->isVisible());
        QVERIFY(message->text().contains(QStringLiteral("草稿尚未保存")));
        QCOMPARE(message->accessibleDescription(), message->text());
        QTRY_VERIFY(!profiles->isBusy());
        client.disconnectCore();
        QTRY_VERIFY(!start->isEnabled());
        QTRY_VERIFY2(readiness->text().contains(QStringLiteral("连接")) || readiness->text().contains(QStringLiteral("新鲜状态")),
                     qPrintable(readiness->text()));
    }
    void benchmarkConfigurationVectors() {
        auto draft = preferences_.at("benchmark_draft");
        draft["scenario"] = "  中文自定义场景  "; draft["map_name"] = "  dust2  "; draft["weapon"] = "  AK-47  ";
        draft["duration_minutes"] = "1"; draft["resolution"] = " 2048 × 1536 "; draft["distance_m"] = "25.5";
        const auto result = dt::BenchmarkCoordinator::configuration(frame(draft));
        QCOMPARE(result.durationSeconds, 60);
        const auto argument = [&](const char *option) { return result.arguments.at(result.arguments.indexOf(QString::fromLatin1(option)) + 1); };
        QCOMPARE(argument("--scenario"), QStringLiteral("中文自定义场景")); QCOMPARE(argument("--map-name"), QStringLiteral("dust2"));
        QCOMPARE(argument("--weapon"), QStringLiteral("AK-47")); QCOMPARE(argument("--resolution"), QStringLiteral("2048x1536"));
        QCOMPARE(argument("--distance-m"), QStringLiteral("25.5")); QCOMPARE(argument("--target"), QStringLiteral("ct_head"));
        QCOMPARE(argument("--distance"), QStringLiteral("unspecified")); QCOMPARE(argument("--fire-state"), QStringLiteral("unspecified"));
        QCOMPARE(argument("--msaa"), QStringLiteral("4x")); QCOMPARE(argument("--fsr-profile"), QStringLiteral("disabled"));
        const std::map<std::string, std::vector<std::string>> invalid{{"duration_minutes", {"0", "31", "1.5", "text"}},
            {"distance_m", {"0.09", "500.1", "nan", "inf", "text"}}, {"game_fps_cap", {"29", "1001", "100.5", "fps"}},
            {"resolution", {"639x480", "640x479", "7681x4320", "7680x4321", "oops"}},
            {"scenario", {"", "   ", "a\nb", std::string(257, 'x')}}, {"map_name", {"a\nb", std::string(65, 'x')}},
            {"weapon", {"a\tb", std::string(65, 'x')}}, {"target", {"other"}}, {"msaa", {"16x"}}, {"fsr_profile", {"other"}}};
        for (const auto &[key, values] : invalid) for (const auto &value : values) {
            auto broken = draft; broken[key] = value;
            QVERIFY_EXCEPTION_THROWN((void)dt::BenchmarkCoordinator::configuration(frame(broken)), std::exception);
        }
        for (const auto &duration : {"1", "30"}) for (const auto &distance : {"", "0.1", "500"}) {
            auto valid = draft; valid["duration_minutes"] = duration; valid["distance_m"] = distance;
            QVERIFY(dt::BenchmarkCoordinator::configuration(frame(valid)).durationSeconds > 0);
        }
        auto unicode = draft; unicode["target"] = " CT Head "; unicode["msaa"] = " 4x ";
        unicode["resolution"] = "\u3000１９２０\u00a0x\u00a0１０８０\u3000";
        QVERIFY(dt::BenchmarkCoordinator::configuration(frame(unicode)).arguments.contains(QStringLiteral("1920x1080")));
        unicode["duration_minutes"] = "１"; unicode["game_fps_cap"] = "１００";
        unicode["resolution"] = "１９２０x１０８０"; unicode["distance_m"] = "２_５.５";
        const auto normalized = dt::BenchmarkCoordinator::configuration(frame(unicode));
        QCOMPARE(normalized.durationSeconds, 60); QVERIFY(normalized.arguments.contains(QStringLiteral("1920x1080")));
        QVERIFY(normalized.arguments.contains(QStringLiteral("25.5")));
        auto status = statusResult(); status["paused"] = false;
        dt::BenchmarkCoordinator::validateRuntime(frame(status));
        status["paused"] = true; QVERIFY_EXCEPTION_THROWN(dt::BenchmarkCoordinator::validateRuntime(frame(status)), std::exception);
        status["paused"] = false; status["game_sensitivity"] = 1.001;
        QVERIFY_EXCEPTION_THROWN(dt::BenchmarkCoordinator::validateRuntime(frame(status)), std::exception);
    }
    void benchmarkSessionRestoreStopAndIdentityRefusal() {
        context_.runtime_root = rt::pathFromUtf8(AIME_BENCHMARK_RUNTIME);
        context_.benchmark_root = context_.data_root / "benchmarks";
        context_.logs_root = context_.data_root / "logs";
        context_.components["benchmark"] = {rt::sha256Text("fixture producer"), "unused", context_.core_exe};
        const auto id = QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
        const auto root = context_.data_root / "state/benchmarks" / id;
        dt::storage::directory(context_, root);
        dt::ChildProcessLaunch child; child.context = context_; child.executable = context_.runtime_root / "python/python.exe";
        const auto script = std::string("import logging,time;from logging.handlers import RotatingFileHandler;h=RotatingFileHandler(")
            + Json(rt::pathToUtf8(root / "process.log")).dump()
            + ",maxBytes=10485760,backupCount=4,encoding='utf-8');h.setFormatter(logging.Formatter('%(asctime)s %(levelname)s %(message)s'));"
              "l=logging.Logger('worker-fixture');l.addHandler(h);l.info('worker visible password=fixture-private');time.sleep(10)";
        child.working_directory = context_.runtime_root;
        child.arguments = {L"-I", L"-B", L"-c", QString::fromStdString(script).toStdWString()};
        child.environment = {{L"SystemRoot", QString::fromLocal8Bit(qgetenv("SystemRoot")).toStdWString()}};
        auto worker = dt::WindowsChildProcess::launch(child);
        const auto cleanupWorker = qScopeGuard([&worker] { worker.terminateOwned(0); });
        const auto identity = Json::parse(core_->identityJson());
        Json launch{{"schema", "aime.v2.worker-context.v1"}, {"session_id", id}, {"owner", "control_panel"},
            {"namespace_id", context_.namespace_id}, {"instance_id", context_.instance_id},
            {"producer_id", context_.components.at("benchmark").component_id}, {"core_identity", identity},
            {"output_dir", rt::pathToUtf8(context_.benchmark_root / id)}};
        Json record = launch; record.erase("core_identity"); record.erase("output_dir");
        record["schema"] = "aime.v2.benchmark-session.v1"; record["state"] = "warmup"; record["phase"] = "warmup";
        record["progress"] = .25; record["counts"] = Json::object(); record["timing"] = Json::object();
        record["result"] = Json::object(); record["run_dir"] = ""; record["error"] = "";
        record["core_pid"] = identity.at("core_pid"); record["core_process_creation_filetime"] = identity.at("process_creation_filetime");
        record["pid"] = worker.identity().pid; record["process_creation_filetime"] = std::to_string(worker.identity().creation_filetime);
        record["python_exe"] = rt::pathToUtf8(worker.identity().executable);
        auto authorization = record; authorization["schema"] = "aime.v2.benchmark-authorization.v1";
        dt::storage::atomicWrite(context_, root / "worker-context.json", frame(launch), "fixture");
        dt::storage::atomicWrite(context_, root / "benchmark-session.json", frame(record), "fixture");
        dt::storage::atomicWrite(context_, root / "benchmark-panel-authorization.json", frame(authorization), "fixture");
        dt::ParameterEditModel model(*runtime_); dt::ControlClient client; attach(client, model);
        {
            dt::BenchmarkCoordinator coordinator; coordinator.bind(client, context_, {});
            QTRY_VERIFY(coordinator.protectedSession() && coordinator.canStop());
            dt::MainWindow window;
            window.bindRuntime(client, context_, false, {}, {}, false);
            QTRY_VERIFY(window.findChild<dt::BenchmarkCoordinator *>()->protectedSession());
            window.runtimeState()->acceptIdentity(client.identityJson());
            QVERIFY(client.refreshStatus()); QTRY_VERIFY(window.runtimeState()->isFresh());
            auto *producer = window.findChild<QComboBox *>(QStringLiteral("logProducerFilter")); QVERIFY(producer);
            producer->setCurrentIndex(producer->findData(QStringLiteral("benchmark")));
            auto *logs = window.findChild<QListView *>(QStringLiteral("logView")); QVERIFY(logs);
            QTRY_COMPARE(logs->model()->rowCount(), 1);
            const auto visible = logs->model()->index(0, 0).data().toString();
            QVERIFY(visible.contains(QStringLiteral("worker visible")));
            QVERIFY(!visible.contains(QStringLiteral("fixture-private")));
            window.resize(1120, 860); window.show();
            window.findChild<QTabWidget *>(QStringLiteral("pageTabs"))->setCurrentWidget(
                window.findChild<QWidget *>(QStringLiteral("diagnosticsPage")));
            auto *scroll = window.findChild<QScrollArea *>(QStringLiteral("diagnosticsPage")); QVERIFY(scroll);
            scroll->ensureWidgetVisible(logs); QCoreApplication::processEvents();
            QVERIFY(window.grab().save(QCoreApplication::applicationDirPath()
                + QStringLiteral("/U8b-worker-dpr%1.png").arg(window.devicePixelRatioF())));
            auto *operation = window.findChild<QLabel *>(QStringLiteral("operationState")); QVERIFY(operation);
            QVERIFY(operation->text().contains(QStringLiteral("性能测试保护中")));
            QVERIFY(!window.findChild<QPushButton *>(QStringLiteral("stopCoreButton"))->isEnabled());
            QVERIFY(!client.sendCommand("shutdown")); QVERIFY(coordinator.stop());
            QTRY_VERIFY(rt::fs::exists(root / "benchmark-command.json"));
            const auto command = rt::detail::objectFromFile(root / "benchmark-command.json");
            QCOMPARE(command.at("process_creation_filetime").get<std::string>(), record.at("process_creation_filetime").get<std::string>());
            QCOMPARE(command.at("command").get<std::string>(), std::string("stop"));
        }
        QVERIFY(!worker.exitCode());
        client.setBenchmarkProtected(false);
        bool terminalBarrierReleased = false;
        dt::BenchmarkCoordinator reopened; reopened.bind(client, context_, {});
        QTRY_VERIFY(reopened.protectedSession() && reopened.canStop());
        record["process_creation_filetime"] = "1";
        dt::storage::atomicWrite(context_, root / "benchmark-session.json", frame(record), "fixture");
        QSignalSpy refused(&reopened, &dt::BenchmarkCoordinator::errorOccurred);
        reopened.refresh(); QTRY_VERIFY(!refused.isEmpty());
        QCOMPARE(refused.first().at(0).toString(), QStringLiteral("PROCESS_PEER_IDENTITY:13"));
        QCOMPARE(refused.first().at(1).toString(), QStringLiteral("benchmark-session"));
        QCOMPARE(refused.first().at(2).toString(), QString::fromStdString(id));
        QVERIFY(reopened.stateText().contains(QStringLiteral("下一步")));
        QVERIFY(!worker.exitCode());
        record["process_creation_filetime"] = std::to_string(worker.identity().creation_filetime);
        QSignalSpy ready(&reopened, &dt::BenchmarkCoordinator::reportReady);
        record["state"] = "complete";
        const auto run = context_.benchmark_root / id / "fixture-run";
        dt::storage::directory(context_, run); record["run_dir"] = rt::pathToUtf8(run);
        dt::storage::atomicWrite(context_, root / "benchmark-session.json", frame(record), "fixture");
        reopened.refresh(); QTRY_VERIFY(!reopened.sessionJson().isEmpty());
        QTRY_COMPARE(Json::parse(reopened.sessionJson().toStdString()).at("state").get<std::string>(), std::string("complete"));
        QVERIFY(reopened.protectedSession()); QVERIFY(!reopened.canStop());
        QCOMPARE(reopened.outputPath(), dt::storage::name(rt::checkedAbsolutePath(run)));
        QSignalSpy changed(&reopened, &dt::BenchmarkCoordinator::changed);
        reopened.refresh(); QTRY_VERIFY(!changed.isEmpty()); QCOMPARE(reopened.outputPath(), dt::storage::name(rt::checkedAbsolutePath(run)));
        QCOMPARE(ready.size(), 0);
        worker.terminateOwned(0); QTRY_VERIFY(worker.exitCode());
        reopened.refresh(); QTRY_COMPARE(ready.size(), 1);
        QVERIFY(!reopened.protectedSession());
        worker = dt::WindowsChildProcess::launch(child);
        const auto nextId = QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
        const auto nextRoot = context_.data_root / "state/benchmarks" / nextId;
        dt::storage::directory(context_, nextRoot);
        launch["session_id"] = nextId; launch["owner"] = "external";
        launch["output_dir"] = rt::pathToUtf8(context_.benchmark_root / nextId);
        record["session_id"] = nextId; record["owner"] = "external"; record["state"] = "warmup"; record["run_dir"] = "";
        record["pid"] = worker.identity().pid; record["process_creation_filetime"] = std::to_string(worker.identity().creation_filetime);
        dt::storage::atomicWrite(context_, nextRoot / "worker-context.json", frame(launch), "fixture");
        dt::storage::atomicWrite(context_, nextRoot / "benchmark-session.json", frame(record), "fixture");
        reopened.refresh(); QTRY_VERIFY(reopened.protectedSession()); QVERIFY(!reopened.canStop());
        QCOMPARE(Json::parse(reopened.sessionJson().toStdString()).at("session_id").get<std::string>(), nextId);
        QVERIFY(!client.sendCommand("shutdown"));
        worker.terminateOwned(0); QTRY_VERIFY(worker.exitCode());
        QVERIFY(!dt::WindowsChildProcess::observePeer(worker.identity()));
        // An exited worker without a terminal record still owns the protection barrier.
        const auto unfinished = record;
        refused.clear(); reopened.refresh(); QTRY_VERIFY(!refused.isEmpty()); QVERIFY(reopened.protectedSession());
        QVERIFY(QFile::remove(dt::storage::name(nextRoot / "benchmark-session.json")));
        refused.clear(); reopened.refresh(); QTRY_VERIFY(!refused.isEmpty()); QVERIFY(reopened.protectedSession());
        worker = dt::WindowsChildProcess::launch(child);
        const auto recoveredId = QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
        const auto recoveredRoot = context_.data_root / "state/benchmarks" / recoveredId;
        dt::storage::directory(context_, recoveredRoot);
        launch["session_id"] = recoveredId; launch["output_dir"] = rt::pathToUtf8(context_.benchmark_root / recoveredId);
        record["session_id"] = recoveredId; record["pid"] = worker.identity().pid;
        record["process_creation_filetime"] = std::to_string(worker.identity().creation_filetime);
        dt::storage::atomicWrite(context_, recoveredRoot / "worker-context.json", frame(launch), "fixture");
        dt::storage::atomicWrite(context_, recoveredRoot / "benchmark-session.json", frame(record), "fixture");
        refused.clear(); reopened.refresh(); QTRY_VERIFY(!refused.isEmpty()); QVERIFY(reopened.protectedSession());
        QCOMPARE(refused.last().at(2).toString(), QString::fromStdString(nextId));
        auto barrierConnection = connect(&reopened, &dt::BenchmarkCoordinator::changed, &reopened, [&] {
            if (!reopened.protectedSession() && !reopened.sessionJson().isEmpty()
                    && Json::parse(reopened.sessionJson().toStdString()).at("session_id") == nextId)
                terminalBarrierReleased = true;
        });
        const auto disconnectBarrier = qScopeGuard([&barrierConnection] { QObject::disconnect(barrierConnection); });
        auto terminal = unfinished; terminal["state"] = "failed";
        dt::storage::atomicWrite(context_, nextRoot / "benchmark-session.json", frame(terminal), "fixture");
        reopened.refresh(); QTRY_VERIFY(terminalBarrierReleased);
        QObject::disconnect(barrierConnection);
        reopened.refresh(); QTRY_VERIFY(reopened.protectedSession());
        QCOMPARE(Json::parse(reopened.sessionJson().toStdString()).at("session_id").get<std::string>(), recoveredId);
        QVERIFY(!reopened.canStop());
        worker.terminateOwned(0); QTRY_VERIFY(worker.exitCode());
        record["state"] = "failed";
        dt::storage::atomicWrite(context_, recoveredRoot / "benchmark-session.json", frame(record), "fixture");
        reopened.refresh(); QTRY_VERIFY(!reopened.protectedSession());
        for (int index = 0; index < 4097; ++index) {
            const auto directory = context_.data_root / "state/benchmarks" / ("scan-limit-" + std::to_string(index));
            dt::storage::directory(context_, directory);
        }
        refused.clear(); reopened.refresh(); QTRY_VERIFY(!refused.isEmpty());
        QCOMPARE(refused.last().at(0).toString(), QStringLiteral("BENCH_SESSION_SCAN_LIMIT"));
        QCOMPARE(refused.last().at(1).toString(), QStringLiteral("benchmark-session"));
    }
    void benchmarkCloseChoices_data() {
        QTest::addColumn<QString>("phase"); QTest::addColumn<QString>("choice"); QTest::addColumn<bool>("external");
        for (const auto *phase : {"warmup", "recording", "finalizing"})
            for (const auto *choice : {"cancel", "background", "end"})
                QTest::newRow(qPrintable(QString::fromLatin1(phase) + QLatin1Char('-') + QString::fromLatin1(choice)))
                    << QString::fromLatin1(phase) << QString::fromLatin1(choice) << false;
        QTest::newRow("external-cancel") << QStringLiteral("recording") << QStringLiteral("cancel") << true;
        QTest::newRow("external-background") << QStringLiteral("recording") << QStringLiteral("background") << true;
        QTest::newRow("stop-timeout") << QStringLiteral("recording") << QStringLiteral("timeout") << false;
        QTest::newRow("report-fails") << QStringLiteral("finalizing") << QStringLiteral("report-fails") << false;
        QTest::newRow("cancel-waiting") << QStringLiteral("recording") << QStringLiteral("cancel-waiting") << false;
        QTest::newRow("terminal-worker-timeout") << QStringLiteral("complete") << QStringLiteral("terminal-timeout") << false;
        QTest::newRow("lease-timeout") << QStringLiteral("complete") << QStringLiteral("lease-timeout") << false;
    }
    void benchmarkCloseChoices() {
        QFETCH(QString, phase); QFETCH(QString, choice); QFETCH(bool, external);
        aimer::TrackingConfig config; saved(config, config.defaultValues(), preferences_);
        const auto old = dt::SettingsStore(context_, config).inspect().current; QVERIFY(old);
        context_.runtime_root = rt::pathFromUtf8(AIME_BENCHMARK_RUNTIME);
        context_.benchmark_root = context_.data_root / "benchmarks"; context_.logs_root = context_.data_root / "logs";
        context_.components["benchmark"] = {rt::sha256Text("fixture producer"), "unused", context_.core_exe};
        dt::ChildProcessLaunch child; child.context = context_; child.executable = context_.runtime_root / "python/python.exe";
        child.working_directory = context_.runtime_root; child.arguments = {L"-I", L"-B", L"-c", L"import time;time.sleep(30)"};
        child.environment = {{L"SystemRoot", QString::fromLocal8Bit(qgetenv("SystemRoot")).toStdWString()}};
        auto worker = dt::WindowsChildProcess::launch(child);
        const auto cleanupWorker = qScopeGuard([&worker] { worker.terminateOwned(0); });
        const auto id = QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
        const auto root = context_.data_root / "state/benchmarks" / id; dt::storage::directory(context_, root);
        const auto identity = Json::parse(core_->identityJson());
        Json launch = {{"schema", "aime.v2.worker-context.v1"}, {"session_id", id}, {"owner", external ? "external" : "control_panel"},
            {"namespace_id", context_.namespace_id}, {"instance_id", context_.instance_id},
            {"producer_id", context_.components.at("benchmark").component_id}, {"core_identity", identity},
            {"output_dir", rt::pathToUtf8(context_.benchmark_root / id)}};
        Json record = launch; record.erase("core_identity"); record.erase("output_dir");
        record["schema"] = "aime.v2.benchmark-session.v1"; record["state"] = phase.toStdString(); record["phase"] = phase.toStdString();
        record["progress"] = .25; record["counts"] = Json::object(); record["timing"] = Json::object();
        record["result"] = Json::object(); record["run_dir"] = ""; record["error"] = "";
        record["core_pid"] = identity.at("core_pid"); record["core_process_creation_filetime"] = identity.at("process_creation_filetime");
        record["pid"] = worker.identity().pid; record["process_creation_filetime"] = std::to_string(worker.identity().creation_filetime);
        record["python_exe"] = rt::pathToUtf8(worker.identity().executable);
        auto authorization = record; authorization["schema"] = "aime.v2.benchmark-authorization.v1";
        dt::storage::atomicWrite(context_, root / "worker-context.json", frame(launch), "fixture");
        dt::storage::atomicWrite(context_, root / "benchmark-session.json", frame(record), "fixture");
        if (!external) dt::storage::atomicWrite(context_, root / "benchmark-panel-authorization.json", frame(authorization), "fixture");
        locked_ = true;
        dt::MainWindow window; dt::ControlClient client; window.show(); window.bindRuntime(client, context_, false, {}, {}, false);
        QVERIFY(client.attach(context_)); QTRY_VERIFY(client.canWrite()); QVERIFY(client.refreshParameters());
        auto *coordinator = window.findChild<dt::BenchmarkCoordinator *>(); QVERIFY(coordinator);
        QTRY_VERIFY(coordinator->protectedSession() && !coordinator->sessionJson().isEmpty());
        window.findChild<QTabWidget *>(QStringLiteral("pageTabs"))->setCurrentIndex(4);
        auto *sessionView = window.findChild<QGroupBox *>(QStringLiteral("benchmarkSession")); QVERIFY(sessionView);
        auto *configurationView = window.findChild<QGroupBox *>(QStringLiteral("benchmarkConfiguration")); QVERIFY(configurationView);
        QTRY_VERIFY(sessionView->y() < configurationView->y());
        QVERIFY(!sessionView->findChild<QProgressBar *>()->isHidden());
        QTRY_VERIFY(coordinator->canStop() == (!external && phase != QStringLiteral("complete")));
        auto *protection = window.findChild<QLabel *>(QStringLiteral("benchmarkProtection")); QVERIFY(protection);
        locked_ = false; QVERIFY(client.refreshParameters());
        QTRY_VERIFY(protection->text().contains(QStringLiteral("等待 worker 的 Core 租约确认")));
        QTRY_VERIFY(protection->text().contains(external
            ? QStringLiteral("此测试不由面板结束") : QStringLiteral("退出时需选择结束测试或明确后台继续")));
        locked_ = true; QVERIFY(client.refreshParameters());
        QTRY_VERIFY(protection->text().contains(QStringLiteral("Core 参数租约已确认")));
        QVERIFY(protection->text().contains(external
            ? QStringLiteral("此测试不由面板结束") : QStringLiteral("退出时需选择结束测试或明确后台继续")));
        QVERIFY(!window.close());
        auto *dialog = window.findChild<QMessageBox *>(QStringLiteral("benchmarkCloseDialog")); QVERIFY(dialog);
        QTRY_VERIFY(dialog->isVisible());
        QCOMPARE(dialog->defaultButton()->objectName(), QStringLiteral("cancelBenchmarkCloseButton"));
        QCOMPARE(dialog->escapeButton()->objectName(), QStringLiteral("cancelBenchmarkCloseButton"));
        QVERIFY(dialog->informativeText().contains(QStringLiteral("测试与 Core 继续运行")));
        QVERIFY(dialog->informativeText().contains(QStringLiteral("重新打开同一实例")));
        QVERIFY(!dialog->informativeText().contains(QStringLiteral("worker")));
        QCOMPARE(dialog->findChild<QPushButton *>(QStringLiteral("endBenchmarkBeforeCloseButton"))->isEnabled(), !external);
        QVERIFY(dialog->grab().save(QCoreApplication::applicationDirPath()
            + QStringLiteral("/L2b3-benchmark-close-%1-%2-%3-dpr%4.png").arg(phase, choice, external ? QStringLiteral("external") : QStringLiteral("panel")).arg(dialog->devicePixelRatioF())));
        if (choice == QStringLiteral("cancel")) {
            QTest::keyClick(dialog, Qt::Key_Return);
            QTRY_VERIFY(!window.findChild<QMessageBox *>(QStringLiteral("benchmarkCloseDialog")));
            QVERIFY(window.isVisible()); QVERIFY(!worker.exitCode());
            QVERIFY(!rt::fs::exists(root / "benchmark-command.json"));
            QVERIFY(!window.close());
            dialog = window.findChild<QMessageBox *>(QStringLiteral("benchmarkCloseDialog")); QVERIFY(dialog);
            QTRY_VERIFY(dialog->isVisible());
            QTest::keyClick(dialog, Qt::Key_Escape); QTRY_VERIFY(!window.findChild<QMessageBox *>(QStringLiteral("benchmarkCloseDialog")));
            QVERIFY(window.isVisible()); QVERIFY(!worker.exitCode()); QVERIFY(!rt::fs::exists(root / "benchmark-command.json"));
        } else if (choice == QStringLiteral("background")) {
            auto *button = dialog->findChild<QPushButton *>(QStringLiteral("backgroundBenchmarkCloseButton")); QTRY_VERIFY(button->isEnabled());
            button->click(); QTRY_VERIFY(!window.isVisible()); QVERIFY(!worker.exitCode()); QVERIFY(!rt::fs::exists(root / "benchmark-command.json"));
        } else {
            dialog->findChild<QPushButton *>(QStringLiteral("endBenchmarkBeforeCloseButton"))->click();
            if (phase != QStringLiteral("complete")) QTRY_VERIFY(rt::fs::exists(root / "benchmark-command.json"));
            else QVERIFY(!rt::fs::exists(root / "benchmark-command.json"));
            QVERIFY(window.isVisible());
            if (choice == QStringLiteral("timeout")) {
                coordinator->findChild<QTimer *>(QStringLiteral("benchmarkStopDeadline"))->start(1);
                QTRY_VERIFY(window.findChild<QLabel *>(QStringLiteral("operationState"))->text().contains(QStringLiteral("测试收尾未确认")));
                QVERIFY(window.isVisible()); QVERIFY(!worker.exitCode());
            } else if (choice == QStringLiteral("report-fails")) {
                window.findChild<dt::BenchmarkResultsView *>()->reportFailed(QStringLiteral("BENCH_FILE_READ_SIZE"));
                QVERIFY(window.isVisible());
                QVERIFY(window.findChild<QLabel *>(QStringLiteral("operationState"))->text().contains(QStringLiteral("测试收尾未确认")));
            } else if (choice == QStringLiteral("terminal-timeout") || choice == QStringLiteral("lease-timeout")) {
                if (choice == QStringLiteral("lease-timeout")) {
                    worker.terminateOwned(0); QTRY_VERIFY(worker.exitCode()); coordinator->refresh();
                    QTest::qWait(50); QVERIFY(coordinator->protectedSession());
                }
                window.findChild<QTimer *>(QStringLiteral("benchmarkCloseDeadline"))->start(1);
                QTRY_VERIFY(window.findChild<QLabel *>(QStringLiteral("operationState"))->text().contains(QStringLiteral("测试收尾未确认")));
                QVERIFY(window.isVisible()); QVERIFY(!window.close());
                QTRY_VERIFY(window.findChild<QMessageBox *>(QStringLiteral("benchmarkCloseDialog")));
                window.findChild<QPushButton *>(QStringLiteral("cancelBenchmarkCloseButton"))->click();
            } else {
                if (choice == QStringLiteral("cancel-waiting")) {
                    QTRY_VERIFY(!window.findChild<QMessageBox *>(QStringLiteral("benchmarkCloseDialog")));
                    QVERIFY(!window.close());
                    window.findChild<QPushButton *>(QStringLiteral("cancelBenchmarkCloseButton"))->click();
                    QTRY_VERIFY(!window.findChild<QMessageBox *>(QStringLiteral("benchmarkCloseDialog")));
                }
                record["state"] = "interrupted"; record["error"] = "panel stop requested during warmup";
                dt::storage::atomicWrite(context_, root / "benchmark-session.json", frame(record), "fixture");
                coordinator->refresh(); QTRY_COMPARE(Json::parse(coordinator->sessionJson().toStdString()).at("state"), Json("interrupted"));
                QVERIFY(window.isVisible()); QVERIFY(coordinator->protectedSession());
                worker.terminateOwned(0); QTRY_VERIFY(worker.exitCode()); coordinator->refresh();
                QTest::qWait(50); QVERIFY(window.isVisible()); QVERIFY(coordinator->protectedSession());
                locked_ = false; QVERIFY(client.refreshParameters());
                QTRY_VERIFY(!coordinator->protectedSession());
                if (choice == QStringLiteral("cancel-waiting")) { QTest::qWait(50); QVERIFY(window.isVisible()); }
                else QTRY_VERIFY(!window.isVisible());
            }
        }
        QCOMPARE(rt::sha256File(context_.data_root / "settings.json"), old->document_sha256);
        QVERIFY(!commands_.contains("shutdown"));
    }
    void benchmarkPreparingCloseFailure_data() {
        QTest::addColumn<QString>("choice");
        for (const auto *choice : {"cancel", "end", "background"}) QTest::newRow(choice) << QString::fromLatin1(choice);
    }
    void benchmarkPreparingCloseFailure() {
        QFETCH(QString, choice);
        aimer::TrackingConfig config; saved(config, config.defaultValues(), preferences_);
        const auto old = dt::SettingsStore(context_, config).inspect().current; QVERIFY(old);
        paused_ = false;
        dt::MainWindow window; dt::ControlClient client; window.show();
        window.bindRuntime(client, context_, false, QStringLiteral("controlled-unused-context.json"), {}, false);
        QVERIFY(client.attach(context_)); QTRY_VERIFY(client.canWrite());
        auto *coordinator = window.findChild<dt::BenchmarkCoordinator *>(); QVERIFY(coordinator);
        QTRY_VERIFY(coordinator->canStart());
        QSignalSpy errors(coordinator, &dt::BenchmarkCoordinator::errorOccurred);
        QVERIFY(coordinator->start(frame(preferences_.at("benchmark_draft"))));
        QVERIFY(coordinator->preparing()); QVERIFY(coordinator->panelOwnedSession());
        QVERIFY(!window.close());
        auto *dialog = window.findChild<QMessageBox *>(QStringLiteral("benchmarkCloseDialog")); QVERIFY(dialog);
        const auto name = choice == QStringLiteral("end") ? QStringLiteral("endBenchmarkBeforeCloseButton")
            : choice == QStringLiteral("background") ? QStringLiteral("backgroundBenchmarkCloseButton") : QStringLiteral("cancelBenchmarkCloseButton");
        auto *button = dialog->findChild<QPushButton *>(name); QVERIFY(button); QVERIFY(button->isEnabled()); button->click();
        QTRY_VERIFY(!errors.isEmpty()); QVERIFY(window.isVisible()); QVERIFY(!coordinator->preparing());
        if (choice != QStringLiteral("cancel"))
            QVERIFY(window.findChild<QLabel *>(QStringLiteral("operationState"))->text().contains(QStringLiteral("测试收尾未确认")));
        QCOMPARE(rt::sha256File(context_.data_root / "settings.json"), old->document_sha256);
        QVERIFY(!commands_.contains("shutdown"));
    }
    void benchmarkCapabilityMismatchIsRejected() {
        const auto definition = rt::detail::objectFromFile(rt::pathFromUtf8(AIME_BENCHMARK_SAMPLES));
        std::map<std::string, std::set<std::string>> streams;
        for (const auto &stream : definition.at("streams")) {
            auto &fields = streams[stream.at("stream_id").get<std::string>()];
            for (const auto &field : stream.at("fields")) fields.insert(field.get<std::string>());
        }
        auto status = streams.at("metrics");
        for (const auto *field : {"timestamp", "elapsed_sec", "version", "pid", "attached_existing", "cs2_running", "control_reachable",
                "process_alive", "process_cpu_percent", "process_ram_mb", "gpu_util_percent", "gpu_memory_mb", "resource_sample_time",
                "resource_sample_age_ms", "resource_sample_error"}) status.erase(field);
        auto trace = streams.at("tracking_trace");
        for (const auto *field : {"radial_error_px", "along_motion_lag_px", "along_motion_lag_abs_px", "radial_group", "head_size_group"}) trace.erase(field);
        trace.insert("selection_candidates");
        auto raw = streams.at("raw_input_trace"); raw.erase("raw_input_qpc_time_ms"); raw.erase("raw_input_qpc_to_steady_offset_ms");
        auto acquisition = streams.at("acquisition_trace");
        for (const auto *field : {"active_region_candidate", "detection_role", "pair_ambiguous", "pair_cost", "paired", "person_tracklet_id"}) acquisition.insert(field);
        std::set<std::string> candidates;
        for (const auto &field : streams.at("selection_candidates")) if (!trace.contains(field)) candidates.insert(field);
        Json capabilities = {{"ok", true}, {"schema", "aime.v2.benchmark-collection.v1"},
            {"fields", {{"status", status}, {"tracking_trace", trace}, {"raw_input_trace", raw},
                {"acquisition_trace", acquisition}, {"selection_candidates", candidates}}}};
        dt::BenchmarkCoordinator::validateCapabilities(frame(capabilities), frame(definition));
        auto optional = capabilities;
        for (const auto *field : {"output_permission_revision", "key_tracking_enabled", "trigger_held", "output_allowed"})
            optional["fields"]["tracking_trace"].push_back(field);
        dt::BenchmarkCoordinator::validateCapabilities(frame(optional), frame(definition));
        auto futureOptional = optional; futureOptional["fields"]["tracking_trace"].push_back("future_unregistered");
        QVERIFY_EXCEPTION_THROWN(dt::BenchmarkCoordinator::validateCapabilities(frame(futureOptional), frame(definition)), std::exception);
        for (const auto &[stream, fields] : capabilities.at("fields").items()) {
            auto missing = capabilities; missing["fields"][stream] = Json::array();
            QVERIFY_EXCEPTION_THROWN(dt::BenchmarkCoordinator::validateCapabilities(frame(missing), frame(definition)), std::exception);
            auto duplicate = capabilities; duplicate["fields"][stream].push_back(duplicate["fields"][stream].at(0));
            QVERIFY_EXCEPTION_THROWN(dt::BenchmarkCoordinator::validateCapabilities(frame(duplicate), frame(definition)), std::exception);
        }
        auto future = capabilities; future["fields"]["tracking_trace"].push_back("future_unregistered");
        QVERIFY_EXCEPTION_THROWN(dt::BenchmarkCoordinator::validateCapabilities(frame(future), frame(definition)), std::exception);
        auto wrong = capabilities; wrong["schema"] = "future";
        QVERIFY_EXCEPTION_THROWN(dt::BenchmarkCoordinator::validateCapabilities(frame(wrong), frame(definition)), std::exception);
    }
    void externalRevision_data() {
        QTest::addColumn<QString>("scenario");
        QTest::newRow("CAS conflict") << QStringLiteral("external-before-cas");
        QTest::newRow("after ack") << QStringLiteral("external-after-cas");
        QTest::newRow("uncertain and external") << QStringLiteral("lost-ack-external");
        QTest::newRow("hash mismatch") << QStringLiteral("bad-ack");
    }
    void externalRevision() {
        QFETCH(QString, scenario); scenario_ = scenario;
        aimer::TrackingConfig config; dt::ParameterEditModel model(config); dt::ControlClient client;
        client.setTimeouts(std::chrono::milliseconds(100), std::chrono::milliseconds(150)); attach(client, model);
        dt::ProfileCoordinator operation(model, config); operation.bind(client, context_); QTRY_VERIFY(operation.isLoaded());
        QSignalSpy uncertain(&client, &dt::ControlClient::commandUncertain);
        QSignalSpy acknowledgements(&client, &dt::ControlClient::commandAck);
        QSignalSpy errors(&operation, &dt::ProfileCoordinator::errorOccurred);
        const auto diagnostic = qScopeGuard([&] {
            if (operation.state() != dt::ProfileCoordinator::State::Conflict)
                qWarning() << "CAS failure evidence" << scenario << "state" << operation.state()
                    << "ack" << acknowledgements.size() << "uncertain" << uncertain.size()
                    << "error" << (errors.isEmpty() ? QString{} : errors.last().at(0).toString());
        });
        QVERIFY(model.setDraftValue("motion.ocm_history_capacity", std::int64_t{10})); QVERIFY(operation.applyDraft());
        QTRY_COMPARE(operation.state(), dt::ProfileCoordinator::State::Conflict);
        QVERIFY(!dt::SettingsStore(context_, config).inspect().current);
        QCOMPARE(commands_.count("apply_tracking_parameters"), 1); QVERIFY(!operation.canResume());
    }
    void holdAndVoicePreferences_data() {
        QTest::addColumn<QString>("scenario"); QTest::addColumn<bool>("success");
        QTest::newRow("confirmed") << QString{} << true;
        QTest::newRow("lost trigger ack") << QStringLiteral("trigger-lost-ack") << true;
        QTest::newRow("lost guard ack") << QStringLiteral("guard-lost-ack") << true;
        QTest::newRow("lost release ack") << QStringLiteral("release-lost-ack") << true;
        QTest::newRow("rejected trigger") << QStringLiteral("trigger-reject") << false;
        QTest::newRow("mismatched trigger") << QStringLiteral("trigger-mismatch") << false;
    }
    void holdAndVoicePreferences() {
        QFETCH(QString, scenario); QFETCH(bool, success); scenario_ = scenario;
        aimer::TrackingConfig config;
        dt::ParameterEditModel model(config); dt::ControlClient client;
        client.setTimeouts(std::chrono::milliseconds(100), std::chrono::milliseconds(150)); attach(client, model);
        dt::ProfileCoordinator operation(model, config); operation.bind(client, context_); QTRY_VERIFY(operation.isLoaded());
        auto desired = preferences_;
        desired["key_tracking_enabled"] = true; desired["hotkey_tracking_trigger"] = "Ctrl+Mouse4";
        desired["hotkey_voice_enabled"] = true;
        QVERIFY(operation.applyPreferences(frame(desired)));
        QTRY_COMPARE(operation.state(), success ? dt::ProfileCoordinator::State::Idle : dt::ProfileCoordinator::State::Conflict);
        const auto saved = dt::SettingsStore(context_, config).inspect().current;
        if (success) {
            QVERIFY(saved); QCOMPARE(Json::parse(saved->settings.values_json), desired);
            QCOMPARE(preferences_, desired);
            QCOMPARE(commands_.count("configure_key_tracking"), 1);
            QVERIFY(paused_);
            QCOMPARE(commands_.count("set_hotkey_voice_enabled"), 2);
            QVERIFY(!configuration_applying_);
        } else {
            QVERIFY(!saved);
            QVERIFY(!operation.canResume());
            QVERIFY(configuration_applying_);
            QCOMPARE(preferences_, Json::parse(dt::SettingsStore::defaultValues()));
        }
    }
    void preferencesGuardDoesNotChangeActivePauseChoice() {
        aimer::TrackingConfig config; dt::ParameterEditModel model(config); dt::ControlClient client;
        paused_ = false; attach(client, model);
        dt::ProfileCoordinator operation(model, config); operation.bind(client, context_); QTRY_VERIFY(operation.isLoaded());
        auto desired = preferences_; desired["tracking_strength"] = 1.25;
        QVERIFY(operation.applyPreferences(frame(desired)));
        QTRY_COMPARE(operation.state(), dt::ProfileCoordinator::State::Idle);
        QVERIFY(!paused_); QVERIFY(!configuration_applying_);
        QVERIFY(commands_.indexOf("set_configuration_applying") < commands_.indexOf("apply_tracking_parameters"));
        QCOMPARE(commands_.count("set_configuration_applying"), 2);
    }
    void holdPreferencesRejectNoneAndSharedMainKey() {
        aimer::TrackingConfig config; dt::ParameterEditModel model(config); dt::ControlClient client; attach(client, model);
        dt::ProfileCoordinator operation(model, config); operation.bind(client, context_); QTRY_VERIFY(operation.isLoaded());
        auto desired = preferences_; desired["key_tracking_enabled"] = true;
        QVERIFY(!operation.applyPreferences(frame(desired)));
        desired["hotkey_tracking_trigger"] = "Ctrl+F9"; desired["hotkey_pause"] = "F9";
        QVERIFY(!operation.applyPreferences(frame(desired)));
        QCOMPARE(commands_.count("configure_key_tracking"), 0);
        QVERIFY(!dt::SettingsStore(context_, config).inspect().current);
    }
    void timeoutReconcilesWithoutResend() {
        scenario_ = "lost-ack";
        aimer::TrackingConfig config; dt::ParameterEditModel model(config); dt::ControlClient client;
        client.setTimeouts(std::chrono::milliseconds(100), std::chrono::milliseconds(150)); attach(client, model);
        dt::ProfileCoordinator operation(model, config); operation.bind(client, context_); QTRY_VERIFY(operation.isLoaded());
        QVERIFY(model.setDraftValue("motion.ocm_history_capacity", std::int64_t{10})); QVERIFY(operation.applyDraft());
        QTRY_COMPARE(operation.state(), dt::ProfileCoordinator::State::Idle);
        QCOMPARE(commands_.count("apply_tracking_parameters"), 1);
        QVERIFY(dt::SettingsStore(context_, config).inspect().current);
    }
    void singleParameterTransaction_data() {
        QTest::addColumn<QString>("scenario"); QTest::addColumn<bool>("success");
        QTest::newRow("confirmed") << QString{} << true;
        QTest::newRow("lost ack") << QStringLiteral("lost-ack") << true;
        QTest::newRow("CAS revision changed") << QStringLiteral("external-before-cas") << false;
        QTest::newRow("after ack") << QStringLiteral("external-after-cas") << false;
        QTest::newRow("uncertain revision changed") << QStringLiteral("lost-ack-external") << false;
        QTest::newRow("hash mismatch") << QStringLiteral("bad-ack") << false;
    }
    void singleParameterTransaction() {
        QFETCH(QString, scenario); QFETCH(bool, success); scenario_ = scenario;
        auto original = runtime_->snapshot()->values(); original["motion.ocm_history_capacity"] = std::int64_t{10};
        QVERIFY(runtime_->replaceAll(original, runtime_->snapshot()->revision()).ok());
        aimer::TrackingConfig config; dt::ParameterEditModel model(config); dt::ControlClient client;
        client.setTimeouts(std::chrono::milliseconds(100), std::chrono::milliseconds(150)); attach(client, model);
        dt::ProfileCoordinator operation(model, config); operation.bind(client, context_); QTRY_VERIFY(operation.isLoaded());
        QVERIFY(operation.applySingleParameter("selection.body_first_head_fallback_enabled", true));
        QCOMPARE(operation.state(), dt::ProfileCoordinator::State::Refreshing);
        QVERIFY(!operation.applySingleParameter("selection.body_first_head_fallback_enabled", false));
        QTRY_COMPARE(operation.state(), success ? dt::ProfileCoordinator::State::Idle : dt::ProfileCoordinator::State::Conflict);
        QCOMPARE(commands_.count("apply_tracking_parameters"), 1);
        const auto committed = dt::SettingsStore(context_, config).inspect().current;
        QCOMPARE(committed.has_value(), success);
        if (success) {
            original["selection.body_first_head_fallback_enabled"] = true;
            QVERIFY(runtime_->snapshot()->values() == original); QVERIFY(*model.currentValues() == original);
            QCOMPARE(model.dirtyCount(), 0);
        }
    }
    void axisSwitchesConfirmAllCombinationsAndShareAdvancedDraft() {
        dt::MainWindow window; dt::ControlClient client; window.bindRuntime(client, context_); window.show();
        window.findChild<QTabWidget *>(QStringLiteral("pageTabs"))->setCurrentWidget(window.findChild<QWidget *>(QStringLiteral("otherFeaturesPage")));
        auto *x = window.findChild<QCheckBox *>(QStringLiteral("axisXEnabled")); QVERIFY(x);
        auto *y = window.findChild<QCheckBox *>(QStringLiteral("axisYEnabled")); QVERIFY(y);
        auto *operation = window.findChild<dt::ProfileCoordinator *>(); QVERIFY(operation);
        QTRY_VERIFY(x->isEnabled() && y->isEnabled()); QVERIFY(x->isChecked() && y->isChecked());
        auto expected = runtime_->snapshot()->values();
        for (const auto *axis : {"X", "Y", "X", "Y"}) {
            auto *check = axis[0] == 'X' ? x : y;
            const auto name = axis[0] == 'X' ? "control.x_enabled" : "control.y_enabled";
            const bool old = check->isChecked();
            const auto count = commands_.count("apply_tracking_parameters");
            auto *page = window.findChild<QScrollArea *>(QStringLiteral("otherFeaturesPage"));
            page->ensureWidgetVisible(check); QCoreApplication::processEvents();
            check->setFocus(); QTest::keyClick(check, Qt::Key_Space);
            QVERIFY(!x->isEnabled() && !y->isEnabled()); QCOMPARE(check->isChecked(), old);
            check->click(); QCOMPARE(commands_.count("apply_tracking_parameters"), count);
            QTRY_COMPARE(operation->state(), dt::ProfileCoordinator::State::Idle);
            QTRY_VERIFY(x->isEnabled() && y->isEnabled());
            QCOMPARE(commands_.count("apply_tracking_parameters"), count + 1);
            expected[name] = !old;
            QCOMPARE(runtime_->snapshot()->values(), expected);
            QCOMPARE(*window.parameterEditModel()->currentValues(), expected);
            QCOMPARE(check->isChecked(), !old);
            const auto savedState = dt::SettingsStore(context_, *runtime_).inspect().current; QVERIFY(savedState);
            QCOMPARE(dt::ProfileService(context_, *runtime_).load(savedState->settings.profile).parameters, expected);
            QVERIFY(QTest::qWaitForWindowExposed(&window));
            const auto expectedDpr = qEnvironmentVariable("AIME_EXPECT_DPR");
            if (!expectedDpr.isEmpty()) QCOMPARE(window.devicePixelRatioF(), expectedDpr.toDouble());
            QVERIFY(window.grab().save(QCoreApplication::applicationDirPath()
                + QStringLiteral("/U7a-axis-%1-%2-dpr%3.png").arg(x->isChecked()).arg(y->isChecked()).arg(window.devicePixelRatioF())));
        }
        auto *model = window.parameterEditModel();
        QVERIFY(model->setDraftValue("control.x_enabled", false));
        QVERIFY(x->isChecked()); QVERIFY(!x->isEnabled() && !y->isEnabled());
        QVERIFY(operation->applyDraft()); QTRY_COMPARE(operation->state(), dt::ProfileCoordinator::State::Idle);
        QTRY_VERIFY(x->isEnabled() && y->isEnabled()); QVERIFY(!x->isChecked() && y->isChecked());
    }
    void axisSwitchesProtectCandidatesEditorsLocksAndDisconnect() {
        dt::MainWindow window; dt::ControlClient client; window.bindRuntime(client, context_);
        auto *x = window.findChild<QCheckBox *>(QStringLiteral("axisXEnabled")); QVERIFY(x);
        auto *y = window.findChild<QCheckBox *>(QStringLiteral("axisYEnabled")); QVERIFY(y);
        QTRY_VERIFY(x->isEnabled() && y->isEnabled());
        const auto count = commands_.count("apply_tracking_parameters");
        auto *model = window.parameterEditModel();
        QVERIFY(model->beginEditing("control.x_tracking_ratio")); QVERIFY(!x->isEnabled() && !y->isEnabled());
        x->click(); QCOMPARE(commands_.count("apply_tracking_parameters"), count);
        model->endEditing("control.x_tracking_ratio"); QTRY_VERIFY(x->isEnabled() && y->isEnabled());
        window.findChild<QSpinBox *>(QStringLiteral("bodyHeightPercent"))->setValue(30);
        QVERIFY(!x->isEnabled() && !y->isEnabled());
        window.findChild<QPushButton *>(QStringLiteral("discardBodyHeightButton"))->click();
        QTRY_VERIFY(x->isEnabled() && y->isEnabled());
        client.setBenchmarkProtected(true); QTRY_VERIFY(!x->isEnabled() && !y->isEnabled());
        client.setBenchmarkProtected(false); QTRY_VERIFY(x->isEnabled() && y->isEnabled());
        locked_ = true; QVERIFY(client.refreshParameters()); QTRY_VERIFY(!x->isEnabled() && !y->isEnabled());
        locked_ = false; QVERIFY(client.refreshParameters()); QTRY_VERIFY(x->isEnabled() && y->isEnabled());
        client.disconnectCore(); client.operationFailed(QStringLiteral("CONTROL_DISCONNECTED"));
        QVERIFY(!x->isEnabled() && !y->isEnabled());
        QCOMPARE(x->checkState(), Qt::PartiallyChecked); QCOMPARE(y->checkState(), Qt::PartiallyChecked);
        QCOMPARE(commands_.count("apply_tracking_parameters"), count);
    }
    void axisConfigurationSaveFailureRetryAndReload_data() {
        QTest::addColumn<bool>("ratio");
        QTest::newRow("switch") << false; QTest::newRow("ratio") << true;
    }
    void axisConfigurationSaveFailureRetryAndReload() {
        QFETCH(bool, ratio);
        dt::MainWindow window; dt::ControlClient client; window.bindRuntime(client, context_);
        auto *x = window.findChild<QCheckBox *>(QStringLiteral("axisXEnabled")); QVERIFY(x);
        auto *operation = window.findChild<dt::ProfileCoordinator *>(); QVERIFY(operation);
        QTRY_VERIFY(x->isEnabled());
        const auto blockedPointer = context_.data_root / "settings.json";
        auto injected = std::make_shared<bool>(false);
        connect(operation, &dt::ProfileCoordinator::changed, &window, [operation, blockedPointer, injected] {
            if (!*injected && operation->state() == dt::ProfileCoordinator::State::Saving) {
                *injected = true; QVERIFY(rt::fs::create_directory(blockedPointer));
            }
        });
        if (ratio) {
            auto *editor = window.findChild<QLineEdit *>(QStringLiteral("axisXRatioEditor"));
            editor->setText(QStringLiteral("0.7")); editor->setProperty("draftDirty", true);
            QVERIFY(QMetaObject::invokeMethod(editor, "textEdited", Qt::DirectConnection, Q_ARG(QString, editor->text())));
            window.findChild<QPushButton *>(QStringLiteral("axisXApplyButton"))->click();
        } else x->click();
        QTRY_COMPARE(operation->state(), dt::ProfileCoordinator::State::AppliedUnsaved);
        QCOMPARE(x->isChecked(), ratio); QVERIFY(!x->isEnabled());
        QVERIFY(window.findChild<QLabel *>(QStringLiteral("axisControlFeedback"))->text().contains(QStringLiteral("保存失败")));
        auto *retry = window.findChild<QPushButton *>(QStringLiteral("retryAxisSaveButton")); QVERIFY(retry->isEnabled());
        QVERIFY(rt::fs::remove(blockedPointer)); retry->click();
        QTRY_COMPARE(operation->state(), dt::ProfileCoordinator::State::Idle);
        QCOMPARE(commands_.count("apply_tracking_parameters"), 1);
        dt::MainWindow reopened; dt::ControlClient next; reopened.bindRuntime(next, context_);
        auto *restored = reopened.findChild<QCheckBox *>(QStringLiteral("axisXEnabled"));
        QTRY_VERIFY(restored->isEnabled()); QCOMPARE(restored->isChecked(), ratio);
        if (ratio) QCOMPARE(reopened.findChild<QLineEdit *>(QStringLiteral("axisXRatioEditor"))->text().toDouble(), 0.7);
        QVERIFY(reopened.findChild<QCheckBox *>(QStringLiteral("axisYEnabled"))->isChecked());
        QCOMPARE(commands_.count("apply_tracking_parameters"), 1);
    }
    void axisRatioInputsUsePreciseConfirmedValuesAndSingleTransactions_data() {
        QTest::addColumn<QString>("axis"); QTest::addColumn<QString>("text");
        for (const auto *axis : {"X", "Y"})
            for (const auto *text : {"0.5", "1.5", "0.61234567890123457"})
                QTest::newRow((QString::fromLatin1(axis) + QLatin1Char('-') + QString::fromLatin1(text)).toUtf8().constData())
                    << QString::fromLatin1(axis) << QString::fromLatin1(text);
    }
    void axisRatioInputsUsePreciseConfirmedValuesAndSingleTransactions() {
        QFETCH(QString, axis); QFETCH(QString, text);
        auto expected = runtime_->snapshot()->values();
        expected["control.x_tracking_ratio"] = 0.7123456789012345;
        QVERIFY(runtime_->replaceAll(expected, runtime_->snapshot()->revision()).ok());
        dt::MainWindow window; dt::ControlClient client; window.bindRuntime(client, context_); window.show();
        window.findChild<QTabWidget *>(QStringLiteral("pageTabs"))->setCurrentWidget(window.findChild<QWidget *>(QStringLiteral("otherFeaturesPage")));
        const auto prefix = QStringLiteral("axis") + axis;
        const auto name = "control." + axis.toLower().toStdString() + "_tracking_ratio";
        auto *editor = window.findChild<QLineEdit *>(prefix + QStringLiteral("RatioEditor")); QVERIFY(editor);
        auto *apply = window.findChild<QPushButton *>(prefix + QStringLiteral("ApplyButton")); QVERIFY(apply);
        auto *operation = window.findChild<dt::ProfileCoordinator *>(); QVERIFY(operation);
        QTRY_VERIFY(editor->isEnabled());
        QCOMPARE(window.findChild<QLineEdit *>(QStringLiteral("axisXRatioEditor"))->text().toDouble(), 0.7123456789012345);
        editor->setFocus(); editor->selectAll(); QTest::keyClicks(editor, text);
        QVERIFY(editor->property("draftDirty").toBool()); QVERIFY(apply->isEnabled());
        QCOMPARE(runtime_->snapshot()->values(), expected); QVERIFY(!window.parameterEditModel()->hasDraft());
        QVERIFY(!window.findChild<QCheckBox *>(QStringLiteral("axisXEnabled"))->isEnabled());
        apply->setFocus(); QTest::keyClick(apply, Qt::Key_Space); QVERIFY(!apply->isEnabled());
        QTRY_COMPARE(operation->state(), dt::ProfileCoordinator::State::Idle);
        expected[name] = text.toDouble();
        QCOMPARE(runtime_->snapshot()->values(), expected); QCOMPARE(*window.parameterEditModel()->currentValues(), expected);
        QVERIFY(!editor->property("draftDirty").toBool()); QCOMPARE(editor->text().toDouble(), text.toDouble());
        const auto savedState = dt::SettingsStore(context_, *runtime_).inspect().current; QVERIFY(savedState);
        QCOMPARE(dt::ProfileService(context_, *runtime_).load(savedState->settings.profile).parameters, expected);
        QCOMPARE(commands_.count("apply_tracking_parameters"), 1);
        auto *page = window.findChild<QScrollArea *>(QStringLiteral("otherFeaturesPage"));
        page->ensureWidgetVisible(editor); QCoreApplication::processEvents();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        const auto expectedDpr = qEnvironmentVariable("AIME_EXPECT_DPR");
        if (!expectedDpr.isEmpty()) QCOMPARE(window.devicePixelRatioF(), expectedDpr.toDouble());
        QVERIFY(window.grab().save(QCoreApplication::applicationDirPath()
            + QStringLiteral("/U7b-ratio-%1-%2-dpr%3.png").arg(axis, text).arg(window.devicePixelRatioF())));
    }
    void axisRatioSelectionAndCursorSurviveRefreshAndExplicitRestore() {
        dt::MainWindow window; dt::ControlClient client; window.bindRuntime(client, context_); window.show();
        window.findChild<QTabWidget *>(QStringLiteral("pageTabs"))->setCurrentWidget(window.findChild<QWidget *>(QStringLiteral("otherFeaturesPage")));
        auto *editor = window.findChild<QLineEdit *>(QStringLiteral("axisXRatioEditor")); QVERIFY(editor);
        QTRY_VERIFY(editor->isEnabled());
        window.findChild<QScrollArea *>(QStringLiteral("otherFeaturesPage"))->ensureWidgetVisible(editor);
        QVERIFY(QTest::qWaitForWindowExposed(&window)); editor->setFocus(); QTRY_VERIFY(editor->hasFocus());
        editor->selectAll(); const auto selected = editor->selectedText(); const auto position = editor->cursorPosition();
        QSignalSpy status(&client, &dt::ControlClient::statusReady);
        QVERIFY(client.refreshStatus()); QTRY_VERIFY(!status.isEmpty());
        QCOMPARE(editor->selectedText(), selected); QCOMPARE(editor->cursorPosition(), position);
        editor->deselect(); editor->setCursorPosition(1); status.clear();
        QVERIFY(client.refreshStatus()); QTRY_VERIFY(!status.isEmpty()); QCOMPARE(editor->cursorPosition(), 1);
        editor->selectAll(); QTest::keyClicks(editor, "0.8");
        window.findChild<QPushButton *>(QStringLiteral("axisXDiscardButton"))->click();
        QVERIFY(!editor->property("draftDirty").toBool()); QCOMPARE(editor->text().toDouble(), 1.0);
        QCOMPARE(commands_.count("apply_tracking_parameters"), 0);
    }
    void axisRatioCandidatesStayLocalAcrossInvalidInputOtherAxisAndAdvancedConflict() {
        dt::MainWindow window; dt::ControlClient client; window.bindRuntime(client, context_);
        auto *x = window.findChild<QLineEdit *>(QStringLiteral("axisXRatioEditor"));
        auto *y = window.findChild<QLineEdit *>(QStringLiteral("axisYRatioEditor"));
        QTRY_VERIFY(x->isEnabled() && y->isEnabled());
        const auto edit = [](QLineEdit *editor, const QString &text) {
            editor->setText(text); editor->setProperty("draftDirty", true);
            return QMetaObject::invokeMethod(editor, "textEdited", Qt::DirectConnection, Q_ARG(QString, text));
        };
        QVERIFY(edit(x, QStringLiteral("1e999")));
        auto *apply = window.findChild<QPushButton *>(QStringLiteral("axisXApplyButton"));
        QVERIFY(!apply->isEnabled()); QVERIFY(!x->hasAcceptableInput());
        QVERIFY(QMetaObject::invokeMethod(apply, "clicked", Qt::DirectConnection));
        QCOMPARE(commands_.count("apply_tracking_parameters"), 0);
        QVERIFY(edit(x, QStringLiteral("0.7"))); QVERIFY(edit(y, QStringLiteral("1.2")));
        apply->click(); auto *operation = window.findChild<dt::ProfileCoordinator *>();
        QTRY_COMPARE(operation->state(), dt::ProfileCoordinator::State::Idle);
        QVERIFY(!x->property("draftDirty").toBool()); QVERIFY(y->property("draftDirty").toBool());
        QCOMPARE(std::get<double>(runtime_->snapshot()->values().at("control.x_tracking_ratio")), 0.7);
        QCOMPARE(std::get<double>(runtime_->snapshot()->values().at("control.y_tracking_ratio")), 1.0);
        QCOMPARE(y->text(), QStringLiteral("1.2"));
        QVERIFY(window.parameterEditModel()->setDraftValue("control.y_tracking_ratio", 0.8));
        QVERIFY(!window.findChild<QPushButton *>(QStringLiteral("axisYApplyButton"))->isEnabled());
        QCOMPARE(y->text(), QStringLiteral("1.2"));
        window.findChild<QPushButton *>(QStringLiteral("axisYDiscardButton"))->click();
        QVERIFY(!y->property("draftDirty").toBool());
        QCOMPARE(std::get<double>(*window.parameterEditModel()->draftValue("control.y_tracking_ratio")), 0.8);
        QCOMPARE(commands_.count("apply_tracking_parameters"), 1);
    }
    void headBodyToggleSharesConfirmedParameterAndProtectsDrafts() {
        dt::MainWindow window; dt::ControlClient client; window.bindRuntime(client, context_); window.show();
        window.findChild<QTabWidget *>(QStringLiteral("pageTabs"))->setCurrentWidget(window.findChild<QWidget *>(QStringLiteral("otherFeaturesPage")));
        auto *check = window.findChild<QCheckBox *>(QStringLiteral("headBodyAdaptiveCheck")); QVERIFY(check);
        auto *operation = window.findChild<dt::ProfileCoordinator *>(); QVERIFY(operation);
        QTRY_VERIFY(check->isEnabled()); QVERIFY(!check->isChecked());
        auto expected = runtime_->snapshot()->values();
        for (bool enabled : {true, false, true}) {
            check->click(); QVERIFY(!check->isEnabled());
            QTRY_COMPARE(operation->state(), dt::ProfileCoordinator::State::Idle);
            QTRY_COMPARE(check->isChecked(), enabled); QTRY_VERIFY(check->isEnabled());
            expected["selection.body_first_head_fallback_enabled"] = enabled;
            QVERIFY(runtime_->snapshot()->values() == expected);
            QVERIFY(*window.parameterEditModel()->currentValues() == expected);
            const auto saved = dt::SettingsStore(context_, *runtime_).inspect().current; QVERIFY(saved);
            const auto profile = dt::ProfileService(context_, *runtime_).load(saved->settings.profile);
            QCOMPARE(std::get<bool>(profile.parameters.at("selection.body_first_head_fallback_enabled")), enabled);
        }
        auto *model = window.parameterEditModel();
        QVERIFY(model->setDraftValue("selection.body_first_head_fallback_enabled", false));
        QVERIFY(!check->isEnabled()); QVERIFY(check->isChecked());
        QVERIFY(operation->applyDraft()); QTRY_COMPARE(operation->state(), dt::ProfileCoordinator::State::Idle);
        QTRY_VERIFY(check->isEnabled()); QVERIFY(!check->isChecked());
        const auto before = commands_.count("apply_tracking_parameters");
        auto *height = window.findChild<QSpinBox *>(QStringLiteral("bodyHeightPercent")); height->setValue(30);
        QVERIFY(!check->isEnabled()); check->click(); QCOMPARE(commands_.count("apply_tracking_parameters"), before);
        window.findChild<QPushButton *>(QStringLiteral("discardBodyHeightButton"))->click(); QTRY_VERIFY(check->isEnabled());
        QVERIFY(model->beginEditing("motion.ocm_history_capacity")); QVERIFY(!check->isEnabled());
        model->endEditing("motion.ocm_history_capacity"); QTRY_VERIFY(check->isEnabled());
        locked_ = true; QVERIFY(client.refreshParameters()); QTRY_VERIFY(!check->isEnabled());
        locked_ = false; QVERIFY(client.refreshParameters()); QTRY_VERIFY(check->isEnabled());
        client.disconnectCore(); client.operationFailed(QStringLiteral("CONTROL_DISCONNECTED"));
        QVERIFY(!check->isEnabled()); QCOMPARE(check->checkState(), Qt::PartiallyChecked);
        window.findChild<QPushButton *>(QStringLiteral("connectCoreButton"))->click(); QTRY_VERIFY(check->isEnabled());
        QVERIFY(!check->isChecked()); QVERIFY(window.close());
    }
    void headBodyToggleSaveFailureRetryAndReload() {
        dt::MainWindow window; dt::ControlClient client; window.bindRuntime(client, context_);
        auto *check = window.findChild<QCheckBox *>(QStringLiteral("headBodyAdaptiveCheck")); QVERIFY(check);
        auto *operation = window.findChild<dt::ProfileCoordinator *>(); QVERIFY(operation);
        QTRY_VERIFY(check->isEnabled());
        const auto blockedPointer = context_.data_root / "settings.json";
        auto injected = std::make_shared<bool>(false);
        connect(operation, &dt::ProfileCoordinator::changed, &window, [operation, blockedPointer, injected] {
            if (!*injected && operation->state() == dt::ProfileCoordinator::State::Saving) {
                *injected = true; QVERIFY(rt::fs::create_directory(blockedPointer));
            }
        });
        check->click(); QTRY_COMPARE(operation->state(), dt::ProfileCoordinator::State::AppliedUnsaved);
        QVERIFY(check->isChecked()); QVERIFY(!check->isEnabled());
        QCOMPARE(commands_.count("apply_tracking_parameters"), 1);
        auto *retry = window.findChild<QPushButton *>(QStringLiteral("retryBodyHeightSaveButton")); QVERIFY(retry->isEnabled());
        QVERIFY(rt::fs::remove(blockedPointer)); retry->click();
        QTRY_COMPARE(operation->state(), dt::ProfileCoordinator::State::Idle);
        QCOMPARE(commands_.count("apply_tracking_parameters"), 1);
        dt::MainWindow reopened; dt::ControlClient next; reopened.bindRuntime(next, context_);
        auto *restored = reopened.findChild<QCheckBox *>(QStringLiteral("headBodyAdaptiveCheck"));
        QTRY_VERIFY(restored->isEnabled()); QVERIFY(restored->isChecked());
        QCOMPARE(commands_.count("apply_tracking_parameters"), 1);
    }
    void bodyHeightUserPathPreservesFineValuesAndCommitsOnlySelection() {
        auto values = runtime_->snapshot()->values();
        values["control.body_anchor_offset_ratio"] = 0.221234;
        QVERIFY(runtime_->replaceAll(values, runtime_->snapshot()->revision()).ok());
        dt::MainWindow window; dt::ControlClient client;
        window.bindRuntime(client, context_); window.show();
        window.findChild<QTabWidget *>(QStringLiteral("pageTabs"))->setCurrentWidget(window.findChild<QWidget *>(QStringLiteral("otherFeaturesPage")));
        auto *height = window.findChild<QSlider *>(QStringLiteral("bodyHeightSlider")); QVERIFY(height);
        auto *percent = window.findChild<QSpinBox *>(QStringLiteral("bodyHeightPercent")); QVERIFY(percent);
        auto *apply = window.findChild<QPushButton *>(QStringLiteral("applyBodyHeightButton")); QVERIFY(apply);
        auto *operation = window.findChild<dt::ProfileCoordinator *>(); QVERIFY(operation);
        QTRY_VERIFY2(percent->isEnabled(), qPrintable(operation->stateText() + QStringLiteral(" / ")
            + window.findChild<QLabel *>(QStringLiteral("bodyHeightFeedback"))->text()
            + QStringLiteral(" / canApply=%1 fresh=%2 connected=%3").arg(operation->canApply())
                .arg(window.runtimeState()->isFresh()).arg(window.parameterEditModel()->runtimeConnected())));
        QCOMPARE(percent->value(), 28);
        QVERIFY(!window.findChild<QLabel *>(QStringLiteral("bodyHeightCurrent")));
        QCOMPARE(std::get<double>(*window.parameterEditModel()->currentValue("control.body_anchor_offset_ratio")), 0.221234);
        QVERIFY(!apply->isEnabled()); QVERIFY(client.refreshParameters()); QTest::qWait(100);
        QVERIFY(runtime_->snapshot()->values() == values); QCOMPARE(commands_.count("apply_tracking_parameters"), 0);
        for (int selected : {10, 90, 28, 29}) {
            percent->setValue(selected); QCOMPARE(height->value(), selected); QVERIFY(apply->isEnabled());
            apply->click(); QTRY_COMPARE(operation->state(), dt::ProfileCoordinator::State::Idle);
            values["control.body_anchor_offset_ratio"] = (50 - selected) / 100.0;
            QVERIFY(runtime_->snapshot()->values() == values);
            QVERIFY(*window.parameterEditModel()->currentValues() == values);
            const auto saved = dt::SettingsStore(context_, *runtime_).inspect().current; QVERIFY(saved);
            const auto savedProfile = dt::ProfileService(context_, *runtime_).load(saved->settings.profile);
            QCOMPARE(std::get<double>(savedProfile.parameters.at("control.body_anchor_offset_ratio")), (50 - selected) / 100.0);
            QVERIFY(!apply->isEnabled());
        }
        percent->setValue(30); QVERIFY(!window.close()); QVERIFY(window.isVisible());
        QVERIFY(window.findChild<QMessageBox *>(QStringLiteral("unsavedCloseDialog")));
        window.findChild<QPushButton *>(QStringLiteral("cancelCloseButton"))->click();
        QTRY_VERIFY(!window.findChild<QMessageBox *>(QStringLiteral("unsavedCloseDialog")));
        QCOMPARE(percent->value(), 30);
        window.findChild<QPushButton *>(QStringLiteral("discardBodyHeightButton"))->click(); QCOMPARE(percent->value(), 29);
        QVERIFY(window.parameterEditModel()->setDraftValue("motion.ocm_history_capacity", std::int64_t{12}));
        QVERIFY(!percent->isEnabled()); QVERIFY(!apply->isEnabled());
        window.parameterEditModel()->discardDraft(); QTRY_VERIFY(percent->isEnabled());
        auto *text = percent->findChild<QLineEdit *>(); QVERIFY(text);
        text->setFocus(); text->selectAll(); QTest::keyClick(text, Qt::Key_Backspace);
        QVERIFY(!percent->hasAcceptableInput()); QVERIFY(!apply->isEnabled());
        window.findChild<QPushButton *>(QStringLiteral("discardBodyHeightButton"))->click();
        percent->setValue(31); client.disconnectCore(); client.operationFailed(QStringLiteral("CONTROL_DISCONNECTED"));
        QVERIFY(!percent->isEnabled()); QCOMPARE(percent->value(), 31); QVERIFY(!apply->isEnabled());
        window.findChild<QPushButton *>(QStringLiteral("connectCoreButton"))->click(); QTRY_VERIFY(percent->isEnabled());
        QCOMPARE(percent->value(), 31); apply->click(); QTRY_COMPARE(operation->state(), dt::ProfileCoordinator::State::Idle);
        QCOMPARE(std::get<double>(runtime_->snapshot()->values().at("control.body_anchor_offset_ratio")), 0.19);
        QVERIFY(window.close());
    }
    void trackingCloseDraftChoices_data() {
        QTest::addColumn<QString>("kind"); QTest::addColumn<QString>("choice");
        for (const auto *choice : {"save", "cancel", "discard"})
            QTest::newRow((QStringLiteral("complete-") + QString::fromLatin1(choice)).toUtf8().constData())
                << QStringLiteral("complete") << QString::fromLatin1(choice);
        QTest::newRow("parameter-save") << QStringLiteral("parameter") << QStringLiteral("save");
        QTest::newRow("body-save") << QStringLiteral("body") << QStringLiteral("save");
        QTest::newRow("combined-save") << QStringLiteral("combined") << QStringLiteral("save");
        QTest::newRow("combined-cancel") << QStringLiteral("combined") << QStringLiteral("cancel");
        QTest::newRow("combined-discard") << QStringLiteral("combined") << QStringLiteral("discard");
        QTest::newRow("body-conflict") << QStringLiteral("body-conflict") << QStringLiteral("blocked");
        QTest::newRow("invalid-parameter") << QStringLiteral("invalid") << QStringLiteral("blocked");
        QTest::newRow("hotkey-save") << QStringLiteral("hotkey") << QStringLiteral("save");
        QTest::newRow("all-save") << QStringLiteral("all") << QStringLiteral("save");
        QTest::newRow("all-cancel") << QStringLiteral("all") << QStringLiteral("cancel");
        QTest::newRow("all-discard") << QStringLiteral("all") << QStringLiteral("discard");
        QTest::newRow("invalid-basic") << QStringLiteral("invalid-basic") << QStringLiteral("blocked");
        QTest::newRow("duplicate-hotkey") << QStringLiteral("duplicate-hotkey") << QStringLiteral("blocked");
        QTest::newRow("protection") << QStringLiteral("locked") << QStringLiteral("blocked");
        for (const auto *choice : {"save", "cancel", "discard"})
            QTest::newRow((QStringLiteral("axes-") + QString::fromLatin1(choice)).toUtf8().constData())
                << QStringLiteral("axes") << QString::fromLatin1(choice);
        QTest::newRow("axes-conflict") << QStringLiteral("axes-conflict") << QStringLiteral("blocked");
        QTest::newRow("axes-invalid") << QStringLiteral("axes-invalid") << QStringLiteral("blocked");
    }
    void trackingCloseDraftChoices() {
        QFETCH(QString, kind); QFETCH(QString, choice);
        aimer::TrackingConfig config; saved(config, config.defaultValues(), preferences_);
        const auto old = dt::SettingsStore(context_, config).inspect().current; QVERIFY(old);
        dt::MainWindow window; dt::ControlClient client; window.show(); window.bindRuntime(client, context_);
        auto *operation = window.findChild<dt::ProfileCoordinator *>(); QVERIFY(operation);
        QTRY_VERIFY(operation->canApply());
        auto expected = runtime_->snapshot()->values();
        if (kind.startsWith(QStringLiteral("axes"))) {
            for (const auto *axis : {"X", "Y"}) {
                auto *editor = window.findChild<QLineEdit *>(QStringLiteral("axis") + QString::fromLatin1(axis) + QStringLiteral("RatioEditor"));
                const auto text = axis[0] == 'X' ? kind == QStringLiteral("axes-invalid") ? QStringLiteral("1e999") : QStringLiteral("0.7")
                    : QStringLiteral("1.2");
                editor->setText(text); editor->setProperty("draftDirty", true);
                QVERIFY(QMetaObject::invokeMethod(editor, "textEdited", Qt::DirectConnection, Q_ARG(QString, text)));
                expected["control." + QString::fromLatin1(axis).toLower().toStdString() + "_tracking_ratio"] = text.toDouble();
            }
            if (kind == QStringLiteral("axes-conflict")) QVERIFY(window.parameterEditModel()->setDraftValue("control.x_tracking_ratio", 0.8));
        }
        auto *percent = window.findChild<QSpinBox *>(QStringLiteral("bodyHeightPercent")); QVERIFY(percent);
        if (kind == QStringLiteral("body") || kind == QStringLiteral("combined") || kind == QStringLiteral("body-conflict") || kind == QStringLiteral("all")) {
            percent->setValue(35); expected["control.body_anchor_offset_ratio"] = 0.15;
        }
        if (kind == QStringLiteral("complete")) {
            QVERIFY(window.parameterEditModel()->loadSavedDraft(expected, true));
            QCOMPARE(window.parameterEditModel()->dirtyCount(), 0);
        } else if (kind != QStringLiteral("body")) {
            QVERIFY(window.parameterEditModel()->setDraftValue("motion.ocm_history_capacity", std::int64_t{12}));
            expected["motion.ocm_history_capacity"] = std::int64_t{12};
        }
        if (kind == QStringLiteral("body-conflict"))
            QVERIFY(window.parameterEditModel()->setDraftValue("control.body_anchor_offset_ratio", 0.2));
        if (kind == QStringLiteral("invalid")) window.parameterEditModel()->setInvalidText("motion.ocm_history_capacity", QStringLiteral("bad"));
        if (kind == QStringLiteral("hotkey") || kind == QStringLiteral("all") || kind == QStringLiteral("duplicate-hotkey")) {
            auto *editor = window.findChild<dt::HotkeyEditor *>(QStringLiteral("hotkey_pauseEditor")); QVERIFY(editor);
            editor->setFocus(); editor->selectAll(); QTest::keyClicks(editor, "F9");
        }
        if (kind == QStringLiteral("duplicate-hotkey")) {
            auto *editor = window.findChild<dt::HotkeyEditor *>(QStringLiteral("hotkey_resumeEditor"));
            editor->setText(QStringLiteral("F9")); editor->setProperty("draftDirty", true);
        }
        if (kind == QStringLiteral("all") || kind == QStringLiteral("invalid-basic")) {
            auto *editor = window.findChild<QLineEdit *>(QStringLiteral("gameSensitivityEditor"));
            editor->setText(kind == QStringLiteral("all") ? QStringLiteral("1.5") : QStringLiteral("bad"));
            editor->setProperty("draftDirty", true);
        }
        if (kind == QStringLiteral("locked")) { locked_ = true; QVERIFY(client.refreshParameters()); QTRY_VERIFY(window.parameterEditModel()->runtimeLocked()); }
        QVERIFY(!window.close());
        auto *dialog = window.findChild<QMessageBox *>(QStringLiteral("unsavedCloseDialog")); QVERIFY(dialog);
        auto *save = dialog->findChild<QPushButton *>(QStringLiteral("saveBeforeCloseButton")); QVERIFY(save);
        if (choice == QStringLiteral("blocked")) { QTRY_VERIFY(!save->isEnabled()); QVERIFY(!dialog->informativeText().isEmpty()); }
        else QTRY_VERIFY(save->isEnabled());
        QTRY_VERIFY(dialog->isVisible());
        QVERIFY(dialog->grab().save(QCoreApplication::applicationDirPath()
            + QStringLiteral("/L2b2-local-close-%1-%2-dpr%3.png").arg(kind, choice).arg(dialog->devicePixelRatioF())));
        if (choice == QStringLiteral("save")) {
            save->click(); QTRY_COMPARE(operation->state(), dt::ProfileCoordinator::State::Idle); QTRY_VERIFY(!window.isVisible());
            QVERIFY(runtime_->snapshot()->values() == expected);
            const auto stored = dt::SettingsStore(context_, config).inspect().current; QVERIFY(stored);
            QVERIFY(dt::ProfileService(context_, config).load(stored->settings.profile).parameters == expected);
            const auto values = Json::parse(stored->settings.values_json);
            if (kind == QStringLiteral("hotkey") || kind == QStringLiteral("all")) {
                QCOMPARE(preferences_.at("hotkey_pause"), Json("F9"));
                QCOMPARE(values.at("hotkey_pause"), Json("F9"));
            }
            if (kind == QStringLiteral("all")) {
                QCOMPARE(preferences_.at("game_sensitivity"), Json(1.5));
                QCOMPARE(values.at("game_sensitivity"), Json(1.5));
            }
            QCOMPARE(commands_.count("apply_tracking_parameters"), 1);
        } else {
            dialog->findChild<QPushButton *>(choice == QStringLiteral("discard")
                ? QStringLiteral("discardBeforeCloseButton") : QStringLiteral("cancelCloseButton"))->click();
            if (choice == QStringLiteral("discard")) QTRY_VERIFY(!window.isVisible());
            else { QTRY_VERIFY(!window.findChild<QMessageBox *>(QStringLiteral("unsavedCloseDialog"))); QVERIFY(window.isVisible()); }
            QVERIFY(runtime_->snapshot()->values() == config.defaultValues());
            QCOMPARE(rt::sha256File(context_.data_root / "settings.json"), old->document_sha256);
            QCOMPARE(commands_.count("apply_tracking_parameters"), 0);
            if (kind == QStringLiteral("complete") && choice == QStringLiteral("cancel"))
                QVERIFY(window.parameterEditModel()->hasDraft());
            if (kind.startsWith(QStringLiteral("axes")) && choice != QStringLiteral("discard"))
                QVERIFY(window.findChild<QLineEdit *>(QStringLiteral("axisYRatioEditor"))->property("draftDirty").toBool());
        }
        QVERIFY(!commands_.contains("shutdown"));
    }
    void unsavedCloseChoices_data() {
        QTest::addColumn<QString>("choice");
        for (const auto *name : {"cancel", "discard", "save", "save-fails", "save-unavailable", "revision-conflict", "disconnected", "timeout"})
            QTest::newRow(name) << QString::fromLatin1(name);
    }
    void combinedCloseSaveFailureRetriesWithoutReapplying() {
        dt::MainWindow window; dt::ControlClient client; window.show(); window.bindRuntime(client, context_);
        auto *operation = window.findChild<dt::ProfileCoordinator *>(); QVERIFY(operation);
        QTRY_VERIFY(operation->canApply());
        auto expected = runtime_->snapshot()->values();
        for (const auto *axis : {"X", "Y"}) {
            auto *editor = window.findChild<QLineEdit *>(QStringLiteral("axis") + QString::fromLatin1(axis) + QStringLiteral("RatioEditor"));
            const auto text = axis[0] == 'X' ? QStringLiteral("0.7") : QStringLiteral("1.2");
            editor->setText(text); editor->setProperty("draftDirty", true);
            QVERIFY(QMetaObject::invokeMethod(editor, "textEdited", Qt::DirectConnection, Q_ARG(QString, text)));
            expected["control." + QString::fromLatin1(axis).toLower().toStdString() + "_tracking_ratio"] = text.toDouble();
        }
        expected["motion.ocm_history_capacity"] = std::int64_t{12};
        expected["control.body_anchor_offset_ratio"] = 0.15;
        window.findChild<QSpinBox *>(QStringLiteral("bodyHeightPercent"))->setValue(35);
        QVERIFY(window.parameterEditModel()->setDraftValue("motion.ocm_history_capacity", std::int64_t{12}));
        auto *hotkey = window.findChild<dt::HotkeyEditor *>(QStringLiteral("hotkey_head_body_adaptiveEditor"));
        hotkey->setText(QStringLiteral("F9")); hotkey->setProperty("draftDirty", true);
        auto *numeric = window.findChild<QLineEdit *>(QStringLiteral("trackingStrengthEditor"));
        numeric->setText(QStringLiteral("1.5")); numeric->setProperty("draftDirty", true); numeric->setFocus();
        const auto blocked = context_.data_root / "settings.json";
        auto injected = std::make_shared<bool>(false);
        connect(operation, &dt::ProfileCoordinator::changed, &window, [operation, blocked, injected] {
            if (!*injected && operation->state() == dt::ProfileCoordinator::State::Saving) {
                *injected = true; QVERIFY(rt::fs::create_directory(blocked));
            }
        });
        QVERIFY(!window.close());
        auto *save = window.findChild<QPushButton *>(QStringLiteral("saveBeforeCloseButton")); QVERIFY(save);
        QTRY_VERIFY(save->isEnabled()); save->click();
        QTRY_COMPARE(operation->state(), dt::ProfileCoordinator::State::AppliedUnsaved);
        QVERIFY(window.isVisible()); QVERIFY(runtime_->snapshot()->values() == expected);
        QVERIFY(!window.findChild<QLineEdit *>(QStringLiteral("axisXRatioEditor"))->property("draftDirty").toBool());
        QVERIFY(!window.findChild<QLineEdit *>(QStringLiteral("axisYRatioEditor"))->property("draftDirty").toBool());
        QVERIFY(hotkey->property("draftDirty").toBool());
        QCOMPARE(preferences_.at("tracking_strength"), Json(1.5));
        QCOMPARE(preferences_.at("hotkey_head_body_adaptive"), Json("F9"));
        QVERIFY(!window.close());
        save = window.findChild<QPushButton *>(QStringLiteral("saveBeforeCloseButton")); QVERIFY(save);
        QTRY_VERIFY(save->isEnabled()); QVERIFY(rt::fs::remove(blocked)); save->click();
        QTRY_COMPARE(operation->state(), dt::ProfileCoordinator::State::Idle); QTRY_VERIFY(!window.isVisible());
        const auto stored = dt::SettingsStore(context_, *runtime_).inspect().current; QVERIFY(stored);
        QVERIFY(dt::ProfileService(context_, *runtime_).load(stored->settings.profile).parameters == expected);
        const auto values = Json::parse(stored->settings.values_json);
        QCOMPARE(values.at("tracking_strength"), Json(1.5));
        QCOMPARE(values.at("hotkey_head_body_adaptive"), Json("F9"));
        QCOMPARE(commands_.count("apply_tracking_parameters"), 1);
        QVERIFY(!commands_.contains("shutdown"));
    }
    void unsavedCloseChoices() {
        QFETCH(QString, choice);
        dt::MainWindow window; dt::ControlClient client; window.show(); window.bindRuntime(client, context_);
        auto *operation = window.findChild<dt::ProfileCoordinator *>(); QVERIFY(operation);
        auto *percent = window.findChild<QSpinBox *>(QStringLiteral("bodyHeightPercent")); QVERIFY(percent);
        QTRY_VERIFY(percent->isEnabled());
        const auto blocked = context_.data_root / "settings.json";
        auto injected = std::make_shared<bool>(false);
        connect(operation, &dt::ProfileCoordinator::changed, &window, [operation, blocked, injected] {
            if (!*injected && operation->state() == dt::ProfileCoordinator::State::Saving) {
                *injected = true; QVERIFY(rt::fs::create_directory(blocked));
            }
        });
        percent->setValue(35); window.findChild<QPushButton *>(QStringLiteral("applyBodyHeightButton"))->click();
        QTRY_COMPARE(operation->state(), dt::ProfileCoordinator::State::AppliedUnsaved);
        QVERIFY(!window.close());
        auto *dialog = window.findChild<QMessageBox *>(QStringLiteral("unsavedCloseDialog")); QVERIFY(dialog);
        QTRY_VERIFY(dialog->isVisible());
        QVERIFY(dialog->screen()->availableGeometry().contains(dialog->frameGeometry()));
        QVERIFY(dialog->grab().save(QCoreApplication::applicationDirPath()
            + QStringLiteral("/L2b1-unsaved-close-%1-dpr%2.png").arg(choice).arg(dialog->devicePixelRatioF())));
        auto *save = dialog->findChild<QPushButton *>(QStringLiteral("saveBeforeCloseButton")); QVERIFY(save);
        QCOMPARE(dialog->defaultButton()->objectName(), QStringLiteral("cancelCloseButton"));
        QCOMPARE(dialog->escapeButton()->objectName(), QStringLiteral("cancelCloseButton"));
        QVERIFY(dialog->informativeText().contains(QStringLiteral("原已保存配置保持不变")));
        QVERIFY(dialog->informativeText().contains(QStringLiteral("外部 Core 不会被停止")));
        QVERIFY(save->isEnabled());
        if (choice == QStringLiteral("cancel")) {
            QTest::keyClick(dialog, Qt::Key_Return);
            QTRY_VERIFY(!window.findChild<QMessageBox *>(QStringLiteral("unsavedCloseDialog")));
            QVERIFY(window.isVisible()); QCOMPARE(operation->state(), dt::ProfileCoordinator::State::AppliedUnsaved);
            QVERIFY(!window.close());
            dialog = window.findChild<QMessageBox *>(QStringLiteral("unsavedCloseDialog")); QVERIFY(dialog);
            QTRY_VERIFY(dialog->isVisible());
            QTest::keyClick(dialog, Qt::Key_Escape);
            QTRY_VERIFY(!window.findChild<QMessageBox *>(QStringLiteral("unsavedCloseDialog")));
            QVERIFY(window.isVisible()); QCOMPARE(operation->state(), dt::ProfileCoordinator::State::AppliedUnsaved);
        } else if (choice == QStringLiteral("discard")) {
            dialog->findChild<QPushButton *>(QStringLiteral("discardBeforeCloseButton"))->click();
            QTRY_VERIFY(!window.isVisible()); QVERIFY(rt::fs::is_directory(blocked));
        } else {
            if (choice == QStringLiteral("save")) QVERIFY(rt::fs::remove(blocked));
            if (choice == QStringLiteral("save-unavailable")) {
                client.disconnectCore(); client.operationFailed(QStringLiteral("CONTROL_DISCONNECTED"));
                QVERIFY(!operation->canRetrySave());
                QTRY_VERIFY(!save->isEnabled());
                save->click(); QVERIFY(window.isVisible()); QVERIFY(dialog->isVisible());
                dialog->findChild<QPushButton *>(QStringLiteral("cancelCloseButton"))->click();
                QTRY_VERIFY(!window.findChild<QMessageBox *>(QStringLiteral("unsavedCloseDialog")));
                QCOMPARE(operation->state(), dt::ProfileCoordinator::State::AppliedUnsaved);
                QCOMPARE(commands_.count("apply_tracking_parameters"), 1);
                QVERIFY(!commands_.contains("shutdown"));
                return;
            }
            if (choice == QStringLiteral("revision-conflict")) {
                auto values = runtime_->snapshot()->values(); values["motion.ocm_history_capacity"] = std::int64_t{12};
                QVERIFY(runtime_->replaceAll(values, runtime_->snapshot()->revision()).ok());
            }
            if (choice == QStringLiteral("timeout")) scenario_ = "close-save-timeout";
            connect(operation, &dt::ProfileCoordinator::changed, &window, [operation, taskClient = &client, choice] {
                if (operation->state() != dt::ProfileCoordinator::State::Confirming) return;
                if (choice == QStringLiteral("disconnected")) QTimer::singleShot(0, taskClient, [taskClient] {
                    taskClient->disconnectCore(); taskClient->operationFailed(QStringLiteral("CONTROL_DISCONNECTED"));
                });
                if (choice == QStringLiteral("timeout")) QTimer::singleShot(0, operation, [operation] {
                    operation->findChild<QTimer *>()->start(1);
                });
            });
            QPointer<QMessageBox> originalDialog = dialog;
            save->click();
            QTRY_VERIFY(originalDialog.isNull());
            if (choice == QStringLiteral("save")) {
                QTRY_COMPARE(operation->state(), dt::ProfileCoordinator::State::Idle); QTRY_VERIFY(!window.isVisible());
                const auto stored = dt::SettingsStore(context_, *runtime_).inspect().current; QVERIFY(stored);
                QCOMPARE(std::get<double>(dt::ProfileService(context_, *runtime_).load(stored->settings.profile).parameters.at("control.body_anchor_offset_ratio")), 0.15);
            } else {
                const auto expected = choice == QStringLiteral("save-fails") || choice == QStringLiteral("save-unavailable")
                    ? dt::ProfileCoordinator::State::AppliedUnsaved : dt::ProfileCoordinator::State::Conflict;
                QTRY_COMPARE(operation->state(), expected);
                QVERIFY(window.isVisible()); QVERIFY(rt::fs::is_directory(blocked));
                QTRY_VERIFY(window.findChild<QLabel *>(QStringLiteral("operationState"))->text().contains(QStringLiteral("关闭已取消")));
                QVERIFY(!window.close());
                QTRY_VERIFY(window.findChild<QMessageBox *>(QStringLiteral("unsavedCloseDialog")));
                window.findChild<QPushButton *>(QStringLiteral("cancelCloseButton"))->click();
            }
        }
        QCOMPARE(commands_.count("apply_tracking_parameters"), 1);
        QVERIFY(!commands_.contains("shutdown"));
        QCOMPARE(std::get<double>(runtime_->snapshot()->values().at("control.body_anchor_offset_ratio")), 0.15);
    }
    void bodyHeightSaveFailureRetryAndReopen() {
        dt::MainWindow window; dt::ControlClient client;
        window.bindRuntime(client, context_);
        auto *percent = window.findChild<QSpinBox *>(QStringLiteral("bodyHeightPercent")); QVERIFY(percent);
        auto *operation = window.findChild<dt::ProfileCoordinator *>(); QVERIFY(operation);
        QTRY_VERIFY2(percent->isEnabled(), qPrintable(operation->stateText() + QStringLiteral(" / ")
            + window.findChild<QLabel *>(QStringLiteral("bodyHeightFeedback"))->text()
            + QStringLiteral(" / canApply=%1 fresh=%2 connected=%3").arg(operation->canApply())
                .arg(window.runtimeState()->isFresh()).arg(window.parameterEditModel()->runtimeConnected())));
        const auto blockedPointer = context_.data_root / "settings.json";
        auto injected = std::make_shared<bool>(false);
        connect(operation, &dt::ProfileCoordinator::changed, &window, [operation, blockedPointer, injected] {
            if (!*injected && operation->state() == dt::ProfileCoordinator::State::Saving) {
                *injected = true;
                QVERIFY(rt::fs::create_directory(blockedPointer));
            }
        });
        percent->setValue(35);
        window.findChild<QPushButton *>(QStringLiteral("applyBodyHeightButton"))->click();
        QTRY_COMPARE(operation->state(), dt::ProfileCoordinator::State::AppliedUnsaved);
        QVERIFY(*injected); QCOMPARE(percent->value(), 35);
        QCOMPARE(std::get<double>(runtime_->snapshot()->values().at("control.body_anchor_offset_ratio")), 0.15);
        QCOMPARE(commands_.count("apply_tracking_parameters"), 1);
        auto *retry = window.findChild<QPushButton *>(QStringLiteral("retryBodyHeightSaveButton")); QVERIFY(retry);
        QVERIFY(retry->isEnabled()); QVERIFY(!retry->isHidden());
        QVERIFY(window.findChild<QLabel *>(QStringLiteral("bodyHeightFeedback"))->text().contains(QStringLiteral("保存失败")));
        QVERIFY(rt::fs::remove(blockedPointer)); retry->click();
        QTRY_COMPARE(operation->state(), dt::ProfileCoordinator::State::Idle);
        QCOMPARE(commands_.count("apply_tracking_parameters"), 1);
        const auto saved = dt::SettingsStore(context_, *runtime_).inspect().current; QVERIFY(saved);
        const auto profile = dt::ProfileService(context_, *runtime_).load(saved->settings.profile);
        QCOMPARE(std::get<double>(profile.parameters.at("control.body_anchor_offset_ratio")), 0.15);
        dt::MainWindow reopened; dt::ControlClient second;
        reopened.bindRuntime(second, context_);
        auto *restored = reopened.findChild<QSpinBox *>(QStringLiteral("bodyHeightPercent"));
        QTRY_VERIFY(restored->isEnabled()); QCOMPARE(restored->value(), 35);
        QCOMPARE(commands_.count("apply_tracking_parameters"), 1);
    }
    void singleParameterRefusesEditsAndProtection() {
        aimer::TrackingConfig config; dt::ParameterEditModel model(config); dt::ControlClient client; attach(client, model);
        dt::ProfileCoordinator operation(model, config); operation.bind(client, context_); QTRY_VERIFY(operation.isLoaded());
        QVERIFY(!operation.applySingleParameter("unknown", true));
        QVERIFY(!operation.applySingleParameter("selection.body_first_head_fallback_enabled", std::int64_t{1}));
        QVERIFY(model.setDraftValue("motion.ocm_history_capacity", std::int64_t{12}));
        QVERIFY(!operation.applySingleParameter("selection.body_first_head_fallback_enabled", true));
        model.discardDraft(); QVERIFY(model.beginEditing("motion.ocm_history_capacity"));
        QVERIFY(!operation.applySingleParameter("selection.body_first_head_fallback_enabled", true));
        model.endEditing("motion.ocm_history_capacity"); client.setBenchmarkProtected(true);
        QVERIFY(!operation.applySingleParameter("selection.body_first_head_fallback_enabled", true));
        client.setBenchmarkProtected(false); locked_ = true; QVERIFY(client.refreshParameters()); QTRY_VERIFY(model.runtimeLocked());
        QVERIFY(!operation.applySingleParameter("selection.body_first_head_fallback_enabled", true));
        locked_ = false; QVERIFY(client.refreshParameters()); QTRY_VERIFY(!model.runtimeLocked());
        QVERIFY(operation.applySingleParameter("selection.body_first_head_fallback_enabled", true));
        QVERIFY(model.setDraftValue("motion.ocm_history_capacity", std::int64_t{14}));
        QTRY_COMPARE(operation.state(), dt::ProfileCoordinator::State::Conflict);
        QCOMPARE(std::get<std::int64_t>(*model.draftValue("motion.ocm_history_capacity")), std::int64_t{14});
        QVERIFY(!commands_.contains("apply_tracking_parameters"));
    }
    void singleParameterWaitsForFreshSnapshot() {
        aimer::TrackingConfig config; dt::ParameterEditModel model(config); dt::ControlClient client; attach(client, model);
        dt::ProfileCoordinator operation(model, config); operation.bind(client, context_); QTRY_VERIFY(operation.isLoaded());
        const auto before = commands_.count("get_tracking_parameters"); scenario_ = "delayed-parameters";
        QVERIFY(client.refreshParameters()); QTRY_COMPARE(commands_.count("get_tracking_parameters"), before + 1);
        auto external = runtime_->snapshot()->values(); external["motion.ocm_history_capacity"] = std::int64_t{12};
        QVERIFY(runtime_->replaceAll(external, runtime_->snapshot()->revision()).ok());
        bool oldObserved = false;
        connect(&client, &dt::ControlClient::parametersReady, &operation, [&] {
            if (oldObserved) return;
            oldObserved = true; QCOMPARE(operation.state(), dt::ProfileCoordinator::State::Refreshing);
            QCOMPARE(commands_.count("apply_tracking_parameters"), 0);
        });
        QVERIFY(operation.applySingleParameter("selection.body_first_head_fallback_enabled", true));
        QTRY_COMPARE(operation.state(), dt::ProfileCoordinator::State::Idle); QVERIFY(oldObserved);
        external["selection.body_first_head_fallback_enabled"] = true;
        QVERIFY(runtime_->snapshot()->values() == external); QCOMPARE(commands_.count("apply_tracking_parameters"), 1);
    }
    void singleParameterRejectsInvalidSnapshot_data() {
        QTest::addColumn<QString>("scenario");
        QTest::newRow("identity") << QStringLiteral("quick-identity-change");
        QTest::newRow("profile hash") << QStringLiteral("quick-bad-hash");
    }
    void singleParameterRejectsInvalidSnapshot() {
        QFETCH(QString, scenario);
        aimer::TrackingConfig config; dt::ParameterEditModel model(config); dt::ControlClient client; attach(client, model);
        dt::ProfileCoordinator operation(model, config); operation.bind(client, context_); QTRY_VERIFY(operation.isLoaded());
        scenario_ = scenario;
        QVERIFY(operation.applySingleParameter("selection.body_first_head_fallback_enabled", true));
        QTRY_COMPARE(operation.state(), dt::ProfileCoordinator::State::Conflict);
        QVERIFY(!commands_.contains("apply_tracking_parameters")); QVERIFY(!dt::SettingsStore(context_, config).inspect().current);
    }
    void singleParameterHandlesClientDeletion() {
        aimer::TrackingConfig config; dt::ParameterEditModel model(config);
        auto client = std::make_unique<dt::ControlClient>(); attach(*client, model);
        dt::ProfileCoordinator operation(model, config); operation.bind(*client, context_); QTRY_VERIFY(operation.isLoaded());
        connect(&operation, &dt::ProfileCoordinator::changed, &operation, [&] {
            if (operation.state() == dt::ProfileCoordinator::State::Refreshing) client.reset();
        });
        QVERIFY(!operation.applySingleParameter("selection.body_first_head_fallback_enabled", true));
        QCOMPARE(operation.state(), dt::ProfileCoordinator::State::Conflict);
        QVERIFY(!commands_.contains("apply_tracking_parameters"));
    }
    void timeoutWithQueuedPauseStillReconciles() {
        scenario_ = "lost-ack";
        aimer::TrackingConfig config; dt::ParameterEditModel model(config); dt::ControlClient client;
        client.setTimeouts(std::chrono::milliseconds(100), std::chrono::milliseconds(200)); attach(client, model);
        dt::ProfileCoordinator operation(model, config); operation.bind(client, context_); QTRY_VERIFY(operation.isLoaded());
        QVERIFY(model.setDraftValue("motion.ocm_history_capacity", std::int64_t{10})); QVERIFY(operation.applyDraft());
        QTRY_COMPARE(operation.state(), dt::ProfileCoordinator::State::Applying);
        QVERIFY(client.sendCommand("pause"));
        QTRY_COMPARE(operation.state(), dt::ProfileCoordinator::State::Idle);
        QCOMPARE(commands_.count("apply_tracking_parameters"), 1);
        QVERIFY(dt::SettingsStore(context_, config).inspect().current);
    }
    void hotkeySwapRestoresWithoutIntermediateConflict() {
        aimer::TrackingConfig config;
        auto desired = preferences_; desired["hotkey_pause"] = "F9"; desired["hotkey_resume"] = "F8";
        saved(config, config.defaultValues(), desired);
        preferences_["hotkey_pause"] = "F8"; preferences_["hotkey_resume"] = "F9";
        dt::ParameterEditModel model(config); dt::ControlClient client; attach(client, model);
        dt::ProfileCoordinator operation(model, config); operation.bind(client, context_); QTRY_VERIFY(operation.isLoaded());
        QVERIFY(operation.restoreSaved()); QTRY_COMPARE(operation.state(), dt::ProfileCoordinator::State::Idle);
        QCOMPARE(preferences_, desired);
        QCOMPARE(commands_.count("set_hotkey_pause"), 0); QCOMPARE(commands_.count("set_hotkey_resume"), 0);
    }
    void retryRefusesExternalRevisionAndExplicitRestoreUsesFreshCas() {
        aimer::TrackingConfig config; auto stored = config.defaultValues(); stored["motion.ocm_history_capacity"] = std::int64_t{9};
        saved(config, stored, preferences_);
        dt::ParameterEditModel model(config); dt::ControlClient client; attach(client, model);
        auto failSave = std::make_shared<std::atomic_bool>(true);
        dt::ProfileCoordinator operation(model, config, nullptr, [failSave](std::string_view phase, QSaveFile *) {
            if (*failSave && phase == "settings_opened") throw std::runtime_error("STORE_INJECTED_WRITE");
        });
        operation.bind(client, context_); QTRY_VERIFY(operation.isLoaded());
        QVERIFY(model.setDraftValue("motion.ocm_history_capacity", std::int64_t{10})); QVERIFY(operation.applyDraft());
        QTRY_COMPARE(operation.state(), dt::ProfileCoordinator::State::AppliedUnsaved);
        auto external = runtime_->snapshot()->values(); external["motion.ocm_history_capacity"] = std::int64_t{14};
        (void)runtime_->replaceAll(external, runtime_->snapshot()->revision()); QVERIFY(client.refreshParameters());
        QTRY_COMPARE(std::get<std::int64_t>(*model.currentValue("motion.ocm_history_capacity")), std::int64_t{14});
        QVERIFY(!operation.canRetrySave()); QVERIFY(!operation.retrySave());
        QCOMPARE(commands_.count("apply_tracking_parameters"), 1);
        *failSave = false; QVERIFY(operation.restoreSaved()); QTRY_COMPARE(operation.state(), dt::ProfileCoordinator::State::Idle);
        QCOMPARE(commands_.count("apply_tracking_parameters"), 2);
        QCOMPARE(std::get<std::int64_t>(*model.currentValue("motion.ocm_history_capacity")), std::int64_t{9});
    }
    void restartRestoresConfigurationBeforeResume() {
        aimer::TrackingConfig config; auto stored = config.defaultValues(); stored["motion.ocm_history_capacity"] = std::int64_t{11};
        auto preferences = preferences_; preferences["target"] = "t_head"; preferences["game_sensitivity"] = 1.75;
        preferences["tracking_strength"] = 1.25; preferences["hotkey_pause"] = "F8"; preferences["hotkey_resume"] = "F9";
        saved(config, stored, preferences);
        dt::ParameterEditModel model(config); dt::ControlClient client; attach(client, model);
        dt::ProfileCoordinator operation(model, config); operation.bind(client, context_); QTRY_VERIFY(operation.isLoaded());
        QSignalSpy completed(&operation, &dt::ProfileCoordinator::startupFinished);
        QVERIFY(operation.configureStartup(context_)); QVERIFY(paused_);
        QTRY_COMPARE(completed.size(), 1); QVERIFY(completed.at(0).at(0).toBool());
        QCOMPARE(runtime_->snapshot()->values(), stored); QCOMPARE(preferences_, preferences);
        QVERIFY(paused_); QVERIFY(!commands_.contains("resume"));
        QVERIFY(operation.canResume()); QVERIFY(client.sendCommand("resume")); QTRY_VERIFY(!paused_);
        QVERIFY(commands_.indexOf("resume") > commands_.indexOf("set_hotkey_resume"));
        const auto current = dt::SettingsStore(context_, config).inspect().current; QVERIFY(current);
        QCOMPARE(Json::parse(current->settings.values_json), preferences);
    }
    void invalidStartup_data() {
        QTest::addColumn<QString>("scenario");
        QTest::newRow("rejected basic") << QStringLiteral("basic-reject");
        QTest::newRow("wrong basic ack") << QStringLiteral("basic-mismatch");
    }
    void invalidStartup() {
        QFETCH(QString, scenario); scenario_ = scenario;
        aimer::TrackingConfig config; dt::ParameterEditModel model(config); dt::ControlClient client; attach(client, model);
        dt::ProfileCoordinator operation(model, config); operation.bind(client, context_); QTRY_VERIFY(operation.isLoaded());
        QSignalSpy completed(&operation, &dt::ProfileCoordinator::startupFinished);
        QVERIFY(operation.configureStartup(context_)); QTRY_COMPARE(completed.size(), 1);
        QVERIFY(!completed.at(0).at(0).toBool()); QVERIFY(paused_); QVERIFY(!commands_.contains("resume"));
        QVERIFY(!dt::SettingsStore(context_, config).inspect().current);
    }
    void corruptSettingsAndActiveEditorKeepPaused() {
        aimer::TrackingConfig config;
        dt::storage::directory(context_, context_.data_root);
        dt::storage::atomicWrite(context_, context_.data_root / "settings.json", "{}", "fixture");
        dt::ParameterEditModel model(config); dt::ControlClient client; attach(client, model);
        dt::ProfileCoordinator operation(model, config); operation.bind(client, context_); QTRY_VERIFY(operation.isLoaded());
        QCOMPARE(operation.state(), dt::ProfileCoordinator::State::RecoveryRequired);
        QVERIFY(!operation.needsDefaultConfigurationChoice());
        QVERIFY(!operation.canAdoptDefaultConfiguration()); QVERIFY(!operation.adoptDefaultConfiguration());
        QVERIFY(!operation.configureStartup(context_)); QVERIFY(!operation.applyDraft()); QVERIFY(paused_);
    }
    void activeEditorAndLockRefuseApplication() {
        aimer::TrackingConfig config; dt::ParameterEditModel model(config); dt::ControlClient client; attach(client, model);
        dt::ProfileCoordinator operation(model, config); operation.bind(client, context_); QTRY_VERIFY(operation.isLoaded());
        QVERIFY(model.beginEditing("motion.ocm_history_capacity")); QVERIFY(!operation.applyDraft());
        QVERIFY(!operation.configureStartup(context_)); QVERIFY(!operation.canResume()); QVERIFY(paused_);
        model.endEditing("motion.ocm_history_capacity"); locked_ = true; QVERIFY(client.refreshParameters());
        QTRY_VERIFY(model.runtimeLocked()); QVERIFY(!operation.applyDraft());
        QVERIFY(!commands_.contains("apply_tracking_parameters"));
    }
    void editsDuringApplicationSurvive() {
        aimer::TrackingConfig config; dt::ParameterEditModel model(config); dt::ControlClient client; attach(client, model);
        dt::ProfileCoordinator operation(model, config); operation.bind(client, context_); QTRY_VERIFY(operation.isLoaded());
        QVERIFY(model.setDraftValue("motion.ocm_history_capacity", std::int64_t{10})); QVERIFY(operation.applyDraft());
        QVERIFY(model.setDraftValue("motion.ocm_history_capacity", std::int64_t{11}));
        QTRY_COMPARE(operation.state(), dt::ProfileCoordinator::State::Idle);
        QCOMPARE(std::get<std::int64_t>(*model.currentValue("motion.ocm_history_capacity")), std::int64_t{10});
        QCOMPARE(std::get<std::int64_t>(*model.draftValue("motion.ocm_history_capacity")), std::int64_t{11});
        QCOMPARE(model.dirtyCount(), 1); QVERIFY(!operation.canResume());
    }
    void externalChangeDuringSavePreventsStartupResume() {
        aimer::TrackingConfig config; dt::ParameterEditModel model(config); dt::ControlClient client; attach(client, model);
        dt::ProfileCoordinator operation(model, config, nullptr, [this](std::string_view phase, QSaveFile *) {
            if (phase != "settings_committed") return;
            QMetaObject::invokeMethod(this, [this] {
                auto external = runtime_->snapshot()->values(); external["motion.ocm_history_capacity"] = std::int64_t{15};
                (void)runtime_->replaceAll(external, runtime_->snapshot()->revision());
            }, Qt::QueuedConnection);
        });
        operation.bind(client, context_); QTRY_VERIFY(operation.isLoaded());
        QSignalSpy completed(&operation, &dt::ProfileCoordinator::startupFinished);
        QVERIFY(operation.configureStartup(context_)); QTRY_COMPARE(completed.size(), 1);
        QVERIFY(!completed.at(0).at(0).toBool());
        QCOMPARE(operation.state(), dt::ProfileCoordinator::State::Conflict);
        QVERIFY(!operation.canResume()); QVERIFY(paused_); QVERIFY(!commands_.contains("resume"));
        QVERIFY(dt::SettingsStore(context_, config).inspect().current);
        QCOMPARE(std::get<std::int64_t>(*model.currentValue("motion.ocm_history_capacity")), std::int64_t{15});
    }
    void successfulWindowStartupRemainsPausedUntilExplicitResume() {
        dt::MainWindow window; dt::ControlClient client; window.show();
        window.bindRuntime(client, context_);
        auto *operation = window.findChild<dt::ProfileCoordinator *>(); QVERIFY(operation);
        QTRY_VERIFY(operation->isLoaded() && window.parameterEditModel()->runtimeConnected());
        QVERIFY(operation->configureStartup(context_));
        QTRY_COMPARE(operation->state(), dt::ProfileCoordinator::State::Idle);
        QTest::qWait(100);
        QVERIFY(paused_); QVERIFY(!commands_.contains("resume"));
        auto *resume = window.findChild<QPushButton *>("resumeCoreButton"); QVERIFY(resume);
        QTRY_VERIFY(resume->isEnabled()); resume->click();
        QTRY_VERIFY(!paused_);
        QCOMPARE(commands_.count("resume"), 1);
        window.close(); QTRY_VERIFY(!window.isVisible());
    }
    void unfocusedInvalidBasicDraftKeepsStartupPaused() {
        dt::MainWindow window; dt::ControlClient client; window.show();
        window.bindRuntime(client, context_);
        auto *operation = window.findChild<dt::ProfileCoordinator *>(); QVERIFY(operation);
        QTRY_VERIFY(operation->isLoaded() && window.parameterEditModel()->runtimeConnected());
        auto *editor = window.findChild<QLineEdit *>("gameSensitivityEditor"); QVERIFY(editor);
        QTRY_VERIFY(editor->isEnabled()); editor->setFocus(); editor->selectAll(); QTest::keyClicks(editor, "1e");
        window.findChild<QPushButton *>("refreshStatusButton")->setFocus();
        QVERIFY(!editor->hasFocus()); QVERIFY(editor->property("draftDirty").toBool());
        QVERIFY(!window.findChild<QPushButton *>("resumeCoreButton")->isEnabled());
        QVERIFY(!window.findChild<QPushButton *>("importV1SettingsButton")->isEnabled());
        QVERIFY(operation->configureStartup(context_)); QTRY_COMPARE(operation->state(), dt::ProfileCoordinator::State::Idle);
        QVERIFY(editor->property("draftDirty").toBool()); QCOMPARE(editor->text(), QStringLiteral("1e"));
        QVERIFY(paused_); QVERIFY(!commands_.contains("resume")); window.close();
    }
    void closeDuringInitialLoadPreventsAutomaticStart() {
        dt::MainWindow window; dt::ControlClient client; window.show();
        window.bindRuntime(client, context_);
        auto *operation = window.findChild<dt::ProfileCoordinator *>(); QVERIFY(operation);
        auto *controller = window.findChild<dt::AppController *>(); QVERIFY(controller);
        QSignalSpy starts(controller, &dt::AppController::instanceChanged);
        window.close(); QTRY_VERIFY(operation->isLoaded()); QTRY_VERIFY(!window.isVisible());
        QCOMPARE(starts.size(), 0); QVERIFY(!commands_.contains("resume")); QVERIFY(!client.isConnected());
    }
    void closeDuringStartupSavePreventsResume() {
        dt::MainWindow window; dt::ControlClient client; window.show(); window.bindRuntime(client, context_);
        auto *operation = window.findChild<dt::ProfileCoordinator *>(); QVERIFY(operation);
        QTRY_VERIFY(operation->isLoaded() && window.parameterEditModel()->runtimeConnected());
        bool requested = false;
        connect(operation, &dt::ProfileCoordinator::changed, &window, [&] {
            if (!requested && operation->state() == dt::ProfileCoordinator::State::Saving) {
                requested = true;
                auto *check = window.findChild<QCheckBox *>("preview_enabled"); QVERIFY(check && check->isEnabled());
                window.close();
                QVERIFY(!check->isEnabled());
                // Invoke the already-connected action to exercise the guard independently of widget repaint.
                QVERIFY(QMetaObject::invokeMethod(check, "clicked", Qt::DirectConnection, Q_ARG(bool, true)));
                auto *open = window.findChild<QPushButton *>("openPreviewButton"); QVERIFY(open);
                QVERIFY(QMetaObject::invokeMethod(open, "clicked", Qt::DirectConnection));
                QVERIFY(!client.sendCommand(QStringLiteral("set_preview_show_unknown"), true));
            }
        });
        QVERIFY(operation->configureStartup(context_));
        QTRY_VERIFY(requested); QTRY_VERIFY(!operation->isBusy()); QTRY_VERIFY(!window.isVisible());
        QVERIFY(paused_); QVERIFY(!commands_.contains("resume")); QVERIFY(!client.isConnected());
        QVERIFY(!commands_.contains("set_preview_enabled"));
    }
};
int main(int argc, char **argv) {
    const auto expected = qEnvironmentVariable("AIME_EXPECT_DPR");
    if (!expected.isEmpty()) {
        bool valid = false; const auto target = expected.toDouble(&valid);
        if (!valid || target < 1 || target > 2) return 2;
        const auto previous = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        if (!previous) return 3;
        const auto dpi = GetDpiForSystem();
        if (!SetThreadDpiAwarenessContext(previous) || !dpi) return 4;
        qunsetenv("QT_SCREEN_SCALE_FACTORS");
        qputenv("QT_SCALE_FACTOR", QByteArray::number(target * 96.0 / dpi, 'g', 17));
    }
    QApplication app(argc, argv);
    dt::applyTheme(app, dt::systemHighContrast());
    ProfileCoordinatorTests tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "ProfileCoordinatorTests.moc"
