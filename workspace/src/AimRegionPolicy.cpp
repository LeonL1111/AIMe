/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "AimRegionPolicy.hpp"

#include "TrackingConfig.hpp"

#include <stdexcept>

namespace aimer {
namespace {
[[nodiscard]] constexpr std::uint32_t classMask(const int classId) noexcept {
    return classId >= 0 && classId < 32
        ? (std::uint32_t{1} << static_cast<unsigned int>(classId))
        : 0U;
}
} // namespace

bool AimRegionPolicy::allowsClass(const int classId) const noexcept {
    const std::uint32_t mask = classMask(classId);
    return mask != 0U && (allowedClassMask & mask) != 0U;
}

AimRegionPolicy resolveAimRegionPolicy(
    const std::string_view requestedTarget,
    const bool bodyFirstHeadFallbackEnabled) {
    AimRegionPolicy policy;
    policy.requestedTarget = requestedTarget;
    policy.bodyFirstHeadFallbackEnabled = bodyFirstHeadFallbackEnabled;

    if (requestedTarget == "ct" || requestedTarget == "ct_head") {
        policy.family = TargetFamily::Ct;
        policy.bodyClassId = 0;
        policy.headClassId = 1;
        policy.requestedRegion = requestedTarget == "ct"
            ? RequestedAimRegion::Body
            : RequestedAimRegion::Head;
    } else if (requestedTarget == "t" || requestedTarget == "t_head") {
        policy.family = TargetFamily::T;
        policy.bodyClassId = 2;
        policy.headClassId = 3;
        policy.requestedRegion = requestedTarget == "t"
            ? RequestedAimRegion::Body
            : RequestedAimRegion::Head;
    } else {
        throw std::invalid_argument(
            "unsupported target option for aim-region policy: " +
            std::string(requestedTarget));
    }

    policy.requestedClassId = policy.requestedRegion == RequestedAimRegion::Body
        ? policy.bodyClassId
        : policy.headClassId;
    policy.allowedClassMask = bodyFirstHeadFallbackEnabled
        ? classMask(policy.bodyClassId) | classMask(policy.headClassId)
        : classMask(policy.requestedClassId);
    return policy;
}

AimRegionPolicy resolveAimRegionPolicy(
    const std::string_view requestedTarget,
    const TrackingConfigSnapshot &config) {
    return resolveAimRegionPolicy(
        requestedTarget,
        config.boolean("selection.body_first_head_fallback_enabled"));
}

std::string_view targetFamilyName(const TargetFamily family) noexcept {
    return family == TargetFamily::Ct ? "ct" : "t";
}

std::string_view requestedAimRegionName(
    const RequestedAimRegion region) noexcept {
    return region == RequestedAimRegion::Body ? "body" : "head";
}

std::string_view detectionRoleName(const DetectionRole role) noexcept {
    return role == DetectionRole::Body ? "body" : "head";
}

bool isBodyClass(
    const AimRegionPolicy &policy,
    const int classId) noexcept {
    return classId == policy.bodyClassId;
}

bool isHeadClass(
    const AimRegionPolicy &policy,
    const int classId) noexcept {
    return classId == policy.headClassId;
}

bool sameEffectiveTargetFamily(
    const AimRegionPolicy &left,
    const AimRegionPolicy &right) noexcept {
    return left.family == right.family;
}

} // namespace aimer
