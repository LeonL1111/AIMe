/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once

#include <atomic>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <opencv2/core.hpp>

#include "AimRuntime.hpp"
#include "detector/Detector.hpp"

enum class DebugPreviewLifecycleState : std::uint8_t {
    Disabled,
    Opening,
    WaitingFrame,
    Rendering,
    Error,
};

[[nodiscard]] constexpr std::string_view debugPreviewLifecycleStateName(
    const DebugPreviewLifecycleState state) noexcept {
    switch (state) {
        case DebugPreviewLifecycleState::Disabled: return "disabled";
        case DebugPreviewLifecycleState::Opening: return "opening";
        case DebugPreviewLifecycleState::WaitingFrame: return "waiting_frame";
        case DebugPreviewLifecycleState::Rendering: return "rendering";
        case DebugPreviewLifecycleState::Error: return "error";
    }
    return "error";
}

struct DebugPreviewRuntimeStatus {
    DebugPreviewLifecycleState state{DebugPreviewLifecycleState::Disabled};
    std::string error;
};

struct DebugPreviewSettings {
    bool enabled{false};
    bool showDetections{true};
    bool showActiveTrack{true};
    bool showRawAimVector{true};
    bool showEstimatedAimVector{true};
    bool showPredictedAimVector{true};
    bool showAcquisitionRange{true};
    bool showPerformance{true};
    bool showBenchmarkTimestamp{false};
};

struct DebugPreviewDetection {
    int frameIndex{0};
    int classId{-1};
    std::string className;
    float confidence{0.0f};
    cv::Rect2f box{};
};

// A snapshot is immutable after publication. The consumer receives ownership
// of the cv::Mat and may render on that owned image without touching inference.
struct DebugPreviewSnapshot {
    cv::Mat frame;
    std::uint64_t sequenceId{0};
    std::uint64_t captureSequence{0};
    std::vector<DebugPreviewDetection> detections;
    AimSnapshot aim{};
    cv::Point2f modelCenter{160.0f, 160.0f};
    float initialAcquisitionRadiusPx{0.0f};
    double captureFps{0.0};
    double inferenceFps{0.0};
    double controlHz{0.0};
    bool paused{false};
    bool benchmarkTraceActive{false};
    std::uint64_t benchmarkSessionId{0};
    double presentationTimeMs{0.0};
};

[[nodiscard]] std::optional<DebugPreviewSnapshot> makeDebugPreviewSnapshot(
    bool enabled,
    const cv::Mat &frame,
    const Detector::Detection &detection,
    const AimSnapshot &aim,
    const std::vector<std::string> &classNames,
    cv::Point2f modelCenter,
    float initialAcquisitionRadiusPx,
    double captureFps,
    double inferenceFps,
    double controlHz,
    bool paused,
    bool benchmarkTraceActive,
    std::uint64_t benchmarkSessionId,
    std::atomic<std::uint64_t> *cloneCounter = nullptr);
