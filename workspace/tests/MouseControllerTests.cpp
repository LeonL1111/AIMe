/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "MouseController.hpp"
#include "RuntimeContext.hpp"

#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <future>
#include <memory>
#include <mutex>
#include <vector>

void require(bool condition, const char *message) {
    if (!condition) throw std::runtime_error(message);
}

using aime::runtime::InputBackend;
using aime::runtime::NativeErrorDomain;
using namespace std::chrono_literals;

struct MouseControllerTestAccess {
    using Owner = std::unique_ptr<MouseController, void (*)(MouseController *)>;
    static void destroy(MouseController *mouse) { delete mouse; }
    static Owner fake(MouseController::pIbSendInit init, MouseController::pIbSendDestroy end,
                      MouseController::pIbSendMouseMove move) {
        return {new MouseController(init, end, move), destroy};
    }
    static Owner load(const std::filesystem::path &file, std::string_view hash) {
        return {new MouseController(file, hash), destroy};
    }
    static DWORD WINAPI wrongOrigin(HMODULE, LPWSTR output, DWORD size) {
        return GetModuleFileNameW(nullptr, output, size);
    }
    static DWORD WINAPI failedOrigin(HMODULE, LPWSTR, DWORD) {
        SetLastError(ERROR_ACCESS_DENIED);
        return 0;
    }
    static void originHook(bool failure) {
        MouseController::m_moduleFileNameForTest = failure ? failedOrigin : wrongOrigin;
    }
    static void resetOriginHook() { MouseController::m_moduleFileNameForTest = &GetModuleFileNameW; }
    static void replaceDriver(MouseController &mouse, MouseController::pIbSendInit init,
                              MouseController::pIbSendDestroy end, MouseController::pIbSendMouseMove move) {
        std::lock_guard lock(mouse.m_mutex);
        require(!mouse.m_driverNeedsDestroy, "Test injection requires an uninitialized driver");
        mouse.IbSendInit_ptr = init;
        mouse.IbSendDestroy_ptr = end;
        mouse.IbSendMouseMove_ptr = move;
    }
};

struct Gate {
    std::mutex mutex;
    std::condition_variable condition;
    bool entered = false, released = false;
    void enter() {
        std::unique_lock lock(mutex);
        entered = true;
        condition.notify_all();
        condition.wait(lock, [this] { return released; });
    }
    bool wait() {
        std::unique_lock lock(mutex);
        return condition.wait_for(lock, 3s, [this] { return entered; });
    }
    void release() {
        std::lock_guard lock(mutex);
        released = true;
        condition.notify_all();
    }
};

struct FakeDriver {
    static inline Send::Error result = Send::Error::Success;
    static inline bool moveResult = true;
    static inline std::vector<Send::SendType> requested;
    static inline std::atomic<int> destroys = 0, moves = 0, calls = 0, overlaps = 0;
    static inline Gate *gate = nullptr;
    static inline int blockedCall = 0;
    struct Call {
        explicit Call(int kind) {
            if (calls.fetch_add(1) != 0) ++overlaps;
            if (gate && blockedCall == kind) gate->enter();
        }
        ~Call() { --calls; }
    };
    static Send::Error __stdcall init(Send::SendType type, Send::InitFlags flags, void *argument) {
        Call call(1);
        require(flags == 0 && argument == nullptr, "Initialization parameters changed");
        requested.push_back(type);
        SetLastError(ERROR_ACCESS_DENIED);
        return result;
    }
    static void __stdcall destroy() { Call call(2); ++destroys; }
    static bool __stdcall move(int dx, int dy, Send::MoveMode mode) {
        Call call(3);
        require(dx == -3 && dy == 7 && mode == Send::MoveMode::Relative, "Movement arguments changed");
        ++moves;
        return moveResult;
    }
    static void reset() {
        result = Send::Error::Success;
        moveResult = true;
        requested.clear();
        destroys = moves = calls = overlaps = 0;
        gate = nullptr;
        blockedCall = 0;
    }
    static MouseControllerTestAccess::Owner make() {
        reset();
        return MouseControllerTestAccess::fake(init, destroy, move);
    }
};

