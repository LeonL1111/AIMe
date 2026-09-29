/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <optional>
#include <stop_token>

#include <opencv2/core.hpp>

#include "CoordinateTransform.hpp"
#include "ScreenCapture.hpp"

struct FramePacket {
    FramePacket() = default;
    FramePacket(const FramePacket &) = delete;
    FramePacket &operator=(const FramePacket &) = delete;
    FramePacket(FramePacket &&) noexcept = default;
    FramePacket &operator=(FramePacket &&) noexcept = default;

    cv::Mat frame;
    std::uint64_t captureSequence{0};
    std::chrono::steady_clock::time_point presentationTime{};
    std::chrono::steady_clock::time_point acquireReturnTime{};
    std::uint32_t accumulatedFrames{0};
    CaptureInfo captureInfo{};
    CoordinateTransform coordinates{};
    double captureMs{0.0};
};

[[nodiscard]] std::optional<FramePacket> makeFramePacket(
    CaptureResult &&captureResult,
    std::uint64_t &nextCaptureSequence);

class LatestFrameSlot {
public:
    enum class WaitStatus {
        Frame,
        Timeout,
        Closed,
        Stopped
    };

    struct WaitResult {
        WaitStatus status{WaitStatus::Timeout};
        std::optional<FramePacket> packet;
    };

    LatestFrameSlot() = default;
    LatestFrameSlot(const LatestFrameSlot &) = delete;
    LatestFrameSlot &operator=(const LatestFrameSlot &) = delete;

    [[nodiscard]] bool publish(FramePacket &&packet);
    [[nodiscard]] WaitResult waitAndPop(
        std::stop_token stopToken,
        std::chrono::milliseconds timeout);
    void clear();
    void close();

    [[nodiscard]] std::uint64_t overwriteCount() const;
    [[nodiscard]] std::uint64_t publishCount() const;
    [[nodiscard]] bool isClosed() const;

private:
    mutable std::mutex m_mutex;
    std::condition_variable_any m_condition;
    std::optional<FramePacket> m_packet;
    std::uint64_t m_overwriteCount{0};
    std::uint64_t m_publishCount{0};
    bool m_closed{false};
};
