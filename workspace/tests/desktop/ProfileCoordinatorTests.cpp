/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "ProfileCoordinator.hpp"
#include "ConfigurationService.hpp"
#include "PreviewOptions.hpp"
#include "HotkeyCodec.hpp"
#include "../../desktop/ui/HotkeyEditor.hpp"
#include "../../desktop/app/MainWindow.hpp"
#include "../../desktop/app/AppController.hpp"
#include "CoreInstance.hpp"
#include "JsonSupport.hpp"
#include <QFile>
#include <QHostAddress>
#include <QSignalSpy>
#include <QLineEdit>
#include <QComboBox>
#include <QCheckBox>
#include <QLabel>
#include <QTabWidget>
#include <QPushButton>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QTest>
#include <QUuid>
#include <atomic>
#include <fstream>
#include <memory>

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
    Json preview_;
    QStringList commands_;
    QString scenario_;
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
            else if (command == "get_tracking_parameters") result = parameterResult();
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
                result = statusResult();
                result["ok"] = valid;
                if (scenario_ == "basic-reject" && command == "set_game_sensitivity") result["ok"] = false;
                if (scenario_ == "basic-mismatch" && command == "set_tracking_strength") result["tracking_strength"] = 1.5;
            }
            auto bytes = frame(Json::parse(core_->response(route.request_id, result.dump()))) + '\n';
            socket->write(bytes); socket->disconnectFromHost();
        } catch (const std::exception &) { socket->abort(); }
    }
    void createCore() {
        QVERIFY(root_.isValid());
        runtime_ = std::make_unique<aimer::TrackingConfig>();
        preferences_ = Json::parse(dt::SettingsStore::defaultValues()); paused_ = true; locked_ = false;
        preview_ = {{"preview_state", "disabled"}, {"preview_error", ""}, {"preview_fps", 0.0},
            {"preview_publish_count", 0}, {"preview_overwrite_count", 0}, {"preview_clone_count", 0}};
        for (const auto &option : dt::previewOptions) preview_[option.field] = false;
        context_ = {};
        context_.mode = "dev"; context_.artifact_origin = "dev"; context_.application_id = "AIMe2";
        context_.app_version = "v2.0"; context_.runtime_id = "r2"; context_.workspace_id = "controlled-workspace";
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
            R"({"schema":"aime.v2.capture-capabilities.v1"})");
        core_->publish("ready", server_.serverPort());
    }
    void attach(dt::ControlClient &client, dt::ParameterEditModel &model) {
        connect(&client, &dt::ControlClient::parametersReady, &model, [this, &model](const QByteArray &bytes) {
            QVERIFY(model.acceptRuntimeResponse(bytes, QString::fromStdString(context_.instance_id)));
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
    void hotkeyDraftValidationApplyAndReload() {
        aimer::TrackingConfig config; saved(config, config.snapshot()->values(), preferences_);
        dt::MainWindow window; dt::ControlClient client; window.show(); window.bindRuntime(client, context_);
        auto *operation = window.findChild<dt::ProfileCoordinator *>(); QVERIFY(operation);
        auto *apply = window.findChild<QPushButton *>("applyHotkeysButton"); QVERIFY(apply);
        auto *pause = window.findChild<dt::HotkeyEditor *>("hotkey_pauseEditor"); QVERIFY(pause);
        auto *resume = window.findChild<dt::HotkeyEditor *>("hotkey_resumeEditor"); QVERIFY(resume);
        window.findChild<QTabWidget *>("pageTabs")->setCurrentIndex(4);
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
        window.findChild<QTabWidget *>("pageTabs")->setCurrentIndex(4);
        auto *editor = window.findChild<dt::HotkeyEditor *>("hotkey_pauseEditor"); QVERIFY(editor);
        QTRY_VERIFY(editor->isEnabled()); QTRY_VERIFY(window.isActiveWindow());
        auto *record = window.findChild<QPushButton *>("hotkey_pauseRecordButton"); QVERIFY(record);
        const auto before = commands_.size(); record->click(); QVERIFY(editor->isCapturing());
        QTest::keyClick(editor, Qt::Key_Escape); QVERIFY(!editor->isCapturing()); QCOMPARE(editor->text(), QStringLiteral("none"));
        record->click(); QVERIFY(editor->isCapturing()); window.close(); QVERIFY(window.isVisible()); QVERIFY(!editor->isCapturing());
        QVERIFY(!commands_.mid(before).contains("shutdown")); QVERIFY(!commands_.mid(before).contains("resume"));
        record->click(); QVERIFY(editor->isCapturing()); QTest::keyClick(editor, Qt::Key_F9, Qt::ControlModifier);
        QCOMPARE(editor->text(), QStringLiteral("Ctrl+F9")); QVERIFY(editor->property("draftDirty").toBool());
        QCOMPARE(commands_.count("set_hotkey_pause"), 0);
        window.findChild<QPushButton *>("cancelHotkeysButton")->click();
        QVERIFY(!editor->property("draftDirty").toBool()); QCOMPARE(editor->text(), QStringLiteral("none"));
    }
    void hotkeyRejectPreservesDraftAndSavedFile() {
        aimer::TrackingConfig config; saved(config, config.snapshot()->values(), preferences_);
        dt::MainWindow window; dt::ControlClient client; window.show(); window.bindRuntime(client, context_);
        window.findChild<QTabWidget *>("pageTabs")->setCurrentIndex(4);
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
        window.findChild<QTabWidget *>("pageTabs")->setCurrentIndex(4);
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
    void hotkeyCaptureExpiryCancelsConsistently() {
        dt::MainWindow window; dt::ControlClient client; window.show(); window.activateWindow(); window.bindRuntime(client, context_);
        window.findChild<QTabWidget *>("pageTabs")->setCurrentIndex(4);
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
        auto *label = window.findChild<QLabel *>("previewState"); QVERIFY(label);
        QVERIFY(label->text().contains("WINDOW_CREATE_FAILED")); QVERIFY(label->text().contains(QStringLiteral("帧率 未知")));
        preview_["preview_show_raw_aim"] = 1; QVERIFY(client.refreshStatus()); QTest::qWait(50);
        QCOMPARE(check->checkState(), Qt::PartiallyChecked); QVERIFY(!check->isEnabled());
        auto *known = window.findChild<QCheckBox *>("preview_enabled"); QVERIFY(known->isEnabled());
        QTest::qWait(3100); window.runtimeState()->refreshFreshness();
        QCOMPARE(known->checkState(), Qt::PartiallyChecked); QVERIFY(!known->isEnabled());
        QVERIFY(label->text().contains(QStringLiteral("已过期")));
        client.disconnectCore(); QVERIFY(!window.findChild<QPushButton *>("openPreviewButton")->isEnabled());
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
    void v1ImportIsConfirmedBeforeSavingAndKeepsSource() {
        aimer::TrackingConfig config; dt::ParameterEditModel model(config); dt::ControlClient client; attach(client, model);
        auto profile = aimer::ProfileCodec::defaults(config, "2026-10-03T00:00:00Z");
        profile.parameters["motion.ocm_history_capacity"] = std::int64_t{11}; profile.profileSha256 = config.profileSha256(profile.parameters);
        const auto bytes = aimer::ProfileCodec::encode(profile, config);
        const auto old = context_.data_root / "v1"; dt::storage::directory(context_, old);
        dt::storage::atomicWrite(context_, old / "profile.json", QByteArray::fromStdString(bytes), "fixture");
        const auto legacy = Json{{"target", "t_head"}, {"game_sensitivity", 1.23456789},
            {"hotkey_pause", "F8"}, {"tracking_profile_path", "profile.json"}, {"tracking_profile_sha256", profile.profileSha256}}.dump();
        dt::storage::atomicWrite(context_, old / "settings.json", QByteArray::fromStdString(legacy), "fixture");
        const auto oldHash = rt::sha256File(old / "settings.json");
        dt::ProfileCoordinator operation(model, config); operation.bind(client, context_); QTRY_VERIFY(operation.isLoaded());
        QVERIFY(operation.canImport()); QVERIFY(operation.importV1(old / "settings.json"));
        QCOMPARE(std::get<std::int64_t>(*model.currentValue("motion.ocm_history_capacity")), std::int64_t{8});
        QVERIFY(!dt::SettingsStore(context_, config).inspect().current);
        QTRY_COMPARE(operation.state(), dt::ProfileCoordinator::State::Idle);
        const auto saved = dt::SettingsStore(context_, config).inspect().current; QVERIFY(saved);
        QCOMPARE(saved->settings.profile.document_sha256, rt::sha256Text(bytes));
        QCOMPARE(std::get<std::int64_t>(*model.currentValue("motion.ocm_history_capacity")), std::int64_t{11});
        QCOMPARE(model.dirtyCount(), 0); QCOMPARE(preferences_.at("target").get<std::string>(), std::string("t_head"));
        QCOMPARE(rt::sha256File(old / "settings.json"), oldHash); QCOMPARE(rt::sha256File(old / "profile.json"), rt::sha256Text(bytes));
        QCOMPARE(commands_.count("apply_tracking_parameters"), 1); QVERIFY(paused_);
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
    void defaultStartupKeepsInheritanceFailureNotice() {
        aimer::TrackingConfig config; dt::ParameterEditModel model(config); dt::ControlClient client; attach(client, model);
        auto release = context_; release.mode = "release"; release.namespace_id = "default"; release.release_id = "new-release";
        release.data_root = rt::fs::path(root_.path().toStdWString()) / "user/AIMe2/releases/new-release";
        auto catalog = release; catalog.data_root = release.data_root.parent_path().parent_path();
        dt::storage::directory(catalog, catalog.data_root);
        const auto document = Json{{"schema", "aime.v2.configuration-catalog.v1"}, {"latest_release_id", "old-release"},
            {"releases", {{"old-release", {{"settings_document_sha256", rt::sha256Text("missing committed settings")},
                {"data_contract", Json::parse(dt::dataContractsJson(dt::SettingsStore::contracts(config)))}}}}}}.dump();
        dt::storage::atomicWrite(catalog, catalog.data_root / "catalog.json", QByteArray::fromStdString(document), "fixture");
        dt::ProfileCoordinator operation(model, config); operation.bind(client, release); QTRY_VERIFY(operation.isLoaded());
        QVERIFY(operation.stateText().contains(QStringLiteral("STORE_READ")));
        QVERIFY(operation.configureStartup(release)); QTRY_COMPARE(operation.state(), dt::ProfileCoordinator::State::Idle);
        QVERIFY(dt::SettingsStore(release, config).inspect().current);
        QVERIFY(operation.stateText().contains(QStringLiteral("STORE_READ")));
        QVERIFY(operation.stateText().contains(QStringLiteral("默认模板")));
    }
    void saveFailureRetriesWithoutCasOrRollback() {
        aimer::TrackingConfig config; dt::ParameterEditModel model(config); dt::ControlClient client; attach(client, model);
        auto failSave = std::make_shared<std::atomic_bool>(true);
        dt::ProfileCoordinator operation(model, config, nullptr, [failSave](std::string_view phase, QSaveFile *) {
            if (*failSave && phase == "settings_opened") throw std::runtime_error("STORE_INJECTED_WRITE");
        });
        operation.bind(client, context_); QTRY_VERIFY(operation.isLoaded());
        QVERIFY(model.setDraftValue("motion.ocm_history_capacity", std::int64_t{10})); QVERIFY(operation.applyDraft());
        QTRY_COMPARE(operation.state(), dt::ProfileCoordinator::State::AppliedUnsaved);
        QVERIFY(operation.canRetrySave()); QVERIFY(operation.stateText().contains("AppliedUnsaved"));
        QVERIFY(!dt::SettingsStore(context_, config).inspect().current);
        *failSave = false; QVERIFY(operation.retrySave()); QTRY_COMPARE(operation.state(), dt::ProfileCoordinator::State::Idle);
        QCOMPARE(commands_.count("apply_tracking_parameters"), 1);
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
        QVERIFY(model.setDraftValue("motion.ocm_history_capacity", std::int64_t{10})); QVERIFY(operation.applyDraft());
        QTRY_COMPARE(operation.state(), dt::ProfileCoordinator::State::Conflict);
        QVERIFY(!dt::SettingsStore(context_, config).inspect().current);
        QCOMPARE(commands_.count("apply_tracking_parameters"), 1); QVERIFY(!operation.canResume());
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
        QCOMPARE(commands_.count("set_hotkey_pause"), 2); QCOMPARE(commands_.count("set_hotkey_resume"), 2);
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
QTEST_MAIN(ProfileCoordinatorTests)
#include "ProfileCoordinatorTests.moc"
