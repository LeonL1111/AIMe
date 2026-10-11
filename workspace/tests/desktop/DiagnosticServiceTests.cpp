/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "DiagnosticService.hpp"
#include "ErrorCode.hpp"
#include "JsonSupport.hpp"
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
        const auto file = dt::DiagnosticService::write(ctx, {error}, logs);
        const auto bytes = dt::storage::read(ctx, rt::fs::path(file.toStdWString()));
        const auto doc = Json::parse(bytes.toStdString());
        rt::detail::keysExactly(doc, {"schema", "event_id", "created_at", "identity", "components", "dependency_hashes", "errors", "selected_logs"});
        QCOMPARE(doc.at("selected_logs").size(), std::size_t{3}); QCOMPARE(doc.at("errors").size(), std::size_t{1});
        QCOMPARE(doc.at("errors").at(0).at("request_id").get<std::string>(), std::string("request-one"));
        QCOMPARE(doc.at("components").at("desktop").at("sha256").get<std::string>(), std::string(64, 'a'));
        for (const auto *secret : {token.c_str(), "abc-secret", "key-secret", "pw-secret", "bearer-secret", "pem-secret", "Private Name", "C:/Users", "arbitrary injected"})
            QVERIFY2(!bytes.contains(secret), secret);
        const auto plain = dt::DiagnosticService::write(ctx, {}, {});
        const auto empty = Json::parse(dt::storage::read(ctx, rt::fs::path(plain.toStdWString())).toStdString());
        QVERIFY(empty.at("selected_logs").empty()); QVERIFY(empty.at("errors").empty());
        QDirIterator files(QString::fromStdWString((ctx.data_root / "diagnostics").native()), QDir::Files, QDirIterator::Subdirectories);
        int count = 0; while (files.hasNext()) { files.next(); QCOMPARE(files.fileName(), QStringLiteral("diagnostic.json")); ++count; }
        QCOMPARE(count, 2);
        } catch (const std::exception &error) { QFAIL(error.what()); }
    }
    void directoryBoundaryAndDiskWriteFailures() {
        QTemporaryDir dir; QVERIFY(dir.isValid()); auto ctx = context(dir.path());
        const auto obstruction = ctx.data_root / "diagnostics";
        dt::storage::atomicWrite(ctx, obstruction, "obstruction", "TEST");
        rejects([&] { dt::DiagnosticService::write(ctx, {}, {}); }, "CTX_DIRECTORY_MISSING");
        QVERIFY(QFile::remove(dt::storage::name(obstruction)));
        auto protectedCtx = ctx; protectedCtx.protected_roots.push_back(ctx.data_root);
        rejects([&] { dt::DiagnosticService::write(protectedCtx, {}, {}); }, "CTX_PROTECTED_ROOT");
        const auto cancel = [](std::string_view phase, QSaveFile *file) {
            if (phase == "DIAGNOSTIC_written") file->cancelWriting();
        };
        rejects([&] { dt::DiagnosticService::write(ctx, {}, {}, cancel); }, "STORE_WRITE_COMMIT");
        QDirIterator files(dt::storage::name(obstruction), {"diagnostic.json"}, QDir::Files, QDirIterator::Subdirectories);
        QVERIFY(!files.hasNext());
        const auto diskFull = [](std::string_view phase, QSaveFile *) {
            if (phase == "DIAGNOSTIC_partial") throw std::runtime_error("STORE_WRITE:4"); // QFileDevice::ResourceError fault seam.
        };
        rejects([&] { dt::DiagnosticService::write(ctx, {}, {}, diskFull); }, "STORE_WRITE:4");
        QDirIterator after(dt::storage::name(obstruction), {"diagnostic.json"}, QDir::Files, QDirIterator::Subdirectories);
        QVERIFY(!after.hasNext());
    }
    void corruptCredentialRefusesExport() {
        QTemporaryDir dir; QVERIFY(dir.isValid()); auto ctx = context(dir.path());
        ctx.credentials_file = ctx.data_root / "credentials.json";
        dt::storage::atomicWrite(ctx, ctx.credentials_file, "{}", "TEST");
        rejects([&] { dt::DiagnosticService::write(ctx, {}, {}); }, "DIAGNOSTIC_CREDENTIALS");
        QVERIFY(!rt::fs::exists(ctx.data_root / "diagnostics"));
    }
    void boundedAndAsync() {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const auto ctx = context(dir.path());
        QList<dt::PresentedError> errors; for (int i = 0; i < 65; ++i) errors.append(dt::ErrorPresenter::describe("STORE_READ", "load"));
        rejects([&] { dt::DiagnosticService::write(ctx, errors, {}); }, "DIAGNOSTIC_LIMIT");
        dt::DiagnosticService service; QSignalSpy done(&service, &dt::DiagnosticService::exported);
        QSignalSpy failed(&service, &dt::DiagnosticService::failed);
        QVERIFY(service.exportSelected(ctx, {}, {})); QVERIFY(service.busy()); QVERIFY(!service.exportSelected(ctx, {}, {}));
        QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 5000); QVERIFY(!service.busy()); QCOMPARE(failed.size(), 0);
        auto broken = ctx; broken.protected_roots.push_back(ctx.data_root);
        QVERIFY(service.exportSelected(broken, {}, {})); QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, 5000);
        QVERIFY(!service.busy()); QCOMPARE(done.size(), 1);
    }
};
QTEST_GUILESS_MAIN(DiagnosticServiceTests)
#include "DiagnosticServiceTests.moc"
