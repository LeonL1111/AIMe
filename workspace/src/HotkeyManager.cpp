/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "HotkeyManager.hpp"

#include "RuntimeControl.hpp"
#include "WindowsPath.hpp"

#include <Windows.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <memory>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <unordered_set>
#include <utility>

namespace {
constexpr std::chrono::milliseconds HOTKEY_POLL_INTERVAL{2};

[[nodiscard]] std::string trim(std::string value) {
    const auto first = std::find_if_not(value.begin(), value.end(), [](const unsigned char ch) {
        return std::isspace(ch) != 0;
    });
    const auto last = std::find_if_not(value.rbegin(), value.rend(), [](const unsigned char ch) {
        return std::isspace(ch) != 0;
    }).base();
    if (first >= last) return {};
    return std::string(first, last);
}

[[nodiscard]] std::string upper(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](const unsigned char ch) {
        return static_cast<char>(std::toupper(ch));
    });
    return value;
}

[[nodiscard]] std::vector<std::string> splitChord(const std::string &value) {
    std::vector<std::string> parts;
    std::stringstream stream(value);
    std::string part;
    while (std::getline(stream, part, '+')) {
        part = trim(std::move(part));
        if (part.empty()) {
            throw std::runtime_error("hotkey contains an empty key component");
        }
        parts.push_back(std::move(part));
    }
    return parts;
}

struct TriggerKey {
    int virtualKey{0};
    std::string name;
    bool standaloneAllowed{false};
};

[[nodiscard]] std::optional<TriggerKey> parseTrigger(const std::string &raw) {
    const std::string token = upper(raw);
    if (token.size() == 1 && token[0] >= 'A' && token[0] <= 'Z') {
        return TriggerKey{static_cast<int>(token[0]), token, false};
    }
    if (token.size() == 1 && token[0] >= '0' && token[0] <= '9') {
        return TriggerKey{static_cast<int>(token[0]), token, false};
    }
    if (token.starts_with('F') && token.size() <= 3) {
        try {
            const int index = std::stoi(token.substr(1));
            if (index >= 1 && index <= 24) {
                return TriggerKey{VK_F1 + index - 1, "F" + std::to_string(index), true};
            }
        } catch (const std::exception &) {
        }
    }

    struct NamedKey {
        const char *token;
        int virtualKey;
        const char *canonical;
        bool standaloneAllowed;
    };
    static constexpr std::array NAMED_KEYS{
        NamedKey{"MOUSE1", VK_LBUTTON, "Mouse1", true},
        NamedKey{"LBUTTON", VK_LBUTTON, "Mouse1", true},
        NamedKey{"MOUSE2", VK_RBUTTON, "Mouse2", true},
        NamedKey{"RBUTTON", VK_RBUTTON, "Mouse2", true},
        NamedKey{"MOUSE3", VK_MBUTTON, "Mouse3", true},
        NamedKey{"MBUTTON", VK_MBUTTON, "Mouse3", true},
        NamedKey{"MOUSE4", VK_XBUTTON1, "Mouse4", true},
        NamedKey{"XBUTTON1", VK_XBUTTON1, "Mouse4", true},
        NamedKey{"MOUSE5", VK_XBUTTON2, "Mouse5", true},
        NamedKey{"XBUTTON2", VK_XBUTTON2, "Mouse5", true},
        NamedKey{"SPACE", VK_SPACE, "Space", false},
        NamedKey{"TAB", VK_TAB, "Tab", false},
        NamedKey{"ENTER", VK_RETURN, "Enter", false},
        NamedKey{"BACKSPACE", VK_BACK, "Backspace", false},
        NamedKey{"INSERT", VK_INSERT, "Insert", false},
        NamedKey{"DELETE", VK_DELETE, "Delete", false},
        NamedKey{"HOME", VK_HOME, "Home", false},
        NamedKey{"END", VK_END, "End", false},
        NamedKey{"PAGEUP", VK_PRIOR, "PageUp", false},
        NamedKey{"PAGEDOWN", VK_NEXT, "PageDown", false},
        NamedKey{"UP", VK_UP, "Up", false},
        NamedKey{"DOWN", VK_DOWN, "Down", false},
        NamedKey{"LEFT", VK_LEFT, "Left", false},
        NamedKey{"RIGHT", VK_RIGHT, "Right", false},
        NamedKey{"CAPSLOCK", VK_CAPITAL, "CapsLock", false},
        NamedKey{"NUMPAD0", VK_NUMPAD0, "Numpad0", true},
        NamedKey{"NUMPAD1", VK_NUMPAD1, "Numpad1", true},
        NamedKey{"NUMPAD2", VK_NUMPAD2, "Numpad2", true},
        NamedKey{"NUMPAD3", VK_NUMPAD3, "Numpad3", true},
        NamedKey{"NUMPAD4", VK_NUMPAD4, "Numpad4", true},
        NamedKey{"NUMPAD5", VK_NUMPAD5, "Numpad5", true},
        NamedKey{"NUMPAD6", VK_NUMPAD6, "Numpad6", true},
        NamedKey{"NUMPAD7", VK_NUMPAD7, "Numpad7", true},
        NamedKey{"NUMPAD8", VK_NUMPAD8, "Numpad8", true},
        NamedKey{"NUMPAD9", VK_NUMPAD9, "Numpad9", true},
        NamedKey{"NUMPADADD", VK_ADD, "NumpadAdd", true},
        NamedKey{"NUMPADSUBTRACT", VK_SUBTRACT, "NumpadSubtract", true},
        NamedKey{"NUMPADMULTIPLY", VK_MULTIPLY, "NumpadMultiply", true},
        NamedKey{"NUMPADDIVIDE", VK_DIVIDE, "NumpadDivide", true},
        NamedKey{"NUMPADDECIMAL", VK_DECIMAL, "NumpadDecimal", true},
    };
    for (const NamedKey &key : NAMED_KEYS) {
        if (token == key.token) {
            return TriggerKey{key.virtualKey, key.canonical, key.standaloneAllowed};
        }
    }
    return std::nullopt;
}

