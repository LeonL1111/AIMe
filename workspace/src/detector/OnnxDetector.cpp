/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "detector/OnnxDetector.hpp"

#include "ModelContract.hpp"
#include "ProjectPaths.hpp"
#include "detector/EndToEndTopK300Adapter.hpp"

#include <opencv2/imgproc.hpp>
#include <onnxruntime_run_options_config_keys.h>
#include <onnxruntime_session_options_config_keys.h>
#include <Windows.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>

namespace {
constexpr char TENSORRT_RTX_REGISTRATION_NAME[] = "nv_tensorrt_rtx";
constexpr char TENSORRT_RTX_EP_NAME[] = "nv_tensorrt_rtx";
constexpr size_t SELF_TEST_WARMUP_RUNS = 8;
constexpr float SCORE_ABSOLUTE_TOLERANCE = 0.025f;
constexpr float COORDINATE_ABSOLUTE_TOLERANCE = 2.0f;
constexpr float COORDINATE_RELATIVE_TOLERANCE = 0.0025f;
constexpr float DETECTION_CONFIDENCE_TOLERANCE = 0.025f;
constexpr int DETECTION_BOX_TOLERANCE_PX = 3;
constexpr float TRACKING_DECODE_FLOOR = 0.25f;
constexpr float TRACKING_LOW_CONFIDENCE = 0.30f;

[[nodiscard]] size_t tensorElementCount(const std::vector<int64_t> &dims,
                                        const char *name) {
    size_t total = 1;
    for (const int64_t dim : dims) {
        if (dim <= 0) {
            throw std::runtime_error(std::string("dynamic or invalid ") + name +
                                     " tensor shape is unsupported");
        }
        const size_t value = static_cast<size_t>(dim);
        if (total > std::numeric_limits<size_t>::max() / value) {
            throw std::runtime_error(std::string(name) + " tensor element count overflow");
        }
        total *= value;
    }
    return total;
}

[[nodiscard]] double elapsedMs(const std::chrono::steady_clock::time_point start,
                               const std::chrono::steady_clock::time_point end) {
    return std::chrono::duration<double, std::milli>(end - start).count();
}

[[nodiscard]] std::filesystem::path environmentPath(
    const wchar_t *name,
    const std::filesystem::path &fallback) {
    const DWORD required = GetEnvironmentVariableW(name, nullptr, 0);
    if (required == 0) return fallback;
    std::wstring value(static_cast<size_t>(required), L'\0');
    const DWORD written = GetEnvironmentVariableW(name, value.data(), required);
    if (written == 0 || written >= required) return fallback;
    value.resize(written);
    return std::filesystem::path(value);
}

[[nodiscard]] std::filesystem::path utf8Path(const std::string &value) {
    if (value.empty()) return {};
    const int required = MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()),
        nullptr, 0);
    if (required <= 0) return std::filesystem::path(value);
    std::wstring wide(static_cast<size_t>(required), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                        value.data(), static_cast<int>(value.size()),
                        wide.data(), required);
    return std::filesystem::path(wide);
}

[[nodiscard]] std::pair<cv::Mat, cv::Mat> makeSelfTestImages() {
    constexpr int width = aimer::model_contract::inputWidth;
    constexpr int height = aimer::model_contract::inputHeight;
    cv::Mat imageA(height, width, CV_8UC3, cv::Scalar(17, 31, 47));
    cv::rectangle(imageA, cv::Rect(48, 56, 87, 121),
                  cv::Scalar(203, 71, 19), cv::FILLED);
    cv::circle(imageA, cv::Point(234, 106), 34,
               cv::Scalar(11, 219, 137), cv::FILLED);

    cv::Mat imageB(height, width, CV_8UC3);
    for (int y = 0; y < height; ++y) {
        auto *row = imageB.ptr<cv::Vec3b>(y);
        for (int x = 0; x < width; ++x) {
            row[x] = cv::Vec3b{
                static_cast<unsigned char>((x * 3 + y) & 0xFF),
                static_cast<unsigned char>((x + y * 5 + 53) & 0xFF),
                static_cast<unsigned char>((x * 7 + y * 11 + 101) & 0xFF)};
        }
    }
    return {std::move(imageA), std::move(imageB)};
}

