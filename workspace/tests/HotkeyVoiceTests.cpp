/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "HotkeyVoice.hpp"
#include <Windows.h>
#include <atomic>
#include <future>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
using namespace std::chrono_literals;
void require(bool condition, const char *message) {
    if (!condition) throw std::runtime_error(message);
}
template<class Predicate> void await(Predicate predicate, const char *message) {
    const auto deadline = HotkeyVoice::Clock::now() + 3s;
    while (!predicate()) {
        require(HotkeyVoice::Clock::now() < deadline, message);
        std::this_thread::yield();
    }
}

struct FakeState {
    std::mutex mutex;
    std::condition_variable wake;
    std::atomic<std::int64_t> milliseconds{1000};
    int created{0}, initialized{0}, purged{0}, destroyed{0};
    bool initBlocked{false}, speakBlocked{false}, correctOwner{true};
    HotkeyVoiceResult initialization, playback, polling, purgeResult;
    std::vector<std::wstring> phrases;
    std::vector<aime::runtime::ErrorEvent> errors;
};

class FakeBackend final : public HotkeyVoiceBackend {
public:
    explicit FakeBackend(std::shared_ptr<FakeState> state)
        : m_state(std::move(state)), m_owner(std::this_thread::get_id()) {
        std::lock_guard lock(m_state->mutex);
        ++m_state->created;
    }
    ~FakeBackend() override {
        std::lock_guard lock(m_state->mutex);
        checkOwner();
        ++m_state->destroyed;
        m_state->wake.notify_all();
    }
    HotkeyVoiceResult initialize() override {
        std::unique_lock lock(m_state->mutex);
        checkOwner();
        ++m_state->initialized;
        m_state->wake.notify_all();
        require(m_state->wake.wait_for(lock, 3s, [&] { return !m_state->initBlocked; }), "fake init gate timeout");
        return m_state->initialization;
    }
    HotkeyVoiceResult speak(std::wstring_view phrase) override {
        std::unique_lock lock(m_state->mutex);
        checkOwner();
        m_state->phrases.emplace_back(phrase);
        m_state->wake.notify_all();
        require(m_state->wake.wait_for(lock, 3s, [&] { return !m_state->speakBlocked; }), "fake speak gate timeout");
        return m_state->playback;
    }
    HotkeyVoiceResult poll() override {
        std::lock_guard lock(m_state->mutex);
        checkOwner();
        return m_state->polling;
    }
    HotkeyVoiceResult purge() override {
        std::lock_guard lock(m_state->mutex);
        checkOwner();
        ++m_state->purged;
        return m_state->purgeResult;
    }
private:
    void checkOwner() { m_state->correctOwner &= m_owner == std::this_thread::get_id(); }
    std::shared_ptr<FakeState> m_state;
    std::thread::id m_owner;
};

struct Fixture {
    std::shared_ptr<FakeState> state = std::make_shared<FakeState>();
    HotkeyVoice voice{
        [this](aime::runtime::ErrorEvent &event) {
            // The production log may replace the source ID and increment aggregation count.
            require(voice.snapshot().error_code == event.code, "callback ran under state lock or before failure");
            aime::runtime::validateErrorEvent(event);
            event.event_id = "logged-" + event.event_id;
            event.occurrence_count = 2;
            std::lock_guard lock(state->mutex);
            state->errors.push_back(event);
        },
        [this] { return std::make_unique<FakeBackend>(state); },
        [this] { return now(); }};
    HotkeyVoice::TimePoint now() const { return HotkeyVoice::TimePoint(std::chrono::milliseconds(state->milliseconds.load())); }
    template<class Predicate> void waitFake(Predicate predicate, const char *message) {
        std::unique_lock lock(state->mutex);
        require(state->wake.wait_for(lock, 3s, predicate), message);
    }
    void ready() {
        voice.setEnabled(true);
        await([&] { return voice.snapshot().available; }, "voice did not initialize");
    }
    void unblock() {
        std::lock_guard lock(state->mutex);
        state->initBlocked = state->speakBlocked = false;
        state->wake.notify_all();
    }
};

