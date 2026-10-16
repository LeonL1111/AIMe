/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "../../desktop/services/BenchmarkResultReader.hpp"
#include "JsonSupport.hpp"
#include <QFile>
#include <QtTest>
#include <limits>

namespace dt = aime::desktop;
using Json = aime::runtime::detail::Json;
namespace {
std::string read(const char *relative) {
    QFile file(QString::fromUtf8(AIME_BENCHMARK_FIXTURES) + QString::fromUtf8(relative));
    if (!file.open(QIODevice::ReadOnly)) throw std::runtime_error("Fixture read failed");
    const auto bytes = file.readAll();
    if (file.error() != QFileDevice::NoError) throw std::runtime_error("Fixture read failed");
    return bytes.toStdString();
}
Json run() { return aime::runtime::detail::objectFromJson(read("/fixtures/result_1.0.0.json")); }
std::string definitions() { return read("/contracts/metrics_spec/1.0.0/definition.json"); }
template<typename Function> void rejects(Function function, const char *code) {
    bool rejected = false;
    try { function(); }
    catch (const std::runtime_error &error) { QCOMPARE(std::string(error.what()), std::string(code)); rejected = true; }
    QVERIFY(rejected);
}
}
class BenchmarkResultReaderTests final : public QObject {
    Q_OBJECT
private slots:
    void currentDefinitionAndOriginalBytes() {
        const auto raw = read("/fixtures/result_1.0.0.json");
        dt::BenchmarkResult result;
        try { result = dt::BenchmarkResultReader::read(raw, definitions()); }
        catch (const std::exception &error) { QFAIL(error.what()); }
        QCOMPARE(result.read_state, dt::BenchmarkReadState::Current);
        QVERIFY(result.definition_verified);
        QCOMPARE(result.metrics.size(), std::size_t{79});
        QCOMPARE(result.run_document, raw);
        QCOMPARE(result.metrics_definition_document, definitions());
        const auto registry = aime::runtime::detail::objectFromJson(read("/contracts/registry.json"));
        for (const auto &entry : registry["entries"])
            QCOMPARE(result.versions.at(entry["family"].get<std::string>()).definition_sha256,
                     entry["definition_sha256"].get<std::string>());
    }
    void missingZeroSentinelAndIntegerPrecision() {
        auto document = run();
        document["metrics"]["capture_fps_avg"]["value"] = nullptr;
        document["metrics"]["capture_fps_avg"]["status"] = "unavailable";
        document["metrics"]["infer_fps_avg"]["value"] = 0;
        document["metrics"]["infer_capacity_fps_avg"]["value"] = -1;
        const auto large = (std::numeric_limits<std::uint64_t>::max)();
        document["metrics"]["control_hz_p5"]["value"] = large;
        document["source"]["tracking_config_revision"] = large;
        const auto value = dt::BenchmarkResultReader::read(document.dump(), definitions());
        std::map<std::string, const dt::BenchmarkMetric *> metrics;
        for (const auto &metric : value.metrics) metrics.emplace(metric.metric_id, &metric);
        QVERIFY(!metrics.at("capture_fps_avg")->value);
        QCOMPARE(dt::BenchmarkResultReader::numberText(*metrics.at("infer_fps_avg")->value), std::string("0"));
        QCOMPARE(dt::BenchmarkResultReader::numberText(*metrics.at("infer_capacity_fps_avg")->value), std::string("-1"));
        QCOMPARE(dt::BenchmarkResultReader::numberText(*metrics.at("control_hz_p5")->value), std::to_string(large));
        QVERIFY(value.source_document.find(std::to_string(large)) != std::string::npos);
    }
    void optionalMinorExtensionsAndNewMetric() {
        auto document = run();
        for (const auto &entry : document["benchmark_versions"].items()) {
            document["benchmark_versions"][entry.key()]["schema_version"] = "1.1.0";
            document["benchmark_versions"][entry.key()]["definition_sha256"] = std::string(64, 'a');
        }
        document["schema_version"] = "1.1.0";
        document["future_optional"] = {{"explanation", "retained"}};
        document["metrics"]["new_metric"] = {{"value", 3.25}, {"status", "available"}, {"unit", "ms"},
                                             {"valid_sample_count", nullptr}, {"future_optional", true}};
        auto definition = aime::runtime::detail::objectFromJson(definitions());
        definition["schema_version"] = "1.1.0";
        definition["metrics"].push_back({{"metric_id", "new_metric"}, {"unit", "ms"}, {"description", "data only"}});
        const auto raw = document.dump();
        const auto value = dt::BenchmarkResultReader::read(raw, definition.dump());
        QCOMPARE(value.read_state, dt::BenchmarkReadState::Current);
        QVERIFY(!value.definition_verified);
        QCOMPARE(value.metrics.size(), std::size_t{80});
        QCOMPARE(value.run_document, raw);
        QVERIFY(value.run_document.find("future_optional") != std::string::npos);
    }
    void unsupportedMajorDoesNotReadLatestMetrics() {
        auto document = run();
        document["schema_version"] = "2.0.0";
        document["benchmark_versions"]["result"]["schema_version"] = "2.0.0";
        document["benchmark_versions"]["result"]["definition_sha256"] = std::string(64, 'b');
        document["metrics"] = "opaque future structure";
        const auto result = dt::BenchmarkResultReader::read(document.dump(), "opaque future definitions");
        QCOMPARE(result.read_state, dt::BenchmarkReadState::UnsupportedMajor);
        QVERIFY(result.metrics.empty());
        QVERIFY(!result.definition_verified);
        QVERIFY(result.source_document.find("session_id") != std::string::npos);
        document.erase("benchmark_versions");
        const auto opaque = dt::BenchmarkResultReader::read(document.dump());
        QCOMPARE(opaque.read_state, dt::BenchmarkReadState::UnsupportedMajor);
        QVERIFY(opaque.metrics.empty());
    }
    void identityAndDefinitionTamperingRejected() {
        for (const auto *family : {"samples", "result", "metrics_spec", "package"}) {
            auto document = run();
            document["benchmark_versions"][family]["definition_sha256"] = std::string(64, '0');
            rejects([&] { (void)dt::BenchmarkResultReader::read(document.dump(), definitions()); }, "BENCH_DEFINITION_HASH");
        }
        rejects([&] { (void)dt::BenchmarkResultReader::read(run().dump(), definitions() + " "); }, "BENCH_METRIC_DEFINITION_HASH");
        auto document = run();
        document["evaluation_config"]["values"]["scenario"] = "changed";
        rejects([&] { (void)dt::BenchmarkResultReader::read(document.dump(), definitions()); }, "BENCH_EVALUATION_HASH");
    }
    void unversionedAndLegacyKeepOriginalValues() {
        const std::string raw = R"({"version":"v1.23","metrics":{"zero":0,"missing":null,"sentinel":-1},"verdicts":{"TRACKING_QUALITY_PASS":"FAIL"}})";
        const auto value = dt::BenchmarkResultReader::read(raw);
        QCOMPARE(value.read_state, dt::BenchmarkReadState::Legacy);
        QVERIFY(!value.definition_verified);
        QVERIFY(value.versions.empty());
        QCOMPARE(value.metrics.size(), std::size_t{3});
        QCOMPARE(value.run_document, raw);
        QCOMPARE(value.verdicts_document, std::string{R"({"TRACKING_QUALITY_PASS":"FAIL"})"});
        const auto unknown = dt::BenchmarkResultReader::read(R"({"metrics":{"zero":0}})");
        QCOMPARE(unknown.read_state, dt::BenchmarkReadState::Unversioned);
        QVERIFY(unknown.versions.empty());
        const auto evidence = read("/fixtures/legacy_performance_verified.json");
        const auto performance = dt::BenchmarkResultReader::read(evidence);
        QCOMPARE(performance.read_state, dt::BenchmarkReadState::Legacy);
        QVERIFY(performance.definition_verified);
        QVERIFY(!performance.metrics.empty());
        QCOMPARE(performance.run_document, evidence);
        QVERIFY(!dt::BenchmarkResultReader::read(evidence + " ").definition_verified);
        QVERIFY(dt::BenchmarkResultReader::read(raw, {}, evidence).definition_verified);
        QVERIFY(!dt::BenchmarkResultReader::read(raw, {}, evidence + " ").definition_verified);
    }
    void invalidDataAndDefinitionTextStayData() {
        rejects([] { (void)dt::BenchmarkResultReader::read("{\"metrics\":{},\"metrics\":{}}"); }, "BENCH_JSON_DUPLICATE_KEY");
        auto document = run();
        document["metrics"]["capture_fps_avg"]["value"] = true;
        rejects([&] { (void)dt::BenchmarkResultReader::read(document.dump(), definitions()); }, "BENCH_METRIC_NUMBER");
        document = run();
        document["metrics"]["capture_fps_avg"]["valid_sample_count"] = -1;
        rejects([&] { (void)dt::BenchmarkResultReader::read(document.dump(), definitions()); }, "BENCH_SAMPLE_COUNT");
        document = run();
        document["metrics"]["capture_fps_avg"]["value"] = nullptr;
        document["metrics"]["capture_fps_avg"]["status"] = "available";
        rejects([&] { (void)dt::BenchmarkResultReader::read(document.dump(), definitions()); }, "BENCH_METRIC_STATUS_VALUE");
        document["metrics"]["capture_fps_avg"]["value"] = 0;
        document["metrics"]["capture_fps_avg"]["status"] = "unavailable";
        rejects([&] { (void)dt::BenchmarkResultReader::read(document.dump(), definitions()); }, "BENCH_METRIC_STATUS_VALUE");
        document = run(); document["verdicts"]["tracking"] = "UNKNOWN";
        rejects([&] { (void)dt::BenchmarkResultReader::read(document.dump(), definitions()); }, "BENCH_VERDICTS");
        document = run(); document.erase("diagnostics");
        rejects([&] { (void)dt::BenchmarkResultReader::read(document.dump(), definitions()); }, "BENCH_FIELDS");
        const Json oversized = {{"metrics", {{std::string(600000, 'x'), {{"one", 1}, {"two", 2}}}}}};
        rejects([&] { (void)dt::BenchmarkResultReader::read(oversized.dump()); }, "BENCH_METRIC_ID");
    }
};
QTEST_GUILESS_MAIN(BenchmarkResultReaderTests)
#include "BenchmarkResultReaderTests.moc"