[[nodiscard]] bool allFinite(const std::vector<float> &values) {
    return std::all_of(values.begin(), values.end(),
                       [](const float value) { return std::isfinite(value); });
}

[[nodiscard]] bool outputsDiffer(const std::vector<float> &left,
                                 const std::vector<float> &right) {
    if (left.size() != right.size()) return true;
    for (size_t index = 0; index < left.size(); ++index) {
        if (std::abs(left[index] - right[index]) > 1.0e-5f) return true;
    }
    return false;
}

void requireRawEquivalent(const std::vector<float> &reference,
                          const std::vector<float> &candidate,
                          const char *label) {
    if (reference.size() != candidate.size()) {
        throw std::runtime_error(std::string(label) + " raw output size mismatch");
    }
    for (int candidateIndex = 0;
         candidateIndex < aimer::model_contract::outputCandidates;
         ++candidateIndex) {
        for (int attribute = 0;
             attribute < aimer::model_contract::outputAttributes;
             ++attribute) {
            const size_t index = static_cast<size_t>(candidateIndex) *
                aimer::model_contract::outputAttributes + attribute;
            const float expected = reference[index];
            const float actual = candidate[index];
            if (!std::isfinite(actual)) {
                throw std::runtime_error(std::string(label) + " contains non-finite output");
            }
            const float tolerance = attribute < 4
                ? COORDINATE_ABSOLUTE_TOLERANCE +
                    COORDINATE_RELATIVE_TOLERANCE * std::abs(expected)
                : SCORE_ABSOLUTE_TOLERANCE;
            if (std::abs(actual - expected) > tolerance) {
                std::ostringstream message;
                message << label << " output mismatch at element " << index
                        << ": expected " << expected << ", got " << actual
                        << ", tolerance " << tolerance;
                throw std::runtime_error(message.str());
            }
        }
    }
}

void requireDetectionEquivalent(const Detector::Detection &reference,
                                const Detector::Detection &candidate,
                                const char *label) {
    if (reference.valid.size() != candidate.valid.size()) {
        throw std::runtime_error(std::string(label) + " detection count mismatch");
    }
    for (size_t position = 0; position < reference.valid.size(); ++position) {
        const int referenceIndex = reference.valid[position];
        const int candidateIndex = candidate.valid[position];
        if (referenceIndex < 0 || candidateIndex < 0 ||
            static_cast<size_t>(referenceIndex) >= reference.boxes.size() ||
            static_cast<size_t>(candidateIndex) >= candidate.boxes.size()) {
            throw std::runtime_error(std::string(label) + " invalid candidate index");
        }
        if (reference.label_id[referenceIndex] != candidate.label_id[candidateIndex]) {
            throw std::runtime_error(std::string(label) + " detection class mismatch");
        }
        const cv::Rect2f &expected = reference.boxes[referenceIndex];
        const cv::Rect2f &actual = candidate.boxes[candidateIndex];
        if (std::abs(expected.x - actual.x) > DETECTION_BOX_TOLERANCE_PX ||
            std::abs(expected.y - actual.y) > DETECTION_BOX_TOLERANCE_PX ||
            std::abs(expected.width - actual.width) > DETECTION_BOX_TOLERANCE_PX ||
            std::abs(expected.height - actual.height) > DETECTION_BOX_TOLERANCE_PX) {
            throw std::runtime_error(std::string(label) + " detection box mismatch");
        }
        if (std::abs(reference.confidences[referenceIndex] -
                     candidate.confidences[candidateIndex]) >
            DETECTION_CONFIDENCE_TOLERANCE) {
            throw std::runtime_error(std::string(label) + " detection confidence mismatch");
        }
    }
}
} // namespace