void testBackendResults() {
    auto mouse = FakeDriver::make();
    require(FakeDriver::requested.empty(), "Construction initialized a backend");
    require(mouse->getActiveBackend() == InputBackend::None && mouse->getActiveDriverName().empty(),
            "Construction selected a backend");
    require(!mouse->MoveRelative(0, 0) && !mouse->MoveRelative(-3, 7), "Unavailable backend accepted movement");
    const std::array<const char *, 8> codes{"", "INPUT_BACKEND_INIT_FAILED", "INPUT_LIBRARY_LOAD_FAILED",
        "INPUT_LIBRARY_LOAD_FAILED", "INPUT_LIBRARY_LOAD_FAILED", "INPUT_BACKEND_INIT_FAILED",
        "INPUT_DEVICE_NOT_FOUND", "INPUT_DEVICE_OPEN_FAILED"};
    for (std::size_t index = 0; index < codes.size(); ++index) {
        FakeDriver::result = static_cast<Send::Error>(index);
        const auto result = mouse->initialize(InputBackend::Logitech);
        require(result.ok == (index == 0) && result.backend == InputBackend::Logitech && result.code == codes[index],
                "Initialization result classification changed");
        require(result.native_domain == NativeErrorDomain::IbInputSimulator
                && result.native_value == static_cast<std::int64_t>(index), "Ib native result lost or replaced by Win32");
        require(mouse->getInitializationResult().native_value == result.native_value, "Latest result not retained");
        require(FakeDriver::requested.size() == index + 1 && FakeDriver::requested.back() == Send::SendType::Logitech,
                "Logitech initialization automatically tried another backend");
        require(mouse->getActiveBackend() == (index == 0 ? InputBackend::Logitech : InputBackend::None),
                "Failed initialization retained an active backend");
        require(mouse->MoveRelative(0, 0) == (index == 0), "Zero movement ignored initialization state");
    }
    FakeDriver::result = static_cast<Send::Error>(0xffffffffU);
    const auto unknown = mouse->initialize(InputBackend::Logitech);
    require(!unknown.ok && unknown.code == "INPUT_BACKEND_INIT_FAILED" && unknown.native_value == 0xffffffffLL,
            "Unknown Ib status was truncated");
    FakeDriver::result = Send::Error::Success;
    require(mouse->initialize(InputBackend::Logitech).ok && mouse->getActiveDriverName() == "Logitech Gaming Software",
            "Retry failed in the same loaded controller");
    require(mouse->MoveRelative(0, 0) && FakeDriver::moves == 0, "Zero movement called the driver");
    require(mouse->MoveRelative(-3, 7), "Fake dispatch rejected");
    FakeDriver::moveResult = false;
    require(!mouse->MoveRelative(-3, 7), "Driver movement failure was hidden");
    const auto before = FakeDriver::requested.size();
    require(!mouse->initialize(InputBackend::None).ok && FakeDriver::requested.size() == before
            && mouse->getActiveBackend() == InputBackend::Logitech, "Invalid backend changed the current driver");
    FakeDriver::result = Send::Error::DeviceOpenFailed;
    require(!mouse->initialize(InputBackend::Windows).ok && FakeDriver::requested.size() == before + 1
            && FakeDriver::requested.back() == Send::SendType::SendInput
            && mouse->getActiveBackend() == InputBackend::None && mouse->getActiveDriverName().empty(),
            "Failed Windows switch fell back or retained Logitech");
    FakeDriver::result = Send::Error::Success;
    require(mouse->initialize(InputBackend::Windows).ok && mouse->getActiveDriverName() == "Windows Standard Input",
            "Explicit Windows initialization failed");
    mouse->close();
    const auto destroys = FakeDriver::destroys.load();
    mouse->close();
    require(FakeDriver::destroys == destroys && !mouse->initialize(InputBackend::Logitech).ok
            && !mouse->MoveRelative(0, 0) && !mouse->MoveRelative(-3, 7), "Close was not final and idempotent");
    require(destroys == static_cast<int>(FakeDriver::requested.size()), "Driver attempts were not destroyed exactly once");
}

