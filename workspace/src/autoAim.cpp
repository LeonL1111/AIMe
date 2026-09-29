/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "AutoAim.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "TrackingConfig.hpp"

namespace {
constexpr float CS2_JACOBIAN_CALIBRATION_X = 0.97f;
constexpr float CS2_JACOBIAN_CALIBRATION_Y = 0.93f;
constexpr float MAX_JACOBIAN_RATIO = 1.30f;

struct AimFocalGeometry {
    float focalX{0.0f};
    float focalY{0.0f};
};

[[nodiscard]] AimFocalGeometry resolveFocalGeometry(
    const GameSettings &settings,
    const float sourceWidth,
    const float sourceHeight,
    const AimMappingMode mappingMode) {
    const float referenceWidth = mappingMode == AimMappingMode::AdaptiveResolution
                                     ? std::max(1.0f, sourceWidth)
                                     : DEFAULT_CAPTURE_SIZE;
    const float referenceHeight = mappingMode == AimMappingMode::AdaptiveResolution
                                      ? std::max(1.0f, sourceHeight)
                                      : DEFAULT_CAPTURE_SIZE;
    const float halfFov = std::clamp(settings.field_radian, 0.01f, 1.55f);
    const float tangent = std::tan(halfFov);
    if (!std::isfinite(tangent) || std::abs(tangent) < 1e-6f ||
        !std::isfinite(settings.render_aspect_ratio) ||
        settings.render_aspect_ratio <= 0.0f) {
        return {};
    }

    // The horizontal FOV belongs to the native render aspect ratio. The
    // captured client dimensions are used only to express that FOV after
    // non-uniform fullscreen stretching.
    const float horizontalHalfFov = std::atan(tangent * settings.render_aspect_ratio);
    return {
        referenceWidth * 0.5f / std::tan(horizontalHalfFov),
        referenceHeight * 0.5f / tangent
    };
}

[[nodiscard]] float calibratedAxisJacobian(const float error,
                                           const float focal,
                                           const float countsPerRadian,
                                           const float sensitivityScale,
                                           const float calibration) {
    if (!(focal > 0.0f) || !(countsPerRadian > 0.0f) ||
        !(sensitivityScale > 0.0f) || !std::isfinite(error)) {
        return 0.0f;
    }
    const float center = calibration * focal /
                         (countsPerRadian * sensitivityScale);
    const float ratio = std::clamp(
        1.0f + (error * error) / (focal * focal),
        1.0f,
        static_cast<float>(aimer::trackingConfigFloat(
            "control.maximum_jacobian_ratio")));
    return center * ratio;
}
} // namespace

bool isHeadTargetName(const std::string &target) {
    return target == "head" || target.ends_with("_head");
}

int resolveTargetId(const GameSettings &settings, const std::string &target) {
    const auto it = std::find(settings.targets.begin(), settings.targets.end(), target);
    if (it == settings.targets.end()) return -1;
    return static_cast<int>(std::distance(settings.targets.begin(), it));
}

cv::Point2f getAimPointForBox(const cv::Rect2f &box, const bool aimAtHead) {
    if (box.width <= 0 || box.height <= 0) return {};

    const float centerX = box.x + box.width * 0.5f;
    const float centerY = box.y + box.height * 0.5f;

    // Head-class boxes use their geometric center; body-class boxes use upper torso.
    const float aimY = aimAtHead
                           ? centerY
                           : centerY - box.height * static_cast<float>(
                                 aimer::trackingConfigFloat(
                                     "control.body_anchor_offset_ratio"));
    return {centerX, aimY};
}

cv::Point2f mapScreenDeltaToMouseCommand(const float x,
                                         const float y,
                                         const GameSettings &settings,
                                         const float sensitivity,
                                         const float sourceWidth,
                                         const float sourceHeight,
                                         const AimMappingMode mappingMode) {
    if (!std::isfinite(x) || !std::isfinite(y) ||
        !std::isfinite(sensitivity) || sensitivity <= 0.0f) {
        return {};
    }

    const AimFocalGeometry geometry = resolveFocalGeometry(
        settings, sourceWidth, sourceHeight, mappingMode);
    if (!(geometry.focalX > 0.0f) || !(geometry.focalY > 0.0f)) return {};
    const float sensitivityScale = settings.default_sensitivity / sensitivity;

    const float commandX = std::atan2(x, geometry.focalX) *
                           settings.pixels_per_radian * sensitivityScale;
    const float commandY = std::atan2(y, geometry.focalY) *
                           settings.pixels_per_radian * sensitivityScale;

    if (!std::isfinite(commandX) || !std::isfinite(commandY)) return {};
    return {commandX, commandY};
}