OnnxDetector::OnnxDetector(const std::string &modelPath,
                           const float confThreshold,
                           const float nmsThreshold)
    : Detector(confThreshold, nmsThreshold),
      m_modelPath(utf8Path(modelPath)),
      m_ortEnv(ORT_LOGGING_LEVEL_ERROR, "aimer-tensorrt-rtx") {
    resolvePaths();
    registerTensorRtRtxProvider();
    initializeTensorRtRtxSession();
    runCorrectnessSelfTest();
    m_gpuModeSelfTestPassed = true;
    publishStaticMetrics();
    std::cout
        << "ModelContract: model_id=" << aimer::generated_model_contract::modelId
        << " sha256=" << aimer::generated_model_contract::modelSha256
        << " adapter=" << aimer::generated_model_contract::adapter
        << " input=images:FLOAT:[1,3,320,320]"
        << " output=output0:FLOAT:[1,300,6]"
        << " class_remap=[1,0,3,2] external_nms=off legacy_8400=off"
        << std::endl;
}

OnnxDetector::~OnnxDetector() {
    releaseRuntime();
}

void OnnxDetector::resolvePaths() {
    const std::filesystem::path dependencyRoot = environmentPath(
        L"AIME_TRT_RTX_ROOT", aime::paths::runtimeRoot());
    const std::filesystem::path providerRoot = environmentPath(
        L"AIME_TRT_RTX_EP_ROOT",
        dependencyRoot / L"TensorRT-RTX-EP-ABI-v0.3.0-cu12");
    m_providerLibraryPath = environmentPath(
        L"AIME_TRT_RTX_EP_DLL",
        providerRoot / L"onnxruntime_providers_nv_tensorrt_rtx.dll");
    const std::filesystem::path environmentModel = environmentPath(
        L"AIME_TRT_RTX_MODEL", m_modelPath);
    aimer::model_contract::validateFixedModelFile(m_modelPath);
    aimer::model_contract::validateFixedModelPath(environmentModel);
    m_modelPath = aimer::model_contract::fixedModelPath();
    const std::filesystem::path environmentCache = environmentPath(
        L"AIME_TRT_RTX_CACHE", aimer::model_contract::fixedRuntimeCachePath());
    aimer::model_contract::validateFixedRuntimeCachePath(environmentCache);
    m_runtimeCachePath = aimer::model_contract::fixedRuntimeCachePath();

    if (!std::filesystem::is_regular_file(m_providerLibraryPath)) {
        throw std::runtime_error("TensorRT RTX EP library is missing: " +
                                 m_providerLibraryPath.string());
    }
    std::filesystem::create_directories(m_runtimeCachePath);
}

void OnnxDetector::registerTensorRtRtxProvider() {
    m_ortEnv.RegisterExecutionProviderLibrary(
        TENSORRT_RTX_REGISTRATION_NAME, m_providerLibraryPath.native());
    m_providerRegistered = true;
    for (const Ort::ConstEpDevice device : m_ortEnv.GetEpDevices()) {
        if (std::strcmp(device.EpName(), TENSORRT_RTX_EP_NAME) == 0) {
            m_tensorRtDevice = device;
            break;
        }
    }
    if (!m_tensorRtDevice) {
        throw std::runtime_error("registered TensorRT RTX EP exposed no usable GPU device");
    }
}

void OnnxDetector::initializeTensorRtRtxSession() {
    m_syncStream = m_tensorRtDevice.CreateSyncStream();
    const auto cudaStream = static_cast<cudaStream_t>(m_syncStream.GetHandle());
    if (cudaStream == nullptr) {
        throw std::runtime_error("TensorRT RTX EP returned an invalid CUDA stream");
    }

    Ort::SessionOptions sessionOptions;
    sessionOptions.SetExecutionMode(ExecutionMode::ORT_SEQUENTIAL);
    sessionOptions.DisableMemPattern();
    sessionOptions.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
    sessionOptions.AddConfigEntry(kOrtSessionOptionsDisableCPUEPFallback, "1");
    const std::string streamAddress = std::to_string(
        reinterpret_cast<size_t>(m_syncStream.GetHandle()));
    const std::string cachePath = m_runtimeCachePath.string();
    Ort::KeyValuePairs providerOptions;
    providerOptions.Add("device_id", "0");
    providerOptions.Add("has_user_compute_stream", "1");
    providerOptions.Add("user_compute_stream", streamAddress.c_str());
    providerOptions.Add("enable_cuda_graph", "1");
    providerOptions.Add("nv_runtime_cache_path", cachePath.c_str());
    providerOptions.Add("nv_max_workspace_size", "2147483648");
    providerOptions.Add("nv_weight_streaming_budget", "0");
    sessionOptions.AppendExecutionProvider_V2(
        m_ortEnv, std::vector<Ort::ConstEpDevice>{m_tensorRtDevice}, providerOptions);

    m_session = std::make_unique<Ort::Session>(
        m_ortEnv, m_modelPath.c_str(), sessionOptions);
    initializeTensorInfo();
    initializeDeviceTensors();
    m_cudaPipeline = std::make_unique<CudaTensorPipeline>(
        input_w, input_h, m_outputElementCount, cudaStream);
}

