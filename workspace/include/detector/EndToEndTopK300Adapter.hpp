/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once

#include <cstdint>
#include <span>
#include <vector>

namespace aimer::detector {

inline constexpr std::uint32_t kCtBodyClassMask = 1U << 0U;
inline constexpr std::uint32_t kCtHeadClassMask = 1U << 1U;
inline constexpr std::uint32_t kTBodyClassMask = 1U << 2U;
inline constexpr std::uint32_t kTHeadClassMask = 1U << 3U;
inline constexpr std::uint32_t kCtPersonClassMask =
    kCtBodyClassMask | kCtHeadClassMask;
inline constexpr std::uint32_t kTPersonClassMask =
    kTBodyClassMask | kTHeadClassMask;

[[nodiscard]] constexpr bool isSupportedAllowedClassMask(
    const std::uint32_t mask) noexcept {
    return mask == kCtBodyClassMask || mask == kCtHeadClassMask ||
           mask == kTBodyClassMask || mask == kTHeadClassMask ||
           mask == kCtPersonClassMask || mask == kTPersonClassMask;
}

struct EndToEndCandidate {
    float x1{0.0f};
    float y1{0.0f};
    float x2{0.0f};
    float y2{0.0f};
    float confidence{0.0f};
    int classId{-1};
    int sourceIndex{-1};
};

struct EndToEndDiagnostics {
    std::uint32_t allowedClassMask{0};
    int preferredClassId{-1};
    int bodyClassId{-1};
    int headClassId{-1};
    int rawCandidateCount{0};
    float preferredClassMaxRawConfidence{-1.0f};
    int preferredClassAboveThresholdCount{0};
    float bodyClassMaxRawConfidence{-1.0f};
    int bodyClassAboveThresholdCount{0};
    float headClassMaxRawConfidence{-1.0f};
    int headClassAboveThresholdCount{0};
};

struct EndToEndDecodeResult {
    std::vector<EndToEndCandidate> candidates;
    EndToEndDiagnostics diagnostics;
};

class EndToEndTopK300Adapter final {
public:
    [[nodiscard]] static EndToEndDecodeResult decode(
        std::span<const float> output,
        float decodeConfidenceThreshold,
        float highConfidenceThreshold,
        std::uint32_t allowedClassMask,
        bool collectDiagnostics);
};

} // namespace aimer::detector