[[nodiscard]] HotkeyChord parseChord(const std::string &raw, bool allowPrimaryMouse = false) {
    const std::string value = trim(raw);
    if (value.empty() || upper(value) == "NONE" || value == "未设置") {
        return {};
    }

    bool ctrl = false;
    bool alt = false;
    bool shift = false;
    std::optional<TriggerKey> trigger;
    std::unordered_set<std::string> seen;
    for (const std::string &part : splitChord(value)) {
        const std::string token = upper(part);
        if (!seen.insert(token).second) {
            throw std::runtime_error("hotkey contains a duplicate key component");
        }
        if (token == "CTRL" || token == "CONTROL") {
            ctrl = true;
            continue;
        }
        if (token == "ALT") {
            alt = true;
            continue;
        }
        if (token == "SHIFT") {
            shift = true;
            continue;
        }
        if (token == "WIN" || token == "WINDOWS" || token == "META") {
            throw std::runtime_error("Windows-key combinations are reserved and not supported");
        }
        if (!allowPrimaryMouse && (token == "MOUSE1" || token == "LBUTTON" ||
            token == "MOUSE2" || token == "RBUTTON")) {
            throw std::runtime_error("mouse left/right buttons are only allowed for tracking trigger");
        }
        if (token == "ESC" || token == "ESCAPE") {
            throw std::runtime_error("Escape is reserved for canceling hotkey capture");
        }
        if (trigger.has_value()) {
            throw std::runtime_error("a hotkey must contain exactly one non-modifier key");
        }
        trigger = parseTrigger(part);
        if (!trigger.has_value()) {
            throw std::runtime_error("unsupported hotkey key: " + part);
        }
    }
    if (!trigger.has_value()) {
        throw std::runtime_error("a hotkey requires one non-modifier key");
    }
    if (!trigger->standaloneAllowed && !ctrl && !alt && !shift) {
        throw std::runtime_error(
            "letters, digits and navigation keys require Ctrl, Alt or Shift");
    }

    if ((alt && trigger->virtualKey == VK_TAB) ||
        (alt && trigger->virtualKey == VK_F4) ||
        (ctrl && trigger->virtualKey == VK_ESCAPE) ||
        (ctrl && shift && trigger->virtualKey == VK_ESCAPE) ||
        (ctrl && alt && trigger->virtualKey == VK_DELETE)) {
        throw std::runtime_error("the selected combination is reserved by Windows");
    }

    HotkeyChord chord;
    if (ctrl) chord.modifiers.push_back(VK_CONTROL);
    if (alt) chord.modifiers.push_back(VK_MENU);
    if (shift) chord.modifiers.push_back(VK_SHIFT);
    chord.triggerVirtualKey = trigger->virtualKey;
    chord.normalized.clear();
    if (ctrl) chord.normalized += "Ctrl+";
    if (alt) chord.normalized += "Alt+";
    if (shift) chord.normalized += "Shift+";
    chord.normalized += trigger->name;
    return chord;
}

[[nodiscard]] bool isDown(const int virtualKey) {
    return (GetAsyncKeyState(virtualKey) & 0x8000) != 0;
}

