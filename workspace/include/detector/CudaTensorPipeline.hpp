/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once

#include <cstddef>
#include <vector>

#include <cuda_runtime_api.h>
#include <opencv2/core.hpp>

struct CudaTensorTimings {
    double uploadPreprocessMs{0.0};
    double inferenceMs{0.0};
    double outputCopyMs{0.0};
};

class CudaTensorPipeline final {
public:
    CudaTensorPipeline(int width,
                       int height,
                       size_t outputElementCount,
                       cudaStream_t stream);
    ~CudaTensorPipeline();

    CudaTensorPipeline(const CudaTensorPipeline &) = delete;
    CudaTensorPipeline &operator=(const CudaTensorPipeline &) = delete;
    CudaTensorPipeline(CudaTensorPipeline &&) = delete;
    CudaTensorPipeline &operator=(CudaTensorPipeline &&) = delete;

    void beginFrame();
    void uploadAndPreprocess(const cv::Mat &bgr, float *deviceInput);
    void markInferenceComplete();
    void copyOutputToHost(const float *deviceOutput);
    [[nodiscard]] CudaTensorTimings finishFrame(std::vector<float> &output);

private:
    int m_width{0};
    int m_height{0};
    size_t m_outputElementCount{0};
    cudaStream_t m_stream{};
    unsigned char *m_deviceBgr{nullptr};
    float *m_hostOutput{nullptr};
    cudaEvent_t m_frameStart{};
    cudaEvent_t m_preprocessDone{};
    cudaEvent_t m_inferenceDone{};
    cudaEvent_t m_copyDone{};
};
