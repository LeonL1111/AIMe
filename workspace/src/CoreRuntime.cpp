/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "CoreRuntime.hpp"
#include "CoreHardwareIdentity.hpp"
#include "GeneratedInferenceInputs.hpp"
#include "JsonSupport.hpp"
#include "ModelContract.hpp"
#include <windows.h>
#include <cuda_runtime_api.h>
#include <array>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

namespace aime::core {
namespace {
using runtime::detail::Json;
[[noreturn]] void fail(const char *code) { throw std::runtime_error(code); }
struct ModuleCloser { void operator()(void *value) const noexcept { FreeLibrary(static_cast<HMODULE>(value)); } };
struct DirectoryCloser { void operator()(void *value) const noexcept { RemoveDllDirectory(value); } };
using Module = std::unique_ptr<void, ModuleCloser>;
using Directory = std::unique_ptr<void, DirectoryCloser>;
std::string version(const runtime::fs::path &file, const std::string &hash) {
    DWORD ignored = 0;
    const auto name = runtime::detail::windowsApiPath(file);
    const auto size = GetFileVersionInfoSizeW(name.c_str(), &ignored);
    if (!size) return "sha256:" + hash;
    if (size > 1024 * 1024) fail("CORE_DLL_VERSION_SIZE");
    std::vector<unsigned char> bytes(size);
    if (!GetFileVersionInfoW(name.c_str(), 0, size, bytes.data())) fail("CORE_DLL_VERSION");
    VS_FIXEDFILEINFO *info = nullptr;
    UINT length = 0;
    if (!VerQueryValueW(bytes.data(), L"\\", reinterpret_cast<void **>(&info), &length)
            || !info || length < sizeof(*info) || info->dwSignature != 0xfeef04bd) fail("CORE_DLL_VERSION");
    return std::to_string(HIWORD(info->dwFileVersionMS)) + "." + std::to_string(LOWORD(info->dwFileVersionMS))
        + "." + std::to_string(HIWORD(info->dwFileVersionLS)) + "." + std::to_string(LOWORD(info->dwFileVersionLS));
}
void environment(const wchar_t *name, const runtime::fs::path &path) {
    if (!SetEnvironmentVariableW(name, path.c_str())) fail("CORE_ENVIRONMENT");
}
void rejectChangedCudaMode() {
    for (const auto *name : {L"CUDA_CACHE_DISABLE", L"CUDA_FORCE_PTX_JIT", L"CUDA_DISABLE_PTX_JIT"}) {
        const auto size = GetEnvironmentVariableW(name, nullptr, 0);
        if (!size) continue;
        if (size > 32) fail("CORE_CUDA_ENVIRONMENT");
        std::array<wchar_t, 32> value{};
        if (!GetEnvironmentVariableW(name, value.data(), static_cast<DWORD>(value.size()))
                || std::wstring_view(value.data()) != L"0") fail("CORE_CUDA_ENVIRONMENT");
    }
}
std::string cudaUuid(const cudaUUID_t &uuid) {
    constexpr char hex[] = "0123456789abcdef";
    std::string result = "GPU-";
    for (int index = 0; index < 16; ++index) {
        if (index == 4 || index == 6 || index == 8 || index == 10) result += '-';
        const auto value = static_cast<unsigned char>(uuid.bytes[index]);
        result += hex[value >> 4]; result += hex[value & 15];
    }
    return result;
}
}
struct CoreRuntime::State {
    runtime::RuntimeContext context;
    std::vector<Module> modules;
    std::vector<Directory> directories;
    std::optional<runtime::CacheLease> cache = std::nullopt;
    std::string descriptor;
    explicit State(runtime::RuntimeContext value) : context(std::move(value)) {}
};
CoreRuntime::CoreRuntime(runtime::RuntimeContext context) : state_(std::make_unique<State>(std::move(context))) {
    const auto &ctx = state_->context;
    aimer::model_contract::validateModelFile(ctx.model_file, ctx.model_file);
    const auto expectedModel = runtime::detail::objectFromJson(adopted::modelContract);
    const auto actualModel = runtime::detail::objectFromFile(ctx.contracts_dir / "MODEL_CONTRACT.json");
    if (runtime::modelSemanticsId(actualModel.dump()) != runtime::modelSemanticsId(expectedModel.dump())) fail("CORE_MODEL_SEMANTICS");
    rejectChangedCudaMode();
    const auto hardware = queryCoreHardware();
    const auto adoptedLibraries = runtime::detail::objectFromJson(adopted::libraries);
    Json libraries = Json::object();
    for (const auto &[role, record] : adoptedLibraries.items()) {
        const auto path = runtime::checkedAbsolutePath(ctx.runtime_root / runtime::pathFromUtf8(record.at("path").get<std::string>()));
        if (!runtime::isWithin(path, ctx.runtime_root)) fail("CORE_DLL_BOUNDARY");
        const auto digest = runtime::sha256File(path, 2ULL * 1024 * 1024 * 1024);
        if (digest != record.at("sha256").get<std::string>()) fail("CORE_DLL_SHA256");
        libraries[role] = {{"version", version(path, digest)}, {"sha256", digest}};
    }
    for (const auto &module : hardware.driver_modules) {
        if (module.file.filename() == L"nvml.dll" && (!libraries.contains("nvml")
                || (module.file.parent_path().filename() != L"System32" && module.file.parent_path().filename() != L"system32")))
            libraries["nvml"] = {{"version", hardware.nvml_version}, {"sha256", module.sha256}};
    }
    if (!libraries.contains("nvml")) fail("CORE_NVML_IDENTITY");
    Json descriptor = {{"schema", "aime.v2.cache-descriptor.v1"}, {"runtime_id", "r2"},
        {"model_sha256", runtime::sha256File(ctx.model_file)}, {"model_semantics_sha256", runtime::modelSemanticsId(expectedModel.dump())},
        {"inference_cache_abi", "aime.inference-cache.1"}, {"inference_source_id", adopted::inferenceSourceId},
        {"compiler_options", runtime::detail::objectFromJson(adopted::compilerOptions)}, {"libraries", libraries},
        {"gpu", {{"uuid", hardware.gpu_uuid}, {"compute_major", hardware.compute_major}, {"compute_minor", hardware.compute_minor}}},
        {"driver", {{"version", hardware.driver_version}, {"api_version", hardware.driver_api_version}, {"sha256", hardware.driver_sha256}}},
        {"options", {{"device_id", "0"}, {"has_user_compute_stream", "1"}, {"enable_cuda_graph", "1"},
            {"nv_max_workspace_size", "2147483648"}, {"nv_weight_streaming_budget", "0"}, {"execution_mode", "sequential"},
            {"memory_pattern", "0"}, {"graph_optimization", "all"}, {"cpu_ep_fallback", "0"}}}};
    state_->descriptor = runtime::canonicalCacheDescriptor(descriptor.dump());
    state_->cache.emplace(runtime::CacheLease::acquire(ctx, state_->descriptor, true));
    environment(L"CUDA_CACHE_PATH", state_->cache->cudaJitRoot());
    environment(L"TEMP", ctx.temp_root); environment(L"TMP", ctx.temp_root);
    runtime::requireWritablePath(ctx, ctx.temp_root);
    std::error_code error;
    runtime::fs::create_directories(runtime::fs::path(runtime::detail::windowsApiPath(ctx.temp_root)), error);
    if (error) fail("CORE_TEMP_DIRECTORY");
    if (!SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32 | LOAD_LIBRARY_SEARCH_USER_DIRS)) fail("CORE_DLL_SEARCH");
    for (const auto *relative : {L"onnxruntime-win-x64-1.25.1/lib", L"TensorRT-RTX-EP-ABI-v0.3.0-cu12", L"CUDA 12.9/bin", L"opencv/bin"}) {
        const auto directory = runtime::checkedAbsolutePath(ctx.runtime_root / relative);
        if (!runtime::isWithin(directory, ctx.runtime_root)) fail("CORE_DLL_BOUNDARY");
        Directory cookie(AddDllDirectory(directory.c_str()));
        if (!cookie) fail("CORE_DLL_SEARCH");
        state_->directories.push_back(std::move(cookie));
    }
    for (const auto *role : {"cuda_runtime", "opencv", "ort_shared", "tensorrt", "onnxparser", "tensorrt_plugins", "onnxruntime", "rtx_ep"}) {
        const auto path = runtime::checkedAbsolutePath(ctx.runtime_root / runtime::pathFromUtf8(adoptedLibraries.at(role).at("path").get<std::string>()));
        Module module(LoadLibraryExW(path.c_str(), nullptr,
            LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32 | LOAD_LIBRARY_SEARCH_USER_DIRS));
        if (!module) fail("CORE_DLL_LOAD");
        std::array<wchar_t, 32768> loaded{};
        const auto count = GetModuleFileNameW(static_cast<HMODULE>(module.get()), loaded.data(), static_cast<DWORD>(loaded.size()));
        if (!count || count >= loaded.size()) fail("CORE_DLL_ORIGIN");
        const auto origin = runtime::checkedAbsolutePath(runtime::detail::ordinaryWindowsPath(runtime::fs::path(std::wstring(loaded.data(), count))));
        if (!runtime::isWithin(origin, path) || !runtime::isWithin(path, origin)) fail("CORE_DLL_ORIGIN");
        state_->modules.push_back(std::move(module));
    }
    cudaDeviceProp properties = {};
    int driverApi = 0;
    if (cudaGetDeviceProperties(&properties, 0) != cudaSuccess || cudaDriverGetVersion(&driverApi) != cudaSuccess)
        fail("CORE_CUDA_DEVICE");
    if (cudaUuid(properties.uuid) != hardware.gpu_uuid || properties.major != hardware.compute_major
            || properties.minor != hardware.compute_minor || driverApi != hardware.driver_api_version) fail("CORE_GPU_SELECTION_MISMATCH");
}
CoreRuntime::~CoreRuntime() = default;
const runtime::RuntimeContext &CoreRuntime::context() const noexcept { return state_->context; }
const std::string &CoreRuntime::descriptorJson() const noexcept { return state_->descriptor; }
runtime::CacheLease CoreRuntime::takeCacheLease() {
    if (!state_->cache) fail("CORE_CACHE_ALREADY_TAKEN");
    auto result = std::move(*state_->cache); state_->cache.reset(); return result;
}
}
