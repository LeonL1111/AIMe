/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "detector/EndToEndTopK300Adapter.hpp"

#include "ModelContract.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace aimer::detector {
namespace {
[[nodiscard]] constexpr std::uint32_t classMask(
    const int classId) noexcept {
    return classId >= 0 && classId <= 3
        ? (std::uint32_t{1} << static_cast<unsigned int>(classId))
        : 0U;
}

[[nodiscard]] constexpr int singleAllowedClassId(
    const std::uint32_t allowedClassMask) noexcept {
    switch (allowedClassMask) {
    case kCtBodyClassMask: return 0;
    case kCtHeadClassMask: return 1;
    case kTBodyClassMask: return 2;
    case kTHeadClassMask: return 3;
    default: return -1;
    }
}
} // namespace

EndToEndDecodeResult EndToEndTopK300Adapter::decode(
    const std::span<const float> output,
    const float decodeConfidenceThreshold,
    const float highConfidenceThreshold,
    const std::uint32_t allowedClassMask,
    const bool collectDiagnostics) {
    constexpr size_t candidateCount = model_contract::outputCandidates;
    constexpr size_t attributeCount = model_contract::outputAttributes;
    if (output.size() != candidateCount * attributeCount) {
        throw std::runtime_error("EndToEndTopK300 output must contain exactly 1800 float values");
    }
    if (!std::isfinite(decodeConfidenceThreshold) ||
        !std::isfinite(highConfidenceThreshold) ||
        decodeConfidenceThreshold < 0.0f || decodeConfidenceThreshold > 1.0f ||
        highConfidenceThreshold < decodeConfidenceThreshold ||
        highConfidenceThreshold > 1.0f) {
        throw std::runtime_error("invalid EndToEndTopK300 confidence thresholds");
    }
    if (!isSupportedAllowedClassMask(allowedClassMask)) {
        throw std::runtime_error(
            "allowed AIMe class mask must be one class or one same-family body/head pair");
    }

    EndToEndDecodeResult result;
    result.candidates.reserve(candidateCount);
    result.diagnostics.allowedClassMask = allowedClassMask;
    result.diagnostics.preferredClassId =
        singleAllowedClassId(allowedClassMask);
    const bool ctFamily = (allowedClassMask & kCtPersonClassMask) != 0U;
    result.diagnostics.bodyClassId = ctFamily ? 0 : 2;
    result.diagnostics.headClassId = ctFamily ? 1 : 3;
    result.diagnostics.rawCandidateCount = static_cast<int>(candidateCount);
    float preferredMaximum = -std::numeric_limits<float>::infinity();
    float bodyMaximum = -std::numeric_limits<float>::infinity();
    float headMaximum = -std::numeric_limits<float>::infinity();

    for (size_t index = 0; index < candidateCount; ++index) {
        const size_t offset = index * attributeCount;
        const float x1 = output[offset];
        const float y1 = output[offset + 1];
        const float x2 = output[offset + 2];
        const float y2 = output[offset + 3];
        const float confidence = output[offset + 4];
        const float rawClassId = output[offset + 5];
        if (!std::isfinite(x1) || !std::isfinite(y1) ||
            !std::isfinite(x2) || !std::isfinite(y2) ||
            !std::isfinite(confidence) || !std::isfinite(rawClassId)) {
            throw std::runtime_error("EndToEndTopK300 output contains a non-finite value");
        }
        if (confidence < 0.0f || confidence > 1.0f) {
            throw std::runtime_error("EndToEndTopK300 confidence must be in [0,1]");
        }
        const float roundedClass = std::round(rawClassId);
        if (std::abs(rawClassId - roundedClass) > 1.0e-4f) {
            throw std::runtime_error("EndToEndTopK300 class_id must be an integer");
        }
        const int classId = model_contract::remapClassId(
            static_cast<int>(roundedClass));

        if (collectDiagnostics) {
            if (classId == result.diagnostics.bodyClassId) {
                bodyMaximum = std::max(bodyMaximum, confidence);
                if (confidence >= highConfidenceThreshold) {
                    ++result.diagnostics.bodyClassAboveThresholdCount;
                }
            } else if (classId == result.diagnostics.headClassId) {
                headMaximum = std::max(headMaximum, confidence);
                if (confidence >= highConfidenceThreshold) {
                    ++result.diagnostics.headClassAboveThresholdCount;
                }
            }
            if ((allowedClassMask & classMask(classId)) != 0U) {
                preferredMaximum = std::max(preferredMaximum, confidence);
                if (confidence >= highConfidenceThreshold) {
                    ++result.diagnostics.preferredClassAboveThresholdCount;
                }
            }
        }
        if (confidence < decodeConfidenceThreshold) continue;
        if ((allowedClassMask & classMask(classId)) == 0U) continue;

        constexpr float maximumCoordinate = 1.0e6f;
        if (std::abs(x1) > maximumCoordinate || std::abs(y1) > maximumCoordinate ||
            std::abs(x2) > maximumCoordinate || std::abs(y2) > maximumCoordinate ||
            x2 <= x1 || y2 <= y1) {
            throw std::runtime_error("EndToEndTopK300 candidate has an invalid xyxy box");
        }
        result.candidates.push_back({
            x1, y1, x2, y2, confidence, classId, static_cast<int>(index)});
    }

    if (collectDiagnostics && std::isfinite(preferredMaximum)) {
        result.diagnostics.preferredClassMaxRawConfidence = preferredMaximum;
    }
    if (collectDiagnostics && std::isfinite(bodyMaximum)) {
        result.diagnostics.bodyClassMaxRawConfidence = bodyMaximum;
    }
    if (collectDiagnostics && std::isfinite(headMaximum)) {
        result.diagnostics.headClassMaxRawConfidence = headMaximum;
    }
    return result;
}

} // namespace aimer::detector
