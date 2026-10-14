/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "ControlClient.hpp"
#include "../../desktop/app/AppController.hpp"
#include "BenchmarkCoordinator.hpp"
#include "PreviewOptions.hpp"
#include "CoreInstance.hpp"
#include "JsonSupport.hpp"
#include "ProfileCodec.hpp"
#include <QHostAddress>
#include <QPointer>
#include <QSignalSpy>
#include <QScopeGuard>
#include <QTcpServer>
#include <QTest>
#include <QUuid>
#include <fstream>
#include <memory>
#include <limits>

namespace rt = aime::runtime;
namespace dt = aime::desktop;
using Json = rt::detail::Json;
using namespace std::chrono_literals;
class ControlClientTests final : public QObject {
    Q_OBJECT
    QTcpServer server_;
    rt::RuntimeContext context_;
    rt::fs::path root_;
    std::unique_ptr<rt::CoreInstance> core_;
    QString scenario_;
    QStringList commands_;
    QList<QByteArray> payloads_;
    static Json inputSnapshot() {
        return {{"schema", "aime.v2.input-backend.v1"}, {"revision", std::uint64_t{9007199254740993ULL}},
            {"supported", true}, {"requested_backend", "logitech"}, {"active_backend", "logitech"},
            {"stage", "ready"}, {"effect", "unverified"}, {"error_code", ""}, {"native_domain", "none"},
            {"native_value", nullptr}, {"event", nullptr}, {"operation", nullptr}};
    }
    Json input_ = inputSnapshot();
    static QByteArray validParameters() {
        const aimer::TrackingConfig config;
        const auto profile = aimer::ProfileCodec::defaults(config, "2026-10-03T00:00:00Z");
        return QByteArray::fromStdString(Json::parse(aimer::ProfileCodec::encode(profile, config)).at("parameters").dump());
    }
    void createCore(bool candidate = false) {
        context_.mode = candidate ? "test" : "dev";
        context_.artifact_origin = candidate ? "candidate" : "dev";
        context_.application_id = "AIMe2"; context_.app_version = "v2.1"; context_.runtime_id = "r2";
        context_.workspace_id = "controlled-workspace"; context_.dev_channel = candidate ? "" : "control-tests";
        context_.test_run_id = candidate ? "controlled-test" : "";
        context_.release_id = candidate ? "controlled-candidate" : "";
        context_.instance_id = QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
        context_.namespace_id = candidate ? "test:controlled-test" : "dev:controlled-workspace:control-tests";
        context_.build_id = rt::sha256Text("controlled build");
        context_.settings_schema = "aime.v2.desktop-settings.v1";
        context_.core_exe = rt::currentExecutable(); context_.package_root = context_.core_exe.parent_path();
        root_ = rt::pathFromUtf8(AIME_CONTROL_FIXTURE_ROOT) / context_.instance_id;
        context_.data_root = root_; context_.state_root = root_ / "state/instances" / context_.instance_id;
        context_.credentials_file = context_.state_root / "credentials.json";
        context_.contracts_dir = root_ / "contracts"; context_.model_file = root_ / "model.bin";
        context_.components["core"] = {rt::sha256Text("controlled Core"), rt::sha256File(context_.core_exe), context_.core_exe};
        context_.components["desktop"] = {rt::sha256Text("controlled GUI"), "unused", context_.core_exe};
        context_.components["benchmark"] = {rt::sha256Text("controlled worker"), "unused", context_.core_exe};
        for (const auto &file : {context_.model_file, context_.contracts_dir / "MODEL_CONTRACT.json",
                                context_.contracts_dir / "TRACKING_PARAMETERS.json"}) {
            rt::requireWritablePath(context_, file); rt::fs::create_directories(file.parent_path());
            std::ofstream stream(file, std::ios::binary); stream << "{}";
            if (!stream) throw std::runtime_error("CONTROL_FIXTURE_WRITE");
        }
        do { server_.close(); QVERIFY(server_.listen(QHostAddress::LocalHost, 0)); } while (server_.serverPort() == 47639);
        core_ = std::make_unique<rt::CoreInstance>(context_, context_.components.at("core").component_id,
                                                  R"({"schema":"aime.v2.capture-capabilities.v1","features":["input_backend_choice.v1","key_tracking_hold.v1","key_tracking_toggle.v1","hotkey_voice.v1"]})");
        core_->publish("ready", server_.serverPort());
    }
    void reply(QTcpSocket *socket, const QByteArray &request) {
        try {
            const auto route = core_->authorize({request.constData(), static_cast<std::size_t>(request.size())});
            const auto payload = rt::detail::objectFromJson(route.payload_json);
            const auto command = payload.at("command").get<std::string>();
            commands_.append(QString::fromStdString(command));
            payloads_.append(QByteArray::fromStdString(payload.dump()));
            if (scenario_ == QStringLiteral("timeout") || (scenario_ == QStringLiteral("command-timeout") && command != "get_status")) return;
            if (scenario_ == QStringLiteral("status-timeout") && command == "get_status") return;
            if (scenario_ == QStringLiteral("apply-timeout") && command == "apply_tracking_parameters") return;
            Json result = {{"ok", true}};
            if (scenario_ == QStringLiteral("malformed-event")) result["control_event"] = Json{{"code", "CONFIG_APPLY_REJECTED"}};
            if (command == "get_identity") {
                auto identity = rt::detail::objectFromJson(core_->identityJson());
                if (scenario_ == QStringLiteral("input-unsupported")) identity["capture_capabilities"]["features"] = Json::array();
                if (scenario_ == QStringLiteral("core")) identity["component_ids"]["core"] = rt::sha256Text("wrong Core");
                if (scenario_ == QStringLiteral("gui")) identity["component_ids"]["desktop"] = rt::sha256Text("old GUI");
                if (scenario_ == QStringLiteral("contract")) identity["parameter_manifest_sha256"] = rt::sha256Text("wrong parameters");
                if (scenario_ == QStringLiteral("not-ready")) { identity["ready"] = false; identity["stage"] = "self-test"; }
                if (scenario_ == QStringLiteral("namespace")) identity["namespace_id"] = "other namespace";
                if (scenario_ == QStringLiteral("creation-time")) identity["process_creation_filetime"] = "1";
                result["identity"] = identity;
            } else {
                if (command == "get_status" || command == "pause" || command == "resume"
                        || command == "shutdown" || command == "set_target"
                        || command == "set_game_sensitivity" || command == "set_tracking_strength" || dt::previewOption(command)
                        || command == "configure_key_tracking" || command == "set_hotkey_voice_enabled"
                        || command == "set_hotkey_recording" || command == "set_configuration_applying") {
                    result["paused"] = command == "pause" || command == "get_status";
                    result["running"] = command != "shutdown";
                    result["aim_anchor_revision"] = std::uint64_t{9007199254740993ULL};
                    result["key_tracking_revision"] = std::uint64_t{9007199254740993ULL};
                    if (command == "set_hotkey_recording") result["hotkey_recording"] = payload.at("value");
                    if (command == "set_configuration_applying") result["configuration_applying"] = payload.at("value");
                    if (scenario_.startsWith(QStringLiteral("input"))) {
                        result["input_backend"] = input_;
                        if (scenario_ == QStringLiteral("input-not-paused")) result["paused"] = false;
                    }
                    if (const auto *option = dt::previewOption(command)) {
                        if (!payload.at("value").is_boolean()) throw std::runtime_error("PREVIEW_BOOL_REQUIRED");
                        result[option->field] = payload.at("value");
                    }
                    if (scenario_ == QStringLiteral("revision-type")) result["aim_anchor_revision"] = 1.5;
                    if (scenario_ == QStringLiteral("reject") && command != "get_status") {
                        result["ok"] = false;
                        result["message"] = "range rejected";
                    }
                } else if (command == "set_input_backend" || command == "verify_current_input") {
                    const auto backend = command == "set_input_backend" ? payload.at("backend") : input_.at("active_backend");
                    input_["revision"] = input_.at("revision").get<std::uint64_t>() + 1;
                    input_["requested_backend"] = backend;
                    input_["stage"] = command == "set_input_backend" ? "switching" : "verifying";
                    input_["operation"] = {{"operation_id", payload.at("operation_id")}, {"backend", backend},
                        {"base_revision", payload.at("base_revision")}, {"state", "pending"},
                        {"kind", command == "set_input_backend" ? "set_backend" : "verify_input"}};
                    if (scenario_ == QStringLiteral("input-timeout")) return;
                    result["input_backend"] = input_;
                } else if (command == "get_input_backend_operation" || command == "cancel_input_verification") {
                    result["ok"] = !input_.at("operation").is_null()
                        && input_.at("operation").at("operation_id") == payload.at("operation_id");
                    result["error_code"] = result.at("ok").get<bool>() ? "" : "INPUT_OPERATION_UNKNOWN";
                    if (result.at("ok").get<bool>()) {
                        input_["operation"]["state"] = command == "cancel_input_verification" ? "cancelled"
                            : scenario_ == QStringLiteral("input-running") ? "running" : "succeeded";
                        if (input_.at("operation").at("state") != "running") {
                            input_["stage"] = "ready";
                            input_["active_backend"] = input_.at("requested_backend");
                            input_["effect"] = command == "cancel_input_verification" ? "inconclusive" : "unverified";
                        }
                    }
                    result["input_backend"] = input_;
                    if (scenario_ == QStringLiteral("input-wrong-operation")) result["input_backend"]["operation"]["operation_id"] = "other-operation";
                } else if (command == "get_benchmark_capabilities") {
                    result["schema"] = "aime.v2.benchmark-collection.v1";
                    result["fields"] = Json::object();
                } else if (command == "get_tracking_parameters") {
                    result["revision"] = std::uint64_t{9007199254740993ULL};
                    result["manifest_sha256"] = rt::sha256Text("controlled manifest");
                    result["profile_sha256"] = rt::sha256Text("controlled profile");
                    result["parameters"] = Json::object();
                    result["locked"] = scenario_ == QStringLiteral("parameter-locked");
                    if (scenario_ == QStringLiteral("parameter-revision")) result["revision"] = 1.5;
                } else if (command == "apply_tracking_parameters") {
                    result["ok"] = scenario_ != QStringLiteral("apply-reject");
                    const auto revision = payload.at("base_revision").get<std::uint64_t>();
                    result["revision"] = revision + (result.at("ok").get<bool>() ? 1 : 0);
                    const aimer::TrackingConfig config;
                    const auto parameters = aimer::ProfileCodec::decodeParameters(payload.at("parameters").dump(), config);
                    result["manifest_sha256"] = config.snapshot()->manifestSha256();
                    result["profile_sha256"] = config.profileSha256(parameters);
                    result["locked"] = false;
                    if (scenario_ == QStringLiteral("apply-revision")) result["revision"] = 1.25;
                    if (scenario_ == QStringLiteral("apply-missing-hash")) result.erase("profile_sha256");
                } else throw std::runtime_error("Unexpected mutating request");
            }
            const auto framed = core_->response(route.request_id, result.dump());
            QByteArray response(framed.data(), static_cast<qsizetype>(framed.size()));
            auto value = rt::detail::objectFromJson({framed.data(), framed.size()});
            if (scenario_ == QStringLiteral("protocol")) value["protocol_schema"] = "old-protocol";
            if (scenario_ == QStringLiteral("instance")) value["instance_id"] = "old-instance";
            if (scenario_ == QStringLiteral("request")) value["request_id"] = "old-request";
            if (scenario_ == QStringLiteral("secret") || scenario_ == QStringLiteral("escaped-secret"))
                value["message"] = rt::detail::objectFromFile(context_.credentials_file).at("auth_token");
            if (scenario_ == QStringLiteral("depth")) {
                Json deep = Json::object();
                for (int i = 0; i < 40; ++i) deep = Json{{"child", deep}};
                value["extra"] = deep;
            }
            if (scenario_ == QStringLiteral("protocol") || scenario_ == QStringLiteral("instance")
                    || scenario_ == QStringLiteral("request") || scenario_ == QStringLiteral("secret")
                    || scenario_ == QStringLiteral("escaped-secret") || scenario_ == QStringLiteral("depth"))
                response = QByteArray::fromStdString(value.dump() + "\n");
            if (scenario_ == QStringLiteral("escaped-secret")) {
                const auto token = value.at("message").get<std::string>();
                QByteArray escaped;
                for (const auto character : token) escaped.append("\\u00" + QByteArray(1, character).toHex());
                response.replace(QByteArray::fromStdString(token), escaped);
            }
            if (scenario_ == QStringLiteral("duplicate")) response.replace("\"ok\":true", "\"ok\":true,\"ok\":true");
            if (scenario_ == QStringLiteral("utf8")) response = QByteArray("{\"message\":\"\xff\"}\n");
            if (scenario_ == QStringLiteral("size")) response = QByteArray(dt::ControlClient::maximumResponseBytes + 1, 'x');
            if (scenario_ == QStringLiteral("truncated")) response.chop(1);
            if (scenario_ == QStringLiteral("framing")) response.append("{}\n");
            if (scenario_ == QStringLiteral("parameter-delayed") && command == "get_tracking_parameters") {
                QTimer::singleShot(500, socket, [socket, response] {
                    if (socket->write(response) != response.size()) socket->abort();
                    else socket->disconnectFromHost();
                });
                return;
            }
            if (socket->write(response) < 0) throw std::runtime_error("CONTROL_FIXTURE_SOCKET_WRITE");
            socket->disconnectFromHost();
        } catch (const std::exception &) {
            socket->disconnectFromHost();
        }
    }
private slots:
    void typedVoiceAndAtomicTriggerCommands() {
        dt::ControlClient client;
        QSignalSpy status(&client, &dt::ControlClient::statusReady);
        QSignalSpy ack(&client, &dt::ControlClient::commandAck);
        QVERIFY(client.attach(context_)); QTRY_VERIFY(!status.isEmpty());
        QVERIFY(client.supportsKeyTracking()); QVERIFY(client.supportsKeyTrackingToggle()); QVERIFY(client.supportsHotkeyVoice());
        QVERIFY(!client.sendCommand(QStringLiteral("set_hotkey_voice_enabled"), 1));
        QVERIFY(!client.configureKeyTracking(true, QStringLiteral("none")));
        QVERIFY(client.sendCommand(QStringLiteral("set_hotkey_voice_enabled"), true));
        QTRY_COMPARE(ack.size(), 1);
        QVERIFY(client.configureKeyTracking(true, QStringLiteral("Ctrl+Mouse4")));
        QTRY_COMPARE(ack.size(), 2);
        Json voice, trigger;
        for (const auto &payload : payloads_) {
            const auto value = Json::parse(payload.toStdString());
            if (value.at("command") == "set_hotkey_voice_enabled") voice = value;
            if (value.at("command") == "configure_key_tracking") trigger = value;
        }
        QVERIFY(voice.at("value").is_boolean()); QCOMPARE(voice.at("value"), Json(true));
        QVERIFY(trigger.at("enabled").is_boolean()); QCOMPARE(trigger.at("trigger"), Json("Ctrl+Mouse4"));
        QCOMPARE(trigger.at("base_revision"), Json(std::uint64_t{9007199254740993ULL}));
        QVERIFY(!trigger.contains("value"));
        client.setBenchmarkProtected(true);
        QVERIFY(!client.configureKeyTracking(false, QStringLiteral("none")));
        QVERIFY(!client.sendCommand(QStringLiteral("set_hotkey_voice_enabled"), false));
    }
    void newPreferencesRequireAdvertisedCapabilities() {
        scenario_ = QStringLiteral("input-unsupported");
        dt::ControlClient client; QSignalSpy status(&client, &dt::ControlClient::statusReady);
        QVERIFY(client.attach(context_)); QTRY_VERIFY(!status.isEmpty());
        QVERIFY(!client.supportsKeyTracking()); QVERIFY(!client.supportsHotkeyVoice());
        QVERIFY(!client.configureKeyTracking(true, QStringLiteral("F11")));
        QVERIFY(!client.sendCommand(QStringLiteral("set_hotkey_voice_enabled"), true));
    }
    void initTestCase() {
        connect(&server_, &QTcpServer::newConnection, this, [this] {
            while (server_.hasPendingConnections()) {
                auto socket = server_.nextPendingConnection();
                socket->setReadBufferSize(dt::ControlClient::maximumRequestBytes + 1);
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
                connect(socket, &QTcpSocket::readyRead, this, [this, socket, request = QByteArray{}]() mutable {
                    request.append(socket->readAll());
                    if (request.size() > dt::ControlClient::maximumRequestBytes) { socket->abort(); return; }
                    if (request.endsWith('\n')) reply(socket, request);
                });
            }
        });
    }
    void init() {
        scenario_.clear(); commands_.clear(); payloads_.clear();
        input_ = inputSnapshot();
        try { createCore(); }
        catch (const std::exception &error) { QFAIL(error.what()); }
    }
    void cleanup() {
        server_.close();
        const auto sockets = server_.findChildren<QTcpSocket *>();
        for (auto socket : sockets) socket->abort();
        core_.reset();
        std::error_code error;
        rt::fs::remove_all(root_, error);
        QVERIFY2(!error, "Controlled fixture cleanup failed");
    }
    void handshakeStatusAndCoalescing() {
        dt::ControlClient client;
        QSignalSpy identity(&client, &dt::ControlClient::identityReady), status(&client, &dt::ControlClient::statusReady);
        QSignalSpy failed(&client, &dt::ControlClient::operationFailed);
        QVERIFY(client.attach(context_));
        QTRY_COMPARE_WITH_TIMEOUT(status.size(), 1, 3000);
        QCOMPARE(identity.size(), 1); QCOMPARE(failed.size(), 0); QVERIFY(client.isConnected());
        QVERIFY(!client.isAttaching());
        const auto value = rt::detail::objectFromJson(client.statusJson().toStdString());
        QCOMPARE(value.at("aim_anchor_revision").get<std::uint64_t>(), 9007199254740993ULL);
        QCOMPARE(commands_, QStringList({QStringLiteral("get_identity"), QStringLiteral("get_status")}));
        QVERIFY(client.refreshStatus());
        for (int i = 0; i < 1000; ++i) QVERIFY(client.refreshStatus());
        QTRY_COMPARE_WITH_TIMEOUT(status.size(), 3, 3000);
        QTest::qWait(30); QCOMPARE(status.size(), 3);
        QByteArray delivered;
        connect(&client, &dt::ControlClient::statusReady, &client, [&client] { client.disconnectCore(); });
        connect(&client, &dt::ControlClient::statusReady, this, [&delivered](const QByteArray &snapshot) { delivered = snapshot; });
        QVERIFY(client.refreshStatus()); QTRY_VERIFY_WITH_TIMEOUT(!delivered.isEmpty(), 3000);
        QVERIFY(rt::detail::objectFromJson(delivered.toStdString()).at("paused").get<bool>());
        QVERIFY(!client.isConnected()); QVERIFY(!client.refreshStatus());
        QVERIFY(client.statusJson().isEmpty() && client.identityJson().isEmpty());
    }
    void inputBackendRequiresCapabilityConfirmationAndExactFields() {
        scenario_ = QStringLiteral("input-running");
        dt::ControlClient client; QSignalSpy status(&client, &dt::ControlClient::statusReady);
        QVERIFY(client.attach(context_)); QTRY_VERIFY(!status.isEmpty()); QVERIFY(client.supportsInputBackend());
        QVERIFY(!client.setInputBackend(QStringLiteral("windows_standard"), 9007199254740993ULL, QStringLiteral("choice-one"), false));
        QVERIFY(!client.setInputBackend(QStringLiteral("automatic"), 9007199254740993ULL, QStringLiteral("choice-one"), true));
        QVERIFY(!client.setInputBackend(QStringLiteral("logitech"), 9007199254740993ULL, QStringLiteral("bad id"), false));
        QCOMPARE(commands_.count(QStringLiteral("set_input_backend")), 0);
        QVERIFY(client.setInputBackend(QStringLiteral("windows_standard"), 9007199254740993ULL, QStringLiteral("choice-one"), true));
        QTRY_COMPARE(commands_.count(QStringLiteral("set_input_backend")), 1);
        const auto payload = Json::parse(payloads_.at(commands_.indexOf(QStringLiteral("set_input_backend"))).toStdString());
        QCOMPARE(payload.at("base_revision").get<std::uint64_t>(), 9007199254740993ULL);
        QVERIFY(payload.at("confirmed").get<bool>()); QVERIFY(!payload.contains("value"));
        QCOMPARE(payload.at("operation_id").get<std::string>(), std::string("choice-one"));
        client.disconnectCore(); scenario_ = QStringLiteral("input-unsupported");
        QVERIFY(client.attach(context_)); QTRY_VERIFY(client.canWrite()); QVERIFY(!client.supportsInputBackend());
        QVERIFY(!client.setInputBackend(QStringLiteral("logitech"), 1, QStringLiteral("unsupported"), false));
    }
    void inputBackendTimeoutQueriesOriginalOperationWithoutResubmitting() {
        scenario_ = QStringLiteral("input-timeout");
        dt::ControlClient client; client.setTimeouts(40ms, 2s);
        dt::AppController controller; controller.bind(client, context_, {});
        QSignalSpy status(&client, &dt::ControlClient::statusReady), uncertain(&client, &dt::ControlClient::commandUncertain);
        QSignalSpy finished(&controller, &dt::AppController::inputOperationFinished);
        QVERIFY(client.attach(context_)); QTRY_VERIFY(!status.isEmpty());
        QVERIFY(!controller.setInputBackend(QStringLiteral("windows_standard"), false));
        QVERIFY(controller.setInputBackend(QStringLiteral("windows_standard"), true));
        const auto id = controller.inputOperationId();
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 3000);
        QCOMPARE(uncertain.size(), 1); QCOMPARE(commands_.count(QStringLiteral("set_input_backend")), 1);
        QCOMPARE(commands_.count(QStringLiteral("get_input_backend_operation")), 1);
        const auto query = Json::parse(payloads_.at(commands_.indexOf(QStringLiteral("get_input_backend_operation"))).toStdString());
        QCOMPARE(QString::fromStdString(query.at("operation_id").get<std::string>()), id);
        QVERIFY(!controller.inputOperationActive()); QVERIFY(!controller.hasPending());
        QVERIFY(client.isConnected()); QVERIFY(Json::parse(client.statusJson().toStdString()).at("paused").get<bool>());
        client.disconnectCore();
    }
    void inputVerificationQueriesAndCancelsSameOperation() {
        scenario_ = QStringLiteral("input-running");
        dt::ControlClient client; dt::AppController controller; controller.bind(client, context_, {});
        QSignalSpy status(&client, &dt::ControlClient::statusReady), finished(&controller, &dt::AppController::inputOperationFinished);
        QVERIFY(client.attach(context_)); QTRY_VERIFY(!status.isEmpty());
        QVERIFY(!controller.verifyCurrentInput(0, 1));
        QVERIFY(controller.verifyCurrentInput(1234, 5678)); const auto id = controller.inputOperationId();
        QTRY_VERIFY(commands_.contains(QStringLiteral("get_input_backend_operation")));
        QVERIFY(controller.inputOperationActive()); QVERIFY(!controller.resume());
        const auto request = Json::parse(payloads_.at(commands_.indexOf(QStringLiteral("verify_current_input"))).toStdString());
        QCOMPARE(request.at("diagnostic_window").get<std::uint64_t>(), std::uint64_t{1234});
        QCOMPARE(request.at("process_id").get<std::uint32_t>(), std::uint32_t{5678});
        QVERIFY(!request.contains("backend")); QVERIFY(controller.cancelInputVerification());
        QTRY_VERIFY(!controller.inputOperationActive()); QCOMPARE(finished.size(), 1);
        const auto cancel = Json::parse(payloads_.at(commands_.indexOf(QStringLiteral("cancel_input_verification"))).toStdString());
        QCOMPARE(QString::fromStdString(cancel.at("operation_id").get<std::string>()), id);
        QCOMPARE(commands_.count(QStringLiteral("verify_current_input")), 1); QVERIFY(!controller.cancelInputVerification());
        client.disconnectCore();
    }
    void inputVerificationRequiresPausedCoreAndNoBenchmark() {
        scenario_ = QStringLiteral("input-not-paused");
        dt::ControlClient client; dt::AppController controller; controller.bind(client, context_, {});
        QSignalSpy status(&client, &dt::ControlClient::statusReady);
        QVERIFY(client.attach(context_)); QTRY_VERIFY(!status.isEmpty());
        QVERIFY(!controller.verifyCurrentInput(123, 456));
        scenario_ = QStringLiteral("input-running"); QVERIFY(client.refreshStatus()); QTRY_COMPARE(status.size(), 2);
        client.setBenchmarkProtected(true); QVERIFY(!controller.verifyCurrentInput(123, 456));
        QVERIFY(!controller.setInputBackend(QStringLiteral("logitech"))); QCOMPARE(commands_.count(QStringLiteral("verify_current_input")), 0);
        client.disconnectCore();
    }
    void inputSnapshotRejectsInvalidNativeEvidenceAndOperationRoute() {
        auto value = inputSnapshot(); value["native_domain"] = "IbInputSimulator"; value["native_value"] = "7";
        dt::ControlClient::validateInputBackend(QByteArray::fromStdString(value.dump()));
        value["native_value"] = 7;
        QVERIFY_EXCEPTION_THROWN(dt::ControlClient::validateInputBackend(QByteArray::fromStdString(value.dump())), std::exception);
        for (const auto *number : {"07", "-0", "9223372036854775808"}) {
            value["native_value"] = number;
            QVERIFY_EXCEPTION_THROWN(dt::ControlClient::validateInputBackend(QByteArray::fromStdString(value.dump())), std::exception);
        }
        scenario_ = QStringLiteral("input-wrong-operation"); dt::ControlClient client;
        QSignalSpy status(&client, &dt::ControlClient::statusReady), failed(&client, &dt::ControlClient::operationFailed);
        QVERIFY(client.attach(context_)); QTRY_VERIFY(!status.isEmpty());
        QVERIFY(client.setInputBackend(QStringLiteral("logitech"), 9007199254740993ULL, QStringLiteral("expected-operation"), false));
        QTRY_COMPARE(commands_.count(QStringLiteral("set_input_backend")), 1);
        QVERIFY(client.queryInputBackendOperation(QStringLiteral("expected-operation")));
        QTRY_COMPARE(failed.size(), 1); QVERIFY(!client.isConnected());
    }
    void cancelPeerAttachment_data() {
        QTest::addColumn<QString>("scenario");
        QTest::newRow("before-identity") << QStringLiteral("timeout");
        QTest::newRow("before-status") << QStringLiteral("status-timeout");
    }
    void cancelPeerAttachment() {
        QFETCH(QString, scenario);
        scenario_ = scenario;
        dt::ControlClient client;
        dt::AppController controller;
        controller.bind(client, context_, QStringLiteral("unused-peer-context"));
        QSignalSpy failed(&controller, &dt::AppController::errorOccurred);
        QSignalSpy stopped(&controller, &dt::AppController::stopped);
        QVERIFY(client.attach(context_));
        QTRY_VERIFY(commands_.contains(scenario == QStringLiteral("timeout")
            ? QStringLiteral("get_identity") : QStringLiteral("get_status")));
        QVERIFY(client.isAttaching()); QVERIFY(!controller.ownsCore());
        QVERIFY(!controller.canStart());
        QVERIFY(!controller.restart()); QVERIFY(client.isAttaching());
        client.setBenchmarkProtected(true); QVERIFY(!controller.stop());
        QVERIFY(client.isAttaching());
        client.setBenchmarkProtected(false); QVERIFY(controller.stop());
        QVERIFY(!client.isAttaching()); QVERIFY(!client.isConnected());
        QVERIFY(!controller.isBusy()); QVERIFY(controller.canStart());
        QVERIFY(!controller.stop());
        QTest::qWait(50);
        QCOMPARE(failed.size(), 0); QCOMPARE(stopped.size(), 0);
        QVERIFY(!commands_.contains(QStringLiteral("shutdown")));
        QVERIFY(controller.operationText().contains(QStringLiteral("外部 Core")));
        scenario_.clear(); QVERIFY(client.attach(context_));
        QTRY_VERIFY(client.canWrite());
        QVERIFY(!controller.ownsCore());
        QCOMPARE(failed.size(), 0);
    }
    void benchmarkTerminalBarrier_data() {
        QTest::addColumn<QString>("state");
        QTest::addColumn<bool>("exitBeforeDelivery");
        for (const auto *state : {"complete", "interrupted", "failed", "recording"})
            QTest::newRow(state) << QString::fromLatin1(state) << false;
        QTest::newRow("exit-before-delivery") << QStringLiteral("complete") << true;
    }
    void benchmarkTerminalBarrier() {
        QFETCH(QString, state);
        QFETCH(bool, exitBeforeDelivery);
        try {
            context_.runtime_root = root_ / "runtime";
            context_.benchmark_root = root_ / "benchmark";
            const auto python = context_.runtime_root / "python/python.exe";
            rt::fs::create_directories(python.parent_path());
            QVERIFY(rt::fs::copy_file(rt::pathFromUtf8(AIME_PROCESS_TEST_CHILD), python));
            dt::ChildProcessLaunch launch;
            launch.context = context_; launch.executable = python; launch.working_directory = python.parent_path();
            launch.arguments = {L"--sleep", L"10000"};
            launch.environment[L"SystemRoot"] = qEnvironmentVariable("SystemRoot").toStdWString();
            auto worker = dt::WindowsChildProcess::launch(launch);
            const auto cleanupWorker = qScopeGuard([&] {
                try {
                    worker.terminateOwned(0);
                    for (int i = 0; i < 200 && !worker.exitCode(); ++i) QTest::qWait(5);
                    if (!worker.exitCode()) QTest::qFail("Controlled worker cleanup deadline", __FILE__, __LINE__);
                } catch (const std::exception &error) { QTest::qFail(error.what(), __FILE__, __LINE__); }
            });
            dt::ControlClient client;
            dt::AppController controller;
            controller.bind(client, context_, QStringLiteral("unused-peer-context"));
            QVERIFY(client.attach(context_)); QTRY_VERIFY(client.canWrite());
            QVERIFY(client.refreshParameters()); QTRY_VERIFY(!client.parametersJson().isEmpty());
            const auto sessionId = QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
            const auto sessionRoot = root_ / "state/benchmarks" / sessionId;
            const auto output = context_.benchmark_root / sessionId;
            rt::fs::create_directories(sessionRoot);
            rt::fs::create_directories(output);
            Json fields = {{"session_id", sessionId}, {"owner", "control_panel"},
                {"namespace_id", context_.namespace_id}, {"instance_id", context_.instance_id},
                {"producer_id", context_.components.at("benchmark").component_id}};
            auto authorization = fields; authorization["schema"] = "aime.v2.benchmark-authorization.v1";
            rt::writeRuntimeJson(context_, sessionRoot / "benchmark-panel-authorization.json", authorization.dump());
            auto descriptor = fields; descriptor["schema"] = "aime.v2.worker-context.v1";
            descriptor["core_identity"] = Json::parse(client.identityJson().toStdString());
            descriptor["output_dir"] = rt::pathToUtf8(output);
            rt::writeRuntimeJson(context_, sessionRoot / "worker-context.json", descriptor.dump());
            auto record = fields; record["schema"] = "aime.v2.benchmark-session.v1";
            record["core_pid"] = descriptor["core_identity"]["core_pid"];
            record["core_process_creation_filetime"] = descriptor["core_identity"]["process_creation_filetime"];
            record["pid"] = worker.identity().pid;
            record["process_creation_filetime"] = std::to_string(worker.identity().creation_filetime);
            record["python_exe"] = rt::pathToUtf8(python); record["state"] = state.toStdString();
            record["progress"] = 1.0; record["error"] = ""; record["run_dir"] = rt::pathToUtf8(output);
            for (const auto *key : {"counts", "timing", "result"}) record[key] = Json::object();
            const auto sessionFile = sessionRoot / "benchmark-session.json";
            rt::writeRuntimeJson(context_, sessionFile, record.dump());
            dt::BenchmarkCoordinator coordinator;
            QSignalSpy errors(&coordinator, &dt::BenchmarkCoordinator::errorOccurred);
            QSignalSpy reports(&coordinator, &dt::BenchmarkCoordinator::reportReady);
            QSignalSpy workerLogs(&coordinator, &dt::BenchmarkCoordinator::workerLogReady);
            coordinator.bind(client, context_, QStringLiteral("unused-worker-context"));
            if (exitBeforeDelivery) {
                auto *pool = coordinator.findChild<QThreadPool *>();
                QVERIFY(pool); QVERIFY(pool->waitForDone(3000));
                scenario_ = QStringLiteral("parameter-locked"); worker.terminateOwned(0);
                for (int i = 0; i < 200 && !worker.exitCode(); ++i) QThread::msleep(5);
                QVERIFY(worker.exitCode());
            }
            QTRY_VERIFY(coordinator.protectedSession());
            QTRY_COMPARE(workerLogs.size(), 1);
            QCOMPARE(workerLogs.at(0).at(0).toString(), QString::fromStdString(sessionId));
            QVERIFY(!controller.stop()); QCOMPARE(reports.size(), 0);
            if (!exitBeforeDelivery) QVERIFY(!worker.exitCode());
            if (state == QStringLiteral("complete") && !exitBeforeDelivery) {
                record["process_creation_filetime"] = std::to_string(worker.identity().creation_filetime + 1);
                rt::writeRuntimeJson(context_, sessionFile, record.dump()); coordinator.refresh();
                QTRY_COMPARE(errors.size(), 1);
                QVERIFY(coordinator.protectedSession()); QVERIFY(!worker.exitCode());
                record["process_creation_filetime"] = std::to_string(worker.identity().creation_filetime);
                rt::writeRuntimeJson(context_, sessionFile, record.dump());
                errors.clear(); coordinator.refresh(); QTRY_VERIFY(!coordinator.sessionJson().isEmpty());
            }
            if (state == QStringLiteral("recording")) {
                QTRY_VERIFY(coordinator.canStop()); QVERIFY(coordinator.stop());
                QTRY_VERIFY(rt::fs::exists(sessionRoot / "benchmark-command.json"));
                auto *deadline = coordinator.findChild<QTimer *>(QStringLiteral("benchmarkStopDeadline"));
                QVERIFY(deadline); QCOMPARE(deadline->interval(), 60000); deadline->start(10);
                QTRY_COMPARE(errors.size(), 1);
                QCOMPARE(errors.first().at(0).toString(), QStringLiteral("BENCH_STOP_TIMEOUT"));
                QVERIFY(coordinator.protectedSession()); QVERIFY(!worker.exitCode());
                record["state"] = "interrupted";
                rt::writeRuntimeJson(context_, sessionFile, record.dump());
                errors.clear(); coordinator.refresh(); QTRY_VERIFY(!coordinator.sessionJson().isEmpty());
            }
            if (!exitBeforeDelivery) {
                const auto oldReads = commands_.count(QStringLiteral("get_tracking_parameters"));
                scenario_ = QStringLiteral("parameter-delayed"); QVERIFY(client.refreshParameters());
                QTRY_VERIFY(commands_.count(QStringLiteral("get_tracking_parameters")) > oldReads);
                scenario_ = QStringLiteral("parameter-locked");
                worker.terminateOwned(0); QTRY_VERIFY(worker.exitCode().has_value());
                const auto reads = commands_.count(QStringLiteral("get_tracking_parameters"));
                coordinator.refresh();
                QTRY_VERIFY(commands_.count(QStringLiteral("get_tracking_parameters")) > reads);
            }
            QTRY_VERIFY(Json::parse(client.parametersJson().toStdString()).at("locked") == true);
            QVERIFY(coordinator.protectedSession()); QCOMPARE(reports.size(), 0);
            scenario_.clear(); QVERIFY(client.refreshParameters());
            QTRY_VERIFY(!coordinator.protectedSession()); QTRY_COMPARE(reports.size(), 1);
            QCOMPARE(errors.size(), 0); QVERIFY(!client.benchmarkProtected());
        } catch (const std::exception &error) { QFAIL(error.what()); }
    }
    void benchmarkCapabilitiesAndMutationProtection() {
        dt::ControlClient client;
        QSignalSpy status(&client, &dt::ControlClient::statusReady);
        QSignalSpy capabilities(&client, &dt::ControlClient::benchmarkCapabilitiesReady);
        QSignalSpy ack(&client, &dt::ControlClient::commandAck);
        QVERIFY(client.attach(context_)); QTRY_COMPARE(status.size(), 1);
        const auto original = client.statusJson();
        client.setBenchmarkProtected(true);
        QVERIFY(!client.sendCommand("shutdown")); QVERIFY(!client.sendCommand("pause"));
        QVERIFY(!client.sendCommand("set_target", QStringLiteral("t_head")));
        QVERIFY(!client.applyParameters(1, validParameters()));
        QVERIFY(client.refreshBenchmarkCapabilities()); QTRY_COMPARE(capabilities.size(), 1);
        QCOMPARE(status.size(), 1); QCOMPARE(client.statusJson(), original);
        QCOMPARE(ack.size(), 1); QCOMPARE(ack.first().at(0).toString(), QStringLiteral("get_benchmark_capabilities"));
        QVERIFY(client.sendCommand("set_preview_enabled", true)); QTRY_COMPARE(ack.size(), 2);
        client.setBenchmarkProtected(false); QVERIFY(client.sendCommand("pause")); QTRY_COMPARE(ack.size(), 3);
    }
    void businessCommandsAndValidation() {
        dt::ControlClient client;
        QSignalSpy status(&client, &dt::ControlClient::statusReady);
        QSignalSpy pending(&client, &dt::ControlClient::commandPending);
        QSignalSpy ack(&client, &dt::ControlClient::commandAck);
        QVERIFY(client.attach(context_));
        QTRY_COMPARE_WITH_TIMEOUT(status.size(), 1, 3000);
        QVERIFY(client.sendCommand(QStringLiteral("set_target"), QStringLiteral("ct_head")));
        QVERIFY(client.sendCommand(QStringLiteral("set_game_sensitivity"), 1.250));
        QVERIFY(client.sendCommand(QStringLiteral("set_tracking_strength"), 1.100));
        QVERIFY(client.sendCommand(QStringLiteral("pause")));
        QTRY_COMPARE_WITH_TIMEOUT(ack.size(), 4, 3000);
        QCOMPARE(pending.size(), 4);
        QCOMPARE(ack.at(0).at(0).toString(), QStringLiteral("set_target"));
        QCOMPARE(ack.at(0).at(2).toBool(), true);
        QCOMPARE(ack.at(1).at(0).toString(), QStringLiteral("pause"));
        QCOMPARE(rt::detail::objectFromJson(payloads_.at(2).toStdString()), (Json{{"command", "set_target"}, {"value", "ct_head"}}));
        QCOMPARE(rt::detail::objectFromJson(payloads_.at(4).toStdString()), (Json{{"command", "set_game_sensitivity"}, {"value", 1.25}}));
        QCOMPARE(rt::detail::objectFromJson(payloads_.at(5).toStdString()), (Json{{"command", "set_tracking_strength"}, {"value", 1.1}}));
        QVERIFY(!client.sendCommand(QStringLiteral("set_game_sensitivity"), 0.0009));
        QVERIFY(!client.sendCommand(QStringLiteral("set_tracking_strength"), 1.501));
        QVERIFY(!client.sendCommand(QStringLiteral("set_target"), 1.0));
    }
    void previewBooleanCommandMatrix() {
        dt::ControlClient client; QSignalSpy status(&client, &dt::ControlClient::statusReady);
        QSignalSpy ack(&client, &dt::ControlClient::commandAck);
        QVERIFY(client.attach(context_)); QTRY_COMPARE(status.size(), 1);
        for (const auto &option : dt::previewOptions) {
            const auto name = QString::fromLatin1(option.command);
            QVERIFY(!client.sendCommand(name, QVariant{}));
            QVERIFY(!client.sendCommand(name, QStringLiteral("true")));
            QVERIFY(!client.sendCommand(name, 1));
            QVERIFY(!client.sendCommand(name, 0.0));
            for (bool enabled : {true, false}) {
                const auto before = ack.size();
                QVERIFY(client.sendCommand(name, enabled)); QTRY_COMPARE(ack.size(), before + 1);
                const auto request = Json::parse(payloads_.last().toStdString());
                QVERIFY(request.at("value").is_boolean()); QCOMPARE(request.at("value").get<bool>(), enabled);
                const auto response = Json::parse(ack.last().at(1).toByteArray().toStdString());
                QCOMPARE(response.at(option.field).get<bool>(), enabled);
            }
        }
        QCOMPARE(ack.size(), 18);
        QVERIFY(!client.sendCommand(QStringLiteral("set_preview_show_unknown"), true));
    }
    void previewTimeoutReadsStatusWithoutRetry() {
        dt::ControlClient client; client.setTimeouts(100ms, 2000ms);
        QSignalSpy status(&client, &dt::ControlClient::statusReady), uncertain(&client, &dt::ControlClient::commandUncertain);
        QVERIFY(client.attach(context_)); QTRY_COMPARE(status.size(), 1);
        scenario_ = QStringLiteral("command-timeout");
        QVERIFY(client.sendCommand(QStringLiteral("set_preview_enabled"), true));
        QTRY_COMPARE(uncertain.size(), 1); QTRY_COMPARE(status.size(), 2);
        QCOMPARE(commands_.count(QStringLiteral("set_preview_enabled")), 1);
        QCOMPARE(commands_.last(), QStringLiteral("get_status")); QVERIFY(client.canWrite());
    }
    void rejectedCommandIsAck() {
        dt::ControlClient client; QSignalSpy status(&client, &dt::ControlClient::statusReady);
        QSignalSpy ack(&client, &dt::ControlClient::commandAck); scenario_ = QStringLiteral("reject");
        QVERIFY(client.attach(context_)); QTRY_COMPARE_WITH_TIMEOUT(status.size(), 1, 3000);
        QVERIFY(client.sendCommand(QStringLiteral("set_target"), QStringLiteral("ct_head")));
        QTRY_COMPARE_WITH_TIMEOUT(ack.size(), 1, 3000);
        QCOMPARE(ack.at(0).at(2).toBool(), false); QVERIFY(client.isConnected());
    }
    void commandTimeoutIsUncertain() {
        dt::ControlClient client; QSignalSpy status(&client, &dt::ControlClient::statusReady);
        QSignalSpy failures(&client, &dt::ControlClient::requestFailed);
        qint64 failedElapsed = -1;
        connect(&client, &dt::ControlClient::requestFailed, this, [&] { failedElapsed = client.requestElapsedMs(); });
        QSignalSpy uncertain(&client, &dt::ControlClient::commandUncertain);
        scenario_.clear(); client.setTimeouts(100ms, 2000ms);
        QVERIFY(client.attach(context_)); QTRY_COMPARE_WITH_TIMEOUT(status.size(), 1, 3000);
        scenario_ = QStringLiteral("command-timeout");
        bool writesBlocked = false;
        connect(&client, &dt::ControlClient::commandUncertain, this, [&] {
            writesBlocked = !client.sendCommand(QStringLiteral("resume"));
        });
        QVERIFY(client.sendCommand(QStringLiteral("pause")));
        QVERIFY(client.sendCommand(QStringLiteral("set_target"), QStringLiteral("t")));
        QTRY_COMPARE_WITH_TIMEOUT(uncertain.size(), 1, 1000);
        QCOMPARE(failures.size(), 1);
        QCOMPARE(failures.at(0).at(0).toString(), QStringLiteral("CONTROL_TIMEOUT"));
        QVERIFY(!failures.at(0).at(1).toString().isEmpty());
        QVERIFY(failedElapsed >= 90 && failedElapsed < 1000);
        QTRY_COMPARE_WITH_TIMEOUT(status.size(), 2, 1000);
        QVERIFY(writesBlocked); QVERIFY(client.canWrite());
        QCOMPARE(commands_.last(), QStringLiteral("get_status"));
        QCOMPARE(commands_.count(QStringLiteral("pause")), 1);
        QVERIFY(!commands_.contains(QStringLiteral("set_target")));
        QCOMPARE(uncertain.at(0).at(0).toString(), QStringLiteral("pause"));
    }
    void parameterApplyUsesNativePayloadAndIndependentAck() {
        dt::ControlClient client;
        QSignalSpy status(&client, &dt::ControlClient::statusReady), ack(&client, &dt::ControlClient::commandAck);
        QSignalSpy parameters(&client, &dt::ControlClient::parametersReady);
        QVERIFY(client.attach(context_)); QTRY_COMPARE_WITH_TIMEOUT(status.size(), 1, 3000);
        const auto before = client.statusJson();
        constexpr auto revision = std::uint64_t{9007199254740993ULL};
        QVERIFY(client.applyParameters(revision, validParameters()));
        QTRY_COMPARE_WITH_TIMEOUT(ack.size(), 1, 3000);
        QVERIFY(ack.at(0).at(2).toBool());
        const auto response = rt::detail::objectFromJson(ack.at(0).at(1).toByteArray().toStdString());
        QCOMPARE(response.at("revision").get<std::uint64_t>(), revision + 1);
        QVERIFY(!response.contains("parameters") && !response.contains("paused"));
        QTRY_COMPARE_WITH_TIMEOUT(parameters.size(), 1, 3000);
        QCOMPARE(client.statusJson(), before); QCOMPARE(status.size(), 1);
        const auto payload = rt::detail::objectFromJson(payloads_.at(2).toStdString());
        QCOMPARE(payload.at("base_revision").get<std::uint64_t>(), revision);
        QCOMPARE(payload.at("parameters"), Json::parse(validParameters().toStdString()));
        QCOMPARE(payload.size(), std::size_t(4));
        QVERIFY(!client.applyParameters(0, validParameters()));
        QVERIFY(!client.applyParameters(revision, QByteArrayLiteral("{}")));
        QVERIFY(!client.applyParameters(revision, QByteArrayLiteral("{\"x\":1,\"x\":2}")));
        QVERIFY(!client.sendCommand(QStringLiteral("apply_tracking_parameters"), validParameters()));
    }
    void parameterApplyRejectionIsRoutedAck() {
        dt::ControlClient client;
        QSignalSpy status(&client, &dt::ControlClient::statusReady), ack(&client, &dt::ControlClient::commandAck);
        QVERIFY(client.attach(context_)); QTRY_COMPARE_WITH_TIMEOUT(status.size(), 1, 3000);
        scenario_ = QStringLiteral("apply-reject");
        QVERIFY(client.applyParameters(42, validParameters()));
        QTRY_COMPARE_WITH_TIMEOUT(ack.size(), 1, 3000);
        QVERIFY(!ack.at(0).at(2).toBool()); QVERIFY(client.isConnected());
        QCOMPARE(status.size(), 1);
    }
    void parameterApplyTimeoutReadsParametersWithoutRetry() {
        dt::ControlClient client; client.setTimeouts(100ms, 200ms);
        QSignalSpy status(&client, &dt::ControlClient::statusReady), uncertain(&client, &dt::ControlClient::commandUncertain);
        QSignalSpy parameters(&client, &dt::ControlClient::parametersReady);
        QVERIFY(client.attach(context_)); QTRY_COMPARE_WITH_TIMEOUT(status.size(), 1, 3000);
        scenario_ = QStringLiteral("apply-timeout");
        bool blocked = false;
        connect(&client, &dt::ControlClient::commandUncertain, this, [&] { blocked = !client.sendCommand(QStringLiteral("resume")); });
        QVERIFY(client.applyParameters(9007199254740993ULL, validParameters()));
        QVERIFY(client.sendCommand(QStringLiteral("set_target"), QStringLiteral("t")));
        QTRY_COMPARE_WITH_TIMEOUT(uncertain.size(), 1, 3000);
        QTRY_COMPARE_WITH_TIMEOUT(parameters.size(), 1, 3000);
        QVERIFY(blocked); QVERIFY(client.canWrite());
        QCOMPARE(commands_.count(QStringLiteral("apply_tracking_parameters")), 1);
        QCOMPARE(commands_.last(), QStringLiteral("get_tracking_parameters"));
        QVERIFY(!commands_.contains(QStringLiteral("set_target"))); QCOMPARE(status.size(), 1);
    }
    void parameterApplyInvalidAck_data() {
        QTest::addColumn<QString>("scenario");
        QTest::newRow("revision-type") << QStringLiteral("apply-revision");
        QTest::newRow("missing-hash") << QStringLiteral("apply-missing-hash");
    }
    void parameterApplyInvalidAck() {
        QFETCH(QString, scenario);
        dt::ControlClient client; QSignalSpy status(&client, &dt::ControlClient::statusReady);
        QSignalSpy failure(&client, &dt::ControlClient::operationFailed), ack(&client, &dt::ControlClient::commandAck);
        QVERIFY(client.attach(context_)); QTRY_COMPARE_WITH_TIMEOUT(status.size(), 1, 3000);
        scenario_ = scenario;
        QVERIFY(client.applyParameters(42, validParameters()));
        QTRY_COMPARE_WITH_TIMEOUT(failure.size(), 1, 3000);
        QCOMPARE(ack.size(), 0); QVERIFY(!client.isConnected());
    }
    void frozenOriginalBusinessVectors() {
        dt::ControlClient client; QSignalSpy status(&client, &dt::ControlClient::statusReady);
        QSignalSpy ack(&client, &dt::ControlClient::commandAck);
        QVERIFY(client.attach(context_)); QTRY_COMPARE_WITH_TIMEOUT(status.size(), 1, 3000);
        const auto fixture = rt::detail::objectFromFile(rt::pathFromUtf8(AIME_CONTROL_VECTORS_FILE));
        for (const auto &vector : fixture.at("vectors")) {
            const auto command = QString::fromStdString(vector.at("command").get<std::string>());
            QVariant value;
            if (vector.at("value").is_string()) value = QString::fromStdString(vector.at("value").get<std::string>());
            else if (vector.at("value").is_number()) value = vector.at("value").get<double>();
            const auto before = ack.size();
            QVERIFY(client.sendCommand(command, value));
            QTRY_COMPARE_WITH_TIMEOUT(ack.size(), before + 1, 3000);
            QVERIFY(rt::detail::objectFromJson(payloads_.last().toStdString()) == vector.at("payload"));
        }
    }
    void queueBoundAndSensitiveInputs() {
        dt::ControlClient client; QSignalSpy status(&client, &dt::ControlClient::statusReady);
        QVERIFY(client.attach(context_)); QTRY_COMPARE_WITH_TIMEOUT(status.size(), 1, 3000);
        for (const auto &value : {QVariant(true), QVariant(QStringLiteral("1")), QVariant(std::numeric_limits<double>::quiet_NaN()),
                                  QVariant(std::numeric_limits<double>::infinity()), QVariant(-1.0), QVariant(1e100)})
            QVERIFY(!client.sendCommand(QStringLiteral("set_game_sensitivity"), value));
        QVERIFY(!client.sendCommand(QStringLiteral("pause"), 1.0));
        QVERIFY(!client.sendCommand(QStringLiteral("set_target"), QStringLiteral("unknown")));
        for (const auto *target : {"ct", "ct_head", "t", "t_head"})
            QVERIFY(client.sendCommand(QStringLiteral("set_target"), QString::fromLatin1(target)));
        for (int i = 0; i < 59; ++i) QVERIFY(client.sendCommand(QStringLiteral("set_tracking_strength"), 1.0));
        QVERIFY(!client.sendCommand(QStringLiteral("set_tracking_strength"), 1.0));
        QVERIFY(client.sendCommand(QStringLiteral("pause")));
        QVERIFY(client.sendCommand(QStringLiteral("shutdown")));
        QVERIFY(!client.sendCommand(QStringLiteral("pause")));
        client.disconnectCore();
    }
    void ackReentrantDisconnectKeepsSnapshot() {
        dt::ControlClient client; QSignalSpy status(&client, &dt::ControlClient::statusReady);
        QVERIFY(client.attach(context_)); QTRY_COMPARE_WITH_TIMEOUT(status.size(), 1, 3000);
        QByteArray delivered;
        connect(&client, &dt::ControlClient::commandAck, &client, [&] { client.disconnectCore(); });
        connect(&client, &dt::ControlClient::commandAck, this, [&](const QString &, const QByteArray &reply, bool) { delivered = reply; });
        QVERIFY(client.sendCommand(QStringLiteral("pause")));
        QTRY_VERIFY_WITH_TIMEOUT(!delivered.isEmpty(), 1000);
        QVERIFY(rt::detail::objectFromJson(delivered.toStdString()).at("paused").get<bool>());
        QVERIFY(!client.isConnected()); QCOMPARE(status.size(), 1);
    }
    void parameterReadsCoalesceAndKeepStatusSeparate() {
        dt::ControlClient client;
        QSignalSpy status(&client, &dt::ControlClient::statusReady);
        QSignalSpy parameters(&client, &dt::ControlClient::parametersReady);
        QSignalSpy failed(&client, &dt::ControlClient::operationFailed);
        QVERIFY(client.attach(context_));
        QTRY_COMPARE_WITH_TIMEOUT(status.size(), 1, 3000);
        for (int i = 0; i < 100; ++i) QVERIFY(client.refreshParameters());
        QTRY_COMPARE_WITH_TIMEOUT(parameters.size(), 2, 3000);
        QCOMPARE(commands_.count(QStringLiteral("get_tracking_parameters")), 2);
        QCOMPARE(status.size(), 1);
        QCOMPARE(rt::detail::objectFromJson(client.parametersJson().toStdString()).at("revision").get<std::uint64_t>(),
            std::uint64_t{9007199254740993ULL});
        QCOMPARE(failed.size(), 0);
        scenario_ = QStringLiteral("parameter-revision");
        QVERIFY(client.refreshParameters());
        QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, 3000);
        QCOMPARE(parameters.size(), 2);
        QVERIFY(client.parametersJson().isEmpty());
    }
    void malformedReplies_data() {
        QTest::addColumn<QString>("scenario");
        for (const auto *name : {"protocol", "instance", "request", "core", "contract", "not-ready", "secret",
                                 "duplicate", "utf8", "depth", "size", "truncated", "framing", "revision-type",
                                 "namespace", "creation-time", "escaped-secret", "malformed-event"})
            QTest::newRow(name) << QString::fromLatin1(name);
    }
    void malformedReplies() {
        QFETCH(QString, scenario); scenario_ = scenario;
        dt::ControlClient client; QSignalSpy failed(&client, &dt::ControlClient::operationFailed);
        QSignalSpy status(&client, &dt::ControlClient::statusReady);
        QVERIFY(client.attach(context_)); QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, 3000);
        QCOMPARE(status.size(), 0); QVERIFY(!client.isConnected());
        const auto token = QString::fromStdString(rt::detail::objectFromFile(context_.credentials_file).at("auth_token").get<std::string>());
        QVERIFY(!failed.at(0).at(0).toString().contains(token));
    }
    void timeoutRefusalAndReadiness() {
        dt::ControlClient client; QSignalSpy failed(&client, &dt::ControlClient::operationFailed);
        QSignalSpy detailed(&client, &dt::ControlClient::requestFailed);
        scenario_ = QStringLiteral("timeout"); client.setTimeouts(40ms, 80ms);
        int heartbeat = 0; QTimer timer; timer.setInterval(2);
        connect(&timer, &QTimer::timeout, this, [&heartbeat] { ++heartbeat; }); timer.start();
        QVERIFY(client.attach(context_)); QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, 1000);
        QCOMPARE(failed.at(0).at(0).toString(), QStringLiteral("CONTROL_TIMEOUT")); QVERIFY(heartbeat > 5);
        QCOMPARE(detailed.size(), 1); QCOMPARE(detailed.at(0).at(0).toString(), QStringLiteral("CONTROL_TIMEOUT"));
        QVERIFY(!QUuid(detailed.at(0).at(1).toString()).isNull());
        scenario_.clear(); core_->publish("self-test"); QVERIFY(!client.attach(context_));
        core_->publish("ready", server_.serverPort()); server_.close();
        client.setTimeouts(dt::ControlClient::interactionTimeout, dt::ControlClient::handshakeTimeout);
        QVERIFY(client.attach(context_)); QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 3, 3000);
        const auto refusal = failed.at(2).at(0).toString();
        QVERIFY(refusal == QStringLiteral("CONTROL_SOCKET_ERROR") || refusal == QStringLiteral("CONTROL_TIMEOUT"));
        QVERIFY(!client.isConnected());
        QVERIFY_EXCEPTION_THROWN(client.setTimeouts(0ms, 100ms), std::runtime_error);
    }
    void developmentGuiChangeAndFrozenCandidate() {
        scenario_ = QStringLiteral("gui");
        dt::ControlClient client; QSignalSpy status(&client, &dt::ControlClient::statusReady);
        QSignalSpy failed(&client, &dt::ControlClient::operationFailed);
        auto changed = context_; changed.build_id = rt::sha256Text("new GUI aggregate");
        changed.components["desktop"].component_id = rt::sha256Text("new GUI source");
        QVERIFY(client.attach(changed)); QTRY_COMPARE_WITH_TIMEOUT(status.size(), 1, 3000); QCOMPARE(failed.size(), 0);
        client.disconnectCore(); core_.reset();
        const auto oldRoot = root_;
        createCore(true); rt::fs::remove_all(oldRoot);
        QVERIFY(client.attach(context_)); QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, 3000);
        QCOMPARE(status.size(), 1); QVERIFY(!client.isConnected());
    }
};
QTEST_GUILESS_MAIN(ControlClientTests)
#include "ControlClientTests.moc"