cv::Point2f mapScreenVelocityToMouseRate(
    const cv::Point2f &pixelDelta,
    const cv::Point2f &pixelVelocityPxS,
    const GameSettings &settings,
    const float gameSensitivity,
    const float sourceWidth,
    const float sourceHeight,
    const AimMappingMode mappingMode) {
    if (!std::isfinite(pixelDelta.x) || !std::isfinite(pixelDelta.y) ||
        !std::isfinite(pixelVelocityPxS.x) || !std::isfinite(pixelVelocityPxS.y) ||
        !std::isfinite(gameSensitivity) || gameSensitivity <= 0.0f) {
        return {};
    }

    const AimFocalGeometry geometry = resolveFocalGeometry(
        settings, sourceWidth, sourceHeight, mappingMode);
    if (!(geometry.focalX > 0.0f) || !(geometry.focalY > 0.0f)) return {};

    const float sensitivityScale = settings.default_sensitivity / gameSensitivity;
    const float radiansPerPixelX = geometry.focalX /
        (geometry.focalX * geometry.focalX + pixelDelta.x * pixelDelta.x);
    const float radiansPerPixelY = geometry.focalY /
        (geometry.focalY * geometry.focalY + pixelDelta.y * pixelDelta.y);
    return {
        pixelVelocityPxS.x * radiansPerPixelX *
            settings.pixels_per_radian * sensitivityScale,
        pixelVelocityPxS.y * radiansPerPixelY *
            settings.pixels_per_radian * sensitivityScale
    };
}

LocalMouseJacobian resolveLocalMouseJacobian(
    const cv::Point2f &pixelDelta,
    const GameSettings &settings,
    const float gameSensitivity,
    const float sourceWidth,
    const float sourceHeight,
    const AimMappingMode mappingMode) {
    if (!std::isfinite(pixelDelta.x) || !std::isfinite(pixelDelta.y) ||
        !std::isfinite(gameSensitivity) || gameSensitivity <= 0.0f) {
        return {};
    }

    const AimFocalGeometry geometry = resolveFocalGeometry(
        settings, sourceWidth, sourceHeight, mappingMode);
    if (!(geometry.focalX > 0.0f) || !(geometry.focalY > 0.0f)) return {};

    const float sensitivityScale = settings.default_sensitivity / gameSensitivity;
    const float calibrationX = settings.name == "cs2"
                                   ? static_cast<float>(aimer::trackingConfigFloat(
                                         "control.cs2_jacobian_calibration_x"))
                                   : 1.0f;
    const float calibrationY = settings.name == "cs2"
                                   ? static_cast<float>(aimer::trackingConfigFloat(
                                         "control.cs2_jacobian_calibration_y"))
                                   : 1.0f;
    return {
        calibratedAxisJacobian(pixelDelta.x, geometry.focalX,
                               settings.pixels_per_radian,
                               sensitivityScale, calibrationX),
        calibratedAxisJacobian(pixelDelta.y, geometry.focalY,
                               settings.pixels_per_radian,
                               sensitivityScale, calibrationY)
    };
}

cv::Point2f mapPixelsToCalibratedMouseCounts(
    const cv::Point2f &pixelDelta,
    const GameSettings &settings,
    const float gameSensitivity,
    const float sourceWidth,
    const float sourceHeight,
    const AimMappingMode mappingMode) {
    const LocalMouseJacobian jacobian = resolveLocalMouseJacobian(
        pixelDelta, settings, gameSensitivity,
        sourceWidth, sourceHeight, mappingMode);
    if (!(jacobian.xPxPerCount > 0.0f) ||
        !(jacobian.yPxPerCount > 0.0f)) {
        return {};
    }
    return {
        pixelDelta.x / jacobian.xPxPerCount,
        pixelDelta.y / jacobian.yPxPerCount
    };
}

cv::Point2f mapPixelVelocityToCalibratedMouseRate(
    const cv::Point2f &pixelDelta,
    const cv::Point2f &pixelVelocityPxS,
    const GameSettings &settings,
    const float gameSensitivity,
    const float sourceWidth,
    const float sourceHeight,
    const AimMappingMode mappingMode) {
    if (!std::isfinite(pixelVelocityPxS.x) ||
        !std::isfinite(pixelVelocityPxS.y)) {
        return {};
    }
    const LocalMouseJacobian jacobian = resolveLocalMouseJacobian(
        pixelDelta, settings, gameSensitivity,
        sourceWidth, sourceHeight, mappingMode);
    if (!(jacobian.xPxPerCount > 0.0f) ||
        !(jacobian.yPxPerCount > 0.0f)) {
        return {};
    }
    return {
        pixelVelocityPxS.x / jacobian.xPxPerCount,
        pixelVelocityPxS.y / jacobian.yPxPerCount
    };
}
