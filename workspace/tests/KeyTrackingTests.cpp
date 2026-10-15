/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "RuntimeControl.hpp"
#include "RawInputMonitor.hpp"
#include "MouseController.hpp"

#include <Windows.h>
#include <array>
#include <chrono>
#include <future>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {
void require(bool condition, const char *message) {
    if (!condition) throw std::runtime_error(message);
}

struct Fixture {
    RuntimeState state{{"head"}, "head", 1.0f, 1.0f, "gpu", 0, "test"};
    std::array<bool, 256> keys{};
    KeyTrackingFocus focus{10, 20, true};
    int calls{0};
    Fixture() {
        state.setKeyTrackingQueries({[this](int key) {
            if (key == VK_CONTROL) return keys[VK_LCONTROL] || keys[VK_RCONTROL];
            if (key == VK_SHIFT) return keys[VK_LSHIFT] || keys[VK_RSHIFT];
            if (key == VK_MENU) return keys[VK_LMENU] || keys[VK_RMENU];
            return key >= 0 && key < static_cast<int>(keys.size()) && keys[key];
        }, [this](const CaptureRuntimeStatus &) { return focus; }});
        state.setInputBackendAvailable(true);
        state.setRawInputMonitorStatus(true, {});
        state.setTriggerInputMonitorStatus(true, {});
    }
    void event(int key, bool down) {
        keys[key] = down;
        state.onTrackingKeyEvent(key, down);
    }
    void configure(const char *binding = "F10") {
        require(state.configureKeyTracking(true, binding), "configuration rejected");
    }
    bool held() const { return state.outputPermissionSnapshot().triggerHeld; }
    void arm(int key = VK_F10) {
        event(key, false);
        state.synchronizeKeyTracking();
        event(key, true);
        require(held(), "fresh press did not arm");
    }
    TrackingDispatchResult dispatch(std::uint64_t permission = 0) {
        const auto frameBoundary = state.outputPermissionSnapshot();
        return state.dispatchTrackingMovement(state.trackingConfig().snapshot()->revision(),
            state.getResetToken(), permission ? permission : state.outputPermissionSnapshot().revision,
            8, -9, [this](int, int) { ++calls; return true; },
            frameBoundary.captureSequenceFloor + 1, frameBoundary.frameNotBefore + std::chrono::nanoseconds(1));
    }
};

void combinationsAndEdges() {
    for (int trigger : {VK_F10, VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2}) {
        for (int modifier : {VK_LCONTROL, VK_RCONTROL, VK_LSHIFT, VK_RSHIFT, VK_LMENU, VK_RMENU}) {
            Fixture f;
            const char *prefix = modifier == VK_LCONTROL || modifier == VK_RCONTROL ? "Ctrl+" :
                (modifier == VK_LSHIFT || modifier == VK_RSHIFT ? "Shift+" : "Alt+");
            const char *name = trigger == VK_F10 ? "F10" : trigger == VK_LBUTTON ? "Mouse1" :
                trigger == VK_RBUTTON ? "Mouse2" : trigger == VK_MBUTTON ? "Mouse3" :
                trigger == VK_XBUTTON1 ? "Mouse4" : "Mouse5";
            const std::string binding = std::string(prefix) + name;
            f.configure(binding.c_str());
            f.keys[trigger] = true;
            f.keys[modifier] = true;
            f.state.synchronizeKeyTracking();
            require(!f.held(), "startup held key armed");
            f.arm(trigger);
            require(f.dispatch().dispatched(), "complete chord must dispatch");
            const auto revision = f.state.outputPermissionSnapshot().revision;
            f.event(trigger, true);
            require(f.state.outputPermissionSnapshot().revision == revision, "repeat rearmed");
            f.event(modifier, false);
            require(!f.held() && !f.dispatch(revision).dispatched(), "modifier release must revoke");
            f.event(modifier, true);
            f.state.synchronizeKeyTracking();
            require(!f.held(), "modifier re-press inherited the held main key");
            f.arm(trigger);
            const auto beforeRelease = f.state.outputPermissionSnapshot().revision;
            // No poll occurs between the release and the new press.
            f.event(trigger, false);
            f.event(trigger, true);
            require(f.held() && f.state.outputPermissionSnapshot().revision > beforeRelease &&
                !f.dispatch(beforeRelease).dispatched(), "short release must invalidate the old plan");
        }
    }
}

