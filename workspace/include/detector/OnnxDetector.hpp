/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once

#include <array>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <onnxruntime_cxx_api.h>
#include <opencv2/core.hpp>

#include "CudaTensorPipeline.hpp"
#include "Detector.hpp"

class OnnxDetector final : public Detector {
public:
    explicit OnnxDetector(const std::string &modelPath,
                          float confThreshold = 0.6f,
                          float nmsThreshold = 0.0f);

    ~OnnxDetector() override;

    InferenceStatus infer(const cv::Mat &frame, Detection &detection) override;
    [[nodiscard]] PerformanceMetrics getPerformanceMetrics() const override;

private:
    struct RunTimings {
        double uploadPreprocessMs{0.0};
        double inferenceMs{0.0};
        double outputCopyMs{0.0};
    };

    void resolvePaths();
    void registerTensorRtRtxProvider();
    void initializeTensorRtRtxSession();
    void initializeTensorInfo();
    void initializeDeviceTensors();
    void runCorrectnessSelfTest();
    void warmUp(const cv::Mat &frame, size_t runs);
    void releaseRuntime() noexcept;
    void publishStaticMetrics();

    [[nodiscard]] std::vector<float> runGpuOutput(
        const cv::Mat &frame,
        RunTimings *timings = nullptr);
    [[nodiscard]] Detection postprocessRaw(const std::vector<float> &output) const;

    std::filesystem::path m_modelPath;
    std::filesystem::path m_providerLibraryPath;
    std::filesystem::path m_runtimeCachePath;
    Ort::Env m_ortEnv;
    bool m_providerRegistered{false};
    Ort::ConstEpDevice m_tensorRtDevice{};
    Ort::SyncStream m_syncStream{nullptr};
    std::unique_ptr<Ort::Session> m_session;
    Ort::AllocatorWithDefaultOptions m_nameAllocator;
    Ort::Value m_deviceInputTensor{nullptr};
    Ort::Value m_deviceOutputTensor{nullptr};
    std::unique_ptr<Ort::IoBinding> m_ioBinding;
    std::unique_ptr<CudaTensorPipeline> m_cudaPipeline;

    std::string m_inputNodeName;
    std::string m_outputNodeName;
    std::vector<int64_t> m_inputDims;
    std::vector<int64_t> m_outputDims;
    std::array<const char *, 1> m_inputNames{};
    std::array<const char *, 1> m_outputNames{};
    size_t m_inputElementCount{0};
    size_t m_outputElementCount{0};

    mutable std::mutex m_metricsMutex;
    PerformanceMetrics m_metrics;
    bool m_gpuModeSelfTestPassed{false};
};
