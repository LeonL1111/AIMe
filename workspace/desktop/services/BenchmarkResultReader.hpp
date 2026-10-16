/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace aime::desktop {
using BenchmarkNumber = std::variant<std::int64_t, std::uint64_t, double>;
enum class BenchmarkReadState { Current, Legacy, Unversioned, UnsupportedMajor };
struct BenchmarkVersionReference {
    std::string schema;
    std::string version;
    std::string definition_sha256;
    bool recognized = false;
};
struct BenchmarkMetric {
    std::string metric_id;
    std::optional<BenchmarkNumber> value = std::nullopt;
    std::string status;
    std::string unit;
    std::optional<std::uint64_t> valid_sample_count = std::nullopt;
    std::string definition_document;
};
struct BenchmarkResult {
    BenchmarkReadState read_state = BenchmarkReadState::Unversioned;
    bool definition_verified = false;
    std::string definition_identity;
    std::map<std::string, BenchmarkVersionReference> versions;
    std::string source_document;
    std::string run_document;
    std::string metrics_definition_document;
    std::string state;
    std::string verdicts_document;
    std::string read_error;
    std::vector<BenchmarkMetric> metrics;
    // Original bytes retained only after package/Profile identity validation.
    std::string profile_document;
};
// Parses bounded data only. Original bytes and optional extensions remain in the DTO.
class BenchmarkResultReader final {
public:
    [[nodiscard]] static std::map<std::string, BenchmarkVersionReference> references(std::string_view document);
    [[nodiscard]] static BenchmarkResult unsupportedPackage(std::string_view package);
    [[nodiscard]] static BenchmarkResult read(std::string_view run,
        std::string_view metricsDefinition = {}, std::string_view legacyPerformance = {});
    [[nodiscard]] static std::string numberText(const BenchmarkNumber &value);
};
}