void testConcurrentLifecycle() {
    for (const int blocking : {1, 2, 3}) {
        auto mouse = FakeDriver::make();
        require(mouse->initialize(InputBackend::Logitech).ok, "Initial fake initialization failed");
        Gate gate;
        FakeDriver::gate = &gate;
        FakeDriver::blockedCall = blocking;
        auto first = std::async(std::launch::async, [&] {
            if (blocking == 3) return mouse->MoveRelative(-3, 7);
            return mouse->initialize(InputBackend::Windows).ok;
        });
        const bool entered = gate.wait();
        if (!entered) { gate.release(); first.get(); require(false, "Driver barrier not reached"); }
        const bool refused = !mouse->MoveRelative(-3, 7) && !mouse->MoveRelative(0, 0);
        auto close = std::async(std::launch::async, [&] { mouse->close(); });
        const bool waited = close.wait_for(20ms) == std::future_status::timeout;
        gate.release();
        const bool completed = first.get();
        close.get();
        FakeDriver::gate = nullptr;
        require(refused && waited && completed && FakeDriver::overlaps == 0,
                "Initialization, destruction and movement overlapped");
        require(mouse->getActiveBackend() == InputBackend::None && !mouse->MoveRelative(-3, 7),
                "Concurrent close left an active backend");
    }
    auto mouse = FakeDriver::make();
    require(mouse->initialize(InputBackend::Logitech).ok, "Fake initialization failed");
    Gate gate;
    FakeDriver::gate = &gate;
    FakeDriver::blockedCall = 3;
    auto moving = std::async(std::launch::async, [&] { return mouse->MoveRelative(-3, 7); });
    const bool entered = gate.wait();
    if (!entered) { gate.release(); moving.get(); require(false, "Movement barrier not reached"); }
    const auto destroys = FakeDriver::destroys.load();
    auto switching = std::async(std::launch::async, [&] { return mouse->initialize(InputBackend::Windows); });
    const bool waited = switching.wait_for(20ms) == std::future_status::timeout;
    const bool untouched = FakeDriver::destroys == destroys;
    gate.release();
    const bool moved = moving.get();
    const auto result = switching.get();
    FakeDriver::gate = nullptr;
    require(waited && untouched && moved && result.ok && FakeDriver::overlaps == 0,
            "Switch destroyed a driver with an active movement call");
}

void testLibraryBoundaries(const std::filesystem::path &library) {
    for (const bool failedQuery : {false, true}) {
        MouseControllerTestAccess::originHook(failedQuery);
        bool rejected = false;
        try {
            auto mouse = MouseControllerTestAccess::load(library, aime::runtime::sha256File(library));
        } catch (const MouseLibraryError &error) {
            rejected = std::string_view(error.what()) == (failedQuery ? "INPUT_LIBRARY_LOAD_FAILED" : "CORE_INPUT_MODULE_ORIGIN")
                && error.native_domain == (failedQuery ? NativeErrorDomain::Win32 : NativeErrorDomain::None)
                && error.native_value == (failedQuery ? std::optional<std::int64_t>(ERROR_ACCESS_DENIED) : std::nullopt);
        }
        MouseControllerTestAccess::resetOriginHook();
        require(rejected, "Module origin or native query failure was accepted");
    }
    const std::array fixtures{std::filesystem::path(AIME_TEST_INVALID_INPUT_LIBRARY), aime::runtime::currentExecutable()};
    for (std::size_t index = 0; index < fixtures.size(); ++index) {
        bool rejected = false;
        try {
            auto mouse = MouseControllerTestAccess::load(fixtures[index], aime::runtime::sha256File(fixtures[index]));
        } catch (const MouseLibraryError &error) {
            rejected = std::string_view(error.what()) == (index == 0 ? "INPUT_LIBRARY_LOAD_FAILED" : "INPUT_EXPORT_MISSING")
                && error.native_domain == NativeErrorDomain::Win32 && error.native_value.has_value()
                && error.native_value != 0;
        }
        require(rejected, "Invalid library or missing exports were accepted");
    }
    try {
        auto mouse = MouseControllerTestAccess::load(library.filename(), aime::runtime::sha256File(library));
        require(false, "Relative library path was accepted");
    } catch (const std::runtime_error &error) {
        require(std::string_view(error.what()) == "CTX_ABSOLUTE_PATH", "Unexpected absolute path rejection");
    }
}

