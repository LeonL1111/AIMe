#include "ModelContract.hpp"
#include "detector/EndToEndTopK300Adapter.hpp"

#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
void require(const bool condition, const char *message) {
    if (!condition) throw std::runtime_error(message);
}

template <typename Function>
void requireThrows(Function &&function, const char *message) {
    try {
        function();
    } catch (const std::exception &) {
        return;
    }
    throw std::runtime_error(message);
}

std::vector<float> blankOutput() {
    std::vector<float> output(
        static_cast<size_t>(aimer::model_contract::outputCandidates) *
            aimer::model_contract::outputAttributes,
        0.0f);
    for (int index = 0; index < aimer::model_contract::outputCandidates; ++index) {
        const size_t offset = static_cast<size_t>(index) * 6;
        output[offset] = 1.0f;
        output[offset + 1] = 1.0f;
        output[offset + 2] = 2.0f;
        output[offset + 3] = 2.0f;
        output[offset + 5] = 0.0f;
    }
    return output;
}
} // namespace

int main() {
    using aimer::detector::EndToEndTopK300Adapter;
    try {
        require(aimer::model_contract::inputWidth == 320 &&
                    aimer::model_contract::inputHeight == 320,
                "fixed input size mismatch");
        require(aimer::model_contract::outputCandidates == 300 &&
                    aimer::model_contract::outputAttributes == 6,
                "fixed output shape mismatch");
        require(aimer::model_contract::remapClassId(0) == 1 &&
                    aimer::model_contract::remapClassId(1) == 0 &&
                    aimer::model_contract::remapClassId(2) == 3 &&
                    aimer::model_contract::remapClassId(3) == 2,
                "class remap mismatch");
        requireThrows([] { (void)aimer::model_contract::remapClassId(4); },
                      "invalid class must fail");

        aimer::model_contract::validateFixedModelFile(
            aimer::model_contract::fixedModelPath());
        aimer::model_contract::validateFixedRuntimeCachePath(
            aimer::model_contract::fixedRuntimeCachePath());
        require(aimer::model_contract::fixedRuntimeCachePath().filename() ==
                    aimer::generated_model_contract::modelSha256,
                "runtime cache must be isolated by the complete model SHA-256");
        requireThrows([] {
            aimer::model_contract::validateFixedModelPath(
                L"D:\\almer\\models\\tensorrt-rtx\\missing-v1.21-model.onnx");
        }, "missing model path must fail");
        requireThrows([] {
            aimer::model_contract::validateFixedRuntimeCachePath(
                L"D:\\almer-control-panel-data\\v1.21\\tensorrt-rtx\\runtime-cache\\7FFCBB6137AD9993");
        }, "short-hash runtime cache must fail");
        const std::string statusFields = aimer::model_contract::runtimeStatusJsonFields();
        for (const char *field : {
                 "\"model_id\"", "\"model_sha256\"", "\"model_adapter\"",
                 "\"model_input_shape\"", "\"model_output_shape\"",
                 "\"model_class_remap\"", "\"model_external_nms\"",
                 "\"model_legacy_8400_decoder\"", "\"tracking_parameters_sha256\""}) {
            require(statusFields.find(field) != std::string::npos,
                    "runtime status model contract field is missing");
        }

        const std::filesystem::path temporary =
            std::filesystem::temp_directory_path() / "aimer-v121-sha-test.bin";
        {
            std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
            output << "not-the-model";
        }
        requireThrows([&] {
            aimer::model_contract::validateFileSha256(
                temporary, std::string(aimer::generated_model_contract::modelSha256));
        }, "wrong model SHA must fail");
        std::error_code removeError;
        std::filesystem::remove(temporary, removeError);

        std::vector<float> output = blankOutput();
        output[0] = 10.25f;
        output[1] = 20.5f;
        output[2] = 30.75f;
        output[3] = 60.0f;
        output[4] = 0.75f;
        output[5] = 0.0f;
        output[6] = 11.0f;
        output[7] = 21.0f;
        output[8] = 31.0f;
        output[9] = 61.0f;
        output[10] = 0.70f;
        output[11] = 0.0f;
        output[16] = 0.249f;
        output[17] = 0.0f;
        output[22] = 0.250f;
        output[23] = 0.0f;
        output[28] = 0.300f;
        output[29] = 0.0f;
        output[34] = 0.600f;
        output[35] = 0.0f;
        const auto decoded = EndToEndTopK300Adapter::decode(
            output, 0.25f, 0.60f,
            aimer::detector::kCtHeadClassMask, true);
        require(decoded.candidates.size() == 5,
                "confidence threshold layering or duplicate preservation changed");
        require(decoded.candidates[0].classId == 1 &&
                    decoded.candidates[0].x1 == 10.25f,
                "TopK300 mapping or float coordinate changed");
        require(decoded.candidates[2].confidence == 0.250f &&
                    decoded.candidates[3].confidence == 0.300f &&
                    decoded.candidates[4].confidence == 0.600f,
                "decode threshold must retain the 0.25/0.30/0.60 boundaries");
        require(decoded.diagnostics.rawCandidateCount == 300 &&
                    decoded.diagnostics.preferredClassAboveThresholdCount == 3 &&
                    decoded.diagnostics.preferredClassMaxRawConfidence == 0.75f,
                "TopK300 diagnostics mismatch");

        std::vector<float> familyOutput = blankOutput();
        const auto setRow = [&](const int row,
                                const float confidence,
                                const int modelClassId) {
            const size_t offset = static_cast<size_t>(row) * 6;
            familyOutput[offset] = 10.0f + static_cast<float>(row * 20);
            familyOutput[offset + 1] = 20.0f;
            familyOutput[offset + 2] = familyOutput[offset] + 10.0f;
            familyOutput[offset + 3] = 40.0f;
            familyOutput[offset + 4] = confidence;
            familyOutput[offset + 5] = static_cast<float>(modelClassId);
        };
        setRow(0, 0.91f, 1); // model 1 -> AIMe CT body 0
        setRow(1, 0.81f, 0); // model 0 -> AIMe CT head 1
        setRow(2, 0.71f, 3); // model 3 -> AIMe T body 2
        setRow(3, 0.61f, 2); // model 2 -> AIMe T head 3

        const auto requireClasses = [&](const std::uint32_t mask,
                                        const std::vector<int> &expected) {
            const auto result = EndToEndTopK300Adapter::decode(
                familyOutput, 0.25f, 0.60f, mask, true);
            std::vector<int> actual;
            actual.reserve(result.candidates.size());
            for (const auto &candidate : result.candidates) {
                actual.push_back(candidate.classId);
            }
            require(actual == expected,
                    "allowed class mask admitted an unexpected class");
            return result;
        };

        const auto ctBody = requireClasses(
            aimer::detector::kCtBodyClassMask, {0});
        const auto ctHead = requireClasses(
            aimer::detector::kCtHeadClassMask, {1});
        const auto tBody = requireClasses(
            aimer::detector::kTBodyClassMask, {2});
        const auto tHead = requireClasses(
            aimer::detector::kTHeadClassMask, {3});
        require(ctBody.diagnostics.preferredClassId == 0 &&
                    ctHead.diagnostics.preferredClassId == 1 &&
                    tBody.diagnostics.preferredClassId == 2 &&
                    tHead.diagnostics.preferredClassId == 3,
                "single-class diagnostics compatibility changed");

        const auto ctPair = requireClasses(
            aimer::detector::kCtPersonClassMask, {0, 1});
        require(ctPair.diagnostics.allowedClassMask ==
                    aimer::detector::kCtPersonClassMask &&
                    ctPair.diagnostics.preferredClassId == -1 &&
                    ctPair.diagnostics.bodyClassId == 0 &&
                    ctPair.diagnostics.headClassId == 1 &&
                    std::abs(ctPair.diagnostics.bodyClassMaxRawConfidence -
                             0.91f) < 1.0e-6f &&
                    std::abs(ctPair.diagnostics.headClassMaxRawConfidence -
                             0.81f) < 1.0e-6f &&
                    ctPair.diagnostics.bodyClassAboveThresholdCount == 1 &&
                    ctPair.diagnostics.headClassAboveThresholdCount == 1 &&
                    std::abs(
                        ctPair.diagnostics.preferredClassMaxRawConfidence -
                        0.91f) < 1.0e-6f &&
                    ctPair.diagnostics.preferredClassAboveThresholdCount == 2,
                "CT dual-class diagnostics aggregation mismatch");

        const auto tPair = requireClasses(
            aimer::detector::kTPersonClassMask, {2, 3});
        require(tPair.diagnostics.allowedClassMask ==
                    aimer::detector::kTPersonClassMask &&
                    tPair.diagnostics.preferredClassId == -1 &&
                    tPair.diagnostics.bodyClassId == 2 &&
                    tPair.diagnostics.headClassId == 3 &&
                    std::abs(tPair.diagnostics.bodyClassMaxRawConfidence -
                             0.71f) < 1.0e-6f &&
                    std::abs(tPair.diagnostics.headClassMaxRawConfidence -
                             0.61f) < 1.0e-6f &&
                    tPair.diagnostics.bodyClassAboveThresholdCount == 1 &&
                    tPair.diagnostics.headClassAboveThresholdCount == 1 &&
                    tPair.diagnostics.preferredClassAboveThresholdCount == 2,
                "T dual-class diagnostics aggregation mismatch");

        for (const std::uint32_t invalidMask : {
                 0U, 0x5U, 0x6U, 0x9U, 0xFU, 0x10U}) {
            require(!aimer::detector::isSupportedAllowedClassMask(invalidMask),
                    "invalid test mask unexpectedly became supported");
            requireThrows([&] {
                (void)EndToEndTopK300Adapter::decode(
                    familyOutput, 0.25f, 0.60f, invalidMask, true);
            }, "invalid or empty allowed class mask must fail");
        }

        for (const float invalid : {
                 std::numeric_limits<float>::quiet_NaN(),
                 std::numeric_limits<float>::infinity(),
                 -std::numeric_limits<float>::infinity(), -0.01f, 1.01f}) {
            std::vector<float> invalidOutput = blankOutput();
            invalidOutput[4] = invalid;
            requireThrows([&] {
                (void)EndToEndTopK300Adapter::decode(
                    invalidOutput, 0.25f, 0.60f,
                    aimer::detector::kCtHeadClassMask, false);
            }, "invalid confidence must fail");
        }
        std::vector<float> invalidClass = blankOutput();
        invalidClass[4] = 0.75f;
        invalidClass[5] = 1.5f;
        requireThrows([&] {
            (void)EndToEndTopK300Adapter::decode(
                invalidClass, 0.25f, 0.60f,
                aimer::detector::kCtHeadClassMask, false);
        }, "fractional class must fail");
        invalidClass[5] = 4.0f;
        requireThrows([&] {
            (void)EndToEndTopK300Adapter::decode(
                invalidClass, 0.25f, 0.60f,
                aimer::detector::kCtHeadClassMask, false);
        }, "out-of-range class must fail");
        std::vector<float> nonFiniteCoordinate = blankOutput();
        nonFiniteCoordinate[0] = std::numeric_limits<float>::quiet_NaN();
        requireThrows([&] {
            (void)EndToEndTopK300Adapter::decode(
                nonFiniteCoordinate, 0.25f, 0.60f,
                aimer::detector::kCtHeadClassMask, false);
        }, "non-finite coordinate must fail");
        std::vector<float> invalidBox = blankOutput();
        invalidBox[4] = 0.75f;
        invalidBox[2] = invalidBox[0];
        requireThrows([&] {
            (void)EndToEndTopK300Adapter::decode(
                invalidBox, 0.25f, 0.60f,
                aimer::detector::kCtHeadClassMask, false);
        }, "degenerate box must fail");
        std::vector<float> oversizedBox = blankOutput();
        oversizedBox[4] = 0.75f;
        oversizedBox[0] = 1.0e6f + 1.0f;
        requireThrows([&] {
            (void)EndToEndTopK300Adapter::decode(
                oversizedBox, 0.25f, 0.60f,
                aimer::detector::kCtHeadClassMask, false);
        }, "out-of-contract coordinate must fail");

        std::cout << "ModelContractTests passed\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
