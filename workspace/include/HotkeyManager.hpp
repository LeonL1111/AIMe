/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <stop_token>
#include <string>
#include <vector>

class RuntimeState;

enum class HotkeyAction : std::uint8_t {
    Pause = 0,
    Resume = 1,
    SelectCtHead = 2,
    SelectTHead = 3,
    ToggleHeadBodyAdaptive = 4,
    ToggleKeyTracking = 5,
};

inline constexpr std::size_t HOTKEY_ACTION_COUNT =
    static_cast<std::size_t>(HotkeyAction::ToggleKeyTracking) + 1;
inline constexpr std::size_t HOTKEY_TRACKING_TRIGGER_INDEX = HOTKEY_ACTION_COUNT;
inline constexpr std::size_t HOTKEY_BINDING_COUNT = HOTKEY_ACTION_COUNT + 1;

struct HotkeyBindings {
    std::string pause{"none"};
    std::string resume{"none"};
    std::string ctHead{"none"};
    std::string tHead{"none"};
    std::string headBodyAdaptive{"none"};
    std::string trackingTrigger{"none"};
    std::string keyTrackingToggle{"none"};
    bool operator==(const HotkeyBindings &) const = default;
};

struct HotkeyChord {
    std::vector<int> modifiers;
    int triggerVirtualKey{0};
    std::string normalized{"none"};

    [[nodiscard]] bool enabled() const noexcept {
        return triggerVirtualKey != 0;
    }
};

struct HotkeyValidationResult {
    bool valid{false};
    std::string error;
    HotkeyBindings normalized;
    std::array<HotkeyChord, HOTKEY_BINDING_COUNT> chords{};
};

[[nodiscard]] HotkeyValidationResult validateHotkeyBindings(
    const HotkeyBindings &bindings);
[[nodiscard]] bool executeHotkeyAction(RuntimeState &runtimeState, HotkeyAction action);

class HotkeyManager {
public:
    explicit HotkeyManager(RuntimeState &runtimeState);

    HotkeyManager(const HotkeyManager &) = delete;
    HotkeyManager &operator=(const HotkeyManager &) = delete;

    void run(std::stop_token stopToken);

private:
    RuntimeState &m_runtimeState;
};