[[nodiscard]] bool isChordDown(const HotkeyChord &chord) {
    if (!chord.enabled() || !isDown(chord.triggerVirtualKey)) return false;
    return std::all_of(chord.modifiers.begin(), chord.modifiers.end(), isDown);
}

} // namespace

bool executeHotkeyAction(RuntimeState &runtimeState, const HotkeyAction action) {
    bool changed = false;
    std::wstring_view phrase;
    switch (action) {
    case HotkeyAction::Pause:
        changed = runtimeState.setPaused(true);
        phrase = L"关";
        break;
    case HotkeyAction::Resume:
        changed = runtimeState.setPaused(false);
        phrase = L"开";
        break;
    case HotkeyAction::SelectCtHead:
        if (!runtimeState.setTarget("ct_head", &changed)) {
            runtimeState.setLastError("ct_head is unavailable for the current game");
        }
        phrase = L"CT头部";
        break;
    case HotkeyAction::SelectTHead:
        if (!runtimeState.setTarget("t_head", &changed)) {
            runtimeState.setLastError("t_head is unavailable for the current game");
        }
        phrase = L"T头部";
        break;
    case HotkeyAction::ToggleHeadBodyAdaptive:
        bool enabled;
        changed = runtimeState.toggleHeadBodyAdaptive(&enabled);
        if (!changed) {
            runtimeState.setLastError("head/body adaptive toggle rejected: configuration protected or changed");
        }
        phrase = changed && enabled ? L"开" : L"关";
        break;
    case HotkeyAction::ToggleKeyTracking: {
        std::string error;
        bool enabled = false;
        changed = runtimeState.toggleKeyTracking(&error, &enabled);
        if (!changed) runtimeState.setLastError(error);
        phrase = enabled ? L"开" : L"关";
        break;
    }
    }
    if (changed) runtimeState.announceHotkeyAction(phrase);
    return changed;
}

KeyTrackingQueries nativeKeyTrackingQueries(std::wstring desktopExecutable) {
    desktopExecutable = aime::runtime::detail::ordinaryWindowsPath(std::filesystem::path(desktopExecutable)).lexically_normal().wstring();
    return {
        [](const int key) {
            if (key == VK_CONTROL) return isDown(VK_LCONTROL) || isDown(VK_RCONTROL);
            if (key == VK_MENU) return isDown(VK_LMENU) || isDown(VK_RMENU);
            if (key == VK_SHIFT) return isDown(VK_LSHIFT) || isDown(VK_RSHIFT);
            return isDown(key);
        },
        [desktopExecutable = std::move(desktopExecutable), processHandle = std::shared_ptr<void>{},
         checkedPid = DWORD{0}](const CaptureRuntimeStatus &capture) mutable {
            KeyTrackingFocus focus;
            const HWND window = GetForegroundWindow();
            DWORD pid = 0;
            if (!window || !IsWindow(window) || !IsWindowVisible(window) || IsIconic(window) ||
                !GetWindowThreadProcessId(window, &pid) || !pid || pid == GetCurrentProcessId() ||
                !capture.configValid || !capture.outputMatch) return focus;
            if (desktopExecutable.empty()) return focus;
            if (checkedPid != pid || !processHandle) {
                processHandle.reset();
                checkedPid = 0;
                const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid);
                if (!process) return focus;
                const std::shared_ptr<void> candidate(process, [](void *handle) { CloseHandle(handle); });
                std::wstring executable(32768, L'\0');
                DWORD count = static_cast<DWORD>(executable.size());
                if (!QueryFullProcessImageNameW(process, 0, executable.data(), &count)) return focus;
                executable.resize(count);
                const auto actual = aime::runtime::detail::ordinaryWindowsPath(std::filesystem::path(executable)).lexically_normal().wstring();
                if (CompareStringOrdinal(actual.c_str(), -1, desktopExecutable.c_str(), -1, TRUE) == CSTR_EQUAL)
                    return focus;
                processHandle = candidate;
                checkedPid = pid;
            }
            if (WaitForSingleObject(processHandle.get(), 0) != WAIT_TIMEOUT) {
                processHandle.reset();
                checkedPid = 0;
                return focus;
            }
            if (capture.requestedMode == "cs2-window") {
                if (capture.effectiveMode != "cs2-window" || !capture.windowFound ||
                    capture.windowHandle != reinterpret_cast<std::uintptr_t>(window) ||
                    capture.windowPid != pid) return focus;
            } else if (capture.requestedMode == "primary-center") {
                MONITORINFO info{};
                info.cbSize = sizeof(info);
                if (!GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONULL), &info)) return focus;
                const DesktopRect monitor{info.rcMonitor.left, info.rcMonitor.top,
                    info.rcMonitor.right - info.rcMonitor.left, info.rcMonitor.bottom - info.rcMonitor.top};
                const auto &output = capture.outputDesktopRegion;
                if (!output.valid() || monitor.left != output.left || monitor.top != output.top ||
                    monitor.width != output.width || monitor.height != output.height) return focus;
            } else return focus;
            return KeyTrackingFocus{reinterpret_cast<std::uintptr_t>(window), pid, true};
        }
    };
}

