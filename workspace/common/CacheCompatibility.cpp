/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "CacheCompatibility.hpp"
#include "JsonSupport.hpp"
#include <windows.h>
#include <objbase.h>
#include <charconv>
#include <cstdint>
#include <exception>
#include <limits>
#include <regex>
#include <utility>

namespace aime::runtime {
namespace {
using detail::Json;
[[noreturn]] void fail(const char *code) { throw std::runtime_error(code); }
void hash(const std::string &value) {
    if (value.size() != 64 || value.find_first_not_of("0123456789abcdef") != std::string::npos
            || value == std::string(64, '0')) fail("CACHE_HASH");
}
void string(const std::string &value) {
    if (value.empty() || value.size() > 256 || value.find('\0') != std::string::npos
            || value == "unknown" || value == "unverified" || value == "null") fail("CACHE_STRING");
}
void decimal(const std::string &value) {
    std::uint64_t number;
    const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), number);
    if (error != std::errc{} || end != value.data() + value.size()) fail("CACHE_OPTION");
}
void uuid(const std::string &value) {
    static const std::regex pattern("[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}");
    if (!std::regex_match(value, pattern) || value == "00000000-0000-0000-0000-000000000000") fail("CACHE_UUID");
}
Json descriptor(std::string_view text) {
    try {
        auto value = detail::objectFromJson(text);
        detail::keysExactly(value, {"schema", "model_sha256", "model_semantics_sha256", "runtime_id",
            "inference_cache_abi", "inference_source_id", "compiler_options", "libraries", "gpu", "driver", "options"});
        if (value.at("schema") != "aime.v2.cache-descriptor.v1" || value.at("runtime_id") != "r2") fail("CACHE_SCHEMA");
        for (const auto *key : {"model_sha256", "model_semantics_sha256", "inference_source_id"})
            hash(value.at(key).get<std::string>());
        string(value.at("inference_cache_abi").get<std::string>());
        detail::keysExactly(value.at("compiler_options"), {"cxx_standard", "cuda_standard", "cuda_architectures", "cxx_flags", "cuda_flags", "toolchain_id"});
        for (const auto &[key, item] : value.at("compiler_options").items()) string(item.get<std::string>());
        hash(value.at("compiler_options").at("toolchain_id").get<std::string>());
        const auto &libraries = value.at("libraries");
        if (!libraries.is_object()) fail("CACHE_LIBRARY_ROLE");
        const std::set<std::string> allowedLibraries = {"onnxruntime", "ort_shared", "rtx_ep", "tensorrt", "cuda_runtime",
            "cublas", "cublas_lt", "nvrtc", "nvrtc_builtins", "nvjitlink", "opencv", "onnxparser", "tensorrt_plugins", "nvml"};
        for (const auto *required : {"onnxruntime", "rtx_ep", "tensorrt", "cuda_runtime", "opencv"})
            if (!libraries.contains(required)) fail("CACHE_LIBRARY_MISSING");
        for (const auto &[role, item] : libraries.items())
            if (!allowedLibraries.contains(role)) fail("CACHE_LIBRARY_ROLE");
        for (const auto &[key, item] : value.at("libraries").items()) {
            detail::keysExactly(item, {"version", "sha256"});
            string(item.at("version").get<std::string>());
            hash(item.at("sha256").get<std::string>());
        }
        const auto &gpu = value.at("gpu");
        detail::keysExactly(gpu, {"uuid", "compute_major", "compute_minor"});
        const auto gpuId = gpu.at("uuid").get<std::string>();
        if (!gpuId.starts_with("GPU-")) fail("CACHE_GPU_IDENTITY");
        uuid(gpuId.substr(4));
        if (!gpu.at("compute_major").is_number_unsigned() || !gpu.at("compute_minor").is_number_unsigned()
                || gpu.at("compute_major").get<std::uint64_t>() < 1 || gpu.at("compute_major").get<std::uint64_t>() > 99
                || gpu.at("compute_minor").get<std::uint64_t>() > 99) fail("CACHE_GPU_IDENTITY");
        detail::keysExactly(value.at("driver"), {"version", "api_version", "sha256"});
        string(value.at("driver").at("version").get<std::string>());
        hash(value.at("driver").at("sha256").get<std::string>());
        if (!value.at("driver").at("api_version").is_number_unsigned()
                || value.at("driver").at("api_version").get<std::uint64_t>() < 1
                || value.at("driver").at("api_version").get<std::uint64_t>() > (std::numeric_limits<unsigned>::max)()) fail("CACHE_DRIVER_IDENTITY");
        detail::keysExactly(value.at("options"), {"device_id", "has_user_compute_stream", "enable_cuda_graph",
            "nv_max_workspace_size", "nv_weight_streaming_budget", "execution_mode", "memory_pattern", "graph_optimization", "cpu_ep_fallback"});
        for (const auto &[key, item] : value.at("options").items()) string(item.get<std::string>());
        const auto &options = value.at("options");
        for (const auto *key : {"has_user_compute_stream", "enable_cuda_graph", "memory_pattern", "cpu_ep_fallback"})
            if (options.at(key) != "0" && options.at(key) != "1") fail("CACHE_OPTION");
        for (const auto *key : {"device_id", "nv_max_workspace_size", "nv_weight_streaming_budget"})
            decimal(options.at(key).get<std::string>());
        if (options.at("execution_mode") != "sequential" && options.at("execution_mode") != "parallel") fail("CACHE_OPTION");
        if (options.at("graph_optimization") != "disabled" && options.at("graph_optimization") != "basic"
                && options.at("graph_optimization") != "extended" && options.at("graph_optimization") != "all") fail("CACHE_OPTION");
        return value;
    } catch (const Json::exception &) { fail("CACHE_FIELD_TYPE"); }
}
struct Handle {
    HANDLE value = INVALID_HANDLE_VALUE;
    explicit Handle(HANDLE handle) : value(handle) {}
    ~Handle() { if (value != INVALID_HANDLE_VALUE) CloseHandle(value); }
    Handle(const Handle &) = delete;
    Handle &operator=(const Handle &) = delete;
};
void directory(const RuntimeContext &context, const fs::path &path) {
    requireWritablePath(context, path);
    std::error_code error;
    fs::create_directories(fs::path(detail::windowsApiPath(path)), error);
    if (error) fail("CACHE_DIRECTORY");
    checkedAbsolutePath(path);
}
void write(const RuntimeContext &context, const fs::path &path, const Json &document) {
    requireWritablePath(context, path);
    const auto bytes = document.dump();
    if (bytes.size() > 1024 * 1024) fail("CACHE_DOCUMENT_SIZE");
    GUID id;
    if (FAILED(CoCreateGuid(&id))) fail("CACHE_TEMP_ID");
    wchar_t name[40];
    if (!StringFromGUID2(id, name, 40)) fail("CACHE_TEMP_ID");
    const auto temporary = path.parent_path() / (std::wstring(name) + L".tmp");
    requireWritablePath(context, temporary);
    try {
        {
            Handle file(CreateFileW(detail::windowsApiPath(temporary).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
            if (file.value == INVALID_HANDLE_VALUE) fail("CACHE_WRITE_OPEN");
            DWORD written = 0;
            if (!WriteFile(file.value, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr)
                    || written != bytes.size() || !FlushFileBuffers(file.value)) fail("CACHE_WRITE");
        }
        requireWritablePath(context, path);
        if (!MoveFileExW(detail::windowsApiPath(temporary).c_str(), detail::windowsApiPath(path).c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) fail("CACHE_WRITE_COMMIT");
    } catch (...) {
        const auto error = std::current_exception();
        requireWritablePath(context, temporary);
        if (!DeleteFileW(detail::windowsApiPath(temporary).c_str())) {
            const auto cleanupError = GetLastError();
            if (cleanupError != ERROR_FILE_NOT_FOUND && cleanupError != ERROR_PATH_NOT_FOUND) fail("CACHE_TEMP_CLEANUP");
        }
        std::rethrow_exception(error);
    }
}
std::size_t artifacts(const RuntimeContext &context, const fs::path &root) {
    requireWritablePath(context, root);
    std::size_t count = 0;
    std::size_t visited = 0;
    for (fs::recursive_directory_iterator item(fs::path(detail::windowsApiPath(root))), end; item != end; ++item) {
        if (item.depth() > 16 || ++visited > 4096) fail("CACHE_ARTIFACT_LIMIT");
        requireWritablePath(context, detail::ordinaryWindowsPath(item->path()));
        if (item->is_regular_file()) { if (item->file_size() > 0) ++count; }
        else if (!item->is_directory()) fail("CACHE_ARTIFACT_TYPE");
    }
    return count;
}
Json state(const std::string &identity, bool initialized, const fs::path &generation, std::size_t count) {
    return {{"schema", "aime.v2.cache-status.v1"}, {"cache_compatibility_id", identity},
        {"initialized", initialized}, {"generation", pathToUtf8(generation.filename())}, {"artifact_count", count}};
}
}

std::string modelSemanticsId(std::string_view text) {
    auto input = detail::objectFromJson(text);
    detail::keysExactly(input, {"schema_version", "model_id", "adapter", "model_path", "model_sha256", "input", "output",
        "coordinate_space", "end_to_end", "external_nms", "legacy_8400_decoder", "class_remap_to_aimer"});
    try {
        if (input.at("schema_version") != 1) fail("CACHE_MODEL_SCHEMA");
        for (const auto *key : {"adapter", "coordinate_space"}) string(input.at(key).get<std::string>());
        for (const auto *key : {"end_to_end", "external_nms", "legacy_8400_decoder"})
            if (!input.at(key).is_boolean()) fail("CACHE_MODEL_SEMANTICS");
        for (const auto *key : {"input", "output"}) {
            const auto &tensor = input.at(key);
            if (std::string_view(key) == "input") detail::keysExactly(tensor, {"name", "dtype", "shape"});
            else detail::keysExactly(tensor, {"name", "dtype", "shape", "fields"});
            string(tensor.at("name").get<std::string>()); string(tensor.at("dtype").get<std::string>());
            const auto &shape = tensor.at("shape");
            if (!shape.is_array() || shape.empty() || shape.size() > 8) fail("CACHE_MODEL_SEMANTICS");
            for (const auto &size : shape)
                if (!size.is_number_unsigned() || size.get<std::uint64_t>() < 1
                        || size.get<std::uint64_t>() > 1000000) fail("CACHE_MODEL_SEMANTICS");
        }
        const auto &fields = input.at("output").at("fields");
        if (!fields.is_array() || fields.empty() || fields.size() > 64) fail("CACHE_MODEL_SEMANTICS");
        std::set<std::string> names;
        for (const auto &field : fields) {
            const auto name = field.get<std::string>(); string(name);
            if (!names.insert(name).second) fail("CACHE_MODEL_SEMANTICS");
        }
        const auto &mapping = input.at("class_remap_to_aimer");
        if (!mapping.is_array() || mapping.empty() || mapping.size() > 256) fail("CACHE_MODEL_SEMANTICS");
        for (const auto &id : mapping)
            if (!id.is_number_unsigned() || id.get<std::uint64_t>() > 255) fail("CACHE_MODEL_SEMANTICS");
    } catch (const Json::exception &) { fail("CACHE_MODEL_FIELD_TYPE"); }
    for (const auto *field : {"model_id", "model_path", "model_sha256"}) input.erase(field);
    return sha256Text(input.dump());
}

void writeRuntimeJson(const RuntimeContext &context, const fs::path &file, std::string_view document) {
    write(context, file, detail::objectFromJson(document));
}
std::string inferenceSourceId(const fs::path &workspaceRoot) {
    const auto root = checkedAbsolutePath(workspaceRoot);
    Json inputs = Json::object();
    const char *files[] = {
#define AIME_INFERENCE_SOURCE(path) path,
#include "InferenceSources.inc"
#undef AIME_INFERENCE_SOURCE
    };
    for (const auto *file : files) {
        const auto path = checkedAbsolutePath(root / file);
        if (!isWithin(path, root)) fail("CACHE_SOURCE_BOUNDARY");
        inputs[file] = sha256File(path);
    }
    return sha256Text(inputs.dump());
}
std::string canonicalCacheDescriptor(std::string_view text) { return descriptor(text).dump(); }
std::string cacheCompatibilityId(std::string_view text) { return sha256Text(canonicalCacheDescriptor(text)); }

CacheLease::CacheLease(RuntimeContext context, std::string identity, fs::path slot,
        fs::path generation, void *handle, bool reuse)
    : context_(std::move(context)), identity_(std::move(identity)), slot_(std::move(slot)),
      generation_(std::move(generation)), rtx_(generation_ / "rtx"), cuda_jit_(generation_ / "cuda-jit"),
      handle_(handle), reuse_(reuse) {}
CacheLease::~CacheLease() { if (handle_) CloseHandle(handle_); }
CacheLease::CacheLease(CacheLease &&other) noexcept
    : context_(std::move(other.context_)), identity_(std::move(other.identity_)), slot_(std::move(other.slot_)),
      generation_(std::move(other.generation_)), rtx_(std::move(other.rtx_)), cuda_jit_(std::move(other.cuda_jit_)),
      handle_(std::exchange(other.handle_, nullptr)), reuse_(other.reuse_) {}
CacheLease &CacheLease::operator=(CacheLease &&other) noexcept {
    if (this != &other) {
        if (handle_) CloseHandle(handle_);
        context_ = std::move(other.context_); identity_ = std::move(other.identity_);
        slot_ = std::move(other.slot_); generation_ = std::move(other.generation_);
        rtx_ = std::move(other.rtx_); cuda_jit_ = std::move(other.cuda_jit_);
        handle_ = std::exchange(other.handle_, nullptr); reuse_ = other.reuse_;
    }
    return *this;
}
const std::string &CacheLease::compatibilityId() const noexcept { return identity_; }
const fs::path &CacheLease::rtxRoot() const noexcept { return rtx_; }
const fs::path &CacheLease::cudaJitRoot() const noexcept { return cuda_jit_; }
bool CacheLease::canReuse() const noexcept { return reuse_; }

CacheLease CacheLease::acquire(const RuntimeContext &context, std::string_view text,
        bool verifiedBuildInputs, bool allowVerifiedTestSeed) {
    if (!verifiedBuildInputs) fail("CACHE_BUILD_INPUTS_UNKNOWN");
    if (context.mode != "dev" && context.mode != "test" && context.mode != "release") fail("CACHE_CONTEXT_MODE");
    if (allowVerifiedTestSeed && context.mode != "test") fail("CACHE_TEST_SEED_MODE");
    uuid(context.instance_id);
    const auto canonical = canonicalCacheDescriptor(text);
    const auto identity = sha256Text(canonical);
    const auto slot = checkedAbsolutePath(context.cache_root / identity);
    requireWritablePath(context, slot);
    const bool existed = fs::exists(fs::path(detail::windowsApiPath(slot)));
    if (context.mode == "test" && existed && !allowVerifiedTestSeed) fail("CACHE_TEST_NOT_FRESH");
    directory(context, slot);
    requireWritablePath(context, slot / "owner.lock");
    Handle lock(CreateFileW(detail::windowsApiPath(slot / "owner.lock").c_str(), GENERIC_READ | GENERIC_WRITE, 0,
        nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (lock.value == INVALID_HANDLE_VALUE) fail("CACHE_BUSY");
    const auto record = slot / "descriptor.json";
    Json recorded = {{"schema", "aime.v2.cache-record.v1"}, {"cache_compatibility_id", identity},
        {"descriptor", detail::objectFromJson(canonical)}};
    if (fs::exists(fs::path(detail::windowsApiPath(record)))) {
        if (detail::objectFromFile(record) != recorded) fail("CACHE_DESCRIPTOR_MISMATCH");
    } else write(context, record, recorded);
    auto generation = slot / "generations" / context.instance_id;
    bool reuse = false;
    const auto status = slot / "status.json";
    if (fs::exists(fs::path(detail::windowsApiPath(status)))) {
        const auto previous = detail::objectFromFile(status);
        detail::keysExactly(previous, {"schema", "cache_compatibility_id", "initialized", "generation", "artifact_count"});
        if (previous.at("schema") != "aime.v2.cache-status.v1" || previous.at("cache_compatibility_id") != identity
                || !previous.at("initialized").is_boolean() || !previous.at("artifact_count").is_number_unsigned()) fail("CACHE_STATUS");
        const auto oldGeneration = previous.at("generation").get<std::string>();
        uuid(oldGeneration);
        if (previous.at("initialized").get<bool>()) {
            generation = slot / "generations" / oldGeneration;
            const auto count = artifacts(context, generation / "rtx");
            artifacts(context, generation / "cuda-jit");
            if (!count || count != previous.at("artifact_count").get<std::size_t>()) fail("CACHE_ARTIFACT_CHANGED");
            reuse = true;
        }
    }
    if (!reuse && fs::exists(fs::path(detail::windowsApiPath(generation)))) fail("CACHE_INSTANCE_ALREADY_USED");
    directory(context, generation / "rtx");
    directory(context, generation / "cuda-jit");
    write(context, status, state(identity, false, generation, 0));
    CacheLease lease(context, identity, slot, generation, lock.value, reuse);
    lock.value = INVALID_HANDLE_VALUE;
    return lease;
}
void CacheLease::markInitialized() {
    if (!handle_) fail("CACHE_LEASE_CLOSED");
    const auto count = artifacts(context_, rtx_);
    artifacts(context_, cuda_jit_);
    if (!count) fail("CACHE_ARTIFACT_EMPTY");
    write(context_, slot_ / "status.json", state(identity_, true, generation_, count));
}
void CacheLease::markFailed() {
    if (!handle_) fail("CACHE_LEASE_CLOSED");
    reuse_ = false;
    write(context_, slot_ / "status.json", state(identity_, false, generation_, 0));
}
}
