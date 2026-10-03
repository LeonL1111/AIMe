/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "ProfileService.hpp"
#include <stdexcept>
#include <utility>

namespace aime::desktop {
namespace {
bool hash(std::string_view value, std::string_view alphabet) {
    return value.size() == 64 && value.find_first_not_of(alphabet) == std::string_view::npos;
}
aimer::TrackingProfile decodeProfile(std::string_view text, const aimer::TrackingConfig &config) {
    try { return aimer::ProfileCodec::decode(text, config); }
    catch (const std::invalid_argument &error) { throw std::runtime_error(error.what()); }
}
}
ProfileService::ProfileService(runtime::RuntimeContext context, const aimer::TrackingConfig &config,
        storage::WriteObserver observer) : context_(std::move(context)), config_(config), observer_(std::move(observer)) {}
void ProfileService::validateReference(const ProfileReference &reference) {
    if (!hash(reference.document_sha256, "0123456789abcdef")
            || !hash(reference.profile_sha256, "0123456789ABCDEF")
            || !hash(reference.manifest_sha256, "0123456789ABCDEF")
            || reference.relative_profile_path != "profiles/" + reference.document_sha256 + ".json")
        throw std::runtime_error("STORE_PROFILE_REFERENCE");
}
ProfileReference ProfileService::prepare(std::string_view document) const {
    const auto profile = decodeProfile(document, config_);
    const auto raw = runtime::sha256Text(document);
    const ProfileReference reference{"profiles/" + raw + ".json", raw, profile.profileSha256, profile.manifestSha256};
    storage::directory(context_, context_.data_root / "profiles");
    storage::immutableWrite(context_, context_.data_root / runtime::pathFromUtf8(reference.relative_profile_path),
        QByteArray(document.data(), static_cast<qsizetype>(document.size())), "profile", observer_);
    (void)load(reference);
    return reference;
}
aimer::TrackingProfile ProfileService::load(const ProfileReference &reference) const {
    validateReference(reference);
    const auto bytes = storage::read(context_, context_.data_root / runtime::pathFromUtf8(reference.relative_profile_path));
    const std::string_view text(bytes.constData(), static_cast<std::size_t>(bytes.size()));
    if (runtime::sha256Text(text) != reference.document_sha256) throw std::runtime_error("STORE_PROFILE_RAW_HASH");
    auto profile = decodeProfile(text, config_);
    if (profile.profileSha256 != reference.profile_sha256 || profile.manifestSha256 != reference.manifest_sha256)
        throw std::runtime_error("STORE_PROFILE_HASH");
    return profile;
}
}
