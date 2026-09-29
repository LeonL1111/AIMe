/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <stop_token>
#include <string>

#include "DebugPreviewSlot.hpp"
#include "DesktopRect.hpp"
#include "Win32PreviewWindow.hpp"

struct DebugPreviewRendererHooks {
    std::function<DebugPreviewSettings()> settings;
    std::function<DesktopRect()> captureRegion;
    std::function<void(double)> reportFps;
    std::function<void()> disablePreview;
    std::function<void(const std::string &)> reportError;
    std::function<void(DebugPreviewLifecycleState, const std::string &)> reportState;
    std::function<bool(Win32PreviewWindow &, const std::wstring &, cv::Size, bool)>
        createWindow;
};

[[nodiscard]] cv::Mat renderDebugPreviewFrame(
    DebugPreviewSnapshot snapshot, const DebugPreviewSettings &settings);
[[nodiscard]] std::array<std::string, 2> formatBenchmarkTimestampLines(
    const DebugPreviewSnapshot &snapshot);
[[nodiscard]] std::string formatAimRegionPreviewLabel(
    const AimSnapshot &snapshot);

class PreviewFrameScheduler {
public:
    using Clock = std::chrono::steady_clock;

    [[nodiscard]] static constexpr std::chrono::nanoseconds framePeriod() noexcept {
        return std::chrono::nanoseconds(33333333);
    }

    void reset(Clock::time_point now) noexcept {
        m_nextDeadline = now;
    }

    [[nodiscard]] bool due(Clock::time_point now) const noexcept {
        return now >= m_nextDeadline;
    }

    [[nodiscard]] std::chrono::milliseconds waitTimeout(
        Clock::time_point now, std::chrono::milliseconds maximum) const noexcept {
        if (due(now)) return std::chrono::milliseconds(0);
        const auto remaining = m_nextDeadline - now;
        auto timeout = std::chrono::duration_cast<std::chrono::milliseconds>(remaining);
        if (std::chrono::duration_cast<std::chrono::nanoseconds>(timeout) < remaining) {
            ++timeout;
        }
        if (timeout < std::chrono::milliseconds(1)) {
            timeout = std::chrono::milliseconds(1);
        }
        return timeout < maximum ? timeout : maximum;
    }

    void markPresented(Clock::time_point now) noexcept {
        m_nextDeadline += framePeriod();
        if (m_nextDeadline > now) return;

        const auto overdue = now - m_nextDeadline;
        const auto period = framePeriod();
        const std::int64_t skipped =
            overdue.count() / period.count() + 1;
        if (skipped > 4) {
            m_nextDeadline = now + period;
            return;
        }
        m_nextDeadline += period * skipped;
    }

    [[nodiscard]] Clock::time_point nextDeadline() const noexcept {
        return m_nextDeadline;
    }

private:
    Clock::time_point m_nextDeadline{};
};

class DebugPreviewRenderer {
public:
    DebugPreviewRenderer(LatestPreviewSlot &slot,
                         DebugPreviewRendererHooks hooks);
    DebugPreviewRenderer(const DebugPreviewRenderer &) = delete;
    DebugPreviewRenderer &operator=(const DebugPreviewRenderer &) = delete;

    void run(std::stop_token stopToken);
    void notifyWindowClosed();

private:
    void destroyWindowIfOpen();
    [[nodiscard]] bool enforceCaptureExclusion(bool preferOrderedPlacement,
                                               std::string &error);
    void reportState(DebugPreviewLifecycleState state,
                     const std::string &error = {});
    void failPreview(const std::string &error);

    LatestPreviewSlot &m_slot;
    DebugPreviewRendererHooks m_hooks;
    Win32PreviewWindow m_window;
};
