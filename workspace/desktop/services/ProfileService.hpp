/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once
#include "ProfileCodec.hpp"
#include "StoreFiles.hpp"
#include "AnalysisPackageReader.hpp"

namespace aime::desktop {
struct ProfileReference {
    std::string relative_profile_path;
    std::string document_sha256;
    std::string profile_sha256;
    std::string manifest_sha256;
    bool operator==(const ProfileReference &) const = default;
};
struct ImportedProfileDocument {
    std::string document;
    aimer::TrackingProfile profile;
};
class ProfileService final {
public:
    ProfileService(runtime::RuntimeContext context, const aimer::TrackingConfig &config,
        storage::WriteObserver observer = {});
    [[nodiscard]] ProfileReference prepare(std::string_view document) const;
    [[nodiscard]] aimer::TrackingProfile load(const ProfileReference &reference) const;
    [[nodiscard]] ImportedProfileDocument readImport(const runtime::fs::path &path,
        const PackageCancellation &cancelled = {}) const;
    [[nodiscard]] ProfileReference exportSaved(const runtime::fs::path &destination) const;
    static void validateReference(const ProfileReference &reference);
private:
    runtime::RuntimeContext context_;
    const aimer::TrackingConfig &config_;
    storage::WriteObserver observer_;
};
}
