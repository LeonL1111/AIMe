/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "GameSettings.hpp"

#include <stdexcept>
#include <utility>

namespace {
[[nodiscard]] constexpr float toRadians(const float degrees) noexcept {
    return degrees * PI / 180.0f;
}

[[nodiscard]] GameSettings makeSettings(std::string name,
                                        const float mouseSpeed,
                                         const float defaultSensitivity,
                                         const float fieldAngleDegrees,
                                         const float pixelsPerCircle,
                                         const float renderAspectRatio,
                                         std::vector<std::string> targets) {
    if (name.empty()) {
        throw std::invalid_argument("game name cannot be empty");
    }
    if (!(mouseSpeed > 0.0f) || !(defaultSensitivity > 0.0f) ||
        !(fieldAngleDegrees > 0.0f && fieldAngleDegrees < 89.0f) ||
        !(pixelsPerCircle > 0.0f) || !(renderAspectRatio > 0.0f) || targets.empty()) {
        throw std::invalid_argument("invalid game settings");
    }

    return GameSettings{
        std::move(name),
        mouseSpeed,
        defaultSensitivity,
        toRadians(fieldAngleDegrees),
        pixelsPerCircle / TWO_PI,
        renderAspectRatio,
        std::move(targets)
    };
}

const GameSettings VALORANT_SETTINGS = makeSettings(
    "valorant", 1.8f, 0.1f, 34.0f, 52488.0f, 16.0f / 9.0f, {"head", "enemy"});

const GameSettings CS2_SETTINGS = makeSettings(
    "cs2", 1.8f, 1.0f, 37.0f, 16296.0f, 4.0f / 3.0f,
    {"ct", "ct_head", "t", "t_head"});

const GameSettings SSJJ_SETTINGS = makeSettings(
    "ssjj", 0.5f, 10.0f, 28.2f, 18000.0f, 16.0f / 9.0f,
    {"ct", "ct_head", "t", "t_head"});
} // namespace

GameSettings GameSettings::getSettings(const std::string &gameName) {
    if (gameName == "valorant") return VALORANT_SETTINGS;
    if (gameName == "cs2") return CS2_SETTINGS;
    if (gameName == "ssjj") return SSJJ_SETTINGS;

    throw std::invalid_argument(
        "Unknown game name: " + gameName + ". Supported: valorant, cs2, ssjj");
}
