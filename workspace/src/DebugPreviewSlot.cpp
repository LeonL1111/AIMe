/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "DebugPreviewSlot.hpp"

bool LatestPreviewSlot::publish(DebugPreviewSnapshot &&snapshot) {
    {
        std::scoped_lock lock(m_mutex);
        if (m_closed) return false;
        if (m_snapshot.has_value()) ++m_overwriteCount;
        m_snapshot.emplace(std::move(snapshot));
        ++m_publishCount;
    }
    m_condition.notify_one();
    return true;
}

LatestPreviewSlot::WaitResult LatestPreviewSlot::waitAndPop(
    const std::stop_token stopToken, const std::chrono::milliseconds timeout) {
    std::unique_lock lock(m_mutex);
    const bool ready = m_condition.wait_for(
        lock, stopToken, timeout,
        [this] { return m_closed || m_snapshot.has_value(); });
    if (stopToken.stop_requested()) return {WaitStatus::Stopped, std::nullopt};
    if (!ready) return {WaitStatus::Timeout, std::nullopt};
    if (m_snapshot.has_value()) {
        std::optional<DebugPreviewSnapshot> result{std::move(*m_snapshot)};
        m_snapshot.reset();
        return {WaitStatus::Snapshot, std::move(result)};
    }
    return {WaitStatus::Closed, std::nullopt};
}

void LatestPreviewSlot::clear() {
    std::scoped_lock lock(m_mutex);
    m_snapshot.reset();
}

void LatestPreviewSlot::close() {
    {
        std::scoped_lock lock(m_mutex);
        if (m_closed) return;
        m_closed = true;
        m_snapshot.reset();
    }
    m_condition.notify_all();
}

std::uint64_t LatestPreviewSlot::overwriteCount() const {
    std::scoped_lock lock(m_mutex);
    return m_overwriteCount;
}

std::uint64_t LatestPreviewSlot::publishCount() const {
    std::scoped_lock lock(m_mutex);
    return m_publishCount;
}

bool LatestPreviewSlot::isClosed() const {
    std::scoped_lock lock(m_mutex);
    return m_closed;
}
