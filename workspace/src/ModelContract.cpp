/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "ModelContract.hpp"
#include "ProjectPaths.hpp"
#include "RuntimeContext.hpp"
#include "WindowsPath.hpp"
#include <nlohmann/json.hpp>

#include <Windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <vector>

namespace {
class AlgorithmHandle final {
public:
    AlgorithmHandle() {
        const NTSTATUS status = BCryptOpenAlgorithmProvider(
            &m_handle, BCRYPT_SHA256_ALGORITHM, nullptr, 0);
        if (status < 0) throw std::runtime_error("BCryptOpenAlgorithmProvider(SHA-256) failed");
    }
    ~AlgorithmHandle() {
        if (m_handle != nullptr) BCryptCloseAlgorithmProvider(m_handle, 0);
    }
    [[nodiscard]] BCRYPT_ALG_HANDLE get() const noexcept { return m_handle; }

private:
    BCRYPT_ALG_HANDLE m_handle{nullptr};
};

class HashHandle final {
public:
    explicit HashHandle(const BCRYPT_ALG_HANDLE algorithm) {
        const NTSTATUS status = BCryptCreateHash(
            algorithm, &m_handle, nullptr, 0, nullptr, 0, 0);
        if (status < 0) throw std::runtime_error("BCryptCreateHash(SHA-256) failed");
    }
    ~HashHandle() {
        if (m_handle != nullptr) BCryptDestroyHash(m_handle);
    }
    [[nodiscard]] BCRYPT_HASH_HANDLE get() const noexcept { return m_handle; }

private:
    BCRYPT_HASH_HANDLE m_handle{nullptr};
};

[[nodiscard]] std::filesystem::path normalizedExistingPath(
    const std::filesystem::path &path) {
    const auto canonical = aime::runtime::checkedAbsolutePath(path);
    if (!std::filesystem::is_regular_file(std::filesystem::path(aime::runtime::detail::windowsApiPath(canonical)))) {
        throw std::runtime_error("model file is missing: " + aime::runtime::pathToUtf8(path));
    }
    return canonical;
}

[[nodiscard]] bool equalWindowsPath(const std::filesystem::path &left,
                                    const std::filesystem::path &right) {
    const std::wstring leftText = left.native();
    const std::wstring rightText = right.native();
    return CompareStringOrdinal(leftText.c_str(), static_cast<int>(leftText.size()),
                                rightText.c_str(), static_cast<int>(rightText.size()),
                                TRUE) == CSTR_EQUAL;
}

[[nodiscard]] std::filesystem::path normalizedAbsolutePath(
    const std::filesystem::path &path) {
    std::error_code error;
    const std::filesystem::path absolute = std::filesystem::absolute(path, error);
    if (error) {
        throw std::runtime_error("cannot normalize path: " + path.string());
    }
    return absolute.lexically_normal();
}

[[nodiscard]] std::string uppercase(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](const unsigned char ch) {
        return static_cast<char>(std::toupper(ch));
    });
    return value;
}
} // namespace

namespace aimer::model_contract {

const std::filesystem::path &fixedModelPath() {
    static const std::filesystem::path fixedPath =
        aime::paths::root() / std::string(generated_model_contract::modelPath);
    return fixedPath;
}

const std::filesystem::path &fixedRuntimeCachePath() {
    static const std::filesystem::path fixedPath =
        aime::paths::versionRoot() / "data" / "tensorrt-rtx" / "runtime-cache" /
        std::string(generated_model_contract::modelSha256);
    return fixedPath;
}

std::string sha256File(const std::filesystem::path &path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) throw std::runtime_error("cannot open file for SHA-256: " + path.string());

    AlgorithmHandle algorithm;
    HashHandle hash(algorithm.get());
    std::vector<unsigned char> buffer(1024 * 1024);
    while (input) {
        input.read(reinterpret_cast<char *>(buffer.data()),
                   static_cast<std::streamsize>(buffer.size()));
        const std::streamsize count = input.gcount();
        if (count <= 0) continue;
        const NTSTATUS status = BCryptHashData(
            hash.get(), buffer.data(),
            static_cast<ULONG>(count), 0);
        if (status < 0) throw std::runtime_error("BCryptHashData(SHA-256) failed");
    }
    if (!input.eof()) throw std::runtime_error("failed while reading file for SHA-256");

    std::array<unsigned char, 32> digest{};
    if (BCryptFinishHash(hash.get(), digest.data(),
                         static_cast<ULONG>(digest.size()), 0) < 0) {
        throw std::runtime_error("BCryptFinishHash(SHA-256) failed");
    }
    std::ostringstream text;
    text << std::uppercase << std::hex << std::setfill('0');
    for (const unsigned char byte : digest) text << std::setw(2) << static_cast<int>(byte);
    return text.str();
}

