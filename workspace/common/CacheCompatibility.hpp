/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once
#include "RuntimeContext.hpp"

namespace aime::runtime {
std::string modelSemanticsId(std::string_view modelContractJson);
std::string inferenceSourceId(const fs::path &workspaceRoot);
std::string canonicalCacheDescriptor(std::string_view descriptorJson);
std::string cacheCompatibilityId(std::string_view descriptorJson);

class CacheLease final {
public:
    static CacheLease acquire(const RuntimeContext &context, std::string_view descriptorJson,
                              bool verifiedBuildInputs, bool allowVerifiedTestSeed = false);
    ~CacheLease();
    CacheLease(const CacheLease &) = delete;
    CacheLease &operator=(const CacheLease &) = delete;
    CacheLease(CacheLease &&other) noexcept;
    CacheLease &operator=(CacheLease &&other) noexcept;
    const std::string &compatibilityId() const noexcept;
    const fs::path &rtxRoot() const noexcept;
    const fs::path &cudaJitRoot() const noexcept;
    bool canReuse() const noexcept;
    void markInitialized();
    void markFailed();
private:
    CacheLease(RuntimeContext context, std::string identity, fs::path slot,
               fs::path generation, void *handle, bool reuse);
    RuntimeContext context_;
    std::string identity_;
    fs::path slot_;
    fs::path generation_;
    fs::path rtx_;
    fs::path cuda_jit_;
    void *handle_ = nullptr;
    bool reuse_ = false;
};
}
