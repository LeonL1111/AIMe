/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once

#include <filesystem>
#include <string>

#include "GeneratedModelContract.hpp"

namespace aimer::model_contract {

inline constexpr int inputWidth = 320;
inline constexpr int inputHeight = 320;
inline constexpr int outputCandidates = 300;
inline constexpr int outputAttributes = 6;

[[nodiscard]] const std::filesystem::path &fixedModelPath();
[[nodiscard]] const std::filesystem::path &fixedRuntimeCachePath();
[[nodiscard]] std::string sha256File(const std::filesystem::path &path);
void validateFixedModelPath(const std::filesystem::path &path);
void validateFixedRuntimeCachePath(const std::filesystem::path &path);
void validateFileSha256(const std::filesystem::path &path,
                        const std::string &expectedSha256);
void validateFixedModelFile(const std::filesystem::path &path);
void validateModelFile(const std::filesystem::path &path,
                       const std::filesystem::path &expectedModelPath);
[[nodiscard]] int remapClassId(int modelClassId);
[[nodiscard]] std::string runtimeStatusJsonFields();
[[nodiscard]] std::string runtimeStatusJsonFields(const std::filesystem::path &modelPath,
                                                  const std::filesystem::path &runtimeCachePath);

} // namespace aimer::model_contract