void OnnxDetector::initializeTensorInfo() {
    if (!m_session || m_session->GetInputCount() != 1 ||
        m_session->GetOutputCount() != 1) {
        throw std::runtime_error("ONNX model must have exactly one input and one output");
    }
    m_inputNodeName = m_session->GetInputNameAllocated(0, m_nameAllocator).get();
    m_outputNodeName = m_session->GetOutputNameAllocated(0, m_nameAllocator).get();
    if (m_inputNodeName != aimer::generated_model_contract::inputName ||
        m_outputNodeName != aimer::generated_model_contract::outputName) {
        throw std::runtime_error("TensorRT RTX model input/output names violate MODEL_CONTRACT.json");
    }

    const auto inputInfo = m_session->GetInputTypeInfo(0).GetTensorTypeAndShapeInfo();
    const auto inputType = inputInfo.GetElementType();
    const std::vector<int64_t> reportedInputDims = inputInfo.GetShape();
    if (inputType != ONNX_TENSOR_ELEMENT_DATA_TYPE_UNDEFINED &&
        inputType != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT) {
        throw std::runtime_error("TensorRT RTX model public input must be FLOAT");
    }
    const std::vector<int64_t> expectedInputDims(
        aimer::generated_model_contract::inputShape.begin(),
        aimer::generated_model_contract::inputShape.end());
    if (!reportedInputDims.empty() && reportedInputDims != expectedInputDims) {
        throw std::runtime_error("TensorRT RTX model input must be fixed at [1,3,320,320]");
    }

    const auto outputInfo = m_session->GetOutputTypeInfo(0).GetTensorTypeAndShapeInfo();
    const auto outputType = outputInfo.GetElementType();
    const std::vector<int64_t> reportedOutputDims = outputInfo.GetShape();
    if (outputType != ONNX_TENSOR_ELEMENT_DATA_TYPE_UNDEFINED &&
        outputType != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT) {
        throw std::runtime_error("TensorRT RTX model public output must be FLOAT");
    }
    const std::vector<int64_t> expectedOutputDims(
        aimer::generated_model_contract::outputShape.begin(),
        aimer::generated_model_contract::outputShape.end());
    if (!reportedOutputDims.empty() && reportedOutputDims != expectedOutputDims) {
        throw std::runtime_error("TensorRT RTX model output must be fixed at [1,300,6]");
    }

    m_inputDims = expectedInputDims;
    m_outputDims = expectedOutputDims;
    input_h = aimer::model_contract::inputHeight;
    input_w = aimer::model_contract::inputWidth;
    output_h = aimer::model_contract::outputCandidates;
    output_w = aimer::model_contract::outputAttributes;
    m_inputElementCount = tensorElementCount(m_inputDims, "input");
    m_outputElementCount = tensorElementCount(m_outputDims, "output");
    m_inputNames = {m_inputNodeName.c_str()};
    m_outputNames = {m_outputNodeName.c_str()};
}

void OnnxDetector::initializeDeviceTensors() {
    const Ort::ConstMemoryInfo memoryInfo =
        m_tensorRtDevice.GetMemoryInfo(OrtDeviceMemoryType_DEFAULT);
    if (!memoryInfo || memoryInfo.GetDeviceType() != OrtMemoryInfoDeviceType_GPU) {
        throw std::runtime_error("TensorRT RTX EP exposed no default GPU memory allocator");
    }
    Ort::UnownedAllocator allocator = m_ortEnv.GetSharedAllocator(memoryInfo);
    if (!allocator) {
        throw std::runtime_error("TensorRT RTX shared GPU allocator is unavailable");
    }
    m_deviceInputTensor = Ort::Value::CreateTensor<float>(
        allocator, m_inputDims.data(), m_inputDims.size());
    m_deviceOutputTensor = Ort::Value::CreateTensor<float>(
        allocator, m_outputDims.data(), m_outputDims.size());
    m_ioBinding = std::make_unique<Ort::IoBinding>(*m_session);
    m_ioBinding->BindInput(m_inputNodeName.c_str(), m_deviceInputTensor);
    m_ioBinding->BindOutput(m_outputNodeName.c_str(), m_deviceOutputTensor);
}