void guardTransitions() {
    for (const auto &[binding, key] : {std::pair{"F10", VK_F10}, std::pair{"Mouse1", VK_LBUTTON}, std::pair{"Mouse2", VK_RBUTTON}}) {
    for (int guard = 0; guard != 10; ++guard) {
        Fixture f;
        f.configure(binding); f.arm(key);
        switch (guard) {
        case 0: f.state.setPaused(true); break;
        case 1: f.state.setInputBackendAvailable(false); break;
        case 2: f.state.setRawInputMonitorStatus(false, "test failure"); break;
        case 3: f.state.invalidateKeyTracking(); break;
        case 4: f.state.setHotkeyRecording(true); break;
        case 5: f.focus.eligible = false; f.state.synchronizeKeyTracking(); break;
        case 6: f.focus.window = 11; f.state.synchronizeKeyTracking(); break;
        case 7: f.focus.processId = 21; f.state.synchronizeKeyTracking(); break;
        case 8: f.state.setTriggerInputMonitorStatus(false, "keyboard failed"); break;
        case 9: require(f.state.setConfigurationApplying(true), "configuration guard rejected"); break;
        }
        require(!f.held() && !f.dispatch().dispatched(), "guard did not revoke");
        f.state.setPaused(false);
        f.state.setInputBackendAvailable(true);
        f.state.setRawInputMonitorStatus(true, {});
        f.state.setTriggerInputMonitorStatus(true, {});
        f.state.setHotkeyRecording(false);
        f.state.setConfigurationApplying(false);
        f.focus = {10, 20, true};
        f.state.synchronizeKeyTracking();
        require(!f.held(), "guard recovery armed a held key");
        f.arm(key);
        require(f.dispatch().dispatched(), "release and fresh press must recover");
    }
    }
    Fixture f;
    f.configure(); f.arm();
    f.keys[VK_F10] = false;
    require(!f.dispatch().dispatched() && !f.held(), "final high-state check missed release");
    f.arm(); f.focus.window = 11;
    require(!f.dispatch().dispatched() && !f.held(), "final focus check missed identity change");
    f.arm(); f.state.requestShutdown();
    require(!f.held() && !f.dispatch().dispatched(), "shutdown must revoke");
}

void configurationAndDisabledPath() {
    Fixture f;
    const auto original = f.state.trackingConfig().snapshot();
    const auto token = f.state.getResetToken();
    const auto bindings = f.state.getHotkeyBindings();
    std::string error;
    require(!f.state.configureKeyTracking(true, "none", &error), "none trigger accepted");
    require(f.state.setHotkeyBinding(HotkeyAction::Pause, "Ctrl+F10"), "action config failed");
    require(!f.state.configureKeyTracking(true, "F10", &error), "sixth-key conflict accepted");
    require(!f.state.setHotkeyBinding(HotkeyAction::Resume, "Mouse1") &&
        !f.state.configureKeyTracking(true, "Esc") && !f.state.configureKeyTracking(true, "Win+F10"),
        "reserved input accepted");
    require(f.state.getHotkeyBindings().trackingTrigger == bindings.trackingTrigger &&
        !f.state.outputPermissionSnapshot().keyTrackingEnabled, "failed config partially applied");
    require(f.state.setHotkeyBinding(HotkeyAction::Pause, "none"), "clear failed");
    f.configure(); f.arm();
    f.keys[VK_F11] = true;
    require(f.state.configureKeyTracking(true, "F11"), "new key config failed");
    f.state.synchronizeKeyTracking();
    require(!f.held(), "already-held new key armed");
    f.arm(VK_F11);
    require(!f.state.setHotkeyBinding(HotkeyAction::Resume, "Alt+F11"), "action stole trigger main key");
    require(f.state.configureKeyTracking(false, "none"), "disable failed");
    f.state.setKeyTrackingQueries({});
    f.state.setRawInputMonitorStatus(false, {});
    f.focus = {};
    require(f.dispatch().dispatched(), "disabled mode added key/focus conditions");
    require(f.state.getResetToken() == token &&
        f.state.trackingConfig().snapshot()->profileSha256() == original->profileSha256(),
        "key tracking changed algorithm state");
    Fixture keyboardFailure;
    keyboardFailure.state.setTriggerInputMonitorStatus(false, "keyboard registration failed");
    require(keyboardFailure.state.isRawInputMonitorRegistered() && keyboardFailure.dispatch().dispatched(),
        "keyboard failure must preserve mouse monitoring and default automatic output");
}