HotkeyValidationResult validateHotkeyBindings(const HotkeyBindings &bindings) {
    HotkeyValidationResult result;
    try {
        result.chords = {
            parseChord(bindings.pause),
            parseChord(bindings.resume),
            parseChord(bindings.ctHead),
            parseChord(bindings.tHead),
            parseChord(bindings.headBodyAdaptive),
            parseChord(bindings.keyTrackingToggle),
            parseChord(bindings.trackingTrigger, true),
        };
        result.normalized.pause = result.chords[0].normalized;
        result.normalized.resume = result.chords[1].normalized;
        result.normalized.ctHead = result.chords[2].normalized;
        result.normalized.tHead = result.chords[3].normalized;
        result.normalized.headBodyAdaptive = result.chords[4].normalized;
        result.normalized.keyTrackingToggle = result.chords[static_cast<std::size_t>(HotkeyAction::ToggleKeyTracking)].normalized;
        result.normalized.trackingTrigger = result.chords[HOTKEY_TRACKING_TRIGGER_INDEX].normalized;

        for (std::size_t left = 0; left < result.chords.size(); ++left) {
            if (!result.chords[left].enabled()) continue;
            for (std::size_t right = left + 1; right < result.chords.size(); ++right) {
                if (!result.chords[right].enabled()) continue;
                if (result.chords[left].triggerVirtualKey ==
                    result.chords[right].triggerVirtualKey) {
                    throw std::runtime_error(
                        "each AIMe action must use a different main key");
                }
            }
        }
        result.valid = true;
    } catch (const std::exception &ex) {
        result.error = ex.what();
    }
    return result;
}

HotkeyManager::HotkeyManager(RuntimeState &runtimeState)
    : m_runtimeState(runtimeState) {
}

void HotkeyManager::run(const std::stop_token stopToken) {
    std::uint64_t loadedGeneration = 0;
    std::array<HotkeyChord, HOTKEY_ACTION_COUNT> chords{};
    std::array<bool, HOTKEY_ACTION_COUNT> armed{};
    static constexpr std::array<HotkeyAction, HOTKEY_ACTION_COUNT> ACTIONS{
        HotkeyAction::Pause,
        HotkeyAction::Resume,
        HotkeyAction::SelectCtHead,
        HotkeyAction::SelectTHead,
        HotkeyAction::ToggleHeadBodyAdaptive,
        HotkeyAction::ToggleKeyTracking,
    };

    while (!stopToken.stop_requested() && !m_runtimeState.isShutdownRequested()) {
        m_runtimeState.expireHotkeyRecording();
        const std::uint64_t generation = m_runtimeState.getHotkeyGeneration();
        if (generation != loadedGeneration) {
            const HotkeyValidationResult validation =
                validateHotkeyBindings(m_runtimeState.getHotkeyBindings());
            if (!validation.valid) {
                m_runtimeState.setLastError("invalid hotkey configuration: " + validation.error);
                chords = {};
            } else {
                std::copy_n(validation.chords.begin(), chords.size(), chords.begin());
            }
            for (std::size_t index = 0; index < chords.size(); ++index) {
                armed[index] = !chords[index].enabled() ||
                               !isDown(chords[index].triggerVirtualKey);
            }
            loadedGeneration = generation;
        }

        m_runtimeState.synchronizeKeyTracking();
        if (m_runtimeState.isHotkeyRecording()) {
            armed.fill(false);
            std::this_thread::sleep_for(HOTKEY_POLL_INTERVAL);
            continue;
        }
        for (std::size_t index = 0; index < chords.size(); ++index) {
            const HotkeyChord &chord = chords[index];
            if (!chord.enabled()) continue;
            const bool triggerDown = isDown(chord.triggerVirtualKey);
            if (!triggerDown) {
                armed[index] = true;
                continue;
            }
            if (armed[index] && isChordDown(chord)) {
                armed[index] = false;
                (void)m_runtimeState.performHotkeyAction([&] {
                    (void)executeHotkeyAction(m_runtimeState, ACTIONS[index]);
                });
            }
        }
        std::this_thread::sleep_for(HOTKEY_POLL_INTERVAL);
    }
    m_runtimeState.invalidateKeyTracking();
}
