/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once
#include <string>
#include <string_view>
#include <array>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <utility>

namespace aime::runtime {
// Only complete machine codes (with an optional numeric native status) cross the UI boundary.
inline std::string stableErrorCode(std::string_view text, std::string_view fallback) {
    if (text.empty() || text.size() > 128) return std::string(fallback);
    const auto colon = text.find(':');
    const auto code = text.substr(0, colon);
    if (code.size() < 4 || code.size() > 80 || code.front() < 'A' || code.front() > 'Z'
            || code.find('_') == std::string_view::npos)
        return std::string(fallback);
    for (const auto ch : code)
        if ((ch < 'A' || ch > 'Z') && (ch < '0' || ch > '9') && ch != '_') return std::string(fallback);
    if (colon != std::string_view::npos) {
        const auto native = text.substr(colon + 1);
        if (native.empty() || native.size() > 10) return std::string(fallback);
        for (const auto ch : native) if (ch < '0' || ch > '9') return std::string(fallback);
    }
    return std::string(text);
}

enum class ErrorModule { Core, Input, Capture, Hotkey, Configuration, Voice, Control, Desktop, Detection, Diagnostic };
enum class ErrorStage { Launch, Load, Initialize, SelfTest, Connect, SwitchBackend, Dispatch, Verify, Monitor,
    Apply, Capture, Detect, Pause, Resume, Shutdown, Playback, Read, Save, Export };
enum class NativeErrorDomain { None, Win32, NTSTATUS, HRESULT, IbInputSimulator, QFileDevice, ExitStatus, Socket };
enum class ErrorState { Failed, Degraded, Unavailable, Rejected, Ready, Paused, Stopped };
enum class ErrorResult { Failed, Rejected, Inconclusive, Succeeded, Cancelled, TimedOut };
enum class InputBackend { None, Logitech, Windows };

class NativeRuntimeError : public std::runtime_error {
public:
    NativeRuntimeError(std::string code, NativeErrorDomain domain, std::int64_t value)
        : std::runtime_error(std::move(code)), native_domain(domain), native_value(value) {}
    const NativeErrorDomain native_domain;
    const std::int64_t native_value;
};

inline constexpr std::array errorModuleNames{"core", "input", "capture", "hotkey", "configuration", "voice", "control", "desktop", "detection", "diagnostic"};
inline constexpr std::array errorStageNames{"launch", "load", "initialize", "self-test", "connect", "switch-backend", "dispatch", "verify", "monitor",
    "apply", "capture", "detect", "pause", "resume", "shutdown", "playback", "read", "save", "export"};
inline constexpr std::array nativeErrorDomainNames{"none", "Win32", "NTSTATUS", "HRESULT", "IbInputSimulator", "QFileDevice", "ExitStatus", "Socket"};
inline constexpr std::array errorStateNames{"failed", "degraded", "unavailable", "rejected", "ready", "paused", "stopped"};
inline constexpr std::array errorResultNames{"failed", "rejected", "inconclusive", "succeeded", "cancelled", "timed-out"};
inline constexpr std::array inputBackendNames{"none", "logitech", "windows"};

template<class Enum, std::size_t N>
inline const char *errorEnumName(Enum value, const std::array<const char *, N> &names) {
    const auto index = static_cast<std::size_t>(value);
    if (index >= names.size()) throw std::invalid_argument("ERROR_EVENT_ENUM");
    return names[index];
}
inline const char *errorName(ErrorModule value) { return errorEnumName(value, errorModuleNames); }
inline const char *errorName(ErrorStage value) { return errorEnumName(value, errorStageNames); }
inline const char *errorName(NativeErrorDomain value) { return errorEnumName(value, nativeErrorDomainNames); }
inline const char *errorName(ErrorState value) { return errorEnumName(value, errorStateNames); }
inline const char *errorName(ErrorResult value) { return errorEnumName(value, errorResultNames); }
inline const char *errorName(InputBackend value) { return errorEnumName(value, inputBackendNames); }

inline constexpr std::array errorCodeCatalog{"CORE_INPUT_LIBRARY_SHA256", "INPUT_LIBRARY_LOAD_FAILED", "INPUT_EXPORT_MISSING",
    "INPUT_DEVICE_NOT_FOUND", "INPUT_DEVICE_OPEN_FAILED", "INPUT_BACKEND_INIT_FAILED", "INPUT_BACKEND_SWITCH_REJECTED",
    "INPUT_BACKEND_SWITCH_FAILED", "INPUT_DISPATCH_FAILED", "INPUT_EFFECT_NOT_OBSERVED", "INPUT_EFFECT_INCONCLUSIVE",
    "CAPTURE_WINDOW_UNAVAILABLE", "CAPTURE_OUTPUT_MISMATCH", "OUTPUT_CAPTURE_OVERLAP", "HOTKEY_TRIGGER_REQUIRED",
    "HOTKEY_CONFLICT", "INPUT_TRIGGER_MONITOR_UNAVAILABLE", "CONFIG_APPLY_REJECTED", "CONFIG_STATE_MISMATCH",
    "VOICE_INITIALIZATION_FAILED", "VOICE_ZH_CN_UNAVAILABLE", "VOICE_PLAYBACK_FAILED"};

struct ErrorEvent {
    std::string event_id;
    ErrorModule module = ErrorModule::Core;
    ErrorStage stage = ErrorStage::Initialize;
    std::string code;
    NativeErrorDomain native_domain = NativeErrorDomain::None;
    std::optional<std::int64_t> native_value;
    ErrorState state = ErrorState::Failed;
    ErrorResult result = ErrorResult::Failed;
    InputBackend backend = InputBackend::None;
    std::string parent_event_id, operation_id, request_id;
    std::uint64_t occurrence_count = 1;
};

inline ErrorEvent exceptionEvent(const std::exception &error, ErrorModule module,
                                ErrorStage stage, std::string_view fallback) {
    ErrorEvent event;
    event.module = module; event.stage = stage;
    event.code = stableErrorCode(error.what(), fallback);
    if (const auto colon = event.code.find(':'); colon != std::string::npos) event.code.resize(colon);
    if (const auto *native = dynamic_cast<const NativeRuntimeError *>(&error)) {
        event.native_domain = native->native_domain;
        event.native_value = native->native_value;
    }
    return event;
}

inline bool errorIdentifier(std::string_view value, bool optional = false) {
    if (value.empty()) return optional;
    if (value.size() > 128) return false;
    for (const auto ch : value)
        if ((ch < 'a' || ch > 'z') && (ch < 'A' || ch > 'Z') && (ch < '0' || ch > '9')
                && ch != '-' && ch != '_' && ch != '.') return false;
    return true;
}
inline void validateErrorEvent(const ErrorEvent &event) {
    (void)errorName(event.module); (void)errorName(event.stage); (void)errorName(event.native_domain);
    (void)errorName(event.state); (void)errorName(event.result); (void)errorName(event.backend);
    if (!errorIdentifier(event.event_id) || !errorIdentifier(event.parent_event_id, true)
            || !errorIdentifier(event.operation_id, true) || !errorIdentifier(event.request_id, true)
            || event.parent_event_id == event.event_id || event.occurrence_count == 0
            || stableErrorCode(event.code, "") != event.code || event.code.empty() || event.code.find(':') != std::string::npos
            || (event.native_domain == NativeErrorDomain::None) != !event.native_value.has_value())
        throw std::invalid_argument("ERROR_EVENT_FIELDS");
}
// The wire format carries decimal native values without guessing their source domain.
std::string serializeErrorEvent(const ErrorEvent &event);
ErrorEvent parseErrorEvent(std::string_view bytes);
}
