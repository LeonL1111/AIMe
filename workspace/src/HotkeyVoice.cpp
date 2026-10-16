/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "HotkeyVoice.hpp"
#include <Windows.h>
#include <sapi.h>
#include <wrl/client.h>
#include <atomic>
#include <utility>

namespace {
using Microsoft::WRL::ComPtr;
HotkeyVoiceResult failure(const char *code, HRESULT hr) {
    return {false, code, static_cast<std::int64_t>(hr)};
}

class SapiVoice final : public HotkeyVoiceBackend {
public:
    ~SapiVoice() override {
        m_voice.Reset();
        if (m_comInitialized) CoUninitialize();
    }
    HotkeyVoiceResult initialize() override {
        HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (FAILED(hr)) return failure("VOICE_INITIALIZATION_FAILED", hr);
        m_comInitialized = true;
        hr = CoCreateInstance(CLSID_SpVoice, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&m_voice));
        if (FAILED(hr)) return failure("VOICE_INITIALIZATION_FAILED", hr);
        ComPtr<ISpObjectTokenCategory> category;
        hr = CoCreateInstance(CLSID_SpObjectTokenCategory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&category));
        if (FAILED(hr)) return failure("VOICE_INITIALIZATION_FAILED", hr);
        hr = category->SetId(SPCAT_VOICES, FALSE);
        if (FAILED(hr)) return failure("VOICE_INITIALIZATION_FAILED", hr);
        ComPtr<IEnumSpObjectTokens> voices;
        hr = category->EnumTokens(L"Language=804", nullptr, &voices);
        if (FAILED(hr)) return failure("VOICE_INITIALIZATION_FAILED", hr);
        ComPtr<ISpObjectToken> token;
        ULONG found = 0;
        hr = voices->Next(1, &token, &found);
        if (FAILED(hr)) return failure("VOICE_INITIALIZATION_FAILED", hr);
        if (found == 0) return failure("VOICE_ZH_CN_UNAVAILABLE", hr);
        hr = m_voice->SetVoice(token.Get());
        if (FAILED(hr)) return failure("VOICE_INITIALIZATION_FAILED", hr);
        return {};
    }
    HotkeyVoiceResult speak(std::wstring_view phrase) override {
        const std::wstring text(phrase);
        const HRESULT hr = m_voice->Speak(text.c_str(), SPF_ASYNC | SPF_PURGEBEFORESPEAK, nullptr);
        return FAILED(hr) ? failure("VOICE_PLAYBACK_FAILED", hr) : HotkeyVoiceResult{};
    }
    HotkeyVoiceResult poll() override {
        SPVOICESTATUS status{};
        const HRESULT hr = m_voice->GetStatus(&status, nullptr);
        if (FAILED(hr)) return failure("VOICE_PLAYBACK_FAILED", hr);
        return FAILED(status.hrLastResult) ? failure("VOICE_PLAYBACK_FAILED", status.hrLastResult) : HotkeyVoiceResult{};
    }
    HotkeyVoiceResult purge() override {
        if (!m_voice) return {};
        const HRESULT hr = m_voice->Speak(nullptr, SPF_ASYNC | SPF_PURGEBEFORESPEAK, nullptr);
        return FAILED(hr) ? failure("VOICE_PLAYBACK_FAILED", hr) : HotkeyVoiceResult{};
    }
private:
    bool m_comInitialized{false};
    ComPtr<ISpVoice> m_voice;
};

bool fixedPhrase(std::wstring_view phrase) {
    return phrase == L"关" || phrase == L"开" || phrase == L"CT头部" || phrase == L"T头部";
}
bool timely(HotkeyVoice::TimePoint now, HotkeyVoice::TimePoint confirmed) {
    return now >= confirmed && now - confirmed <= std::chrono::milliseconds(300);
}
}

HotkeyVoice::HotkeyVoice(ErrorCallback callback, BackendFactory factory, Now now)
    : m_callback(std::move(callback)),
      m_factory(factory ? std::move(factory) : BackendFactory([] { return std::make_unique<SapiVoice>(); })),
      m_now(now ? std::move(now) : Now([] { return Clock::now(); })) {}

HotkeyVoice::~HotkeyVoice() { shutdown(); }

void HotkeyVoice::setEnabled(bool enabled) {
    std::lock_guard lifecycle(m_lifecycleMutex);
    std::unique_lock lock(m_mutex);
    if (m_stopping || m_status.enabled == enabled) return;
    m_status.enabled = enabled;
    m_status.available = false;
    m_status.stage = enabled ? "initializing" : m_exited ? "disabled" : "stopping";
    m_status.error_code.clear();
    m_status.native_domain = aime::runtime::NativeErrorDomain::None;
    m_status.native_value.reset();
    m_status.error_event.reset();
    ++m_generation;
    m_lastSequence = 0;
    m_pending.reset();
    if (enabled && m_exited) {
        // Only an owner that already released its backend and finished logging can be reaped here.
        lock.unlock();
        if (m_worker.joinable()) m_worker.join();
        lock.lock();
        m_exited = false;
        try {
            m_worker = std::thread([this] { run(); });
        } catch (const std::system_error &) {
            m_exited = true;
            // Thread creation has no SAPI HRESULT; do not invent a native status.
            const auto generation = m_generation;
            lock.unlock();
            fail({false, "VOICE_INITIALIZATION_FAILED", std::nullopt},
                aime::runtime::ErrorStage::Initialize, generation);
            lock.lock();
        }
    }
    m_wake.notify_all();
}