int main(int argc, char **argv) {
    HWND window = nullptr;
    POINT original{};
    bool restoreCursor = false;
    try {
        testBackendResults();
        testConcurrentLifecycle();
        const auto library = std::filesystem::path(AIME_TEST_INPUT_LIBRARY);
        testLibraryBoundaries(library);
        try {
            (void)MouseController::getInstance(library, std::string(64, '0'));
            throw std::runtime_error("Invalid input library hash accepted");
        } catch (const std::runtime_error &error) {
            require(std::string_view(error.what()) == "CORE_INPUT_LIBRARY_SHA256",
                    "Unexpected input library rejection");
        }
        auto &mouse = MouseController::getInstance(library, aime::runtime::sha256File(library));
        require(&MouseController::getInstance() == &mouse, "No-argument borrow rejected a loaded uninitialized controller");
        try {
            (void)MouseController::getInstance(aime::runtime::currentExecutable(), aime::runtime::sha256File(library));
            require(false, "Changed singleton library path was accepted");
        } catch (const std::runtime_error &error) {
            require(std::string_view(error.what()) == "CORE_INPUT_CONTEXT_CHANGED", "Unexpected changed-path rejection");
        }
        require(mouse.getActiveBackend() == InputBackend::None && mouse.getActiveDriverName().empty()
                && !mouse.MoveRelative(0, 0), "Trusted load performed automatic initialization");
        if (argc == 2 && std::string_view(argv[1]) == "--movement-smoke") {
            require(mouse.initialize(InputBackend::Windows).ok, "Explicit diagnostic Windows initialization failed");
            window = CreateWindowExW(0, L"STATIC", L"AIMe input diagnostics", WS_OVERLAPPEDWINDOW,
                300, 250, 450, 220, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
            require(window != nullptr, "Diagnostic window creation failed");
            ShowWindow(window, SW_SHOW);
            SetForegroundWindow(window);
            Sleep(250);
            require(GetForegroundWindow() == window, "No input: diagnostic window lacks foreground");
            for (const int key : {VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2}) {
                require((GetAsyncKeyState(key) & 0x8000) == 0, "No input: mouse button held");
            }
            require(GetCursorPos(&original), "Cursor position unavailable");
            restoreCursor = true;
            for (const auto delta : {POINT{32, 0}, POINT{0, 32}}) {
                require(GetForegroundWindow() == window, "Foreground changed; stop input test");
                POINT before{}, after{};
                require(GetCursorPos(&before), "Cursor position unavailable");
                require(mouse.MoveRelative(delta.x, delta.y), "Input dispatch rejected");
                Sleep(120);
                require(GetCursorPos(&after), "Cursor position unavailable");
                require(GetForegroundWindow() == window, "Foreground changed; result invalid");
                require(delta.x ? after.x != before.x : after.y != before.y,
                        "Successful dispatch produced no observed cursor movement");
                std::cout << "Observed cursor delta: " << after.x - before.x << ","
                          << after.y - before.y << '\n';
            }
        } else {
            require(argc == 1, "Unsupported test argument");
            FakeDriver::reset();
            MouseControllerTestAccess::replaceDriver(mouse, FakeDriver::init, FakeDriver::destroy, FakeDriver::move);
            FakeDriver::result = Send::Error::DeviceNotFound;
            require(!mouse.initialize(InputBackend::Logitech).ok && &MouseController::getInstance() == &mouse,
                    "Driver failure prevented a no-argument management borrow");
            FakeDriver::result = Send::Error::Success;
            require(mouse.initialize(InputBackend::Logitech).ok && &MouseController::getInstance() == &mouse,
                    "Same trusted library could not retry initialization");
        }
        mouse.close();
        require(!mouse.MoveRelative(1, 1), "Closed input library accepted movement");
        try {
            (void)MouseController::getInstance();
            require(false, "Closed singleton was borrowed");
        } catch (const std::runtime_error &error) {
            require(std::string_view(error.what()) == "CORE_INPUT_CLOSED", "Unexpected closed singleton rejection");
        }
        if (restoreCursor && GetForegroundWindow() == window) {
            require(SetCursorPos(original.x, original.y), "Cursor restoration failed");
            restoreCursor = false;
        }
        if (window) DestroyWindow(window);
        std::cout << "MouseController tests passed\n";
        return 0;
    } catch (const std::exception &error) {
        if (restoreCursor && GetForegroundWindow() == window) SetCursorPos(original.x, original.y);
        if (window) DestroyWindow(window);
        std::cerr << error.what() << '\n';
        return 1;
    }
}