void rawPacketsPreserveRelease() {
    for (int key : {VK_F10, VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2}) {
        Fixture f;
        f.configure(key == VK_F10 ? "F10" : key == VK_LBUTTON ? "Mouse1" : key == VK_RBUTTON ? "Mouse2"
            : key == VK_MBUTTON ? "Mouse3" : key == VK_XBUTTON1 ? "Mouse4" : "Mouse5");
        f.arm(key);
        RAWINPUT packet{};
        if (key == VK_F10) {
            packet.header.dwType = RIM_TYPEKEYBOARD;
            packet.data.keyboard.VKey = static_cast<USHORT>(key);
            packet.data.keyboard.Flags = RI_KEY_BREAK;
        } else {
            packet.header.dwType = RIM_TYPEMOUSE;
            packet.data.mouse.usButtonFlags = key == VK_LBUTTON ? RI_MOUSE_LEFT_BUTTON_UP :
                key == VK_RBUTTON ? RI_MOUSE_RIGHT_BUTTON_UP : key == VK_MBUTTON ? RI_MOUSE_MIDDLE_BUTTON_UP :
                key == VK_XBUTTON1 ? RI_MOUSE_BUTTON_4_UP : RI_MOUSE_BUTTON_5_UP;
        }
        const auto revision = f.state.outputPermissionSnapshot().revision;
        RawInputMonitor::processTrackingPacket(f.state, packet);
        require(!f.held() && !f.dispatch(revision).dispatched(), "Raw Input release was not retained");
    }
    Fixture f;
    f.configure("Ctrl+F10"); f.keys[VK_RCONTROL] = true; f.arm();
    RAWINPUT packet{};
    packet.header.dwType = RIM_TYPEKEYBOARD;
    packet.data.keyboard.VKey = VK_CONTROL;
    packet.data.keyboard.Flags = RI_KEY_BREAK | RI_KEY_E0;
    RawInputMonitor::processTrackingPacket(f.state, packet);
    require(!f.held(), "generic right-control Raw release must revoke");
}