std::vector<float> OnnxDetector::runGpuOutput(const cv::Mat &frame,
                                              RunTimings *timings) {
    if (!m_session || !m_ioBinding || !m_cudaPipeline) {
        throw std::runtime_error("TensorRT RTX session is not initialized");
    }
    m_cudaPipeline->beginFrame();
    m_cudaPipeline->uploadAndPreprocess(
        frame, m_deviceInputTensor.GetTensorMutableData<float>());
    Ort::RunOptions runOptions;
    runOptions.AddConfigEntry(kOrtRunOptionsConfigDisableSynchronizeExecutionProviders, "1");
    m_session->Run(runOptions, *m_ioBinding);
    m_cudaPipeline->markInferenceComplete();
    m_cudaPipeline->copyOutputToHost(
        m_deviceOutputTensor.GetTensorMutableData<float>());
    std::vector<float> output;
    const CudaTensorTimings measured = m_cudaPipeline->finishFrame(output);
    if (timings != nullptr) {
        *timings = {measured.uploadPreprocessMs,
                    measured.inferenceMs,
                    measured.outputCopyMs};
    }
    return output;
}

Detector::Detection OnnxDetector::postprocessRaw(
    const std::vector<float> &output) const {
    const TrackingThresholds thresholds = activeTrackingThresholds();
    const auto decoded = aimer::detector::EndToEndTopK300Adapter::decode(
        output, thresholds.decode, thresholds.high, getAllowedClassMask(),
        acquisitionDiagnosticsEnabled());

    Detection detection;
    detection.highConfidenceThreshold = thresholds.high;
    detection.decodeConfidenceThreshold = thresholds.decode;
    detection.allowedClassMask = decoded.diagnostics.allowedClassMask;
    detection.preferredClassId = decoded.diagnostics.preferredClassId;
    detection.bodyClassId = decoded.diagnostics.bodyClassId;
    detection.headClassId = decoded.diagnostics.headClassId;
    detection.rawCandidateCount = decoded.diagnostics.rawCandidateCount;
    detection.preferredClassMaxRawConfidence =
        decoded.diagnostics.preferredClassMaxRawConfidence;
    detection.preferredClassAboveThresholdCount =
        decoded.diagnostics.preferredClassAboveThresholdCount;
    detection.bodyClassMaxRawConfidence =
        decoded.diagnostics.bodyClassMaxRawConfidence;
    detection.bodyClassAboveThresholdCount =
        decoded.diagnostics.bodyClassAboveThresholdCount;
    detection.headClassMaxRawConfidence =
        decoded.diagnostics.headClassMaxRawConfidence;
    detection.headClassAboveThresholdCount =
        decoded.diagnostics.headClassAboveThresholdCount;
    detection.preNmsCandidateCount = static_cast<int>(decoded.candidates.size());
    detection.postNmsCandidateCount = detection.preNmsCandidateCount;
    detection.boxes.reserve(decoded.candidates.size());
    detection.label_id.reserve(decoded.candidates.size());
    detection.confidences.reserve(decoded.candidates.size());
    detection.sourceIndices.reserve(decoded.candidates.size());
    detection.valid.reserve(decoded.candidates.size());

    for (const aimer::detector::EndToEndCandidate &candidate : decoded.candidates) {
        const float width = candidate.x2 - candidate.x1;
        const float height = candidate.y2 - candidate.y1;
        detection.boxes.emplace_back(candidate.x1, candidate.y1, width, height);
        detection.label_id.push_back(candidate.classId);
        detection.confidences.push_back(candidate.confidence);
        detection.sourceIndices.push_back(candidate.sourceIndex);
        detection.valid.push_back(static_cast<int>(detection.valid.size()));
        if (candidate.confidence >= thresholds.high) {
            ++detection.highCandidateCount;
        } else if (candidate.confidence >= thresholds.low) {
            ++detection.lowCandidateCount;
        } else if (candidate.confidence >= thresholds.shadowLow) {
            ++detection.shadowLowCandidateCount;
        }
    }
    return detection;
}

