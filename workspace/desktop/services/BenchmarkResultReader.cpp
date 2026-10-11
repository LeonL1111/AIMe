/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "BenchmarkResultReader.hpp"
#include "JsonSupport.hpp"
#include <QRegularExpression>
#include <QString>
#include <array>
#include <cmath>
#include <set>
#include <stdexcept>

namespace aime::desktop {
namespace {
using runtime::detail::Json;
struct PublishedContract {
    const char *family;
    const char *schema;
    const char *bundle;
};
// Content identities of the immutable B01 1.0.0 bundles, not application versions.
constexpr auto contracts = std::array{
    PublishedContract{"samples", "aime.benchmark.samples", "6b9c3f14b803dafadd39fe5bf9aa2ab1b175835cc7a5b3f30f15261759ccc4fc"},
    PublishedContract{"result", "aime.benchmark.result", "168dd2c55a2439d159da2c290dbb50cb4ff91627594136d205770605114d61b2"},
    PublishedContract{"metrics_spec", "aime.benchmark.metrics", "8951254eec7b874085a2373ac7bee68bd18b32bcb6c7294c14a2d77dd90c5a12"},
    PublishedContract{"package", "aime.benchmark.analysis-package", "28efb5984f36429a5be21fc8d2e2a90bf0ac2d694f25b80de5343690b257a24f"}};
constexpr auto metricsFileHash = "6a82afd21d3084dcf8c681f519c9283f9b450672b5fad5b81c93442e87a83d72";
constexpr auto legacyPerformanceHash = "800a2c199f82cbaca343859c82c8f4b2b71eb5b8fdcf9ce61668c791797abfbb";
[[noreturn]] void fail(const char *code) { throw std::runtime_error(code); }
std::string text(const Json &object, const char *key) {
    if (!object.contains(key) || !object[key].is_string()) fail("BENCH_FIELDS");
    return object[key].get<std::string>();
}
bool hash(const std::string &value) {
    return value.size() == 64 && value.find_first_not_of("0123456789abcdef") == std::string::npos;
}
bool version(const std::string &value) {
    static const QRegularExpression pattern(QStringLiteral(
        "^(0|[1-9][0-9]*)\\.(0|[1-9][0-9]*)\\.(0|[1-9][0-9]*)"
        "(?:-(?:0|[1-9][0-9]*|[0-9]*[A-Za-z-][0-9A-Za-z-]*)(?:\\.(?:0|[1-9][0-9]*|[0-9]*[A-Za-z-][0-9A-Za-z-]*))*)?"
        "(?:\\+[0-9A-Za-z-]+(?:\\.[0-9A-Za-z-]+)*)?$"));
    return value.size() <= 256 && pattern.match(QString::fromStdString(value)).hasMatch();
}
BenchmarkNumber number(const Json &value) {
    if (value.is_number_unsigned()) return value.get<std::uint64_t>();
    if (value.is_number_integer()) return value.get<std::int64_t>();
    if (value.is_number_float() && std::isfinite(value.get<double>())) return value.get<double>();
    fail("BENCH_METRIC_NUMBER");
}
std::uint64_t count(const Json &value) {
    if (!value.is_number_integer() || (!value.is_number_unsigned() && value.get<std::int64_t>() < 0))
        fail("BENCH_SAMPLE_COUNT");
    return value.get<std::uint64_t>();
}
Json safeSource(const Json &document) {
    Json result = Json::object();
    if (!document.contains("source") || !document["source"].is_object()) return result;
    const auto &source = document["source"];
    for (const auto *key : {"application_id", "app_version", "mode", "artifact_origin", "workspace_id", "release_id",
            "build_id", "producer_id", "instance_id", "session_id", "algorithm_revision", "model_sha256",
            "model_contract_sha256", "parameter_manifest_sha256", "profile_document_sha256", "profile_canonical_sha256"})
        if (source.contains(key) && (source[key].is_string() || source[key].is_null())) result[key] = source[key];
    if (source.contains("tracking_config_revision") && source["tracking_config_revision"].is_number_integer())
        result["tracking_config_revision"] = count(source["tracking_config_revision"]);
    if (source.contains("components") && source["components"].is_object()) {
        result["components"] = Json::object();
        for (const auto *key : {"desktop", "core", "benchmark"})
            if (source["components"].contains(key) && source["components"][key].is_string())
                result["components"][key] = source["components"][key];
    }
    return result;
}
void validateSource(const Json &document) {
    if (!document.contains("source") || !document["source"].is_object()) fail("BENCH_SOURCE");
    const auto &source = document["source"];
    if (text(source, "application_id") != "AIMe2" || text(source, "app_version").empty()
            || text(source, "algorithm_revision").empty()) fail("BENCH_SOURCE");
    const auto mode = text(source, "mode");
    const auto origin = text(source, "artifact_origin");
    if ((mode != "dev" && mode != "test" && mode != "release") || (origin != "dev" && origin != "candidate"))
        fail("BENCH_SOURCE");
    static const QRegularExpression uuid(QStringLiteral("^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$"));
    for (const auto *key : {"workspace_id", "instance_id", "session_id"}) {
        const auto value = text(source, key);
        if (!uuid.match(QString::fromStdString(value)).hasMatch() || value == "00000000-0000-0000-0000-000000000000")
            fail("BENCH_SOURCE_UUID");
    }
    for (const auto *key : {"build_id", "producer_id", "model_sha256", "model_contract_sha256", "parameter_manifest_sha256",
            "profile_document_sha256", "profile_canonical_sha256"})
        if (!hash(text(source, key))) fail("BENCH_SOURCE_HASH");
    if (!source.contains("release_id") || (!source["release_id"].is_null() && !source["release_id"].is_string())
            || !source.contains("tracking_config_revision")) fail("BENCH_SOURCE");
    (void)count(source["tracking_config_revision"]);
    if (!source.contains("components") || !source["components"].is_object()) fail("BENCH_SOURCE_COMPONENTS");
    for (const auto *key : {"desktop", "core", "benchmark"})
        if (!hash(text(source["components"], key))) fail("BENCH_SOURCE_COMPONENTS");
    if (source["components"]["benchmark"] != source["producer_id"]) fail("BENCH_SOURCE_PRODUCER");
}
void legacyMetrics(const Json &object, const std::string &prefix, std::vector<BenchmarkMetric> &output) {
    for (const auto &[key, value] : object.items()) {
        if (key.size() > 256 || prefix.size() + key.size() + (prefix.empty() ? 0 : 1) > 256)
            fail("BENCH_METRIC_ID");
        const auto id = prefix.empty() ? key : prefix + "." + key;
        if (value.is_object()) legacyMetrics(value, id, output);
        else if (value.is_number() || value.is_null()) {
            if (output.size() >= 4096) fail("BENCH_METRIC_COUNT");
            output.push_back({id, value.is_null() ? std::optional<BenchmarkNumber>{} : number(value),
                              "legacy", {}, {}, {}});
        }
    }
}
void validateRecordedFields(const Json &document, const std::string &samplesVersion) {
    for (const auto *key : {"data_sufficiency", "diagnostics", "legacy_payload"})
        if (!document.contains(key) || !document[key].is_object()) fail("BENCH_FIELDS");
    if (!document.contains("error") || (!document["error"].is_null() && !document["error"].is_object()))
        fail("BENCH_FIELDS");
    if (!document.contains("collection") || !document["collection"].is_object()) fail("BENCH_COLLECTION");
    const auto &collection = document["collection"];
    if (text(collection, "samples_schema_version") != samplesVersion || !collection.contains("stream_ids")
            || !collection["stream_ids"].is_array() || collection["stream_ids"].empty()
            || !collection.contains("fields") || !collection["fields"].is_object()) fail("BENCH_COLLECTION");
    std::set<std::string> streams;
    for (const auto &stream : collection["stream_ids"])
        if (!stream.is_string() || !streams.insert(stream.get<std::string>()).second) fail("BENCH_COLLECTION");
    for (const auto &[stream, fields] : collection["fields"].items()) {
        if (!fields.is_array()) fail("BENCH_COLLECTION");
        std::set<std::string> unique;
        for (const auto &field : fields)
            if (!field.is_string() || !unique.insert(field.get<std::string>()).second) fail("BENCH_COLLECTION");
    }
    if (!document.contains("artifacts") || !document["artifacts"].is_array()) fail("BENCH_ARTIFACTS");
    for (const auto &artifact : document["artifacts"]) {
        if (!artifact.is_object() || text(artifact, "path").empty() || !artifact.contains("sha256")
                || !artifact.contains("size")) fail("BENCH_ARTIFACTS");
        (void)text(artifact, "role");
        if (!artifact["sha256"].is_null() && !hash(text(artifact, "sha256"))) fail("BENCH_ARTIFACTS");
        if (!artifact["size"].is_null()) (void)count(artifact["size"]);
    }
    if (!document.contains("verdicts") || !document["verdicts"].is_object()) fail("BENCH_VERDICTS");
    for (const auto &verdict : document["verdicts"])
        if (!verdict.is_string() || !std::set<std::string>{"PASS", "FAIL", "INCONCLUSIVE", "AVAILABLE"}
                .contains(verdict.get<std::string>())) fail("BENCH_VERDICTS");
}
}
std::map<std::string, BenchmarkVersionReference> BenchmarkResultReader::references(std::string_view document) {
    const auto root = runtime::detail::objectFromJson(document, "BENCH");
    if (!root.contains("benchmark_versions") || !root["benchmark_versions"].is_object()) fail("BENCH_VERSIONS");
    const auto &versions = root["benchmark_versions"];
    if (versions.size() != contracts.size()) fail("BENCH_VERSIONS");
    std::map<std::string, BenchmarkVersionReference> result;
    for (const auto &contract : contracts) {
        if (!versions.contains(contract.family) || !versions[contract.family].is_object()) fail("BENCH_VERSIONS");
        const auto &reference = versions[contract.family];
        auto schema = text(reference, "schema");
        auto semantic = text(reference, "schema_version");
        auto identity = text(reference, "definition_sha256");
        if (schema != contract.schema || !version(semantic) || !hash(identity)) fail("BENCH_VERSION_IDENTITY");
        const bool recognized = semantic == "1.0.0";
        if (recognized && identity != contract.bundle) fail("BENCH_DEFINITION_HASH");
        result.emplace(contract.family, BenchmarkVersionReference{schema, semantic, identity, recognized});
    }
    return result;
}
BenchmarkResult BenchmarkResultReader::unsupportedPackage(std::string_view package) {
    const auto document = runtime::detail::objectFromJson(package, "BENCH");
    BenchmarkResult result;
    result.read_state = BenchmarkReadState::UnsupportedMajor;
    result.definition_identity = "unsupported_major";
    result.source_document = safeSource(document).dump();
    result.versions = references(package);
    return result;
}
BenchmarkResult BenchmarkResultReader::read(std::string_view run, std::string_view metricsDefinition,
        std::string_view legacyPerformance) {
    const auto document = runtime::detail::objectFromJson(run, "BENCH");
    BenchmarkResult result;
    result.run_document = run;
    result.source_document = safeSource(document).dump();
    const bool current = document.value("schema", Json{}) == "aime.benchmark.result";
    if (!current || !document.contains("schema_version")) {
        const bool performanceDocument = document.value("schema", Json{}) == "aimer.v1.16.performance.v1";
        if (document.contains("status") && document["status"].is_string()) result.state = document["status"].get<std::string>();
        result.read_state = document.value("version", Json{}) == "v1.23" ? BenchmarkReadState::Legacy : BenchmarkReadState::Unversioned;
        result.definition_identity = "definition_unverified";
        if (document.contains("verdicts") && document["verdicts"].is_object())
            result.verdicts_document = document["verdicts"].dump();
        if (document.contains("metrics") && document["metrics"].is_object()) legacyMetrics(document["metrics"], {}, result.metrics);
        if (performanceDocument) legacyMetrics(document, "performance", result.metrics);
        if (performanceDocument && runtime::sha256Text(run) == legacyPerformanceHash) {
            result.read_state = BenchmarkReadState::Legacy;
            result.definition_verified = true;
            result.definition_identity = "aime.legacy.v1.23.benchmark.a01";
        }
        if (!legacyPerformance.empty()) {
            const auto performance = runtime::detail::objectFromJson(legacyPerformance, "BENCH");
            legacyMetrics(performance, "performance", result.metrics);
            if (runtime::sha256Text(legacyPerformance) == legacyPerformanceHash) {
                result.read_state = BenchmarkReadState::Legacy;
                result.definition_verified = true;
                result.definition_identity = "aime.legacy.v1.23.benchmark.a01";
            }
        }
        return result;
    }
    const auto semantic = text(document, "schema_version");
    if (!version(semantic)) fail("BENCH_RESULT_VERSION");
    if (!semantic.starts_with("1.")) {
        result.read_state = BenchmarkReadState::UnsupportedMajor;
        result.definition_identity = "unsupported_major";
        result.versions.emplace("result", BenchmarkVersionReference{"aime.benchmark.result", semantic, {}, false});
        return result;
    }
    result.versions = references(run);
    if (semantic != result.versions.at("result").version) fail("BENCH_RESULT_VERSION");
    for (const auto &[family, reference] : result.versions) {
        if (!reference.version.starts_with("1.")) {
            result.read_state = BenchmarkReadState::UnsupportedMajor;
            result.definition_identity = "unsupported_major";
            return result;
        }
    }
    result.read_state = BenchmarkReadState::Current;
    validateSource(document);
    if (result.versions.at("result").recognized) validateRecordedFields(document, result.versions.at("samples").version);
    result.definition_verified = true;
    for (const auto &[family, reference] : result.versions) result.definition_verified &= reference.recognized;
    result.definition_identity = result.definition_verified ? "recognized" : "definition_unverified";
    result.state = text(document, "state");
    if (!std::set<std::string>{"collecting", "finalizing", "complete", "interrupted", "failed"}.contains(result.state))
        fail("BENCH_STATE");
    if (!document.contains("evaluation_config") || !document["evaluation_config"].is_object()) fail("BENCH_EVALUATION");
    const auto &evaluation = document["evaluation_config"];
    const auto canonical = text(evaluation, "canonical_json");
    const auto evaluationHash = text(evaluation, "sha256");
    if (!hash(evaluationHash) || runtime::sha256Text(canonical) != evaluationHash
            || !evaluation.contains("values") || runtime::detail::objectFromJson(canonical, "BENCH") != evaluation["values"])
        fail("BENCH_EVALUATION_HASH");
    if (!document.contains("metrics") || !document["metrics"].is_object() || document["metrics"].size() > 4096)
        fail("BENCH_METRICS");
    std::map<std::string, Json> definitions;
    if (!metricsDefinition.empty()) {
        const auto definition = runtime::detail::objectFromJson(metricsDefinition, "BENCH");
        if (text(definition, "schema") != "aime.benchmark.metrics"
                || text(definition, "schema_version") != result.versions.at("metrics_spec").version
                || !definition.contains("metrics") || !definition["metrics"].is_array() || definition["metrics"].size() > 4096)
            fail("BENCH_METRIC_DEFINITION");
        if (result.versions.at("metrics_spec").recognized && runtime::sha256Text(metricsDefinition) != metricsFileHash)
            fail("BENCH_METRIC_DEFINITION_HASH");
        for (const auto &item : definition["metrics"])
            if (!item.is_object() || !definitions.emplace(text(item, "metric_id"), item).second) fail("BENCH_METRIC_ID");
        result.metrics_definition_document = metricsDefinition;
    } else result.definition_verified = false;
    if (!definitions.empty() && definitions.size() != document["metrics"].size()) fail("BENCH_METRIC_CATALOG");
    for (const auto &[id, item] : document["metrics"].items()) {
        if (id.empty() || id.size() > 256 || !item.is_object() || !item.contains("value")) fail("BENCH_METRIC_ID");
        const auto status = text(item, "status");
        const auto unit = text(item, "unit");
        if (result.versions.at("result").recognized && status != "available" && status != "insufficient" && status != "unavailable")
            fail("BENCH_METRIC_STATUS");
        if (result.versions.at("result").recognized && ((status == "unavailable") != item["value"].is_null()))
            fail("BENCH_METRIC_STATUS_VALUE");
        BenchmarkMetric metric = {id, item["value"].is_null() ? std::optional<BenchmarkNumber>{} : number(item["value"]), status, unit, {}, {}};
        if (!item.contains("valid_sample_count")) fail("BENCH_SAMPLE_COUNT");
        if (!item["valid_sample_count"].is_null()) metric.valid_sample_count = count(item["valid_sample_count"]);
        if (!definitions.empty()) {
            if (!definitions.contains(id) || text(definitions.at(id), "unit") != unit) fail("BENCH_METRIC_CATALOG");
            metric.definition_document = definitions.at(id).dump();
        }
        result.metrics.push_back(std::move(metric));
    }
    if (!document.contains("verdicts") || !document["verdicts"].is_object()) fail("BENCH_VERDICTS");
    result.verdicts_document = document["verdicts"].dump();
    if (!result.definition_verified) result.definition_identity = "definition_unverified";
    return result;
}
std::string BenchmarkResultReader::numberText(const BenchmarkNumber &value) {
    return std::visit([](const auto &number) { return Json(number).dump(); }, value);
}
}
