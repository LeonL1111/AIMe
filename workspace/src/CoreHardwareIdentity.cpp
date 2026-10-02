/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
/* NVML header notice, Copyright 1993-2025 NVIDIA Corporation.
NVIDIA MAKES NO REPRESENTATION ABOUT THE SUITABILITY OF THIS SOURCE
CODE FOR ANY PURPOSE. IT IS PROVIDED "AS IS" WITHOUT EXPRESS OR
IMPLIED WARRANTY OF ANY KIND. NVIDIA DISCLAIMS ALL WARRANTIES WITH
REGARD TO THIS SOURCE CODE, INCLUDING ALL IMPLIED WARRANTIES OF
MERCHANTABILITY, NONINFRINGEMENT, AND FITNESS FOR A PARTICULAR PURPOSE.
IN NO EVENT SHALL NVIDIA BE LIABLE FOR ANY SPECIAL, INDIRECT, INCIDENTAL,
OR CONSEQUENTIAL DAMAGES, OR ANY DAMAGES WHATSOEVER RESULTING FROM LOSS
OF USE, DATA OR PROFITS, WHETHER IN AN ACTION OF CONTRACT, NEGLIGENCE
OR OTHER TORTIOUS ACTION, ARISING OUT OF OR IN CONNECTION WITH THE USE
OR PERFORMANCE OF THIS SOURCE CODE.

U.S. Government End Users. This source code is a "commercial item" as
that term is defined at 48 C.F.R. 2.101 (OCT 1995), consisting of
"commercial computer software" and "commercial computer software
documentation" as such terms are used in 48 C.F.R. 12.212 (SEPT 1995)
and is provided to the U.S. Government only as a commercial end item.
Consistent with 48 C.F.R.12.212 and 48 C.F.R. 227.7202-1 through
227.7202-4 (JUNE 1995), all U.S. Government End Users acquire the
source code with only those rights set forth herein.
*/
#include "CoreHardwareIdentity.hpp"
#include "JsonSupport.hpp"
#include <windows.h>
#include <psapi.h>
#include <nvml.h>
#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cwctype>
#include <regex>
#include <stdexcept>
#include <utility>

