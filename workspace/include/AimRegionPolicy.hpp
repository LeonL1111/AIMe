/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace aimer {

class TrackingConfigSnapshot;

enum class TargetFamily {
    Ct,
    T
};

enum class RequestedAimRegion {
    Body,
    Head
};

enum class DetectionRole {
    Body,
    Head
};

struct AimRegionPolicy {
    std::string requestedTarget;
    int requestedClassId{-1};
    TargetFamily family{TargetFamily::Ct};
    RequestedAimRegion requestedRegion{RequestedAimRegion::Body};
    bool bodyFirstHeadFallbackEnabled{false};
    int bodyClassId{-1};
    int headClassId{-1};
    std::uint32_t allowedClassMask{0};

    [[nodiscard]] bool allowsClass(int classId) const noexcept;
};

[[nodiscard]] AimRegionPolicy resolveAimRegionPolicy(
    std::string_view requestedTarget,
    bool bodyFirstHeadFallbackEnabled);

[[nodiscard]] AimRegionPolicy resolveAimRegionPolicy(
    std::string_view requestedTarget,
    const TrackingConfigSnapshot &config);

[[nodiscard]] std::string_view targetFamilyName(TargetFamily family) noexcept;
[[nodiscard]] std::string_view requestedAimRegionName(
    RequestedAimRegion region) noexcept;
[[nodiscard]] std::string_view detectionRoleName(
    DetectionRole role) noexcept;
[[nodiscard]] bool isBodyClass(
    const AimRegionPolicy &policy,
    int classId) noexcept;
[[nodiscard]] bool isHeadClass(
    const AimRegionPolicy &policy,
    int classId) noexcept;
[[nodiscard]] bool sameEffectiveTargetFamily(
    const AimRegionPolicy &left,
    const AimRegionPolicy &right) noexcept;

} // namespace aimer