void defaultOffAndPhrases() {
    Fixture f;
    require(!f.voice.snapshot().enabled && !f.voice.snapshot().available, "voice default must be off");
    require(!f.voice.submit(L"开", 1, f.now()), "disabled voice queued a phrase");
    require(f.state->created == 0, "disabled voice created backend");
    f.ready();
    const std::vector<std::wstring> expected{L"关", L"开", L"CT头部", L"T头部"};
    for (std::size_t i = 0; i < expected.size(); ++i) {
        require(f.voice.submit(expected[i], i + 1, f.now()), "fixed phrase rejected");
        f.waitFake([&] { return f.state->phrases.size() == i + 1; }, "fixed phrase not spoken");
        require(!f.voice.submit(expected[i], i + 1, f.now()), "duplicate sequence queued");
    }
    require(!f.voice.submit(L"任意文本", 5, f.now()), "untrusted phrase accepted");
    require(!f.voice.submit(L"开", 0, f.now()), "zero action sequence accepted");
    require(!f.voice.submit(L"开", 1, f.now()), "older action replayed");
    f.voice.shutdown();
    std::lock_guard lock(f.state->mutex);
    require(f.state->phrases == expected && f.state->correctOwner, "phrase or owner mismatch");
    require(f.state->purged == 1 && f.state->destroyed == 1, "shutdown leaked resources");
    require(f.voice.snapshot().enabled, "shutdown changed saved preference");
}

void newestOnlyAndDeadline() {
    Fixture f;
    f.state->initBlocked = true;
    f.voice.setEnabled(true);
    f.waitFake([&] { return f.state->initialized == 1; }, "init gate not reached");
    require(f.voice.submit(L"关", 1, f.now()) && f.voice.submit(L"开", 2, f.now())
        && f.voice.submit(L"CT头部", 3, f.now()) && f.voice.submit(L"T头部", 4, f.now()), "pending event rejected");
    f.unblock();
    f.waitFake([&] { return f.state->phrases.size() == 1; }, "newest intent not spoken");
    {
        std::lock_guard lock(f.state->mutex);
        require(f.state->phrases.front() == L"T头部", "old pending intent replayed");
    }
    f.voice.setEnabled(false);
    await([&] { return f.voice.snapshot().stage == "disabled"; }, "disable did not finish");
    {
        std::lock_guard lock(f.state->mutex);
        f.state->initBlocked = true;
    }
    f.voice.setEnabled(true);
    f.waitFake([&] { return f.state->initialized == 2; }, "restart init gate not reached");
    require(f.voice.submit(L"开", 1, f.now()), "generation did not reset deduplication");
    f.state->milliseconds += 301;
    f.unblock();
    await([&] { return f.voice.snapshot().available; }, "restart not ready");
    require(!f.voice.submit(L"关", 2, f.now() - 301ms), "expired event accepted");
    require(!f.voice.submit(L"关", 3, f.now() + 1ms), "future event accepted");
    require(f.voice.submit(L"CT头部", 4, f.now() - 300ms), "300ms boundary rejected");
    f.waitFake([&] { return f.state->phrases.size() == 2; }, "boundary event not spoken");
    f.voice.shutdown();
    std::lock_guard lock(f.state->mutex);
    require(f.state->phrases == std::vector<std::wstring>{L"T头部", L"CT头部"}, "expired event replayed");
    require(f.state->created == 2 && f.state->destroyed == 2 && f.state->correctOwner, "restart leaked or crossed owner");
}

void latestWhileSpeakingAndConcurrentShutdown() {
    Fixture f;
    f.state->speakBlocked = true;
    f.ready();
    require(f.voice.submit(L"开", 1, f.now()), "first event rejected");
    f.waitFake([&] { return f.state->phrases.size() == 1; }, "speak gate not reached");
    require(f.voice.submit(L"关", 2, f.now()) && f.voice.submit(L"CT头部", 3, f.now())
        && f.voice.submit(L"T头部", 4, f.now()), "latest intent rejected");
    f.unblock();
    f.waitFake([&] { return f.state->phrases.size() == 2; }, "latest intent not submitted");
    {
        std::lock_guard lock(f.state->mutex);
        require(f.state->phrases == std::vector<std::wstring>{L"开", L"T头部"}, "speech queued an intermediate intent");
        f.state->speakBlocked = true;
    }
    require(f.voice.submit(L"关", 5, f.now()), "playing event rejected");
    f.waitFake([&] { return f.state->phrases.size() == 3; }, "second gate not reached");
    require(f.voice.submit(L"开", 6, f.now()), "queued event rejected");
    auto disable = std::async(std::launch::async, [&] { f.voice.setEnabled(false); });
    require(disable.wait_for(1s) == std::future_status::ready, "disable waited for backend");
    disable.get();
    std::vector<std::future<void>> exits;
    for (int i = 0; i < 4; ++i) exits.push_back(std::async(std::launch::async, [&] { f.voice.shutdown(); }));
    await([&] { return f.voice.snapshot().stage == "stopping"; }, "shutdown did not signal owner");
    f.unblock();
    for (auto &exit : exits) {
        require(exit.wait_for(3s) == std::future_status::ready, "concurrent shutdown stuck");
        exit.get();
    }
    f.voice.setEnabled(true);
    require(!f.voice.submit(L"开", 7, f.now()), "shutdown restarted voice");
    std::lock_guard lock(f.state->mutex);
    require(f.state->phrases.size() == 3 && f.state->purged == 1 && f.state->destroyed == 1
        && f.state->correctOwner, "disable did not discard, purge and release");
}