bool HotkeyVoice::submit(std::wstring_view phrase, std::uint64_t actionSequence, TimePoint confirmedAt) {
    if (!fixedPhrase(phrase) || actionSequence == 0) return false;
    const auto now = m_now();
    std::lock_guard lock(m_mutex);
    if (m_stopping || !m_status.enabled || m_status.stage == "failed" || actionSequence <= m_lastSequence)
        return false;
    m_lastSequence = actionSequence;
    m_pending.reset();
    if (!timely(now, confirmedAt)) return false;
    m_pending = Pending{std::wstring(phrase), m_generation, actionSequence, confirmedAt};
    m_wake.notify_one();
    return true;
}

HotkeyVoiceStatus HotkeyVoice::snapshot() const {
    std::lock_guard lock(m_mutex);
    return m_status;
}

void HotkeyVoice::shutdown() {
    std::lock_guard lifecycle(m_lifecycleMutex);
    {
        std::lock_guard lock(m_mutex);
        m_stopping = true;
        m_pending.reset();
        m_status.available = false;
        m_status.stage = "stopping";
    }
    m_wake.notify_all();
    if (m_worker.joinable()) m_worker.join();
    std::lock_guard lock(m_mutex);
    m_status.stage = "stopped";
    m_exited = true;
}

void HotkeyVoice::fail(const HotkeyVoiceResult &result, aime::runtime::ErrorStage stage, std::uint64_t generation) {
    static std::atomic<std::uint64_t> nextEvent{0};
    aime::runtime::ErrorEvent event;
    event.event_id = "voice-" + std::to_string(++nextEvent);
    event.module = aime::runtime::ErrorModule::Voice;
    event.stage = stage;
    event.code = result.error_code;
    event.native_domain = result.native_value ? aime::runtime::NativeErrorDomain::HRESULT : aime::runtime::NativeErrorDomain::None;
    event.native_value = result.native_value;
    event.state = aime::runtime::ErrorState::Unavailable;
    {
        std::lock_guard lock(m_mutex);
        if (generation == m_generation && m_status.enabled && !m_stopping) {
            m_status.available = false;
            m_status.stage = "failed";
            m_status.error_code = event.code;
            m_status.native_domain = event.native_domain;
            m_status.native_value = event.native_value;
            m_status.error_event = event;
            m_pending.reset();
        }
    }
    const auto sourceId = event.event_id;
    if (m_callback) {
        try { m_callback(event); }
        catch (...) { /* Preserve the source event if the diagnostic sink fails. */ }
    }
    std::lock_guard lock(m_mutex);
    if (generation == m_generation && m_status.error_event && m_status.error_event->event_id == sourceId)
        m_status.error_event = std::move(event);
}

void HotkeyVoice::run() {
    std::unique_ptr<HotkeyVoiceBackend> backend;
    std::uint64_t activeGeneration = 0;
    const auto close = [&] {
        if (!backend) return;
        try {
            const auto result = backend->purge();
            if (!result.success) fail(result, aime::runtime::ErrorStage::Playback, activeGeneration);
        } catch (...) {
            fail({false, "VOICE_PLAYBACK_FAILED", std::nullopt}, aime::runtime::ErrorStage::Playback, activeGeneration);
        }
        backend.reset();
    };
    for (;;) {
        std::unique_lock lock(m_mutex);
        const auto changed = [&] {
            return m_stopping || !m_status.enabled || activeGeneration != m_generation || m_pending.has_value();
        };
        if (backend && m_status.available) {
            if (!m_wake.wait_for(lock, std::chrono::milliseconds(20), changed)) {
                lock.unlock();
                HotkeyVoiceResult result;
                try { result = backend->poll(); }
                catch (...) { result = {false, "VOICE_PLAYBACK_FAILED", std::nullopt}; }
                if (!result.success) fail(result, aime::runtime::ErrorStage::Playback, activeGeneration);
                continue;
            }
        } else m_wake.wait(lock, changed);
        if (m_stopping || !m_status.enabled || activeGeneration != m_generation) {
            const auto generation = m_generation;
            lock.unlock();
            close();
            lock.lock();
            if (m_stopping || !m_status.enabled) {
                m_status.available = false;
                m_status.stage = m_stopping ? "stopped" : "disabled";
                m_exited = true;
                return;
            }
            if (generation != m_generation) continue;
            activeGeneration = generation;
            lock.unlock();
            HotkeyVoiceResult result;
            try {
                backend = m_factory();
                result = backend ? backend->initialize() : HotkeyVoiceResult{false, "VOICE_INITIALIZATION_FAILED", std::nullopt};
            } catch (...) {
                result = {false, "VOICE_INITIALIZATION_FAILED", std::nullopt};
            }
            if (!result.success) {
                // Partial initialization still belongs to the owner and must be released here.
                backend.reset();
                fail(result, aime::runtime::ErrorStage::Initialize, generation);
                std::lock_guard stateLock(m_mutex);
                if (generation == m_generation) m_pending.reset();
            } else {
                std::lock_guard stateLock(m_mutex);
                if (generation == m_generation && m_status.enabled && !m_stopping) {
                    m_status.available = true;
                    m_status.stage = "ready";
                }
            }
            continue;
        }
        auto pending = std::move(m_pending);
        m_pending.reset();
        const bool available = m_status.available;
        lock.unlock();
        if (!pending || !available || !timely(m_now(), pending->confirmed_at)) continue;
        {
            std::lock_guard stateLock(m_mutex);
            if (m_stopping || !m_status.enabled || pending->generation != m_generation ||
                pending->sequence != m_lastSequence) continue;
        }
        HotkeyVoiceResult result;
        try { result = backend->speak(pending->phrase); }
        catch (...) { result = {false, "VOICE_PLAYBACK_FAILED", std::nullopt}; }
        if (!result.success) fail(result, aime::runtime::ErrorStage::Playback, activeGeneration);
    }
}
