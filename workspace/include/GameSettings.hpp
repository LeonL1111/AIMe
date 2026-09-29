/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once

#include <numbers>
#include <string>
#include <vector>

#include "ModelContract.hpp"

inline constexpr int NEAR_DIST = 5;
inline constexpr float PI = std::numbers::pi_v<float>;
inline constexpr float TWO_PI = 2.0f * PI;
// Existing tracker and Author640 geometry use a 640-pixel reference space.
// The native v1.23 model crop is independently defined by ModelContract.hpp.
inline constexpr float DEFAULT_CAPTURE_SIZE = 640.0f;

enum class AimMappingMode {
    AdaptiveResolution,
    Author640
};

struct GameSettings {
    const std::string name;
    const float mouse_speed;
    const float default_sensitivity;
    // Vertical half-FOV calibration angle in radians.
    const float field_radian;
    const float pixels_per_radian;
    // Native render aspect ratio. This is intentionally independent from the
    // stretched client-area aspect ratio used for capture.
    const float render_aspect_ratio;
    const std::vector<std::string> targets;

    [[nodiscard]] static GameSettings getSettings(const std::string &gameName);
};
