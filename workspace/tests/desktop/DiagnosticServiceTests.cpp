/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "DiagnosticService.hpp"
#include "ErrorCode.hpp"
#include "JsonSupport.hpp"
#include "RuntimeLog.hpp"
#include <QDirIterator>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

namespace dt = aime::desktop;
namespace rt = aime::runtime;
using rt::detail::Json;
namespace {
rt::RuntimeContext context(const QString &root) {
    rt::RuntimeContext value;
    value.data_root = rt::fs::path(root.toStdWString()) / L"数据 空格";
    value.package_root = rt::fs::path(root.toStdWString()) / "payload";
    value.app_version = "v2.1"; value.runtime_id = "r2"; value.mode = "test";
    value.namespace_id = "test.unit"; value.instance_id = "10000000-0000-4000-8000-000000000001";
    value.build_id = "unit-build";
    value.components["desktop"] = {"desktop.component", std::string(64, 'a'), rt::fs::path(L"C:/Users/Private Name/payload/AIMe.exe")};
    dt::storage::directory(value, value.data_root);
    return value;
}
template<class F> void rejects(F operation, const std::string &code) {
    bool caught = false;
    try { operation(); }
    catch (const std::exception &error) { caught = true; QVERIFY2(std::string(error.what()).starts_with(code), error.what()); }
    QVERIFY(caught);
}
}
class DiagnosticServiceTests final : public QObject {
    Q_OBJECT
private slots:
    void knownSummaryAndRawRecordAreExportedTogether() {
        QTemporaryDir directory; QVERIFY(directory.isValid()); const auto ctx = context(directory.path());
        dt::LogEntry entry; entry.time = QStringLiteral("2026-10-15T01:00:00Z"); entry.level = QStringLiteral("info");
        entry.module = QStringLiteral("core.control"); entry.producer = QStringLiteral("core");
        entry.instance = QString::fromStdString(ctx.instance_id); entry.message = QStringLiteral("set_target succeeded elapsed_ms=2");
        const auto path = dt::DiagnosticService::write(ctx, {}, {entry}, {false, 1, 0});
        const auto document = rt::detail::objectFromFile(rt::fs::path(path.toStdWString()));
        QCOMPARE(document.at("logs").at(0).at("message").get<std::string>(), entry.message.toStdString());
        QCOMPARE(document.at("logs").at(0).at("summary").get<std::string>(), dt::LogModel::summary(entry).toStdString());
    }
    void inputEvidenceDoesNotClaimGameEffectAndPreservesNativeStatus() {
        Json input = {{"schema", "aime.v2.input-backend.v1"}, {"revision", std::uint64_t{3}}, {"supported", true},
            {"requested_backend", "logitech"}, {"active_backend", "logitech"}, {"stage", "ready"},
            {"effect", "unverified"}, {"error_code", ""}, {"native_domain", "none"}, {"native_value", nullptr},
            {"event", nullptr}, {"operation", nullptr}};
        auto text = dt::DiagnosticService::inputBackendText(QByteArray::fromStdString(input.dump()));
        QVERIFY(text.contains(QStringLiteral("Logitech · 已初始化"))); QVERIFY(text.contains(QStringLiteral("实际输入效果待验证")));
        QVERIFY(text.contains(QStringLiteral("端点归属、驱动活动及目标游戏接收：未知")));
        input["effect"] = "api_accepted";
        text = dt::DiagnosticService::inputBackendText(QByteArray::fromStdString(input.dump()));
        QVERIFY(text.contains(QStringLiteral("接口接受，实际输入效果待验证")));
        input["effect"] = "desktop_observed";
        text = dt::DiagnosticService::inputBackendText(QByteArray::fromStdString(input.dump()));
        QVERIFY(text.contains(QStringLiteral("已观察到桌面位移；游戏内效果需实测确认")));
        input["effect"] = "not_observed";
        QVERIFY(dt::DiagnosticService::inputBackendText(QByteArray::fromStdString(input.dump())).contains(QStringLiteral("未观察到桌面位移")));
        input["effect"] = "inconclusive";
        input["error_code"] = "INPUT_BACKEND_INIT_FAILED"; input["native_domain"] = "IbInputSimulator"; input["native_value"] = "7";
        text = dt::DiagnosticService::inputBackendText(QByteArray::fromStdString(input.dump()));
        QVERIFY(text.contains(QStringLiteral("结果不确定"))); QVERIFY(text.contains(QStringLiteral("IbInputSimulator:7")));
        QVERIFY(!text.contains(QStringLiteral("Win32:7")));
        input["operation"] = {{"operation_id", "cancelled-observation"}, {"state", "cancelling"}};
        QVERIFY(dt::DiagnosticService::inputBackendText(QByteArray::fromStdString(input.dump())).contains(QStringLiteral("正在取消并恢复鼠标位置")));
    }
    void repeatedFaultReturnsIdentityUsedByPresentationAndExport() {
        QTemporaryDir dir; QVERIFY(dir.isValid()); auto ctx = context(dir.path()); ctx.logs_root = ctx.data_root / "logs";
        rt::LogOptions options; options.event_clock = [] { return std::chrono::steady_clock::time_point{}; };
        rt::RuntimeLog source(ctx, "core", options);
        rt::ErrorEvent event; event.event_id = "source-first-event"; event.code = "INPUT_DISPATCH_FAILED";
        event.module = rt::ErrorModule::Input; event.stage = rt::ErrorStage::Dispatch;
        QVERIFY(source.writeEvent(event)); event.event_id = "new-repeated-fault-id";
        QVERIFY(source.writeEvent(event)); QCOMPARE(event.event_id, std::string("source-first-event"));
        QCOMPARE(event.occurrence_count, std::uint64_t{2}); QVERIFY(source.flush());
        const auto error = dt::ErrorPresenter::describe(event, QString::fromStdString(ctx.instance_id));
        dt::LogEntry entry{{}, "error", "input", "core", {}, "INPUT_DISPATCH_FAILED"};
        entry.event = event; entry.sourceSchema = "aime.v2.log.v2";
        const auto path = dt::DiagnosticService::write(ctx, {error}, {entry}, {false, 1, 0});
        const auto document = Json::parse(dt::storage::read(ctx, rt::fs::path(path.toStdWString())).toStdString());
        const auto record = Json::parse(dt::storage::read(ctx, source.file()).toStdString());
        QVERIFY(record.at("event").at("event_id") == document.at("errors").at(0).at("event_id"));
        QVERIFY(record.at("event").at("event_id") == document.at("logs").at(0).at("event").at("event_id"));
    }
    void eventIdentityNativeDomainsAndLegacyExport() {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const auto ctx = context(dir.path());
        const QList<std::pair<rt::NativeErrorDomain, std::int64_t>> domains = {
            {rt::NativeErrorDomain::Win32, 5}, {rt::NativeErrorDomain::NTSTATUS, 3221225781LL},
            {rt::NativeErrorDomain::HRESULT, -2147467259LL}, {rt::NativeErrorDomain::IbInputSimulator, -7}};
        QList<dt::PresentedError> errors; QList<dt::LogEntry> selected;
        for (const auto &[domain, native] : domains) {
            rt::ErrorEvent event; event.event_id = std::string("source-") + rt::errorName(domain);
            event.module = rt::ErrorModule::Input; event.stage = rt::ErrorStage::Initialize;
            event.code = "INPUT_BACKEND_INIT_FAILED"; event.native_domain = domain; event.native_value = native;
            event.backend = rt::InputBackend::Logitech; event.request_id = "input-request";
            event.operation_id = "input-operation"; event.parent_event_id = "first-cause";
            const auto error = dt::ErrorPresenter::describe(event, QString::fromStdString(ctx.instance_id));
            QCOMPARE(error.eventId.toStdString(), event.event_id);
            QCOMPARE(error.nativeDomain, QString::fromLatin1(rt::errorName(domain)));
            QCOMPARE(error.nativeCode.toStdString(), std::to_string(native)); QVERIFY(error.reason.contains(QStringLiteral("初始化")));
            errors.append(error);
            dt::LogEntry entry{"2026-10-13T01:00:00Z", "error", "input", "core", QString::fromStdString(ctx.instance_id), "source", true, true};
            entry.event = event; entry.sourceSchema = "aime.v2.log.v2"; selected.append(entry);
        }
        selected.append({"2026-10-13T01:00:00Z", "info", "legacy", "core", {}, "old record"});
        const auto file = dt::DiagnosticService::write(ctx, errors, selected, {false, selected.size(), 0});
        const auto doc = Json::parse(dt::storage::read(ctx, rt::fs::path(file.toStdWString())).toStdString());
        QCOMPARE(doc.at("schema").get<std::string>(), std::string("aime.v2.diagnostic.v3"));
        for (std::size_t index = 0; index < 4; ++index) {
            const auto &error = doc.at("errors").at(index); const auto &log = doc.at("logs").at(index);
            QVERIFY(error.at("event_id") == log.at("event").at("event_id"));
            QVERIFY(error.at("event") == log.at("event"));
            QVERIFY(error.at("native_domain") == log.at("event").at("native_domain"));
            QVERIFY(error.at("native_code") == log.at("event").at("native_value"));
            QVERIFY(log.at("truncated") == true && log.at("encoding_replaced") == true);
            QVERIFY(rt::serializeErrorEvent(rt::parseErrorEvent(log.at("event").dump())) == log.at("event").dump());
        }
        QVERIFY(doc.at("logs").back().at("event").is_null());
        QCOMPARE(doc.at("logs").back().at("source_schema").get<std::string>(), std::string("aime.v2.log.v1"));
        auto invalid = selected.front(); invalid.sourceSchema = "aime.v2.log.v1";
        rejects([&] { dt::DiagnosticService::write(ctx, {}, {invalid}, {false, 1, 0}); }, "DIAGNOSTIC_LOG_EVENT");
        invalid = selected.front(); invalid.event->event_id = "C:/Users/Private";
        rejects([&] { dt::DiagnosticService::write(ctx, {}, {invalid}, {false, 1, 0}); }, "ERROR_EVENT_FIELDS");
        auto legacy = dt::ErrorPresenter::describe("CORE_PROCESS_EXITED:5", "core-exit"); legacy.nativeDomain = "HRESULT";
        const auto legacyFile = dt::DiagnosticService::write(ctx, {legacy}, {}, {false, 0, 0});
        const auto legacyDoc = Json::parse(dt::storage::read(ctx, rt::fs::path(legacyFile.toStdWString())).toStdString());
        QCOMPARE(legacyDoc.at("errors").at(0).at("native_domain").get<std::string>(), std::string("HRESULT"));
    }
    void successfulEventsKeepTheirOperationMeaning() {
        struct Case { const char *code; rt::ErrorStage stage; const char *reason; };
        const Case cases[] = {
            {"INPUT_BACKEND_READY", rt::ErrorStage::Initialize, "输入后端已初始化。"},
            {"INPUT_BACKEND_READY", rt::ErrorStage::SwitchBackend, "输入后端已切换。"},
            {"INPUT_BACKEND_READY", rt::ErrorStage::Connect, "输入后端已就绪。"},
            {"INPUT_DESKTOP_OBSERVED", rt::ErrorStage::Verify, "受控输入验证已观察到预期桌面效果。"},
            {"INPUT_DISPATCH_FAILED", rt::ErrorStage::Dispatch, "输入分发已恢复。"},
            {"CORE_FUTURE_READY", rt::ErrorStage::Initialize, "操作已完成；当前事件代码尚无专用说明。"},
            {"INPUT_DEVICE_OPEN_FAILED", rt::ErrorStage::Verify, "操作已完成；当前事件代码尚无专用说明。"}
        };
        rt::ErrorEvent event; event.event_id = "successful-event";
        event.state = rt::ErrorState::Ready; event.result = rt::ErrorResult::Succeeded;
        event.native_domain = rt::NativeErrorDomain::IbInputSimulator; event.native_value = -7;
        for (const auto &value : cases) {
            event.code = value.code; event.stage = value.stage;
            const auto presented = dt::ErrorPresenter::describe(event, QStringLiteral("instance"));
            QCOMPARE(presented.reason, QString::fromUtf8(value.reason)); QVERIFY(!presented.action.isEmpty());
            QCOMPARE(presented.eventId, QString::fromStdString(event.event_id));
            QCOMPARE(presented.nativeCode, QStringLiteral("-7"));
            QVERIFY(presented.event->native_value == event.native_value);
            QCOMPARE(presented.event->result, rt::ErrorResult::Succeeded);
        }
        event.code = "INPUT_DISPATCH_FAILED"; event.result = rt::ErrorResult::Failed; event.state = rt::ErrorState::Failed;
        QCOMPARE(dt::ErrorPresenter::describe(event).reason, QStringLiteral("输入驱动拒绝本次派发，当前控制需求已停止。"));
        event.code = "INPUT_EFFECT_INCONCLUSIVE"; event.result = rt::ErrorResult::Cancelled;
        QCOMPARE(dt::ErrorPresenter::describe(event).reason, QStringLiteral("操作已取消。"));
    }
    void catalogHasChineseActionsAndEventsRejectSecrets() {
        for (const auto *code : rt::errorCodeCatalog) {
            const auto error = dt::ErrorPresenter::describe(QString::fromLatin1(code), "initialize");
            QVERIFY(!error.reason.contains(QStringLiteral("尚无专用说明"))); QVERIFY(!error.action.isEmpty());
        }
        QTemporaryDir dir; QVERIFY(dir.isValid()); auto ctx = context(dir.path());
        ctx.credentials_file = ctx.data_root / "credentials.json";
        dt::storage::atomicWrite(ctx, ctx.credentials_file, QByteArray::fromStdString(Json{{"schema", "aime.v2.credentials.v1"},
            {"namespace_id", ctx.namespace_id}, {"instance_id", ctx.instance_id}, {"auth_token", "diagnostic-event-secret"}}.dump()), "TEST");
        rt::ErrorEvent event; event.event_id = "diagnostic-event-secret"; event.code = "INPUT_DEVICE_NOT_FOUND";
        const auto error = dt::ErrorPresenter::describe(event);
        rejects([&] { dt::DiagnosticService::write(ctx, {error}, {}, {false, 0, 0}); }, "DIAGNOSTIC_EVENT_SECRET");
    }
    void faultMatrix() {
        const QList<std::pair<QString, QString>> cases = {
            {"CTX_PATH_ESCAPE", "路径"}, {"CORE_DLL_LOAD", "运行库"}, {"CORE_CUDA_DEVICE", "GPU"},
            {"CORE_MODEL_SEMANTICS", "模型"}, {"CORE_HARDWARE_BUSY", "占用"}, {"CONTROL_CORE_IDENTITY", "身份"},
            {"CONTROL_CREDENTIALS", "凭据"}, {"CONTROL_AUTHENTICATION", "身份验证"}, {"CTRL_AUTH_REJECTED", "身份验证"},
            {"CONTROL_RESPONSE_ROUTE", "控制"}, {"PROFILE_REVISION_CHANGED", "配置"},
            {"STORE_WRITE:4", "文件"}, {"CONTROL_BENCHMARK_PROTECTED", "Benchmark"},
            {"PACKAGE_MEMBER_CRC", "结果包"}, {"BENCH_CORE_CAPABILITIES", "Benchmark"}, {"DIAGNOSTIC_SIZE", "诊断"},
            {"CORE_PROCESS_EXITED:3221225781", "运行库"}};
        for (const auto &[code, expected] : cases) {
            const auto error = dt::ErrorPresenter::describe(code, "actual-operation-stage", "instance-id", "request-id", "operation-id");
            QVERIFY2(error.reason.contains(expected), qPrintable(dt::ErrorPresenter::text(error)));
            QCOMPARE(error.stage, QStringLiteral("actual-operation-stage"));
            QCOMPARE(error.instanceId, QStringLiteral("instance-id")); QCOMPARE(error.requestId, QStringLiteral("request-id"));
            QVERIFY(!error.action.isEmpty()); QVERIFY(!error.eventId.isEmpty());
        }
        const auto native = dt::ErrorPresenter::describe("PROCESS_CREATE:5", "core-launch");
        const auto authentication = dt::ErrorPresenter::describe("CONTROL_AUTHENTICATION", "control-request");
        QVERIFY(authentication.action.contains(QStringLiteral("诊断页")));
        QVERIFY(authentication.action.contains(QStringLiteral("不要复制或手动编辑凭据")));
        QCOMPARE(native.nativeCode, QStringLiteral("5")); QCOMPARE(native.nativeDomain, QStringLiteral("Win32"));
        const auto library = dt::ErrorPresenter::describe("STORE_WRITE:4", "settings-save");
        QCOMPARE(library.nativeDomain, QStringLiteral("QFileDevice"));
        QCOMPARE(dt::ErrorPresenter::describe("CORE_PROCESS_EXITED:3221225781", "core-exit").nativeDomain, QStringLiteral("NTSTATUS"));
    }
    void unknownAndUntrustedErrors() {
        for (const auto &raw : {QStringLiteral("new vendor error C:/Users/Alice auth_token=secret"),
                QStringLiteral("CORE_DLL_LOAD:secret"), QString(10000, QLatin1Char('A'))}) {
            const auto error = dt::ErrorPresenter::describe(raw, "C:/Users/Alice", "token=secret");
            QCOMPARE(error.code, QStringLiteral("UNKNOWN_ERROR")); QCOMPARE(error.stage, QStringLiteral("unknown"));
            QVERIFY(error.instanceId.isEmpty()); QVERIFY(!dt::ErrorPresenter::text(error).contains("secret"));
        }
        const auto unknown = dt::ErrorPresenter::describe("FUTURE_NEW_ERROR", "new-stage");
        QVERIFY(!unknown.reason.isEmpty()); QVERIFY(!unknown.action.isEmpty());
        QCOMPARE(rt::stableErrorCode("CORE_DLL_LOAD:126", "UNKNOWN_ERROR"), std::string("CORE_DLL_LOAD:126"));
        QCOMPARE(rt::stableErrorCode("DLL missing: C:/Users/Alice", "CORE_LOADER_FAILED"), std::string("CORE_LOADER_FAILED"));
    }
    void importAndExportAreNotPortErrors() {
        const auto invalid = dt::ErrorPresenter::describe("IMPORT_JSON_INVALID", "apply");
        QCOMPARE(invalid.code, QStringLiteral("IMPORT_JSON_INVALID"));
        QCOMPARE(invalid.reason, QStringLiteral("所选文件不是有效的 JSON 配置，导入未完成。"));
        QVERIFY(invalid.action.contains(QStringLiteral("当前配置已保留")));
        for (const auto &code : {"CONFIG_IMPORT_SCHEMA", "PROFILE_EXPORT_NO_SAVED", "FUTURE_EXPORT_ERROR"}) {
            const auto error = dt::ErrorPresenter::describe(QString::fromLatin1(code), "apply");
            QVERIFY2(!error.reason.contains(QStringLiteral("控制端口")), qPrintable(error.reason));
        }
        QVERIFY(dt::ErrorPresenter::describe("CORE_PORT_BUSY", "connect").reason.contains(QStringLiteral("控制端口")));
    }
    void allowlistAndSecrets() {
        try {
        QTemporaryDir dir; QVERIFY(dir.isValid()); auto ctx = context(dir.path());
        ctx.credentials_file = ctx.data_root / "credentials.json";
        const std::string token = "active-secret-credential-1234";
        const Json credentials{{"schema", "aime.v2.credentials.v1"}, {"namespace_id", ctx.namespace_id},
            {"instance_id", ctx.instance_id}, {"auth_token", token}};
        dt::storage::atomicWrite(ctx, ctx.credentials_file, QByteArray::fromStdString(credentials.dump()), "TEST");
        auto error = dt::ErrorPresenter::describe("STORE_WRITE:4", "settings-save", QString::fromStdString(ctx.instance_id), "request-one", "save-one");
        error.reason = "arbitrary injected private payload"; error.action = "C:/Users/Alice/private";
        QList<dt::LogEntry> logs{{"2026-10-05T01:00:00Z", "error", "module", "desktop", QString::fromStdString(ctx.instance_id),
            QString::fromStdString(token) + " auth_token=abc-secret private_key=key-secret password=pw-secret"},
            {{}, "error", "module", "core", {}, "opened C:/Users/Private Name/private/file.txt"},
            {{}, "warning", "module", "benchmark", {}, "Bearer bearer-secret\n-----BEGIN PRIVATE KEY-----\npem-secret\n-----END PRIVATE KEY-----"}};
        const auto file = dt::DiagnosticService::write(ctx, {error}, logs, {false, logs.size(), 0});
        const auto bytes = dt::storage::read(ctx, rt::fs::path(file.toStdWString()));
        const auto doc = Json::parse(bytes.toStdString());
        rt::detail::keysExactly(doc, {"schema", "event_id", "created_at", "identity", "components", "dependency_hashes", "errors", "logs", "scope"});
        QCOMPARE(doc.at("logs").size(), std::size_t{3}); QCOMPARE(doc.at("errors").size(), std::size_t{1});
        QCOMPARE(doc.at("errors").at(0).at("request_id").get<std::string>(), std::string("request-one"));
        QCOMPARE(doc.at("components").at("desktop").at("sha256").get<std::string>(), std::string(64, 'a'));
        for (const auto *secret : {token.c_str(), "abc-secret", "key-secret", "pw-secret", "bearer-secret", "pem-secret", "Private Name", "C:/Users", "arbitrary injected"})
            QVERIFY2(!bytes.contains(secret), secret);
        const auto plain = dt::DiagnosticService::write(ctx, {}, {}, {false, 0, 0});
        const auto empty = Json::parse(dt::storage::read(ctx, rt::fs::path(plain.toStdWString())).toStdString());
        QVERIFY(empty.at("logs").empty()); QVERIFY(empty.at("errors").empty());
        QDirIterator files(QString::fromStdWString((ctx.data_root / "diagnostics").native()), QDir::Files, QDirIterator::Subdirectories);
        int count = 0; while (files.hasNext()) { files.next(); QCOMPARE(files.fileName(), QStringLiteral("diagnostic.json")); ++count; }
        QCOMPARE(count, 2);
        } catch (const std::exception &error) { QFAIL(error.what()); }
    }
    void directoryBoundaryAndDiskWriteFailures() {
        QTemporaryDir dir; QVERIFY(dir.isValid()); auto ctx = context(dir.path());
        const auto obstruction = ctx.data_root / "diagnostics";
        dt::storage::atomicWrite(ctx, obstruction, "obstruction", "TEST");
        rejects([&] { dt::DiagnosticService::write(ctx, {}, {}, {false, 0, 0}); }, "CTX_DIRECTORY_MISSING");
        QVERIFY(QFile::remove(dt::storage::name(obstruction)));
        auto protectedCtx = ctx; protectedCtx.protected_roots.push_back(ctx.data_root);
        rejects([&] { dt::DiagnosticService::write(protectedCtx, {}, {}, {false, 0, 0}); }, "CTX_PROTECTED_ROOT");
        const auto cancel = [](std::string_view phase, QSaveFile *file) {
            if (phase == "DIAGNOSTIC_written") file->cancelWriting();
        };
        rejects([&] { dt::DiagnosticService::write(ctx, {}, {}, {false, 0, 0}, cancel); }, "STORE_WRITE_COMMIT");
        QDirIterator files(dt::storage::name(obstruction), {"diagnostic.json"}, QDir::Files, QDirIterator::Subdirectories);
        QVERIFY(!files.hasNext());
        const auto diskFull = [](std::string_view phase, QSaveFile *) {
            if (phase == "DIAGNOSTIC_partial") throw std::runtime_error("STORE_WRITE:4"); // QFileDevice::ResourceError fault seam.
        };
        rejects([&] { dt::DiagnosticService::write(ctx, {}, {}, {false, 0, 0}, diskFull); }, "STORE_WRITE:4");
        QDirIterator after(dt::storage::name(obstruction), {"diagnostic.json"}, QDir::Files, QDirIterator::Subdirectories);
        QVERIFY(!after.hasNext());
    }
    void corruptCredentialRefusesExport() {
        QTemporaryDir dir; QVERIFY(dir.isValid()); auto ctx = context(dir.path());
        ctx.credentials_file = ctx.data_root / "credentials.json";
        dt::storage::atomicWrite(ctx, ctx.credentials_file, "{}", "TEST");
        rejects([&] { dt::DiagnosticService::write(ctx, {}, {}, {false, 0, 0}); }, "DIAGNOSTIC_CREDENTIALS");
        QVERIFY(!rt::fs::exists(ctx.data_root / "diagnostics"));
    }
    void boundedAndAsync() {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const auto ctx = context(dir.path());
        QList<dt::PresentedError> errors; for (int i = 0; i <= dt::LogModel::maximumEntries; ++i) errors.append(dt::ErrorPresenter::describe("STORE_READ", "load"));
        rejects([&] { dt::DiagnosticService::write(ctx, errors, {}, {false, 0, 0}); }, "DIAGNOSTIC_LIMIT");
        dt::DiagnosticService service; QSignalSpy done(&service, &dt::DiagnosticService::exported);
        QSignalSpy failed(&service, &dt::DiagnosticService::failed);
        QVERIFY(service.exportSelected(ctx, {}, {}, {false, 0, 0})); QVERIFY(service.busy()); QVERIFY(!service.exportSelected(ctx, {}, {}, {false, 0, 0}));
        QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 5000); QVERIFY(!service.busy()); QCOMPARE(failed.size(), 0);
        auto broken = ctx; broken.protected_roots.push_back(ctx.data_root);
        QVERIFY(service.exportSelected(broken, {}, {}, {false, 0, 0})); QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, 5000);
        QVERIFY(!service.busy()); QCOMPARE(done.size(), 1);
    }
    void legalFullBatchUsesBoundedReadbackAndKeepsDefaultStoreLimit() {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const auto ctx = context(dir.path());
        QList<dt::LogEntry> logs; QList<dt::PresentedError> errors;
        for (int index = 0; index < dt::LogModel::maximumEntries; ++index) {
            rt::ErrorEvent event;
            const auto suffix = std::to_string(index);
            event.event_id = std::string(128 - suffix.size(), 'e') + suffix;
            event.parent_event_id = std::string(128, 'p'); event.request_id = std::string(128, 'r');
            event.operation_id = std::string(128, 'o'); event.code = "INPUT_EFFECT_INCONCLUSIVE";
            event.module = rt::ErrorModule::Input; event.stage = rt::ErrorStage::Verify;
            event.result = rt::ErrorResult::Inconclusive;
            event.native_domain = rt::NativeErrorDomain::HRESULT; event.native_value = INT64_MIN;
            dt::LogEntry entry{QString(64, QLatin1Char('t')), "warning", "input", "core", QString(128, QLatin1Char('i')),
                QString(65536, QChar(u'测')), false, index % 2 == 0};
            entry.event = event; entry.sourceSchema = "aime.v2.log.v2";
            errors.append(dt::ErrorPresenter::describe(event, entry.instance)); logs.append(std::move(entry));
        }
        const auto file = dt::DiagnosticService::write(ctx, errors, logs, {false, logs.size(), 123});
        const auto path = rt::fs::path(file.toStdWString());
        const auto bytes = dt::storage::read(ctx, path, dt::DiagnosticService::maximumOutputBytes);
        QVERIFY(bytes.size() > 1024 * 1024); QVERIFY(bytes.size() <= dt::DiagnosticService::maximumOutputBytes);
        const auto doc = Json::parse(bytes.toStdString());
        QCOMPARE(doc.at("logs").size(), std::size_t{1000}); QCOMPARE(doc.at("errors").size(), std::size_t{1000});
        const auto &scope = doc.at("scope");
        rt::detail::keysExactly(scope, {"kind", "loaded_count", "exported_count", "evicted_count", "truncated_count", "encoding_replaced_count", "disk_history_complete"});
        QCOMPARE(scope.at("kind").get<std::string>(), std::string("loaded_all"));
        QCOMPARE(scope.at("loaded_count").get<int>(), 1000); QCOMPARE(scope.at("exported_count").get<int>(), 1000);
        QCOMPARE(scope.at("evicted_count").get<int>(), 123); QCOMPARE(scope.at("truncated_count").get<int>(), 1000);
        QCOMPARE(scope.at("encoding_replaced_count").get<int>(), 500); QVERIFY(scope.at("disk_history_complete") == false);
        QCOMPARE(doc.at("logs").at(0).at("summary").get<std::string>(),
            (QStringLiteral("INPUT_EFFECT_INCONCLUSIVE · ") + dt::ErrorPresenter::describe(*logs.first().event).reason).toStdString());
        QVERIFY(doc.at("logs").at(0).at("event").at("native_value") == std::to_string(INT64_MIN));
        rejects([&] { dt::storage::read(ctx, path); }, "STORE_READ");
        rejects([&] { dt::storage::read(ctx, path, 0); }, "STORE_LIMIT");
        rejects([&] { dt::storage::read(ctx, path, dt::storage::maximumFileBytes + 1); }, "STORE_LIMIT");
        const auto settings = ctx.data_root / "settings-limit.json";
        rejects([&] { dt::storage::atomicWrite(ctx, settings, QByteArray(1024 * 1024 + 1, 'x'), "TEST"); }, "STORE_SIZE");
        QVERIFY(!rt::fs::exists(settings));
        rejects([&] { dt::storage::atomicWrite(ctx, settings, "x", "TEST", {}, -1); }, "STORE_LIMIT");
        rejects([&] { dt::DiagnosticService::write(ctx, {}, {}, {true, 0, 0}); }, "DIAGNOSTIC_RANGE");
        rejects([&] { dt::DiagnosticService::write(ctx, {}, {logs.first()}, {false, 2, 0}); }, "DIAGNOSTIC_RANGE");
        auto invalid = logs.first(); invalid.message += QLatin1Char('x');
        rejects([&] { dt::DiagnosticService::write(ctx, {}, {invalid}, {false, 1, 0}); }, "DIAGNOSTIC_LOG_ENTRY");
        logs.append(logs.first());
        rejects([&] { dt::DiagnosticService::write(ctx, {}, logs, {false, logs.size(), 0}); }, "DIAGNOSTIC_LIMIT");
    }
    void readbackMismatchAndDirectoryFailureKeepAccurateMeaning() {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const auto ctx = context(dir.path());
        const auto corrupt = [&](std::string_view phase, QSaveFile *) {
            if (phase != "DIAGNOSTIC_committed") return;
            QDirIterator files(dt::storage::name(ctx.data_root / "diagnostics"), {"diagnostic.json"}, QDir::Files, QDirIterator::Subdirectories);
            QVERIFY(files.hasNext());
            dt::storage::atomicWrite(ctx, rt::fs::path(files.next().toStdWString()), "corrupted", "TEST");
        };
        rejects([&] { dt::DiagnosticService::write(ctx, {}, {}, {false, 0, 0}, corrupt); }, "DIAGNOSTIC_READBACK");
        const auto error = dt::ErrorPresenter::describe("DIAGNOSTIC_OPEN_DIRECTORY_FAILED", "diagnostic-open");
        QVERIFY(error.reason.contains(QStringLiteral("已保存"))); QVERIFY(error.action.contains(QStringLiteral("复制保存路径")));
    }
};
QTEST_GUILESS_MAIN(DiagnosticServiceTests)
#include "DiagnosticServiceTests.moc"