void modeTogglePreservesRuntimeAndRequiresFreshPress() {
    Fixture f;
    bool enabledAfter = true;
    require(!f.state.toggleKeyTracking(nullptr, &enabledAfter) && enabledAfter,
        "rejected mode toggle must not publish a successful mode value");
    const auto empty = f.state.outputPermissionSnapshot();
    require(!executeHotkeyAction(f.state, HotkeyAction::ToggleKeyTracking) &&
        f.state.outputPermissionSnapshot().keyTrackingRevision == empty.keyTrackingRevision,
        "mode toggle without a configured trigger must not mutate state");
    const HotkeyBindings bindings{"F8", "F9", "none", "none", "none", "Mouse1", "Ctrl+F10"};
    const auto validation = validateHotkeyBindings(bindings);
    require(validation.valid && validation.chords[HOTKEY_TRACKING_TRIGGER_INDEX].triggerVirtualKey == VK_LBUTTON &&
        validation.chords[static_cast<std::size_t>(HotkeyAction::ToggleKeyTracking)].triggerVirtualKey == VK_F10,
        "mode action and hold trigger indices must remain distinct");
    require(f.state.configureKeyTracking(false, bindings.trackingTrigger, nullptr, &bindings), "toggle fixture");
    require(f.state.toggleKeyTracking(nullptr, &enabledAfter) && enabledAfter &&
        f.state.toggleKeyTracking(nullptr, &enabledAfter) && !enabledAfter,
        "mode toggle must return its own committed mode value");
    require(!f.state.setHotkeyBinding(HotkeyAction::ToggleKeyTracking, "Mouse1") &&
        !f.state.setHotkeyBinding(HotkeyAction::ToggleKeyTracking, "Mouse2") &&
        !f.state.setHotkeyBinding(HotkeyAction::ToggleKeyTracking, "Alt+F8") &&
        !f.state.configureKeyTracking(false, "F10"), "mode action must reject primary buttons and shared main keys");
    const auto profile = f.state.trackingConfig().snapshot();
    const auto token = f.state.getResetToken();
    const auto source = f.state.getSettingsSource();
    f.keys[VK_LBUTTON] = true;
    require(executeHotkeyAction(f.state, HotkeyAction::ToggleKeyTracking) &&
        f.state.outputPermissionSnapshot().keyTrackingEnabled && !f.state.isPaused() &&
        f.state.keyTrackingPhase() == KeyTrackingPhase::WaitingRelease, "mode action must enable and await release");
    f.state.synchronizeKeyTracking();
    require(!f.held(), "enabling must not inherit an already held trigger");
    f.arm(VK_LBUTTON);
    const auto held = f.state.outputPermissionSnapshot();
    require(f.state.lockTrackingParameters("held-mode.lock", GetCurrentProcessId(), 1000).ok, "held mode lock fixture");
    require(!executeHotkeyAction(f.state, HotkeyAction::ToggleKeyTracking) && f.held() &&
        f.state.outputPermissionSnapshot().keyTrackingRevision == held.keyTrackingRevision,
        "Benchmark rejection must preserve an existing hold and mode");
    require(f.state.unlockTrackingParameters("held-mode.lock").ok, "held mode unlock");
    require(executeHotkeyAction(f.state, HotkeyAction::ToggleKeyTracking) && !f.held() &&
        !f.state.outputPermissionSnapshot().keyTrackingEnabled && f.dispatch().dispatched() &&
        f.state.outputPermissionSnapshot().keyTrackingRevision == held.keyTrackingRevision + 1,
        "disable must revoke hold and restore the existing automatic output conditions");
    require(f.state.getHotkeyBindings() == bindings && f.state.getSettingsSource() == source &&
        f.state.getResetToken() == token && f.state.trackingConfig().snapshot() == profile,
        "mode actions must preserve bindings, settings source and algorithm state");
    f.state.setPaused(true);
    require(executeHotkeyAction(f.state, HotkeyAction::ToggleKeyTracking) && f.state.isPaused() &&
        executeHotkeyAction(f.state, HotkeyAction::ToggleKeyTracking) && f.state.isPaused(),
        "both mode transitions must preserve an existing pause");
    for (bool enabled : {false, true}) {
        for (int guard = 0; guard != 3; ++guard) {
            require(f.state.configureKeyTracking(enabled, bindings.trackingTrigger), "protected mode fixture");
            if (guard == 0) require(f.state.setHotkeyRecording(true), "recording fixture");
            if (guard == 1) require(f.state.setConfigurationApplying(true), "configuration fixture");
            if (guard == 2) require(f.state.lockTrackingParameters("mode.lock", GetCurrentProcessId(), 1000).ok, "mode lock fixture");
            const auto before = f.state.outputPermissionSnapshot();
            require(!executeHotkeyAction(f.state, HotkeyAction::ToggleKeyTracking) &&
                f.state.outputPermissionSnapshot().revision == before.revision &&
                f.state.outputPermissionSnapshot().keyTrackingRevision == before.keyTrackingRevision &&
                f.state.outputPermissionSnapshot().keyTrackingEnabled == before.keyTrackingEnabled &&
                f.state.isPaused() && f.state.getHotkeyBindings() == bindings,
                "protected mode action must leave all runtime conditions intact");
            if (guard == 0) f.state.setHotkeyRecording(false);
            if (guard == 1) f.state.setConfigurationApplying(false);
            if (guard == 2) require(f.state.unlockTrackingParameters("mode.lock").ok, "mode unlock");
        }
    }
    f.state.requestShutdown();
    const auto stopped = f.state.outputPermissionSnapshot();
    require(!executeHotkeyAction(f.state, HotkeyAction::ToggleKeyTracking) &&
        f.state.outputPermissionSnapshot().revision == stopped.revision &&
        f.state.outputPermissionSnapshot().keyTrackingRevision == stopped.keyTrackingRevision,
        "shutdown must reject mode changes without further mutation");
}

