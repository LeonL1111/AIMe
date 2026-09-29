/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

class Detector {
public:
    enum class InferenceStatus {
        Completed,
        BackendRecovered
    };

    struct Detection {
        std::vector<cv::Rect2f> boxes;
        std::vector<int> label_id;
        std::vector<float> confidences;
        std::vector<int> sourceIndices;
        std::vector<int> valid;
        float decodeConfidenceThreshold{0.25f};
        float highConfidenceThreshold{0.60f};
        int highCandidateCount{0};
        int lowCandidateCount{0};
        int shadowLowCandidateCount{0};
        int candidateOverflowCount{0};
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
        int preNmsCandidateCount{0};
        int postNmsCandidateCount{0};
    };

    struct PerformanceMetrics {
        double preprocessMs{0.0};
        double ortRunMs{0.0};
        double postprocessMs{0.0};
        double h2dMs{0.0};
        double cudaComputeMs{0.0};
        double d2hMs{0.0};
        bool ioBindingEnabled{false};
        bool cudaGraphEnabled{false};
        std::string cudaGraphFallbackReason;
        std::string requestedGpuMode{"not-applicable"};
        std::string activeGpuMode{"not-applicable"};
        bool gpuModeSelfTestPassed{true};
        std::string gpuModeFallbackReason;
    };

    struct CandidateCapacityPlan {
        int highCount{0};
        int lowCount{0};
        int overflowCount{0};
    };

    struct TrackingThresholds {
        float decode{0.25f};
        float shadowLow{0.25f};
        float low{0.30f};
        float high{0.60f};
    };

    virtual ~Detector() = default;

    Detector(const Detector &) = delete;
    Detector &operator=(const Detector &) = delete;
    Detector(Detector &&) = delete;
    Detector &operator=(Detector &&) = delete;

    virtual InferenceStatus infer(const cv::Mat &image, Detection &detection) = 0;

    [[nodiscard]] static CandidateCapacityPlan planCandidateCapacity(
        int highAvailable,
        int lowAvailable,
        int capacity) noexcept;
    [[nodiscard]] static TrackingThresholds activeTrackingThresholds();

    [[nodiscard]] virtual PerformanceMetrics getPerformanceMetrics() const {
        return {};
    }

    [[nodiscard]] int getInputWidth() const noexcept { return input_w; }
    [[nodiscard]] int getInputHeight() const noexcept { return input_h; }
    [[nodiscard]] int getOutputWidth() const noexcept { return output_w; }
    [[nodiscard]] int getOutputHeight() const noexcept { return output_h; }

    [[nodiscard]] float getConfidenceThreshold() const noexcept {
        return m_conf_threshold.load(std::memory_order_acquire);
    }

    [[nodiscard]] float getNmsThreshold() const noexcept {
        return m_nms_threshold.load(std::memory_order_acquire);
    }

    void setConfidenceThreshold(const float value) noexcept {
        m_conf_threshold.store(std::clamp(value, 0.0f, 1.0f),
                               std::memory_order_release);
    }

    void setNmsThreshold(const float value) noexcept {
        m_nms_threshold.store(std::clamp(value, 0.0f, 1.0f),
                              std::memory_order_release);
    }

    void setAllowedClassMask(std::uint32_t allowedClassMask);

    void setAcquisitionDiagnosticsEnabled(const bool enabled) noexcept {
        m_acquisitionDiagnosticsEnabled.store(
            enabled, std::memory_order_release);
    }

    [[nodiscard]] bool acquisitionDiagnosticsEnabled() const noexcept {
        return m_acquisitionDiagnosticsEnabled.load(
            std::memory_order_acquire);
    }

protected:
    Detector(float confThreshold, float nmsThreshold);
    [[nodiscard]] std::uint32_t getAllowedClassMask() const noexcept {
        return m_allowedClassMask.load(std::memory_order_acquire);
    }

    int input_w{-1};
    int input_h{-1};
    int output_w{-1};
    int output_h{-1};

private:
    std::atomic<float> m_conf_threshold;
    std::atomic<float> m_nms_threshold;
    std::atomic<std::uint32_t> m_allowedClassMask{1U};
    std::atomic<bool> m_acquisitionDiagnosticsEnabled{false};
};