void OnnxDetector::warmUp(const cv::Mat &frame, const size_t runs) {
    for (size_t run = 0; run < runs; ++run) {
        (void)runGpuOutput(frame);
    }
}

void OnnxDetector::runCorrectnessSelfTest() {
    const auto [imageA, imageB] = makeSelfTestImages();
    const std::vector<float> outputA = runGpuOutput(imageA);
    const std::vector<float> outputARepeat = runGpuOutput(imageA);
    const std::vector<float> outputB = runGpuOutput(imageB);
    if (!allFinite(outputA) || !allFinite(outputARepeat) || !allFinite(outputB) ||
        !outputsDiffer(outputA, outputB)) {
        throw std::runtime_error("TensorRT RTX self-test produced invalid or stale output");
    }
    requireRawEquivalent(outputA, outputARepeat, "self-test repeat image A");
    requireDetectionEquivalent(postprocessRaw(outputA), postprocessRaw(outputARepeat),
                               "self-test repeat image A");
    (void)postprocessRaw(outputB);
    warmUp(imageA, SELF_TEST_WARMUP_RUNS);
}

void OnnxDetector::releaseRuntime() noexcept {
    m_cudaPipeline.reset();
    m_ioBinding.reset();
    m_deviceInputTensor = Ort::Value{nullptr};
    m_deviceOutputTensor = Ort::Value{nullptr};
    m_session.reset();
    m_syncStream = Ort::SyncStream{nullptr};
    if (m_providerRegistered) {
        try {
            m_ortEnv.UnregisterExecutionProviderLibrary(TENSORRT_RTX_REGISTRATION_NAME);
        } catch (...) {
        }
        m_providerRegistered = false;
    }
}

void OnnxDetector::publishStaticMetrics() {
    std::scoped_lock lock(m_metricsMutex);
    m_metrics.requestedGpuMode = "tensorrt-rtx";
    m_metrics.activeGpuMode = "tensorrt-rtx-end-to-end-topk-300";
    m_metrics.gpuModeSelfTestPassed = m_gpuModeSelfTestPassed;
    m_metrics.gpuModeFallbackReason.clear();
    m_metrics.ioBindingEnabled = true;
    m_metrics.cudaGraphEnabled = true;
    m_metrics.cudaGraphFallbackReason.clear();
}

Detector::InferenceStatus OnnxDetector::infer(
    const cv::Mat &frame,
    Detection &detection) {
    RunTimings timings;
    const std::vector<float> output = runGpuOutput(frame, &timings);
    const auto postStart = std::chrono::steady_clock::now();
    detection = postprocessRaw(output);
    const auto postEnd = std::chrono::steady_clock::now();

    PerformanceMetrics metrics;
    metrics.preprocessMs = timings.uploadPreprocessMs;
    metrics.ortRunMs = timings.inferenceMs;
    metrics.postprocessMs = elapsedMs(postStart, postEnd);
    metrics.h2dMs = timings.uploadPreprocessMs;
    metrics.cudaComputeMs = timings.inferenceMs;
    metrics.d2hMs = timings.outputCopyMs;
    metrics.ioBindingEnabled = true;
    metrics.cudaGraphEnabled = true;
    metrics.requestedGpuMode = "tensorrt-rtx";
    metrics.activeGpuMode = "tensorrt-rtx-end-to-end-topk-300";
    metrics.gpuModeSelfTestPassed = m_gpuModeSelfTestPassed;

    std::scoped_lock lock(m_metricsMutex);
    m_metrics = std::move(metrics);
    return InferenceStatus::Completed;
}

Detector::PerformanceMetrics OnnxDetector::getPerformanceMetrics() const {
    std::scoped_lock lock(m_metricsMutex);
    return m_metrics;
}