void validateFixedModelPath(const std::filesystem::path &path) {
    const std::filesystem::path actual = normalizedExistingPath(path);
    const std::filesystem::path expected = normalizedExistingPath(fixedModelPath());
    if (!equalWindowsPath(actual, expected)) {
        throw std::runtime_error(
            "v1.23 only accepts the fixed model path: " + expected.string());
    }
}

void validateFixedRuntimeCachePath(const std::filesystem::path &path) {
    const std::filesystem::path actual = normalizedAbsolutePath(path);
    const std::filesystem::path expected = normalizedAbsolutePath(fixedRuntimeCachePath());
    if (!equalWindowsPath(actual, expected)) {
        throw std::runtime_error(
            "v1.23 TensorRT RTX cache must use the full model SHA-256 path: " +
            expected.string());
    }
}

void validateFileSha256(const std::filesystem::path &path,
                        const std::string &expectedSha256) {
    const std::string actual = sha256File(path);
    if (actual != uppercase(expectedSha256)) {
        throw std::runtime_error(
            "model SHA-256 mismatch: expected " + uppercase(expectedSha256) +
            ", got " + actual);
    }
}

void validateFixedModelFile(const std::filesystem::path &path) {
    validateFixedModelPath(path);
    validateFileSha256(path, std::string(generated_model_contract::modelSha256));
}

void validateModelFile(const std::filesystem::path &path,
                       const std::filesystem::path &expectedModelPath) {
    const auto actual = normalizedExistingPath(path);
    const auto expected = normalizedExistingPath(expectedModelPath);
    if (!equalWindowsPath(actual, expected)) throw std::runtime_error("CORE_MODEL_CONTEXT_PATH");
    const auto actualHash = uppercase(aime::runtime::sha256File(actual));
    if (actualHash != generated_model_contract::modelSha256) throw std::runtime_error("CORE_MODEL_SHA256");
}

int remapClassId(const int modelClassId) {
    if (modelClassId < 0 ||
        modelClassId >= static_cast<int>(generated_model_contract::classRemapToAimer.size())) {
        throw std::runtime_error("model class_id must be an integer in [0,3]");
    }
    return generated_model_contract::classRemapToAimer[static_cast<size_t>(modelClassId)];
}

std::string runtimeStatusJsonFields() {
    return runtimeStatusJsonFields(fixedModelPath(), fixedRuntimeCachePath());
}

std::string runtimeStatusJsonFields(const std::filesystem::path &modelPath,
                                   const std::filesystem::path &runtimeCachePath) {
    std::ostringstream output;
    output
        << ",\"model_id\":\"" << generated_model_contract::modelId << "\""
        << ",\"model_path\":" << nlohmann::json(aime::runtime::pathToUtf8(
            aime::runtime::checkedAbsolutePath(modelPath))).dump()
        << ",\"model_sha256\":\"" << generated_model_contract::modelSha256 << "\""
        << ",\"model_adapter\":\"" << generated_model_contract::adapter << "\""
        << ",\"model_contract_sha256\":\"" << generated_model_contract::contractSha256 << "\""
        << ",\"tracking_parameters_sha256\":\""
        << generated_model_contract::trackingParametersSha256 << "\""
        << ",\"model_runtime_cache_path\":" << nlohmann::json(aime::runtime::pathToUtf8(
            aime::runtime::checkedAbsolutePath(runtimeCachePath))).dump()
        << ",\"model_input_name\":\"" << generated_model_contract::inputName << "\""
        << ",\"model_input_dtype\":\"" << generated_model_contract::inputDtype << "\""
        << ",\"model_input_shape\":[1,3,320,320]"
        << ",\"model_output_name\":\"" << generated_model_contract::outputName << "\""
        << ",\"model_output_dtype\":\"" << generated_model_contract::outputDtype << "\""
        << ",\"model_output_shape\":[1,300,6]"
        << ",\"model_output_fields\":[\"x1\",\"y1\",\"x2\",\"y2\",\"confidence\",\"class_id\"]"
        << ",\"model_class_remap\":[1,0,3,2]"
        << ",\"model_coordinate_space\":\"" << generated_model_contract::coordinateSpace << "\""
        << ",\"model_end_to_end\":" << (generated_model_contract::endToEnd ? "true" : "false")
        << ",\"model_external_nms\":" << (generated_model_contract::externalNms ? "true" : "false")
        << ",\"model_legacy_8400_decoder\":"
        << (generated_model_contract::legacy8400Decoder ? "true" : "false");
    return output.str();
}

} // namespace aimer::model_contract
