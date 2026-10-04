/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once
#include "ProfileCodec.hpp"
#include "RuntimeContext.hpp"
#include "BenchmarkResultReader.hpp"
#include <functional>
#include <vector>

namespace aime::desktop {
using PackageCancellation = std::function<bool()>;
enum class AnalysisPackageFormat { LegacyV123, Benchmark };
struct VerifiedPackageMember {
    std::string path;
    std::string sha256;
    std::uint64_t size;
};
struct AnalysisPackage {
    AnalysisPackageFormat format;
    std::string package_document;
    std::string profile_document;
    std::optional<aimer::TrackingProfile> profile = std::nullopt;
    std::vector<VerifiedPackageMember> members;
    std::optional<BenchmarkResult> result = std::nullopt;
};
// Synchronous file-only reader. Invoke on a file worker; cancellation is polled every 64 KiB.
class AnalysisPackageReader final {
public:
    [[nodiscard]] static bool isZip(const runtime::fs::path &path);
    [[nodiscard]] static AnalysisPackage read(const runtime::fs::path &path,
        const aimer::TrackingConfig &config, const PackageCancellation &cancelled = {});
    [[nodiscard]] static AnalysisPackageFormat dispatch(std::string_view schema);
};
}
