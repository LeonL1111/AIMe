/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once

#include "ErrorCode.hpp"
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>

struct HotkeyVoiceResult {
    bool success{true};
    std::string error_code;
    std::optional<std::int64_t> native_value;
};

// Factory, all methods, and destruction run on the single voice owner thread.
class HotkeyVoiceBackend {
public:
    virtual ~HotkeyVoiceBackend() = default;
    virtual HotkeyVoiceResult initialize() = 0;
    virtual HotkeyVoiceResult speak(std::wstring_view phrase) = 0;
    virtual HotkeyVoiceResult poll() { return {}; }
    virtual HotkeyVoiceResult purge() = 0;
};

struct HotkeyVoiceStatus {
    bool enabled{false};
    bool available{false};
    std::string stage{"disabled"};
    std::string error_code;
    aime::runtime::NativeErrorDomain native_domain{aime::runtime::NativeErrorDomain::None};
    std::optional<std::int64_t> native_value;
    std::optional<aime::runtime::ErrorEvent> error_event;
};

class HotkeyVoice {
public:
    using Clock = std::chrono::steady_clock;
    using TimePoint = Clock::time_point;
    using ErrorCallback = std::function<void(aime::runtime::ErrorEvent &)>;
    using BackendFactory = std::function<std::unique_ptr<HotkeyVoiceBackend>()>;
    using Now = std::function<TimePoint()>;

    explicit HotkeyVoice(ErrorCallback callback = {}, BackendFactory factory = {}, Now now = {});
    ~HotkeyVoice();
    HotkeyVoice(const HotkeyVoice &) = delete;
    HotkeyVoice &operator=(const HotkeyVoice &) = delete;

    void setEnabled(bool enabled);
    [[nodiscard]] bool submit(std::wstring_view phrase, std::uint64_t actionSequence, TimePoint confirmedAt);
    [[nodiscard]] HotkeyVoiceStatus snapshot() const;
    // Call after action/control producers have stopped. Concurrent calls are safe.
    void shutdown();

private:
    struct Pending {
        std::wstring phrase;
        std::uint64_t generation;
        std::uint64_t sequence;
        TimePoint confirmed_at;
    };
    void run();
    void fail(const HotkeyVoiceResult &result, aime::runtime::ErrorStage stage, std::uint64_t generation);

    ErrorCallback m_callback;
    BackendFactory m_factory;
    Now m_now;
    mutable std::mutex m_mutex;
    std::mutex m_lifecycleMutex;
    std::condition_variable m_wake;
    std::thread m_worker;
    HotkeyVoiceStatus m_status;
    std::optional<Pending> m_pending;
    std::uint64_t m_generation{0};
    std::uint64_t m_lastSequence{0};
    bool m_stopping{false};
    bool m_exited{true};
};
