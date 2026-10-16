#pragma once

#include "RuntimeControl.hpp"

#include <Windows.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>

class RawInputMonitor {
public:
    explicit RawInputMonitor(RuntimeState &runtimeState);
    ~RawInputMonitor();

    RawInputMonitor(const RawInputMonitor &) = delete;
    RawInputMonitor &operator=(const RawInputMonitor &) = delete;

    void start();
    void stop();

    [[nodiscard]] static RawInputTraceRecord decodeMousePacket(
        const RAWMOUSE &mouse,
        std::int64_t qpcTicks,
        std::int64_t qpcFrequency,
        double steadyTimeMs,
        std::string device);
    static void processTrackingPacket(RuntimeState &runtimeState, const RAWINPUT &raw);

private:
    static LRESULT CALLBACK windowProcedure(
        HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    void run();
    void handleRawInput(HRAWINPUT input);
    [[nodiscard]] std::string resolveDeviceName(HANDLE device);
    void finishStartup(std::string error);
    [[nodiscard]] std::string windowsError(const char *operation);

    RuntimeState &m_runtimeState;
    std::thread m_thread;
    std::atomic<HWND> m_window{nullptr};
    std::atomic<DWORD> m_threadId{0};
    std::mutex m_startupMutex;
    std::condition_variable m_startupCondition;
    bool m_startupDone{false};
    std::string m_startupError;
    std::unordered_map<std::uintptr_t, std::string> m_deviceNames;
    std::int64_t m_qpcFrequency{0};
};