void backendOperationsAndRecording() {
    using aime::runtime::InputBackend;
    const MouseInitializationResult ready{true, InputBackend::Logitech, {},
        aime::runtime::NativeErrorDomain::IbInputSimulator, 0};
    for (const bool verification : {false, true}) {
        Fixture f;
        f.state.initializeInputBackendState(ready, "test", std::nullopt);
        f.configure(); f.arm();
        if (verification) f.state.setPaused(true);
        InputBackendOperation operation{"operation.1", InputBackend::Logitech,
            f.state.inputBackendSnapshot().revision, false};
        operation.verification = verification;
        operation.diagnosticWindow = 10;
        operation.processId = 20;
        require(f.state.queueInputBackendOperation(operation).empty(), "backend operation rejected");
        require(!f.held() && f.state.isPaused() && f.state.takeInputBackendOperation().has_value(),
            "backend acceptance must preserve pause and revoke before ownership transfer");
        require(f.state.completeInputBackendOperation(operation.id, ready, "test", std::nullopt,
            verification ? "inconclusive" : ""), "backend completion rejected");
        require(!f.held() && f.state.isPaused(), "backend completion restored held output");
        f.state.setPaused(false); f.state.synchronizeKeyTracking();
        require(!f.held(), "backend completion inherited held key");
        f.arm();
    }
    Fixture f;
    f.configure(); f.arm();
    const auto previous = f.state.getHotkeyBindings().trackingTrigger;
    require(f.state.lockTrackingParameters("keytracking.lock", GetCurrentProcessId(), 1000).ok,
        "benchmark lock failed");
    require(!f.state.configureKeyTracking(true, "F11") && f.held() &&
        f.state.getHotkeyBindings().trackingTrigger == previous, "locked transaction partially applied");
    require(f.state.unlockTrackingParameters("keytracking.lock").ok, "benchmark unlock failed");
    f.state.setHotkeyRecording(true);
    int actions = 0;
    require(!f.state.performHotkeyAction([&] { ++actions; }) && actions == 0 && !f.held(),
        "recording allowed an action or held output");
    f.state.setHotkeyRecording(false);
    require(f.state.performHotkeyAction([&] { ++actions; }) && actions == 1 && !f.held(),
        "recording completion retained held output or failed to release actions");
}

void recordingGuardsInputVerification() {
    Fixture f;
    const MouseInitializationResult ready{true, aime::runtime::InputBackend::Logitech, {},
        aime::runtime::NativeErrorDomain::IbInputSimulator, 0};
    f.state.initializeInputBackendState(ready, "test", std::nullopt);
    f.state.setPaused(true);
    InputBackendOperation operation{"recording.validation", aime::runtime::InputBackend::Logitech,
        f.state.inputBackendSnapshot().revision, false, {}, "pending", true, 1, GetCurrentProcessId()};
    require(f.state.queueInputBackendOperation(operation).empty() && f.state.takeInputBackendOperation(),
        "recording overlap fixture must accept a paused verification");
    f.state.setHotkeyRecording(true);
    int calls = 0;
    require(!f.state.outputPermissionSnapshot().permitsTracking() &&
        !f.state.dispatchInputVerification(operation.id, [] { return true; }, [&] { ++calls; return true; }).dispatched()
        && calls == 0, "recording must block ordinary output and in-flight verification before the input API");
    require(f.state.completeInputBackendOperation(operation.id, ready, "test", {}, "inconclusive"),
        "recording overlap must finish the verification safely");
    operation.id = "recording.rejected"; operation.baseRevision = f.state.inputBackendSnapshot().revision;
    require(f.state.queueInputBackendOperation(operation) == "INPUT_VERIFICATION_REJECTED",
        "recording must reject a new verification");
    f.state.setHotkeyRecording(false);
    require(f.state.outputPermissionSnapshot().permitsTracking() && f.state.isPaused(),
        "ending recording must preserve pause and restore only independent availability");
}

