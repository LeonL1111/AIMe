#include "RawInputMonitor.hpp"

#include <chrono>
#include <cstddef>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <utility>
#include <tuple>
#include <vector>

namespace {
constexpr wchar_t WINDOW_CLASS_NAME[] = L"AIMeV121RawInputMessageWindow";

[[nodiscard]] std::string utf8FromWide(const std::wstring &value) {
    if (value.empty()) return {};
    const int size = WideCharToMultiByte(
        CP_UTF8, WC_ERR_INVALID_CHARS, value.data(),
        static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
    if (size <= 0) return {};
    std::string result(static_cast<std::size_t>(size), '\0');
    if (WideCharToMultiByte(
            CP_UTF8, WC_ERR_INVALID_CHARS, value.data(),
            static_cast<int>(value.size()), result.data(), size,
            nullptr, nullptr) != size) {
        return {};
    }
    return result;
}
}

RawInputMonitor::RawInputMonitor(RuntimeState &runtimeState)
    : m_runtimeState(runtimeState) {}

RawInputMonitor::~RawInputMonitor() {
    stop();
}

void RawInputMonitor::start() {
    if (m_thread.joinable()) return;
    {
        std::scoped_lock lock(m_startupMutex);
        m_startupDone = false;
        m_startupError.clear();
    }
    m_thread = std::thread([this] { run(); });

    std::unique_lock lock(m_startupMutex);
    if (!m_startupCondition.wait_for(
            lock, std::chrono::seconds(5),
            [this] { return m_startupDone; })) {
        lock.unlock();
        stop();
        throw std::runtime_error("Raw Input message thread startup timed out");
    }
    const std::string error = m_startupError;
    lock.unlock();
    if (!error.empty()) {
        if (m_thread.joinable()) m_thread.join();
        throw std::runtime_error(error);
    }
}

void RawInputMonitor::stop() {
    if (!m_thread.joinable()) return;
    if (const HWND window = m_window.load(std::memory_order_acquire)) {
        PostMessageW(window, WM_CLOSE, 0, 0);
    } else if (const DWORD threadId = m_threadId.load(std::memory_order_acquire)) {
        PostThreadMessageW(threadId, WM_QUIT, 0, 0);
    }
    m_thread.join();
    m_window.store(nullptr, std::memory_order_release);
    m_threadId.store(0, std::memory_order_release);
}

RawInputTraceRecord RawInputMonitor::decodeMousePacket(
    const RAWMOUSE &mouse,
    const std::int64_t qpcTicks,
    const std::int64_t qpcFrequency,
    const double steadyTimeMs,
    std::string device) {
    RawInputTraceRecord record;
    record.rawInputQpcTicks = qpcTicks;
    record.rawInputQpcFrequency = qpcFrequency;
    record.rawInputTimeMs = steadyTimeMs;
    record.rawInputDevice = std::move(device);
    record.rawInputRelative = (mouse.usFlags & MOUSE_MOVE_ABSOLUTE) == 0;
    record.rawInputDx = mouse.lLastX;
    record.rawInputDy = mouse.lLastY;
    record.rawInputButtonFlags = mouse.usButtonFlags;
    record.rawInputLeftDown =
        (mouse.usButtonFlags & RI_MOUSE_LEFT_BUTTON_DOWN) != 0;
    record.rawInputLeftUp =
        (mouse.usButtonFlags & RI_MOUSE_LEFT_BUTTON_UP) != 0;
    record.rawInputRightDown =
        (mouse.usButtonFlags & RI_MOUSE_RIGHT_BUTTON_DOWN) != 0;
    record.rawInputRightUp =
        (mouse.usButtonFlags & RI_MOUSE_RIGHT_BUTTON_UP) != 0;
    record.rawInputMiddleDown =
        (mouse.usButtonFlags & RI_MOUSE_MIDDLE_BUTTON_DOWN) != 0;
    record.rawInputMiddleUp =
        (mouse.usButtonFlags & RI_MOUSE_MIDDLE_BUTTON_UP) != 0;
    record.rawInputButton4Down =
        (mouse.usButtonFlags & RI_MOUSE_BUTTON_4_DOWN) != 0;
    record.rawInputButton4Up =
        (mouse.usButtonFlags & RI_MOUSE_BUTTON_4_UP) != 0;
    record.rawInputButton5Down =
        (mouse.usButtonFlags & RI_MOUSE_BUTTON_5_DOWN) != 0;
    record.rawInputButton5Up =
        (mouse.usButtonFlags & RI_MOUSE_BUTTON_5_UP) != 0;
    if ((mouse.usButtonFlags & RI_MOUSE_WHEEL) != 0) {
        record.rawInputWheelDelta =
            static_cast<std::int16_t>(mouse.usButtonData);
    }
    if ((mouse.usButtonFlags & RI_MOUSE_HWHEEL) != 0) {
        record.rawInputHorizontalWheelDelta =
            static_cast<std::int16_t>(mouse.usButtonData);
    }
    const bool moved = mouse.lLastX != 0 || mouse.lLastY != 0;
    const bool button = mouse.usButtonFlags != 0;
    record.rawInputEventKind = moved && button
        ? "move_button"
        : (moved ? "move" : (button ? "button" : "empty"));
    return record;
}

LRESULT CALLBACK RawInputMonitor::windowProcedure(
    const HWND window,
    const UINT message,
    const WPARAM wParam,
    const LPARAM lParam) {
    RawInputMonitor *monitor = reinterpret_cast<RawInputMonitor *>(
        GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        const auto *create = reinterpret_cast<const CREATESTRUCTW *>(lParam);
        monitor = static_cast<RawInputMonitor *>(create->lpCreateParams);
        SetWindowLongPtrW(
            window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(monitor));
    }
    if (message == WM_INPUT && monitor != nullptr) {
        monitor->handleRawInput(reinterpret_cast<HRAWINPUT>(lParam));
        return DefWindowProcW(window, message, wParam, lParam);
    }
    if (message == WM_INPUT_DEVICE_CHANGE && monitor != nullptr) {
        monitor->m_runtimeState.invalidateKeyTracking();
        monitor->m_deviceNames.clear();
    }
    if (message == WM_CLOSE) {
        if (monitor != nullptr) monitor->m_runtimeState.setRawInputMonitorStatus(false, {});
        DestroyWindow(window);
        return 0;
    }
    if (message == WM_DESTROY) {
        if (monitor != nullptr) monitor->m_runtimeState.setRawInputMonitorStatus(false, {});
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

void RawInputMonitor::finishStartup(std::string error) {
    {
        std::scoped_lock lock(m_startupMutex);
        m_startupError = std::move(error);
        m_startupDone = true;
    }
    m_startupCondition.notify_all();
}

std::string RawInputMonitor::windowsError(const char *operation) {
    const auto native = GetLastError();
    m_runtimeState.reportMonitorFailure(native);
    return std::string(operation) + " failed with Windows error " + std::to_string(native);
}

void RawInputMonitor::run() {
    m_threadId.store(GetCurrentThreadId(), std::memory_order_release);
    MSG queueMessage{};
    PeekMessageW(&queueMessage, nullptr, WM_USER, WM_USER, PM_NOREMOVE);

    LARGE_INTEGER frequency{};
    if (!QueryPerformanceFrequency(&frequency)) {
        const std::string error = windowsError("QueryPerformanceFrequency");
        m_runtimeState.setRawInputMonitorStatus(false, error);
        finishStartup(error);
        return;
    }
    if (frequency.QuadPart <= 0) {
        m_runtimeState.reportMonitorFailure();
        finishStartup("INPUT_TRIGGER_MONITOR_UNAVAILABLE");
        return;
    }
    m_qpcFrequency = frequency.QuadPart;

    const HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.lpfnWndProc = &RawInputMonitor::windowProcedure;
    windowClass.hInstance = instance;
    windowClass.lpszClassName = WINDOW_CLASS_NAME;
    if (RegisterClassExW(&windowClass) == 0 &&
        GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        const std::string error = windowsError("RegisterClassExW");
        m_runtimeState.setRawInputMonitorStatus(false, error);
        finishStartup(error);
        return;
    }

    const HWND window = CreateWindowExW(
        0, WINDOW_CLASS_NAME, L"", 0, 0, 0, 0, 0,
        HWND_MESSAGE, nullptr, instance, this);
    if (window == nullptr) {
        const std::string error = windowsError("CreateWindowExW");
        m_runtimeState.setRawInputMonitorStatus(false, error);
        finishStartup(error);
        return;
    }
    m_window.store(window, std::memory_order_release);

    RAWINPUTDEVICE devices[2]{};
    for (auto &device : devices) {
        device.usUsagePage = 0x01;
        device.dwFlags = RIDEV_INPUTSINK | RIDEV_DEVNOTIFY;
        device.hwndTarget = window;
    }
    devices[0].usUsage = 0x02;
    devices[1].usUsage = 0x06;
    if (!RegisterRawInputDevices(&devices[0], 1, sizeof(RAWINPUTDEVICE))) {
        const std::string error = windowsError("RegisterRawInputDevices");
        m_runtimeState.setRawInputMonitorStatus(false, error);
        m_window.store(nullptr, std::memory_order_release);
        DestroyWindow(window);
        finishStartup(error);
        return;
    }

    m_runtimeState.setRawInputMonitorStatus(true, {});
    const bool keyboardRegistered = RegisterRawInputDevices(&devices[1], 1, sizeof(RAWINPUTDEVICE)) != FALSE;
    m_runtimeState.setTriggerInputMonitorStatus(keyboardRegistered, keyboardRegistered ? std::string{} :
        "INPUT_TRIGGER_MONITOR_UNAVAILABLE: " + windowsError("RegisterRawInputDevices keyboard"));
    finishStartup({});

    MSG message{};
    BOOL messageResult = 0;
    while ((messageResult = GetMessageW(&message, nullptr, 0, 0)) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    std::string shutdownError = messageResult < 0 ? windowsError("GetMessageW") : std::string{};
    m_runtimeState.setRawInputMonitorStatus(false, shutdownError);
    for (auto &device : devices) {
        device.dwFlags = RIDEV_REMOVE;
        device.hwndTarget = nullptr;
    }
    const bool removed = RegisterRawInputDevices(devices, keyboardRegistered ? 2 : 1, sizeof(RAWINPUTDEVICE)) != FALSE;
    if (!removed && shutdownError.empty()) shutdownError = windowsError("RegisterRawInputDevices remove");
    if (IsWindow(window)) DestroyWindow(window);
    m_runtimeState.setRawInputMonitorStatus(false, shutdownError);
    m_window.store(nullptr, std::memory_order_release);
}

void RawInputMonitor::handleRawInput(const HRAWINPUT input) {
    UINT size = 0;
    const auto measured = GetRawInputData(input, RID_INPUT, nullptr, &size, sizeof(RAWINPUTHEADER));
    if (measured == static_cast<UINT>(-1)) {
        m_runtimeState.setRawInputMonitorStatus(false, windowsError("GetRawInputData"));
        return;
    }
    if (measured != 0 || size < sizeof(RAWINPUTHEADER)) {
        m_runtimeState.reportMonitorFailure();
        m_runtimeState.setRawInputMonitorStatus(false, "INPUT_TRIGGER_MONITOR_UNAVAILABLE");
        return;
    }
    std::vector<std::byte> storage(size);
    const auto received = GetRawInputData(
            input, RID_INPUT, storage.data(), &size,
            sizeof(RAWINPUTHEADER));
    if (received == static_cast<UINT>(-1)) {
        m_runtimeState.setRawInputMonitorStatus(false, windowsError("GetRawInputData"));
        return;
    }
    if (received != size) {
        m_runtimeState.reportMonitorFailure();
        m_runtimeState.setRawInputMonitorStatus(false, "INPUT_TRIGGER_MONITOR_UNAVAILABLE");
        return;
    }
    const auto *raw = reinterpret_cast<const RAWINPUT *>(storage.data());
    if (raw->header.dwType == RIM_TYPEKEYBOARD) {
        if (size < offsetof(RAWINPUT, data) + sizeof(RAWKEYBOARD)) {
            m_runtimeState.reportMonitorFailure();
            m_runtimeState.setTriggerInputMonitorStatus(false, "INPUT_TRIGGER_MONITOR_UNAVAILABLE: Raw Input keyboard packet is incomplete");
            return;
        }
        processTrackingPacket(m_runtimeState, *raw);
        return;
    }
    if (raw->header.dwType != RIM_TYPEMOUSE) return;
    if (size < offsetof(RAWINPUT, data) + sizeof(RAWMOUSE)) {
        m_runtimeState.reportMonitorFailure();
        m_runtimeState.setRawInputMonitorStatus(false, "Raw Input mouse packet is incomplete");
        return;
    }
    processTrackingPacket(m_runtimeState, *raw);

    LARGE_INTEGER counter{};
    if (!QueryPerformanceCounter(&counter)) return;
    const auto now = std::chrono::steady_clock::now();
    const double steadyTimeMs = std::chrono::duration<double, std::milli>(
        now.time_since_epoch()).count();
    RawInputTraceRecord record = decodeMousePacket(
        raw->data.mouse, counter.QuadPart, m_qpcFrequency, steadyTimeMs,
        resolveDeviceName(raw->header.hDevice));
    if (record.rawInputEventKind != "empty") {
        m_runtimeState.pushRawInputTrace(std::move(record));
    }
}

void RawInputMonitor::processTrackingPacket(RuntimeState &runtimeState, const RAWINPUT &raw) {
    if (raw.header.dwType == RIM_TYPEKEYBOARD) {
        runtimeState.onTrackingKeyEvent(raw.data.keyboard.VKey, (raw.data.keyboard.Flags & RI_KEY_BREAK) == 0);
        return;
    }
    if (raw.header.dwType != RIM_TYPEMOUSE) return;
    const auto flags = raw.data.mouse.usButtonFlags;
    for (const auto &[key, down, up] : {
            std::tuple{VK_LBUTTON, RI_MOUSE_LEFT_BUTTON_DOWN, RI_MOUSE_LEFT_BUTTON_UP},
            std::tuple{VK_RBUTTON, RI_MOUSE_RIGHT_BUTTON_DOWN, RI_MOUSE_RIGHT_BUTTON_UP},
            std::tuple{VK_MBUTTON, RI_MOUSE_MIDDLE_BUTTON_DOWN, RI_MOUSE_MIDDLE_BUTTON_UP},
            std::tuple{VK_XBUTTON1, RI_MOUSE_BUTTON_4_DOWN, RI_MOUSE_BUTTON_4_UP},
            std::tuple{VK_XBUTTON2, RI_MOUSE_BUTTON_5_DOWN, RI_MOUSE_BUTTON_5_UP}}) {
        if (flags & up) runtimeState.onTrackingKeyEvent(key, false);
        if (flags & down) runtimeState.onTrackingKeyEvent(key, true);
    }
}

std::string RawInputMonitor::resolveDeviceName(const HANDLE device) {
    const std::uintptr_t key = reinterpret_cast<std::uintptr_t>(device);
    if (const auto found = m_deviceNames.find(key);
        found != m_deviceNames.end()) {
        return found->second;
    }

    std::string name;
    UINT characterCount = 0;
    if (device != nullptr &&
        GetRawInputDeviceInfoW(
            device, RIDI_DEVICENAME, nullptr, &characterCount) !=
            static_cast<UINT>(-1) && characterCount > 0) {
        std::wstring buffer(characterCount, L'\0');
        if (GetRawInputDeviceInfoW(
                device, RIDI_DEVICENAME, buffer.data(), &characterCount) !=
            static_cast<UINT>(-1)) {
            buffer.resize(characterCount);
            while (!buffer.empty() && buffer.back() == L'\0') {
                buffer.pop_back();
            }
            name = utf8FromWide(buffer);
        }
    }
    if (name.empty()) {
        std::ostringstream fallback;
        fallback << "handle:0x" << std::hex << std::uppercase << key;
        name = fallback.str();
    }
    m_deviceNames.emplace(key, name);
    return name;
}
