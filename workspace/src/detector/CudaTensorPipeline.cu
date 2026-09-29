/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "detector/CudaTensorPipeline.hpp"

#include <sstream>
#include <stdexcept>

#include <cuda_runtime.h>

namespace {
void requireCuda(const cudaError_t status, const char *operation) {
    if (status == cudaSuccess) return;
    std::ostringstream message;
    message << operation << " failed: " << cudaGetErrorString(status)
            << " (CUDA " << static_cast<int>(status) << ')';
    throw std::runtime_error(message.str());
}

__global__ void bgrToRgbNchwKernel(const unsigned char *source,
                                   float *destination,
                                   const int width,
                                   const int height) {
    const int index = blockIdx.x * blockDim.x + threadIdx.x;
    const int pixels = width * height;
    if (index >= pixels) return;

    const int sourceIndex = index * 3;
    constexpr float scale = 1.0f / 255.0f;
    destination[index] = static_cast<float>(source[sourceIndex + 2]) * scale;
    destination[pixels + index] = static_cast<float>(source[sourceIndex + 1]) * scale;
    destination[2 * pixels + index] = static_cast<float>(source[sourceIndex]) * scale;
}
} // namespace

CudaTensorPipeline::CudaTensorPipeline(const int width,
                                       const int height,
                                       const size_t outputElementCount,
                                       const cudaStream_t stream)
    : m_width(width),
      m_height(height),
      m_outputElementCount(outputElementCount),
      m_stream(stream) {
    if (m_width <= 0 || m_height <= 0 ||
        m_outputElementCount == 0 || m_stream == nullptr) {
        throw std::invalid_argument("invalid CUDA tensor pipeline configuration");
    }

    try {
        requireCuda(cudaMalloc(reinterpret_cast<void **>(&m_deviceBgr),
                               static_cast<size_t>(m_width) * m_height * 3),
                    "cudaMalloc BGR input");
        requireCuda(cudaHostAlloc(reinterpret_cast<void **>(&m_hostOutput),
                                  m_outputElementCount * sizeof(float),
                                  cudaHostAllocDefault),
                    "cudaHostAlloc EndToEnd output");
        requireCuda(cudaEventCreateWithFlags(&m_frameStart, cudaEventDefault),
                    "cudaEventCreate frame start");
        requireCuda(cudaEventCreateWithFlags(&m_preprocessDone, cudaEventDefault),
                    "cudaEventCreate preprocess done");
        requireCuda(cudaEventCreateWithFlags(&m_inferenceDone, cudaEventDefault),
                    "cudaEventCreate inference done");
        requireCuda(cudaEventCreateWithFlags(&m_copyDone, cudaEventDefault),
                    "cudaEventCreate copy done");
    } catch (...) {
        if (m_copyDone != nullptr) cudaEventDestroy(m_copyDone);
        if (m_inferenceDone != nullptr) cudaEventDestroy(m_inferenceDone);
        if (m_preprocessDone != nullptr) cudaEventDestroy(m_preprocessDone);
        if (m_frameStart != nullptr) cudaEventDestroy(m_frameStart);
        if (m_hostOutput != nullptr) cudaFreeHost(m_hostOutput);
        if (m_deviceBgr != nullptr) cudaFree(m_deviceBgr);
        throw;
    }
}

CudaTensorPipeline::~CudaTensorPipeline() {
    if (m_copyDone != nullptr) cudaEventDestroy(m_copyDone);
    if (m_inferenceDone != nullptr) cudaEventDestroy(m_inferenceDone);
    if (m_preprocessDone != nullptr) cudaEventDestroy(m_preprocessDone);
    if (m_frameStart != nullptr) cudaEventDestroy(m_frameStart);
    if (m_hostOutput != nullptr) cudaFreeHost(m_hostOutput);
    if (m_deviceBgr != nullptr) cudaFree(m_deviceBgr);
}

void CudaTensorPipeline::beginFrame() {
    requireCuda(cudaEventRecord(m_frameStart, m_stream),
                "cudaEventRecord frame start");
}

void CudaTensorPipeline::uploadAndPreprocess(const cv::Mat &bgr,
                                             float *deviceInput) {
    if (bgr.empty() || bgr.type() != CV_8UC3 ||
        bgr.cols != m_width || bgr.rows != m_height || deviceInput == nullptr) {
        throw std::runtime_error("CUDA preprocessing requires a native CV_8UC3 frame");
    }

    const size_t rowBytes = static_cast<size_t>(m_width) * 3;
    requireCuda(cudaMemcpy2DAsync(
                    m_deviceBgr, rowBytes, bgr.data, bgr.step,
                    rowBytes, static_cast<size_t>(m_height),
                    cudaMemcpyHostToDevice, m_stream),
                "cudaMemcpy2DAsync BGR input");
    constexpr int threads = 256;
    const int pixels = m_width * m_height;
    const int blocks = (pixels + threads - 1) / threads;
    bgrToRgbNchwKernel<<<blocks, threads, 0, m_stream>>>(
        m_deviceBgr, deviceInput, m_width, m_height);
    requireCuda(cudaGetLastError(), "BGR to RGB NCHW kernel launch");
    requireCuda(cudaEventRecord(m_preprocessDone, m_stream),
                "cudaEventRecord preprocess done");
}

void CudaTensorPipeline::markInferenceComplete() {
    requireCuda(cudaEventRecord(m_inferenceDone, m_stream),
                "cudaEventRecord inference done");
}

void CudaTensorPipeline::copyOutputToHost(const float *deviceOutput) {
    if (deviceOutput == nullptr) {
        throw std::runtime_error("invalid EndToEnd output copy request");
    }
    requireCuda(cudaMemcpyAsync(m_hostOutput, deviceOutput,
                                m_outputElementCount * sizeof(float),
                                cudaMemcpyDeviceToHost, m_stream),
                "cudaMemcpyAsync EndToEnd output");
    requireCuda(cudaEventRecord(m_copyDone, m_stream),
                "cudaEventRecord output copy done");
}

CudaTensorTimings CudaTensorPipeline::finishFrame(std::vector<float> &output) {
    requireCuda(cudaEventSynchronize(m_copyDone),
                "cudaEventSynchronize output copy done");
    output.assign(m_hostOutput, m_hostOutput + m_outputElementCount);

    float preprocessMs = 0.0f;
    float inferenceMs = 0.0f;
    float outputCopyMs = 0.0f;
    requireCuda(cudaEventElapsedTime(&preprocessMs, m_frameStart, m_preprocessDone),
                "cudaEventElapsedTime preprocess");
    requireCuda(cudaEventElapsedTime(&inferenceMs, m_preprocessDone, m_inferenceDone),
                "cudaEventElapsedTime inference");
    requireCuda(cudaEventElapsedTime(&outputCopyMs, m_inferenceDone, m_copyDone),
                "cudaEventElapsedTime output copy");
    return {preprocessMs, inferenceMs, outputCopyMs};
}