void nativeFailure(const char *code, HRESULT value, bool duringPlayback, bool asynchronous = false) {
    Fixture f;
    const HotkeyVoiceResult result{false, code, static_cast<std::int64_t>(value)};
    if (duringPlayback) {
        if (asynchronous) f.state->polling = result;
        else f.state->playback = result;
        f.voice.setEnabled(true);
        if (!asynchronous) {
            await([&] { return f.voice.snapshot().available; }, "failure fixture not ready");
            require(f.voice.submit(L"开", 1, f.now()), "failure phrase rejected");
        }
    } else {
        f.state->initialization = result;
        f.voice.setEnabled(true);
    }
    await([&] {
        const auto status = f.voice.snapshot();
        return status.error_event && status.error_event->occurrence_count == 2;
    }, "failure event not published");
    const auto status = f.voice.snapshot();
    require(status.enabled && !status.available && status.stage == "failed" && status.error_code == code,
        "failure changed preference or status");
    require(status.native_domain == aime::runtime::NativeErrorDomain::HRESULT && status.native_value == value,
        "native HRESULT lost");
    require(!f.voice.submit(L"开", 2, f.now()), "failure accepted replay");
    f.voice.shutdown();
    std::lock_guard lock(f.state->mutex);
    require(f.state->errors.size() == 1 && status.error_event->event_id == f.state->errors.front().event_id,
        "source failure duplicated or log event changed");
    require(f.state->errors.front().stage == (duringPlayback ? aime::runtime::ErrorStage::Playback : aime::runtime::ErrorStage::Initialize),
        "failure stage incorrect");
    require(f.state->created == 1 && f.state->destroyed == 1 && f.state->correctOwner, "failure leaked owner resources");
}

void rapidDisableEnableDuringInitialization() {
    Fixture f;
    f.state->initBlocked = true;
    f.voice.setEnabled(true);
    f.waitFake([&] { return f.state->initialized == 1; }, "rapid init gate not reached");
    require(f.voice.submit(L"关", 1, f.now()), "rapid pending rejected");
    f.voice.setEnabled(false);
    f.voice.setEnabled(true);
    require(f.voice.submit(L"T头部", 1, f.now()), "new generation rejected");
    f.unblock();
    f.waitFake([&] { return f.state->phrases.size() == 1; }, "rapid generation did not initialize");
    f.voice.shutdown();
    std::lock_guard lock(f.state->mutex);
    require(f.state->phrases.front() == L"T头部" && f.state->created == 2 && f.state->destroyed == 2
        && f.state->correctOwner, "stale generation replayed or leaked");
}
}

int main() {
    try {
        defaultOffAndPhrases();
        newestOnlyAndDeadline();
        latestWhileSpeakingAndConcurrentShutdown();
        rapidDisableEnableDuringInitialization();
        nativeFailure("VOICE_INITIALIZATION_FAILED", RPC_E_CHANGED_MODE, false);
        nativeFailure("VOICE_ZH_CN_UNAVAILABLE", S_FALSE, false);
        nativeFailure("VOICE_PLAYBACK_FAILED", HRESULT_FROM_WIN32(ERROR_DEVICE_NOT_CONNECTED), true);
        nativeFailure("VOICE_PLAYBACK_FAILED", E_ACCESSDENIED, true, true);
        std::cout << "HotkeyVoiceTests passed\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << "HotkeyVoiceTests failed: " << error.what() << '\n';
        return 1;
    }
}
