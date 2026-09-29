/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "FramePipeline.hpp"

#include <utility>

std::optional<FramePacket> makeFramePacket(
    CaptureResult &&captureResult,
    std::uint64_t &nextCaptureSequence) {
    if (captureResult.status != CaptureStatus::FrameReady ||
        captureResult.frame.empty()) {
        return std::nullopt;
    }

    FramePacket packet;
    packet.frame = std::move(captureResult.frame);
    packet.captureSequence = ++nextCaptureSequence;
    packet.presentationTime = captureResult.presentationTime;
    packet.acquireReturnTime = captureResult.acquireReturnTime;
    packet.accumulatedFrames = captureResult.accumulatedFrames;
    packet.captureInfo = std::move(captureResult.info);
    packet.coordinates = CoordinateTransform(
        packet.captureInfo.regionLeft,
        packet.captureInfo.regionTop,
        packet.captureInfo.regionWidth,
        packet.captureInfo.regionHeight);
    packet.coordinates.requireNativeFrame(packet.frame);
    packet.captureMs = captureResult.captureMs;
    return packet;
}

bool LatestFrameSlot::publish(FramePacket &&packet) {
    {
        std::scoped_lock lock(m_mutex);
        if (m_closed) return false;
        if (m_packet.has_value()) ++m_overwriteCount;
        m_packet.emplace(std::move(packet));
        ++m_publishCount;
    }
    m_condition.notify_one();
    return true;
}

LatestFrameSlot::WaitResult LatestFrameSlot::waitAndPop(
    const std::stop_token stopToken,
    const std::chrono::milliseconds timeout) {
    std::unique_lock lock(m_mutex);
    const bool ready = m_condition.wait_for(
        lock, stopToken, timeout,
        [this] { return m_closed || m_packet.has_value(); });

    if (stopToken.stop_requested()) return {WaitStatus::Stopped, std::nullopt};
    if (!ready) return {WaitStatus::Timeout, std::nullopt};
    if (m_packet.has_value()) {
        std::optional<FramePacket> packet{std::move(*m_packet)};
        m_packet.reset();
        return {WaitStatus::Frame, std::move(packet)};
    }
    return {WaitStatus::Closed, std::nullopt};
}

void LatestFrameSlot::clear() {
    std::scoped_lock lock(m_mutex);
    m_packet.reset();
}

void LatestFrameSlot::close() {
    {
        std::scoped_lock lock(m_mutex);
        if (m_closed) return;
        m_closed = true;
        m_packet.reset();
    }
    m_condition.notify_all();
}

std::uint64_t LatestFrameSlot::overwriteCount() const {
    std::scoped_lock lock(m_mutex);
    return m_overwriteCount;
}

std::uint64_t LatestFrameSlot::publishCount() const {
    std::scoped_lock lock(m_mutex);
    return m_publishCount;
}

bool LatestFrameSlot::isClosed() const {
    std::scoped_lock lock(m_mutex);
    return m_closed;
}