namespace aime::core {
namespace {
class Library final {
public:
    explicit Library(const wchar_t *name) : value(LoadLibraryExW(name, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {
        if (!value) throw std::runtime_error("CORE_DRIVER_LIBRARY");
    }
    ~Library() { FreeLibrary(value); }
    Library(const Library &) = delete;
    Library &operator=(const Library &) = delete;
    // Scope-bound: NVML session callbacks borrow this module.
    HMODULE value;
};
template<class Function> Function symbol(HMODULE module, const char *name) {
    const auto value = GetProcAddress(module, name);
    if (!value) throw std::runtime_error(std::string("CORE_NVML_SYMBOL:") + name);
    return reinterpret_cast<Function>(value);
}
void check(nvmlReturn_t status, const char *phase) {
    if (status != NVML_SUCCESS) throw std::runtime_error(std::string("CORE_NVML_") + phase + ":" + std::to_string(status));
}
class Session final {
public:
    explicit Session(HMODULE module) : shutdown_(symbol<decltype(&nvmlShutdown)>(module, "nvmlShutdown")) {
        check(symbol<decltype(&nvmlInit_v2)>(module, "nvmlInit_v2")(), "INIT");
    }
    ~Session() { if (shutdown_() != NVML_SUCCESS) std::fputs("CORE_NVML_SHUTDOWN_FAILED\n", stderr); }
    Session(const Session &) = delete;
    Session &operator=(const Session &) = delete;
private:
    decltype(&nvmlShutdown) shutdown_;
};
}
CoreHardwareIdentity queryCoreHardware() {
    Library nvml(L"nvml.dll");
    Library cuda(L"nvcuda.dll");
    runtime::identifyLoadedSystemModule(nvml.value);
    runtime::identifyLoadedSystemModule(cuda.value);
    Session session(nvml.value);
    nvmlDevice_t device = nullptr;
    check(symbol<decltype(&nvmlDeviceGetHandleByIndex_v2)>(nvml.value, "nvmlDeviceGetHandleByIndex_v2")(0, &device), "DEVICE");
    std::array<char, NVML_DEVICE_UUID_BUFFER_SIZE> uuid{};
    std::array<char, NVML_SYSTEM_DRIVER_VERSION_BUFFER_SIZE> driver{};
    std::array<char, NVML_SYSTEM_NVML_VERSION_BUFFER_SIZE> version{};
    int major = 0, minor = 0, api = 0;
    check(symbol<decltype(&nvmlDeviceGetUUID)>(nvml.value, "nvmlDeviceGetUUID")(device, uuid.data(), static_cast<unsigned>(uuid.size())), "UUID");
    check(symbol<decltype(&nvmlDeviceGetCudaComputeCapability)>(nvml.value, "nvmlDeviceGetCudaComputeCapability")(device, &major, &minor), "CAPABILITY");
    check(symbol<decltype(&nvmlSystemGetDriverVersion)>(nvml.value, "nvmlSystemGetDriverVersion")(driver.data(), static_cast<unsigned>(driver.size())), "DRIVER_VERSION");
    check(symbol<decltype(&nvmlSystemGetNVMLVersion)>(nvml.value, "nvmlSystemGetNVMLVersion")(version.data(), static_cast<unsigned>(version.size())), "VERSION");
    check(symbol<decltype(&nvmlSystemGetCudaDriverVersion_v2)>(nvml.value, "nvmlSystemGetCudaDriverVersion_v2")(&api), "CUDA_VERSION");
    if (!device || major < 1 || major > 99 || minor < 0 || minor > 99 || api <= 0)
        throw std::runtime_error("CORE_GPU_IDENTITY");
    if (std::find(uuid.begin(), uuid.end(), '\0') == uuid.end()
            || std::find(driver.begin(), driver.end(), '\0') == driver.end()
            || std::find(version.begin(), version.end(), '\0') == version.end()) throw std::runtime_error("CORE_GPU_IDENTITY");
    CoreHardwareIdentity result;
    result.gpu_uuid = uuid.data(); result.driver_version = driver.data(); result.nvml_version = version.data();
    if (!result.gpu_uuid.starts_with("GPU-")) throw std::runtime_error("CORE_GPU_IDENTITY");
    result.compute_major = static_cast<unsigned>(major); result.compute_minor = static_cast<unsigned>(minor);
    result.driver_api_version = static_cast<unsigned>(api);
    std::transform(result.gpu_uuid.begin(), result.gpu_uuid.end(), result.gpu_uuid.begin(),
        [](unsigned char value) { return static_cast<char>(std::tolower(value)); });
    result.gpu_uuid.replace(0, 4, "GPU-");
    static const std::regex uuidPattern("GPU-[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}");
    if (!std::regex_match(result.gpu_uuid, uuidPattern)
            || result.gpu_uuid == "GPU-00000000-0000-0000-0000-000000000000"
            || result.driver_version.empty() || result.nvml_version.empty()) throw std::runtime_error("CORE_GPU_IDENTITY");
    std::array<HMODULE, 4096> modules{};
    DWORD needed = 0;
    if (!EnumProcessModules(GetCurrentProcess(), modules.data(), static_cast<DWORD>(sizeof(modules)), &needed)
            || needed > sizeof(modules)) throw std::runtime_error("CORE_DRIVER_MODULES");
    runtime::detail::Json inputs = runtime::detail::Json::object();
    for (std::size_t index = 0; index < needed / sizeof(HMODULE); ++index) {
        std::array<wchar_t, 32768> name{};
        const auto count = GetModuleFileNameW(modules[index], name.data(), static_cast<DWORD>(name.size()));
        if (!count || count >= name.size()) throw std::runtime_error("CORE_DRIVER_MODULES");
        std::wstring base = runtime::fs::path(std::wstring(name.data(), count)).filename().native();
        std::transform(base.begin(), base.end(), base.begin(), [](wchar_t value) { return static_cast<wchar_t>(std::towlower(value)); });
        if (base != L"nvml.dll" && base != L"nvcuda.dll" && base != L"nvcuda64.dll" && base != L"nvcudart_hybrid64.dll") continue;
        auto identity = runtime::identifyLoadedSystemModule(modules[index]);
        const auto key = runtime::pathToUtf8(identity.file.filename()) + "|" + runtime::pathToUtf8(identity.file.parent_path().filename());
        if (inputs.contains(key)) throw std::runtime_error("CORE_DRIVER_MODULE_DUPLICATE");
        inputs[key] = identity.sha256;
        result.driver_modules.push_back(std::move(identity));
    }
    if (result.driver_modules.size() < 2) throw std::runtime_error("CORE_DRIVER_MODULES");
    result.driver_sha256 = runtime::sha256Text(inputs.dump());
    return result;
}
}
