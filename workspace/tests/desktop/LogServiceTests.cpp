/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "../../desktop/services/LogService.hpp"
#include "RuntimeLog.hpp"
#include "JsonSupport.hpp"
#include "WindowsPath.hpp"
#include <Windows.h>
#include <QAbstractItemModelTester>
#include <QDir>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

namespace rt = aime::runtime;
namespace dt = aime::desktop;
using rt::detail::Json;
namespace {
rt::RuntimeContext context(const QTemporaryDir &directory) {
    rt::RuntimeContext value;
    value.package_root = rt::currentExecutable().parent_path();
    value.data_root = rt::fs::path(directory.path().toStdWString());
    value.logs_root = value.data_root / "logs"; value.state_root = value.data_root / "state";
    value.credentials_file = value.state_root / "credentials.json";
    value.instance_id = "gui-log-test"; value.namespace_id = "test:logs"; value.build_id = rt::sha256Text("logs");
    rt::fs::create_directories(value.logs_root); rt::fs::create_directories(value.state_root);
    rt::writeRuntimeJson(value, value.credentials_file, Json{{"schema", "aime.v2.credentials.v1"},
        {"namespace_id", value.namespace_id}, {"instance_id", value.instance_id}, {"auth_token", "fixture-gui-secret-token"}}.dump());
    return value;
}
QByteArray record(const rt::RuntimeContext &value, const std::string &message, const std::string &producer = "core") {
    return QByteArray::fromStdString(Json{{"schema", "aime.v2.log.v1"}, {"producer", producer}, {"instance_id", value.instance_id},
        {"namespace_id", value.namespace_id}, {"release_id", value.release_id}, {"build_id", value.build_id},
        {"time", "2026-10-04T08:00:00Z"}, {"level", "info"}, {"module", "test.module"}, {"message", message},
        {"truncated", false}, {"encoding_replaced", false}, {"overrun_count", 0u}}.dump()) + '\n';
}
void append(const rt::fs::path &path, const QByteArray &bytes) {
    QFile file(QString::fromStdWString(path.native()));
    if (!file.open(QIODevice::WriteOnly | QIODevice::Append) || file.write(bytes) != bytes.size() || !file.flush())
        throw std::runtime_error("LOG_TEST_APPEND");
}
}
class LogServiceTests final : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() { QVERIFY(QDir().mkpath(QString::fromUtf8(AIME_LOG_GUI_FIXTURES))); }
    void modelAndProxyContract() {
        dt::LogModel model; dt::LogFilterModel proxy; proxy.setSourceModel(&model);
        QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        QAbstractItemModelTester proxyTester(&proxy, QAbstractItemModelTester::FailureReportingMode::QtTest);
        QList<dt::LogEntry> entries;
        for (int i = 0; i < 1100; ++i) entries.append({"time", i % 2 ? "warning" : "info", i % 2 ? "core.stdout" : "desktop",
            "core", "instance", QString::number(i), false, false});
        model.appendBatch(entries); QCOMPARE(model.rowCount(), 1000); QCOMPARE(model.evictedCount(), 100u);
        QCOMPARE(model.data(model.index(0), dt::LogModel::MessageRole).toString(), QStringLiteral("100"));
        proxy.setMinimumLevel(2); QCOMPARE(proxy.rowCount(), 500);
        proxy.setModuleFilter(QStringLiteral("CORE")); QCOMPARE(proxy.rowCount(), 500);
        proxy.setModuleFilter(QStringLiteral("desktop")); QCOMPARE(proxy.rowCount(), 0);
        proxy.setModuleFilter({}); model.appendBatch({{"time", "error", "desktop", "desktop", "instance", "new", false, false}});
        QCOMPARE(model.rowCount(), 1000); QCOMPARE(model.evictedCount(), 101u); QCOMPARE(proxy.rowCount(), 501);
        const auto index = proxy.index(proxy.rowCount() - 1, 0);
        QCOMPARE(proxy.mapToSource(index).data(dt::LogModel::MessageRole).toString(), QStringLiteral("new"));
        QVERIFY(!model.data({}).isValid()); QCOMPARE(model.rowCount(model.index(0)), 0);
    }
    void producerFiltersCombineWithLevelAndModule() {
        dt::LogModel model; dt::LogFilterModel proxy; proxy.setSourceModel(&model);
        QAbstractItemModelTester tester(&proxy, QAbstractItemModelTester::FailureReportingMode::QtTest);
        model.appendBatch({{"time", "debug", "shared", "desktop", "one", "debug GUI"},
            {"time", "info", "shared", "desktop", "one", "info GUI"},
            {"time", "info", "shared", "core", "two", "info Core"},
            {"time", "warning", "shared", "benchmark", "three", "warning worker"}});
        proxy.setMinimumLevel(1); QCOMPARE(proxy.rowCount(), 3);
        proxy.setProducerFilter(QStringLiteral("core")); QCOMPARE(proxy.rowCount(), 1);
        QCOMPARE(proxy.mapToSource(proxy.index(0, 0)).data(dt::LogModel::MessageRole).toString(), QStringLiteral("info Core"));
        proxy.setModuleFilter(QStringLiteral("SHARED")); QCOMPARE(proxy.rowCount(), 1);
        proxy.setMinimumLevel(2); QCOMPARE(proxy.rowCount(), 0);
        proxy.setProducerFilter(QStringLiteral("benchmark")); QCOMPARE(proxy.rowCount(), 1);
        proxy.setProducerFilter(QStringLiteral("unknown")); QCOMPARE(proxy.rowCount(), 0);
        proxy.setProducerFilter({}); proxy.setMinimumLevel(0); QCOMPARE(proxy.rowCount(), 4);
        proxy.setProducerFilter(QStringLiteral("desktop")); QCOMPARE(proxy.rowCount(), 2);
        QVERIFY_EXCEPTION_THROWN(proxy.setProducerFilter(QString(129, QLatin1Char('x'))), std::invalid_argument);
        QCOMPARE(proxy.rowCount(), 2);
        proxy.setModuleFilter(QStringLiteral("missing")); QCOMPARE(proxy.rowCount(), 0);
    }
    void incrementalEncodingPrivacyAndPause() {
        QTemporaryDir directory(QString::fromUtf8(AIME_LOG_GUI_FIXTURES) + QStringLiteral("/incremental-XXXXXX")); QVERIFY(directory.isValid());
        const auto value = context(directory); const auto core = value.logs_root / ("core-" + value.instance_id + ".log");
        dt::LogService service; dt::LogModel model;
        connect(&service, &dt::LogService::batchReady, &model, &dt::LogModel::appendBatch);
        service.bind(value, value.logs_root / "desktop-test.log");
        service.setCoreContext(value);
        const auto bytes = record(value, "中文 fixture-gui-secret-token Authorization: Bearer unknown-read-token");
        const auto split = bytes.indexOf(QByteArray::fromHex("e4b8ad")) + 1;
        QVERIFY(split > 0); append(core, bytes.first(split));
        QTest::qWait(350); QCOMPARE(model.rowCount(), 0);
        append(core, bytes.sliced(split)); QTRY_COMPARE_WITH_TIMEOUT(model.rowCount(), 1, 3000);
        const auto message = model.data(model.index(0), dt::LogModel::MessageRole).toString();
        QVERIFY(message.contains(QStringLiteral("中文"))); QVERIFY(!message.contains(QStringLiteral("fixture-gui-secret-token")));
        QVERIFY(!message.contains(QStringLiteral("unknown-read-token")));
        service.setPaused(true); append(core, record(value, "paused backlog"));
        QTest::qWait(350); QCOMPARE(model.rowCount(), 1);
        service.setPaused(false); QTRY_COMPARE_WITH_TIMEOUT(model.rowCount(), 2, 3000);
        QCOMPARE(service.errorCount(), 0u);
        append(core, QByteArray(70000, 'x') + '\n' + "{broken}\n" + record(value, "recovered"));
        QTRY_COMPARE_WITH_TIMEOUT(model.rowCount(), 3, 3000); QVERIFY(service.errorCount() >= 2);
        append(core, record(value, "wrong", "desktop")); QTest::qWait(350); QCOMPARE(model.rowCount(), 3);
        QVERIFY(service.errorCount() >= 3);
        auto expanded = Json::parse(record(value, "oversized redacted module").toStdString());
        expanded["module"] = "password=;password=;password=;password=;password=;password=;";
        append(core, QByteArray::fromStdString(expanded.dump()) + '\n');
        QTest::qWait(350); QCOMPARE(model.rowCount(), 3); QVERIFY(service.errorCount() >= 4);
    }
    void rotationTruncationAndPermission() {
        QTemporaryDir directory(QString::fromUtf8(AIME_LOG_GUI_FIXTURES) + QStringLiteral("/rotation-XXXXXX")); QVERIFY(directory.isValid());
        const auto value = context(directory); const auto core = value.logs_root / ("core-" + value.instance_id + ".log");
        dt::LogService service; dt::LogModel model;
        connect(&service, &dt::LogService::batchReady, &model, &dt::LogModel::appendBatch);
        append(core, record(value, std::string(500, 'x'))); service.bind(value, value.logs_root / "desktop-test.log");
        service.setCoreContext(value);
        QTRY_COMPARE_WITH_TIMEOUT(model.rowCount(), 1, 3000);
        QVERIFY(QFile::rename(QString::fromStdWString(core.native()), QString::fromStdWString((core.parent_path() / "history.log").native())));
        append(core, record(value, "rotated")); QTRY_COMPARE_WITH_TIMEOUT(model.rowCount(), 2, 3000);
        QCOMPARE(service.rotationCount(), 1u);
        { QFile file(QString::fromStdWString(core.native()));
          if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) QFAIL("Cannot truncate log fixture"); }
        service.poll(); QTRY_VERIFY_WITH_TIMEOUT(service.rotationCount() >= 2, 3000);
        append(core, record(value, "truncated")); QTRY_COMPARE_WITH_TIMEOUT(model.rowCount(), 3, 3000);
        HANDLE denied = CreateFileW(rt::detail::windowsApiPath(core).c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        QVERIFY(denied != INVALID_HANDLE_VALUE);
        QTest::qWait(450);
        const auto errors = service.errorCount();
        QVERIFY(CloseHandle(denied)); QVERIFY(errors > 0);
        QTRY_VERIFY_WITH_TIMEOUT(!service.stateText().contains(QStringLiteral("读取失败")), 3000);
    }
    void independentProducerAndBoundaries() {
        QTemporaryDir directory(QString::fromUtf8(AIME_LOG_GUI_FIXTURES) + QStringLiteral("/producer-XXXXXX")); QVERIFY(directory.isValid());
        auto value = context(directory); rt::RuntimeLog core(value, "core"), desktop(value, "desktop");
        QVERIFY(core.refreshSecrets()); QVERIFY(desktop.refreshSecrets());
        {
            dt::LogService service; dt::LogModel model;
            connect(&service, &dt::LogService::batchReady, &model, &dt::LogModel::appendBatch);
            service.bind(value, desktop.file());
            service.setCoreContext(value);
            QVERIFY(core.write(rt::LogLevel::Info, "core", "visible core"));
            QVERIFY(desktop.write(rt::LogLevel::Info, "gui", "visible GUI"));
            QTRY_COMPARE_WITH_TIMEOUT(model.rowCount(), 2, 3000);
            auto outside = value; outside.logs_root = value.data_root.parent_path();
            QVERIFY_EXCEPTION_THROWN(service.setCoreContext(outside), std::runtime_error);
        }
        const auto before = rt::fs::file_size(core.file());
        QVERIFY(core.write(rt::LogLevel::Info, "core", "after GUI reader destroyed")); QVERIFY(core.flush());
        QVERIFY(rt::fs::file_size(core.file()) > before);
        dt::LogService reopened; dt::LogModel rows;
        connect(&reopened, &dt::LogService::batchReady, &rows, &dt::LogModel::appendBatch);
        reopened.bind(value, desktop.file()); reopened.setCoreContext(value); QTRY_COMPARE_WITH_TIMEOUT(rows.rowCount(), 3, 3000);
        dt::LogService rejected; value.logs_root.clear();
        QVERIFY_EXCEPTION_THROWN(rejected.bind(value, desktop.file()), std::runtime_error);
    }
    void independentDevProducerBuild() {
        QTemporaryDir directory(QString::fromUtf8(AIME_LOG_GUI_FIXTURES) + QStringLiteral("/dev-build-XXXXXX")); QVERIFY(directory.isValid());
        auto desktop = context(directory); desktop.artifact_origin = "dev";
        auto core = desktop; core.build_id = rt::sha256Text("previous compatible Core build");
        const auto path = core.logs_root / ("core-" + core.instance_id + ".log");
        dt::LogService service; dt::LogModel rows;
        connect(&service, &dt::LogService::batchReady, &rows, &dt::LogModel::appendBatch);
        append(path, record(core, "compatible previous build"));
        service.bind(desktop, desktop.logs_root / "desktop-test.log");
        QTest::qWait(350); QCOMPARE(rows.rowCount(), 0); QCOMPARE(service.errorCount(), 0u);
        service.setCoreContext(core);
        QTRY_COMPARE_WITH_TIMEOUT(rows.rowCount(), 1, 3000);
        QCOMPARE(service.errorCount(), 0u);
        service.awaitCoreIdentity(); append(path, record(core, "wait for new identity"));
        QTest::qWait(350); QCOMPARE(rows.rowCount(), 1);
        auto frozen = desktop; frozen.artifact_origin = "release";
        dt::LogService release; release.bind(frozen, frozen.logs_root / "desktop-test.log");
        QVERIFY_EXCEPTION_THROWN(release.setCoreContext(core), std::runtime_error);
    }
};
QTEST_MAIN(LogServiceTests)
#include "LogServiceTests.moc"