void rawMonitorLifecycle() {
    const auto registrations = [] {
        UINT count = 0;
        require(GetRegisteredRawInputDevices(nullptr, &count, sizeof(RAWINPUTDEVICE)) != UINT(-1),
            "cannot read process Raw Input registrations");
        std::vector<RAWINPUTDEVICE> devices(count);
        if (count) {
            const auto actual = GetRegisteredRawInputDevices(devices.data(), &count, sizeof(RAWINPUTDEVICE));
            require(actual != UINT(-1), "cannot collect process Raw Input registrations");
            devices.resize(actual);
        }
        return devices;
    };
    const auto before = registrations();
    for (const auto &device : before)
        require(device.usUsagePage != 1 || (device.usUsage != 2 && device.usUsage != 6),
            "lifecycle test must not replace another process-owned input receiver");
    RuntimeState state({"head"}, "head", 1.0f, 1.0f, "gpu", 0, "test");
    for (int cycle = 0; cycle < 3; ++cycle) {
        RawInputMonitor monitor(state);
        monitor.start();
        require(state.isRawInputMonitorRegistered(), "native mouse registration must retain its startup contract");
        HWND mouse = nullptr, keyboard = nullptr;
        for (const auto &device : registrations()) {
            if (device.usUsagePage == 1 && device.usUsage == 2) mouse = device.hwndTarget;
            if (device.usUsagePage == 1 && device.usUsage == 6) keyboard = device.hwndTarget;
        }
        require(mouse && IsWindow(mouse) && (!state.isTriggerInputMonitorReady() || keyboard == mouse),
            "mouse and available keyboard must share one real message window");
        monitor.stop();
        require(!IsWindow(mouse) && !state.isRawInputMonitorRegistered() && !state.isTriggerInputMonitorReady()
            && registrations().size() == before.size(), "stop must join the thread and release its window and registrations");
        monitor.stop();
        require(registrations().size() == before.size(), "duplicate stop must leave the registration baseline intact");
    }
}

void releaseSerializesWithDispatchAndThreadStops() {
    Fixture f;
    f.configure(); f.arm();
    std::promise<void> entered, release, committed;
    auto enteredFuture = entered.get_future(), releaseFuture = release.get_future(), committedFuture = committed.get_future();
    const auto permission = f.state.outputPermissionSnapshot().revision;
    std::thread output([&] {
        (void)f.state.dispatchTrackingMovement(f.state.trackingConfig().snapshot()->revision(),
            f.state.getResetToken(), permission, 8, -9, [&](int, int) {
                entered.set_value();
                return releaseFuture.wait_for(std::chrono::seconds(2)) == std::future_status::ready;
            });
    });
    const bool reached = enteredFuture.wait_for(std::chrono::seconds(1)) == std::future_status::ready;
    std::thread revoke([&] { f.state.onTrackingKeyEvent(VK_F10, false); committed.set_value(); });
    const bool serialized = committedFuture.wait_for(std::chrono::milliseconds(20)) == std::future_status::timeout;
    release.set_value(); output.join(); revoke.join();
    require(reached && serialized && !f.held() && !f.dispatch(permission).dispatched(),
        "release commit must serialize with output and invalidate later dispatch");
    Fixture stopped;
    HotkeyManager manager(stopped.state);
    std::jthread worker([&](std::stop_token stop) { manager.run(stop); });
    worker.request_stop(); worker.join();
    require(!stopped.held(), "hotkey thread stop retained permission");
}
}

int main() {
    try {
        combinationsAndEdges(); guardTransitions(); configurationAndDisabledPath(); rawPacketsPreserveRelease();
        backendOperationsAndRecording();
        modeTogglePreservesRuntimeAndRequiresFreshPress();
        rawMonitorLifecycle();
        recordingGuardsInputVerification();
        releaseSerializesWithDispatchAndThreadStops();
        std::cout << "KeyTrackingTests passed\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
