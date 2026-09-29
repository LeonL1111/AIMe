/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "DebugPreviewTypes.hpp"

#include <algorithm>

std::optional<DebugPreviewSnapshot> makeDebugPreviewSnapshot(
    const bool enabled,
    const cv::Mat &frame,
    const Detector::Detection &detection,
    const AimSnapshot &aim,
    const std::vector<std::string> &classNames,
    const cv::Point2f modelCenter,
    const float initialAcquisitionRadiusPx,
    const double captureFps,
    const double inferenceFps,
    const double controlHz,
    const bool paused,
    const bool benchmarkTraceActive,
    const std::uint64_t benchmarkSessionId,
    std::atomic<std::uint64_t> *cloneCounter) {
    if (!enabled || frame.empty()) return std::nullopt;

    DebugPreviewSnapshot snapshot;
    snapshot.frame = frame.clone();
    if (cloneCounter != nullptr) {
        cloneCounter->fetch_add(1, std::memory_order_relaxed);
    }
    snapshot.sequenceId = aim.sequenceId;
    snapshot.captureSequence = aim.captureSequence;
    snapshot.aim = aim;
    if (!snapshot.aim.hasTarget) {
        snapshot.aim.selectedClassId = -1;
        snapshot.aim.selectedAimRegionClassId = -1;
        snapshot.aim.aimRegionState = AimRegionState::Searching;
    }
    snapshot.modelCenter = modelCenter;
    snapshot.initialAcquisitionRadiusPx = std::max(0.0f, initialAcquisitionRadiusPx);
    snapshot.captureFps = captureFps;
    snapshot.inferenceFps = inferenceFps;
    snapshot.controlHz = controlHz;
    snapshot.paused = paused;
    snapshot.benchmarkTraceActive = benchmarkTraceActive;
    snapshot.benchmarkSessionId = benchmarkTraceActive ? benchmarkSessionId : 0;
    snapshot.presentationTimeMs =
        std::chrono::duration<double, std::milli>(
            aim.timestamp.time_since_epoch()).count();

    const std::size_t count = std::min({
        detection.boxes.size(), detection.label_id.size(), detection.confidences.size()});
    snapshot.detections.reserve(detection.valid.size());
    int frameIndex = 0;
    for (const int validIndex : detection.valid) {
        if (validIndex < 0 || static_cast<std::size_t>(validIndex) >= count) continue;
        const std::size_t index = static_cast<std::size_t>(validIndex);
        DebugPreviewDetection item;
        item.frameIndex = ++frameIndex;
        item.classId = detection.label_id[index];
        item.className = (item.classId >= 0 &&
                          static_cast<std::size_t>(item.classId) < classNames.size())
            ? classNames[static_cast<std::size_t>(item.classId)]
            : "class#" + std::to_string(item.classId);
        item.confidence = std::clamp(detection.confidences[index], 0.0f, 1.0f);
        item.box = detection.boxes[index];
        snapshot.detections.push_back(std::move(item));
    }
    return snapshot;
}
