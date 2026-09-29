/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "detector/Detector.hpp"

#include "TrackingConfig.hpp"
#include "detector/EndToEndTopK300Adapter.hpp"

#include <algorithm>
#include <stdexcept>

Detector::Detector(const float confThreshold, const float nmsThreshold)
    : m_conf_threshold(confThreshold),
      m_nms_threshold(nmsThreshold) {
}

Detector::CandidateCapacityPlan Detector::planCandidateCapacity(
    const int highAvailable,
    const int lowAvailable,
    const int capacity) noexcept {
    const int safeHigh = std::max(0, highAvailable);
    const int safeLow = std::max(0, lowAvailable);
    const int safeCapacity = std::max(0, capacity);
    CandidateCapacityPlan plan;
    plan.highCount = std::min(safeHigh, safeCapacity);
    plan.lowCount = std::min(safeLow, safeCapacity - plan.highCount);
    plan.overflowCount = safeHigh + safeLow - plan.highCount - plan.lowCount;
    return plan;
}

Detector::TrackingThresholds Detector::activeTrackingThresholds() {
    TrackingThresholds thresholds;
    thresholds.high = std::clamp(static_cast<float>(
        aimer::trackingConfigFloat("confidence.high")), 0.0f, 1.0f);
    thresholds.low = std::min(thresholds.high, std::clamp(static_cast<float>(
        aimer::trackingConfigFloat("confidence.low")), 0.0f, 1.0f));
    thresholds.shadowLow = std::min(thresholds.low, std::clamp(static_cast<float>(
        aimer::trackingConfigFloat("confidence.shadow_low")), 0.0f, 1.0f));
    thresholds.decode = std::min(thresholds.shadowLow, std::clamp(static_cast<float>(
        aimer::trackingConfigFloat("confidence.decode")), 0.0f, 1.0f));
    return thresholds;
}

void Detector::setAllowedClassMask(const std::uint32_t allowedClassMask) {
    if (!aimer::detector::isSupportedAllowedClassMask(allowedClassMask)) {
        throw std::invalid_argument(
            "allowed class mask must be a supported single or same-family pair");
    }
    m_allowedClassMask.store(allowedClassMask, std::memory_order_release);
}
