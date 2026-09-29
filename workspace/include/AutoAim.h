/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once

#include <opencv2/core.hpp>

#include <string>

#include "GameSettings.hpp"

struct LocalMouseJacobian {
    float xPxPerCount{0.0f};
    float yPxPerCount{0.0f};
};

[[nodiscard]] bool isHeadTargetName(const std::string &target);

[[nodiscard]] int resolveTargetId(const GameSettings &settings,
                                  const std::string &target);

[[nodiscard]] cv::Point2f getAimPointForBox(const cv::Rect2f &box,
                                            bool aimAtHead);

[[nodiscard]] cv::Point2f mapScreenDeltaToMouseCommand(
    float x,
    float y,
    const GameSettings &settings,
    float sensitivity,
    float sourceWidth = DEFAULT_CAPTURE_SIZE,
    float sourceHeight = DEFAULT_CAPTURE_SIZE,
    AimMappingMode mappingMode = AimMappingMode::Author640);

[[nodiscard]] cv::Point2f mapScreenVelocityToMouseRate(
    const cv::Point2f &pixelDelta,
    const cv::Point2f &pixelVelocityPxS,
    const GameSettings &settings,
    float gameSensitivity,
    float sourceWidth = DEFAULT_CAPTURE_SIZE,
    float sourceHeight = DEFAULT_CAPTURE_SIZE,
    AimMappingMode mappingMode = AimMappingMode::Author640);

[[nodiscard]] LocalMouseJacobian resolveLocalMouseJacobian(
    const cv::Point2f &pixelDelta,
    const GameSettings &settings,
    float gameSensitivity,
    float sourceWidth = DEFAULT_CAPTURE_SIZE,
    float sourceHeight = DEFAULT_CAPTURE_SIZE,
    AimMappingMode mappingMode = AimMappingMode::Author640);

[[nodiscard]] cv::Point2f mapPixelsToCalibratedMouseCounts(
    const cv::Point2f &pixelDelta,
    const GameSettings &settings,
    float gameSensitivity,
    float sourceWidth = DEFAULT_CAPTURE_SIZE,
    float sourceHeight = DEFAULT_CAPTURE_SIZE,
    AimMappingMode mappingMode = AimMappingMode::Author640);

[[nodiscard]] cv::Point2f mapPixelVelocityToCalibratedMouseRate(
    const cv::Point2f &pixelDelta,
    const cv::Point2f &pixelVelocityPxS,
    const GameSettings &settings,
    float gameSensitivity,
    float sourceWidth = DEFAULT_CAPTURE_SIZE,
    float sourceHeight = DEFAULT_CAPTURE_SIZE,
    AimMappingMode mappingMode = AimMappingMode::Author640);
