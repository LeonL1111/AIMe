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
#include <QFont>
#include <QPointer>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>
#include <thread>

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
    void knownControlSummaryPreservesUnknownRecords() {
        dt::LogEntry entry; entry.producer = QStringLiteral("core"); entry.level = QStringLiteral("info"); entry.module = QStringLiteral("core.control");
        entry.message = QStringLiteral("set_target succeeded elapsed_ms=2");
        QCOMPARE(dt::LogModel::summary(entry), QStringLiteral("跟踪目标已更新。"));
        QCOMPARE(entry.message, QStringLiteral("set_target succeeded elapsed_ms=2"));
        for (const auto &message : {QStringLiteral("set_target rejected elapsed_ms=2"),
                QStringLiteral("unknown_command succeeded elapsed_ms=2"), QStringLiteral("set_target succeeded elapsed_ms=2 extra")}) {
            entry.message = message; QCOMPARE(dt::LogModel::summary(entry), message);
        }
        entry.message = QStringLiteral("set_target succeeded elapsed_ms=2"); entry.producer = QStringLiteral("benchmark");
        QCOMPARE(dt::LogModel::summary(entry), entry.message);
    }
    void initTestCase() { QVERIFY(QDir().mkpath(QString::fromUtf8(AIME_LOG_GUI_FIXTURES))); }
    void structuredAndLegacyRecordsAreStrict() {
        QTemporaryDir directory(QString::fromUtf8(AIME_LOG_GUI_FIXTURES) + QStringLiteral("/events-XXXXXX")); QVERIFY(directory.isValid());
        const auto value = context(directory); const auto core = value.logs_root / ("core-" + value.instance_id + ".log");
        rt::ErrorEvent event; event.event_id = "source-error-event"; event.code = "VOICE_PLAYBACK_FAILED";
        event.module = rt::ErrorModule::Voice; event.stage = rt::ErrorStage::Playback;
        event.native_domain = rt::NativeErrorDomain::HRESULT; event.native_value = -2147467259LL;
        event.operation_id = "voice-operation"; event.request_id = "voice-request"; event.parent_event_id = "core-first-error";
        auto v2 = Json::parse(record(value, "structured").toStdString());
        v2["schema"] = "aime.v2.log.v2"; v2["module"] = "voice";
        v2["truncated"] = true; v2["encoding_replaced"] = true; v2["event"] = Json::parse(rt::serializeErrorEvent(event));
        auto plain = v2; plain["event"] = nullptr;
        const auto line = [](const Json &json) { return QByteArray::fromStdString(json.dump()) + '\n'; };
        append(core, record(value, "legacy") + line(v2) + line(plain));
        dt::LogService service; dt::LogModel model;
        connect(&service, &dt::LogService::batchReady, &model, &dt::LogModel::appendBatch);
        service.bind(value, value.logs_root / "desktop-test.log"); service.setCoreContext(value);
        QTRY_COMPARE_WITH_TIMEOUT(model.rowCount(), 3, 3000);
        const auto legacy = model.index(0).data(dt::LogModel::EntryRole).value<dt::LogEntry>();
        QVERIFY(!legacy.event); QCOMPARE(legacy.sourceSchema, QStringLiteral("aime.v2.log.v1"));
        const auto entry = model.index(1).data(dt::LogModel::EntryRole).value<dt::LogEntry>();
        QVERIFY(entry.event); QVERIFY(entry.truncated && entry.encodingReplaced);
        QCOMPARE(entry.event->event_id, event.event_id); QVERIFY(entry.event->native_value == event.native_value);
        QCOMPARE(entry.event->native_domain, rt::NativeErrorDomain::HRESULT);
        QCOMPARE(entry.event->parent_event_id, event.parent_event_id);
        QCOMPARE(model.index(1).data(dt::LogModel::EventIdRole).toString(), QString::fromStdString(event.event_id));
        QCOMPARE(model.index(1).data(dt::LogModel::ErrorCodeRole).toString(), QString::fromStdString(event.code));
        QVERIFY(!model.index(2).data(dt::LogModel::EntryRole).value<dt::LogEntry>().event);
        QList<Json> invalid;
        auto bad = v2; bad["schema"] = "aime.v2.log.v3"; invalid.append(bad);
        bad = v2; bad["extra"] = true; invalid.append(bad);
        bad = Json::parse(record(value, "bad legacy").toStdString()); bad["event"] = nullptr; invalid.append(bad);
        bad = v2; bad.erase("event"); invalid.append(bad);
        bad = v2; bad["event"]["extra"] = true; invalid.append(bad);
        bad = v2; bad["event"]["native_domain"] = "vendor-text"; invalid.append(bad);
        bad = v2; bad["event"]["native_value"] = -2147467259LL; invalid.append(bad);
        bad = v2; bad["event"]["occurrence_count"] = 0; invalid.append(bad);
        bad = v2; bad["event"]["event_id"] = "fixture-gui-secret-token"; invalid.append(bad);
        bad = v2; bad["event"]["module"] = "input"; invalid.append(bad);
        for (const auto &json : invalid) append(core, line(json));
        append(core, record(value, "after malformed"));
        QTRY_COMPARE_WITH_TIMEOUT(model.rowCount(), 4, 3000); QCOMPARE(service.errorCount(), static_cast<quint64>(invalid.size()));
        QCOMPARE(model.index(3).data(dt::LogModel::MessageRole).toString(), QStringLiteral("after malformed"));
    }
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
    void modelEventSummaryAndIdentity() {
        dt::LogModel model; dt::LogFilterModel proxy; proxy.setSourceModel(&model);
        QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        QAbstractItemModelTester proxyTester(&proxy, QAbstractItemModelTester::FailureReportingMode::QtTest);
        rt::ErrorEvent event; event.event_id = "voice-first"; event.code = "VOICE_PLAYBACK_FAILED";
        event.module = rt::ErrorModule::Voice; event.stage = rt::ErrorStage::Playback;
        event.native_domain = rt::NativeErrorDomain::HRESULT; event.native_value = -2147467259LL;
        dt::LogEntry entry{"2026-10-14T12:00:00Z", "error", "voice", "core", "instance-one", "raw failure",
            false, false, event, "aime.v2.log.v2"};
        model.appendBatch({entry});
        const auto display = model.index(0).data().toString();
        QVERIFY(display.startsWith(QStringLiteral("[错误] ")));
        QVERIFY(model.index(0).data(Qt::FontRole).value<QFont>().bold());
        QVERIFY(display.contains(QStringLiteral("2026-10-14T12:00:00Z · error · core/voice")));
        QVERIFY(display.contains(QStringLiteral("VOICE_PLAYBACK_FAILED · 语音提示播放失败。")));
        QVERIFY(!display.contains(entry.message));
        QCOMPARE(model.index(0).data(Qt::AccessibleTextRole).toString(), display);
        QCOMPARE(model.index(0).data(dt::LogModel::MessageRole).toString(), entry.message);
        QVERIFY(model.index(0).data(dt::LogModel::EntryRole).value<dt::LogEntry>().event->native_value == event.native_value);

        QSignalSpy changed(&model, &QAbstractItemModel::dataChanged);
        entry.time = QStringLiteral("2026-10-14T12:00:01Z"); entry.message = QStringLiteral("disk detail");
        entry.event->occurrence_count = 3;
        model.appendBatch({entry, entry});
        QCOMPARE(model.rowCount(), 1); QCOMPARE(proxy.rowCount(), 1); QCOMPARE(changed.size(), 1);
        QCOMPARE(model.index(0).data(dt::LogModel::MessageRole).toString(), entry.message);
        entry.event->occurrence_count = 1; entry.message = QStringLiteral("later detail");
        model.appendBatch({entry});
        const auto merged = model.index(0).data(dt::LogModel::EntryRole).value<dt::LogEntry>();
        QCOMPARE(merged.message, entry.message); QCOMPARE(merged.event->occurrence_count, std::uint64_t{3});
        QVERIFY(merged.event->native_value == event.native_value);
        entry.event->event_id = "voice-second"; entry.event->occurrence_count = 2;
        model.appendBatch({entry, entry});
        QCOMPARE(model.rowCount(), 2);
        entry.event->event_id = event.event_id; entry.instance = QStringLiteral("instance-two");
        const dt::LogEntry plain{"time", "warning", "voice", "core", "instance-one", "普通原文 INPUT_DEVICE_NOT_FOUND"};
        model.appendBatch({entry, plain, plain});
        QCOMPARE(model.rowCount(), 5); QCOMPARE(model.evictedCount(), 0u);
        QCOMPARE(model.index(3).data().toString(), QStringLiteral("time · warning · core/voice · 普通原文 INPUT_DEVICE_NOT_FOUND"));
        QVERIFY(!model.index(3).data(Qt::FontRole).isValid());
        QCOMPARE(model.index(4).data(dt::LogModel::MessageRole).toString(), plain.message);
        QVERIFY(model.index(3).data(dt::LogModel::ErrorCodeRole).toString().isEmpty());
        proxy.setMinimumLevel(3); QCOMPARE(proxy.rowCount(), 3);
        entry.level = QStringLiteral("info"); model.appendBatch({entry});
        QCOMPARE(proxy.rowCount(), 2);
        entry.module = QStringLiteral("input"); entry.event->module = rt::ErrorModule::Input;
        entry.event->event_id = "input-ready"; entry.event->code = "INPUT_BACKEND_READY";
        entry.event->stage = rt::ErrorStage::SwitchBackend; entry.event->state = rt::ErrorState::Ready;
        entry.event->result = rt::ErrorResult::Succeeded;
        model.appendBatch({entry});
        QVERIFY(model.index(5).data().toString().contains(QStringLiteral("INPUT_BACKEND_READY · 输入后端已切换。")));
    }
    void modelMergeValidatesWholeBatchAndClearResetsWindow() {
        dt::LogModel model;
        QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        rt::ErrorEvent event; event.event_id = "input-open"; event.code = "INPUT_DEVICE_OPEN_FAILED";
        event.module = rt::ErrorModule::Input; event.stage = rt::ErrorStage::Initialize;
        const dt::LogEntry entry{"time", "error", "input", "core", "instance", "original",
            false, false, event, "aime.v2.log.v2"};
        model.appendBatch({entry});
        auto replacement = entry; replacement.message = QStringLiteral("replacement"); replacement.event->occurrence_count = 2;
        auto invalid = entry; invalid.event->occurrence_count = 0;
        QSignalSpy changed(&model, &QAbstractItemModel::dataChanged);
        QVERIFY_EXCEPTION_THROWN(model.appendBatch({replacement, invalid}), std::invalid_argument);
        QCOMPARE(model.rowCount(), 1); QCOMPARE(changed.size(), 0);
        QCOMPARE(model.index(0).data(dt::LogModel::MessageRole).toString(), entry.message);
        QCOMPARE(model.index(0).data(dt::LogModel::EntryRole).value<dt::LogEntry>().event->occurrence_count, std::uint64_t{1});
        QList<dt::LogEntry> repeated;
        for (int i = 0; i < 1100; ++i) repeated.append(entry);
        model.appendBatch(repeated); QCOMPARE(model.rowCount(), 1); QCOMPARE(model.evictedCount(), 0u);
        QList<dt::LogEntry> ordinary;
        for (int i = 0; i < 1100; ++i) ordinary.append({"time", "info", "test", "core", "instance", QString::number(i)});
        model.appendBatch(ordinary); QCOMPARE(model.rowCount(), 1000); QCOMPARE(model.evictedCount(), 101u);
        const QPersistentModelIndex previous(model.index(0));
        QSignalSpy reset(&model, &QAbstractItemModel::modelReset);
        model.clear(); QCOMPARE(model.rowCount(), 0); QCOMPARE(model.evictedCount(), 0u); QVERIFY(!previous.isValid());
        QCOMPARE(reset.size(), 1); model.clear(); QCOMPARE(reset.size(), 1);
        bool rejected = false;
        std::thread worker([&] {
            try { model.clear(); } catch (const std::runtime_error &error) { rejected = std::string(error.what()) == "LOG_MODEL_THREAD"; }
        });
        worker.join(); QVERIFY(rejected);
        model.appendBatch({entry}); QCOMPARE(model.rowCount(), 1); QCOMPARE(model.evictedCount(), 0u);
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
    void terminalReadRetainsPauseAndSourceIdentity() {
        QTemporaryDir directory(QString::fromUtf8(AIME_LOG_GUI_FIXTURES) + "/terminal-XXXXXX"); QVERIFY(directory.isValid());
        const auto value = context(directory);
        rt::RuntimeLog writer(value, "core");
        dt::LogService service;
        dt::LogModel model;
        connect(&service, &dt::LogService::batchReady, &model, &dt::LogModel::appendBatch);
        service.bind(value, value.logs_root / "desktop-gui-log-test.log");
        service.setCoreContext(value);
        service.setPaused(true);
        rt::ErrorEvent event;
        event.event_id = "terminal-first-source"; event.code = "CAPTURE_API_FAILED";
        event.module = rt::ErrorModule::Capture; event.stage = rt::ErrorStage::Capture;
        event.native_domain = rt::NativeErrorDomain::HRESULT; event.native_value = -2147024891LL;
        QVERIFY(writer.writeEvent(event)); QVERIFY(writer.flush());
        QTest::qWait(250); QCOMPARE(model.rowCount(), 0);
        service.poll(true);
        QTRY_COMPARE_WITH_TIMEOUT(model.rowCount(), 1, 3000);
        QVERIFY(service.isPaused());
        const auto read = model.data(model.index(0), dt::LogModel::EntryRole).value<dt::LogEntry>();
        QVERIFY(read.event);
        QCOMPARE(rt::serializeErrorEvent(*read.event), rt::serializeErrorEvent(event));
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
    void workerSessionReadPrivacyPauseAndRotation() {
        QTemporaryDir directory(QString::fromUtf8(AIME_LOG_GUI_FIXTURES) + QStringLiteral("/worker-XXXXXX")); QVERIFY(directory.isValid());
        const auto value = context(directory);
        const auto id = QStringLiteral("e4e00000-0000-4000-8000-000000000001");
        const auto file = value.data_root / "state/benchmarks" / id.toStdString() / "process.log";
        rt::fs::create_directories(file.parent_path());
        const QByteArray prefix("2026-10-11 03:00:00,123 INFO ");
        append(file, prefix + "worker 中文 fixture-gui-secret-token password=private\n");
        dt::LogService service; dt::LogModel model;
        connect(&service, &dt::LogService::batchReady, &model, &dt::LogModel::appendBatch);
        service.bind(value, value.logs_root / "desktop-test.log");
        QTest::qWait(350); QCOMPARE(model.rowCount(), 0);
        service.setWorkerSession(value, id);
        QTRY_COMPARE_WITH_TIMEOUT(model.rowCount(), 1, 3000);
        const auto index = model.index(0);
        QCOMPARE(index.data(dt::LogModel::ProducerRole).toString(), QStringLiteral("benchmark"));
        QCOMPARE(index.data(dt::LogModel::InstanceRole).toString(), QString::fromStdString(value.instance_id));
        QCOMPARE(index.data(dt::LogModel::ModuleRole).toString(), QStringLiteral("benchmark.process"));
        const auto message = index.data(dt::LogModel::MessageRole).toString();
        QVERIFY(message.contains(QStringLiteral("中文"))); QVERIFY(!message.contains(QStringLiteral("fixture-gui-secret-token")));
        QVERIFY(!message.contains(QStringLiteral("private")));
        service.setWorkerSession(value, id); QTest::qWait(250); QCOMPARE(model.rowCount(), 1);
        service.setPaused(true); append(file, prefix + "pause backlog\n");
        QTest::qWait(350); QCOMPARE(model.rowCount(), 1);
        service.setPaused(false); QTRY_COMPARE_WITH_TIMEOUT(model.rowCount(), 2, 3000);
        QVERIFY(QFile::rename(QString::fromStdWString(file.native()), QString::fromStdWString((file.parent_path() / "process.log.1").native())));
        append(file, "2026-10-11 03:00:01,123 ERROR worker failure\n");
        QTRY_COMPARE_WITH_TIMEOUT(model.rowCount(), 3, 3000);
        QCOMPARE(service.rotationCount(), 1u); QCOMPARE(service.errorCount(), 0u);
        service.awaitCoreIdentity(); append(file, prefix + "previous instance\n");
        QTest::qWait(350); QCOMPARE(model.rowCount(), 3);
    }
    void workerSessionBoundaryMalformedAndReplacement() {
        QTemporaryDir directory(QString::fromUtf8(AIME_LOG_GUI_FIXTURES) + QStringLiteral("/worker-boundary-XXXXXX")); QVERIFY(directory.isValid());
        const auto value = context(directory);
        const auto first = QStringLiteral("e4e00000-0000-4000-8000-000000000001");
        const auto second = QStringLiteral("e4e00000-0000-4000-8000-000000000002");
        const auto path = [&](const QString &id) { return value.data_root / "state/benchmarks" / id.toStdString() / "process.log"; };
        for (const auto &id : {first, second}) rt::fs::create_directories(path(id).parent_path());
        append(path(first), "2026-10-11 03:00:00,123 INFO first\n");
        append(path(second), "bad record\n2026-99-11 03:00:00,123 INFO bad time\n2026-10-11 03:00:00,123 FATAL bad level\n"
            "2026-10-11 03:00:00,123 INFO invalid \xff\n2026-10-11 03:00:00,123 CRITICAL second\n");
        dt::LogService service; dt::LogModel model;
        connect(&service, &dt::LogService::batchReady, &model, &dt::LogModel::appendBatch);
        service.bind(value, value.logs_root / "desktop-test.log");
        for (const auto &id : {QStringLiteral("../outside"), QStringLiteral("{") + first + QStringLiteral("}")})
            QVERIFY_EXCEPTION_THROWN(service.setWorkerSession(value, id), std::runtime_error);
        for (int field = 0; field < 5; ++field) {
            auto outside = value;
            if (field == 0) outside.namespace_id = "other";
            if (field == 1) outside.data_root = value.data_root.parent_path();
            if (field == 2) outside.logs_root = value.data_root;
            if (field == 3) outside.release_id = "other";
            if (field == 4) outside.build_id = rt::sha256Text("other");
            QVERIFY_EXCEPTION_THROWN(service.setWorkerSession(outside, first), std::runtime_error);
        }
        service.setPaused(true); service.setWorkerSession(value, first); service.setWorkerSession(value, second);
        service.setPaused(false); QTRY_COMPARE_WITH_TIMEOUT(model.rowCount(), 1, 3000);
        QCOMPARE(model.index(0).data(dt::LogModel::MessageRole).toString(), QStringLiteral("second"));
        QCOMPARE(model.index(0).data(dt::LogModel::LevelRole).toString(), QStringLiteral("error"));
        QCOMPARE(service.errorCount(), 4u);
        service.setWorkerSession(value, {});
        append(path(second), "2026-10-11 03:00:00,123 INFO disabled\n");
        QTest::qWait(350); QCOMPARE(model.rowCount(), 1);
        const auto linked = QStringLiteral("e4e00000-0000-4000-8000-000000000003");
        rt::fs::create_directories(path(linked).parent_path());
        service.setWorkerSession(value, linked);
        QVERIFY(CreateHardLinkW(rt::detail::windowsApiPath(path(linked)).c_str(),
            rt::detail::windowsApiPath(path(second)).c_str(), nullptr));
        QTRY_VERIFY_WITH_TIMEOUT(service.errorCount() > 4u, 3000);
        QCOMPARE(model.rowCount(), 1);
        QVERIFY_EXCEPTION_THROWN(service.setWorkerSession(value, linked), std::runtime_error);
    }
    void bindingChangedReceiverCanDestroyService() {
        QTemporaryDir directory(QString::fromUtf8(AIME_LOG_GUI_FIXTURES) + QStringLiteral("/destroy-XXXXXX")); QVERIFY(directory.isValid());
        const auto value = context(directory);
        for (int binding = 0; binding < 3; ++binding) {
            auto *service = new dt::LogService;
            QPointer<dt::LogService> guard(service);
            if (binding != 0) service->bind(value, value.logs_root / "desktop-test.log");
            connect(service, &dt::LogService::changed, service, [service] { delete service; });
            if (binding == 0) service->bind(value, value.logs_root / "desktop-test.log");
            if (binding == 1) service->setCoreContext(value);
            if (binding == 2) service->setWorkerSession(value, QStringLiteral("e4e00000-0000-4000-8000-000000000001"));
            QVERIFY(guard.isNull());
        }
    }
};
QTEST_MAIN(LogServiceTests)
#include "LogServiceTests.moc"
