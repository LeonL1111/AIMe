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

#include "DebugPreviewTypes.hpp"

class LatestPreviewSlot {
public:
    enum class WaitStatus { Snapshot, Timeout, Closed, Stopped };

    struct WaitResult {
        WaitStatus status{WaitStatus::Timeout};
        std::optional<DebugPreviewSnapshot> snapshot;
    };

    LatestPreviewSlot() = default;
    LatestPreviewSlot(const LatestPreviewSlot &) = delete;
    LatestPreviewSlot &operator=(const LatestPreviewSlot &) = delete;

    [[nodiscard]] bool publish(DebugPreviewSnapshot &&snapshot);
    [[nodiscard]] WaitResult waitAndPop(
        std::stop_token stopToken, std::chrono::milliseconds timeout);
    void clear();
    void close();

    [[nodiscard]] std::uint64_t overwriteCount() const;
    [[nodiscard]] std::uint64_t publishCount() const;
    [[nodiscard]] bool isClosed() const;

private:
    mutable std::mutex m_mutex;
    std::condition_variable_any m_condition;
    std::optional<DebugPreviewSnapshot> m_snapshot;
    std::uint64_t m_overwriteCount{0};
    std::uint64_t m_publishCount{0};
    bool m_closed{false};
};
