/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once
#include "TrackingConfig.hpp"
#include <string>
#include <string_view>
namespace aimer {
inline constexpr std::string_view trackingProfileSchema = "aimer.v1.23.tracking-profile.v1";
inline constexpr std::string_view trackingProfileVersion = "v1.23";
inline constexpr std::string_view legacyTrackingManifestSha256 =
    "5F9DFC1FDAE53F8DA073ED9B4B7656CA457BE9BCDA08DD12BDE97BEC802794CC";
inline constexpr std::size_t maximumTrackingProfileBytes = 1024 * 1024;
struct TrackingProfile {
    std::string schema;
    std::string version;
    std::string manifestSha256;
    std::string profileSha256;
    std::string createdAt;
    std::string sourceName;
    TrackingConfig::Values parameters;
};
class ProfileCodec final {
public:
    [[nodiscard]] static TrackingConfig::Values decodeParameters(std::string_view document,
                                                               const TrackingConfig &config);
    [[nodiscard]] static TrackingProfile decode(std::string_view document,
        const TrackingConfig &config, std::string_view sourceName = "AIMeTrackingProfile");
    [[nodiscard]] static TrackingProfile decodeCompatible(std::string_view document,
        const TrackingConfig &config, std::string_view sourceName = "AIMeTrackingProfile");
    [[nodiscard]] static TrackingProfile convertForApplication(std::string_view document,
        const TrackingConfig &config, std::string_view createdAt,
        std::string_view sourceName = "AIMeTrackingProfile");
    [[nodiscard]] static std::string encode(const TrackingProfile &profile,
        const TrackingConfig &config);
    [[nodiscard]] static TrackingProfile defaults(const TrackingConfig &config,
        std::string_view createdAt);
};
}
