/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "CacheCompatibility.hpp"
#include "JsonSupport.hpp"
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace rt = aime::runtime;
namespace fs = std::filesystem;
using Json = aime::runtime::detail::Json;
void require(bool value, const char *message) { if (!value) throw std::runtime_error(message); }
template<class F> void rejects(F operation, const char *code) {
    try { operation(); }
    catch (const std::runtime_error &error) {
        require(std::string_view(error.what()).starts_with(code), "Unexpected cache rejection");
        return;
    }
    throw std::runtime_error("Invalid cache operation accepted");
}
Json descriptor() {
    Json libraries = Json::object();
    for (const auto *role : {"onnxruntime", "rtx_ep", "tensorrt", "cuda_runtime", "cublas", "cublas_lt",
            "nvrtc", "nvrtc_builtins", "nvjitlink", "opencv"})
        libraries[role] = {{"version", "synthetic-1"}, {"sha256", rt::sha256Text(role)}};
    return {{"schema", "aime.v2.cache-descriptor.v1"}, {"runtime_id", "r2"},
        {"model_sha256", rt::sha256Text("synthetic-model")}, {"model_semantics_sha256", rt::sha256Text("synthetic-tensors")},
        {"inference_cache_abi", "aime.inference-cache.1"}, {"inference_source_id", rt::sha256Text("inference sources")},
        {"compiler_options", {{"cxx_standard", "20"}, {"cuda_standard", "17"}, {"cuda_architectures", "89"},
            {"cxx_flags", "/O2 /Ob2 /DNDEBUG"}, {"cuda_flags", "-O2 -Ob2"}, {"toolchain_id", rt::sha256Text("compiler")}}},
        {"libraries", libraries}, {"gpu", {{"uuid", "GPU-62d90bb6-a242-42c9-b7c5-5e3537397c8e"}, {"compute_major", 8}, {"compute_minor", 9}}},
        {"driver", {{"version", "synthetic-driver"}, {"api_version", 12090}, {"sha256", rt::sha256Text("driver")}}},
        {"options", {{"device_id", "0"}, {"has_user_compute_stream", "1"}, {"enable_cuda_graph", "1"},
            {"nv_max_workspace_size", "2147483648"}, {"nv_weight_streaming_budget", "0"},
            {"execution_mode", "sequential"}, {"memory_pattern", "0"}, {"graph_optimization", "all"}, {"cpu_ep_fallback", "0"}}}};
}
rt::RuntimeContext context(const Json &row) {
    rt::LoadOptions options;
    options.consumer_file = rt::pathFromUtf8(row.at("consumer_file").get<std::string>());
    options.developer_root = rt::pathFromUtf8(row.at("developer_root").get<std::string>());
    options.local_app_data_override = rt::pathFromUtf8(row.at("local_app_data_override").get<std::string>());
    return rt::loadRuntimeContext(rt::pathFromUtf8(row.at("file").get<std::string>()), options);
}
void artifact(const rt::RuntimeContext &context, const fs::path &root) {
    const auto file = root / "synthetic-engine.bin";
    rt::requireWritablePath(context, file);
    std::ofstream stream(fs::path(rt::detail::windowsApiPath(file)), std::ios::binary);
    stream << "CPU-only synthetic cache bytes";
    require(static_cast<bool>(stream), "Cache fixture write failed");
}
void sourceFixture(const rt::RuntimeContext &context, const fs::path &file, const std::string &bytes) {
    rt::requireWritablePath(context, file);
    fs::create_directories(fs::path(rt::detail::windowsApiPath(file.parent_path())));
    rt::checkedAbsolutePath(file.parent_path());
    std::ofstream output(fs::path(rt::detail::windowsApiPath(file)), std::ios::binary);
    output << bytes;
    require(static_cast<bool>(output), "Source fixture write failed");
}
int main() {
    try {
        const auto casesFile = rt::pathFromUtf8(AIME_CONTEXT_FIXTURE_ROOT) / "cases.json";
        const auto cases = Json::parse(std::ifstream(casesFile));
        auto dev = context(cases.at(0));
        const auto input = descriptor();
        const auto id = rt::cacheCompatibilityId(input.dump());
        auto minimalRuntime = input;
        for (const auto *optional : {"cublas", "cublas_lt", "nvrtc", "nvrtc_builtins", "nvjitlink"})
            minimalRuntime["libraries"].erase(optional);
        require(rt::cacheCompatibilityId(minimalRuntime.dump()) != id, "Actual library set failed to affect cache identity");
        minimalRuntime["libraries"]["onnxparser"] = {{"version", "synthetic-1"}, {"sha256", rt::sha256Text("parser")}};
        require(rt::cacheCompatibilityId(minimalRuntime.dump()) != id, "Parser library failed identity");
        auto badLibrary = minimalRuntime; badLibrary["libraries"].erase("rtx_ep");
        rejects([&] { rt::cacheCompatibilityId(badLibrary.dump()); }, "CACHE_LIBRARY_MISSING");
        badLibrary = minimalRuntime; badLibrary["libraries"]["worker"] = badLibrary["libraries"]["onnxparser"];
        rejects([&] { rt::cacheCompatibilityId(badLibrary.dump()); }, "CACHE_LIBRARY_ROLE");
        auto duplicate = input.dump(); duplicate.insert(1, "\"runtime_id\":\"r2\",");
        rejects([&] { rt::cacheCompatibilityId(duplicate); }, "DATA_JSON_DUPLICATE_KEY");
        rejects([&] { rt::cacheCompatibilityId(std::string(1024 * 1024 + 1, ' ')); }, "DATA_JSON_SIZE");
        rejects([&] { rt::cacheCompatibilityId("{\"value\":1e999}"); }, "DATA_JSON_INVALID");
        std::string deep = "{\"value\":" + std::string(34, '[') + "0" + std::string(34, ']') + "}";
        rejects([&] { rt::cacheCompatibilityId(deep); }, "DATA_JSON_DEPTH");
        for (const auto *key : {"model_sha256", "model_semantics_sha256", "inference_source_id", "inference_cache_abi"}) {
            auto changed = input;
            changed[key] = std::string_view(key) == "inference_cache_abi" ? "aime.inference-cache.2" : rt::sha256Text(key);
            require(rt::cacheCompatibilityId(changed.dump()) != id, "Inference identity failed to invalidate cache");
        }
        auto changed = input;
        changed["driver"]["sha256"] = rt::sha256Text("new-driver");
        require(rt::cacheCompatibilityId(changed.dump()) != id, "Driver identity unchanged");
        changed = input; changed["driver"]["version"] = "synthetic-driver-2";
        require(rt::cacheCompatibilityId(changed.dump()) != id, "Driver version unchanged");
        changed = input; changed["driver"]["api_version"] = 13000;
        require(rt::cacheCompatibilityId(changed.dump()) != id, "Driver API version unchanged");
        changed = input; changed["gpu"]["compute_major"] = 9;
        require(rt::cacheCompatibilityId(changed.dump()) != id, "GPU capability unchanged");
        changed = input; changed["options"]["enable_cuda_graph"] = "0";
        require(rt::cacheCompatibilityId(changed.dump()) != id, "Inference option unchanged");
        changed = input; changed["gpu"]["compute_major"] = 4294967304ULL;
        rejects([&] { rt::cacheCompatibilityId(changed.dump()); }, "CACHE_GPU_IDENTITY");
        changed = input; changed["build_id"] = dev.build_id;
        rejects([&] { rt::cacheCompatibilityId(changed.dump()); }, "DATA_FIELDS");
        rejects([&] { rt::CacheLease::acquire(dev, input.dump(), false); }, "CACHE_BUILD_INPUTS_UNKNOWN");
        changed = input; changed["libraries"]["onnxruntime"]["version"] = "unknown";
        rejects([&] { rt::cacheCompatibilityId(changed.dump()); }, "CACHE_STRING");
        changed = input; changed["options"]["enable_cuda_graph"] = "true";
        rejects([&] { rt::cacheCompatibilityId(changed.dump()); }, "CACHE_OPTION");
        {
            auto lease = rt::CacheLease::acquire(dev, input.dump(), true);
            require(!lease.canReuse(), "New cache marked reusable");
            rejects([&] { rt::CacheLease::acquire(dev, input.dump(), true); }, "CACHE_BUSY");
            rejects([&] { lease.markInitialized(); }, "CACHE_ARTIFACT_EMPTY");
            artifact(dev, lease.rtxRoot());
            lease.markInitialized();
        }
        auto other = dev;
        other.instance_id = "4d6ec662-2e4e-40e4-8daf-0e33c317ac8d";
        other.state_root = other.data_root / "state/instances" / other.instance_id;
        other.credentials_file = other.state_root / "credentials.json";
        other.temp_root = other.data_root / "temp" / other.instance_id;
        other.build_id = rt::sha256Text("GUI/tracking/worker changed");
        other.components["desktop"].component_id = rt::sha256Text("new desktop");
        {
            auto lease = rt::CacheLease::acquire(other, input.dump(), true);
            require(lease.canReuse() && lease.compatibilityId() == id, "Compatible dev build failed reuse");
            require(other.data_root == dev.data_root && other.state_root != dev.state_root
                && other.credentials_file != dev.credentials_file, "Instance state/credentials reused");
            lease.markFailed();
        }
        other.instance_id = "8e760cf6-fdf2-4237-b34d-fd69849af5a8";
        other.state_root = other.data_root / "state/instances" / other.instance_id;
        other.credentials_file = other.state_root / "credentials.json";
        other.temp_root = other.data_root / "temp" / other.instance_id;
        {
            auto lease = rt::CacheLease::acquire(other, input.dump(), true);
            require(!lease.canReuse(), "Failed initialization reused");
            require(lease.rtxRoot().parent_path().filename() == rt::pathFromUtf8(other.instance_id), "Failure did not select fresh generation");
        }
        const auto test = context(cases.at(1));
        { auto lease = rt::CacheLease::acquire(test, input.dump(), true); require(!lease.canReuse(), "Test reused dev cache"); }
        rejects([&] { rt::CacheLease::acquire(test, input.dump(), true); }, "CACHE_TEST_NOT_FRESH");
        const auto release = context(cases.at(3));
        { auto lease = rt::CacheLease::acquire(release, input.dump(), true); require(!lease.canReuse(), "Release reused dev/test cache"); }
        auto secondRelease = release;
        secondRelease.build_id = rt::sha256Text("second synthetic release build");
        secondRelease.release_id = "v2.0-b" + secondRelease.build_id.substr(0, 16);
        secondRelease.data_root = release.data_root.parent_path() / secondRelease.release_id;
        secondRelease.cache_root = secondRelease.data_root / "cache/r2" / rt::sha256Text("synthetic-model");
        secondRelease.state_root = secondRelease.data_root / "state/instances" / secondRelease.instance_id;
        secondRelease.credentials_file = secondRelease.state_root / "credentials.json";
        secondRelease.temp_root = secondRelease.data_root / "temp" / secondRelease.instance_id;
        { auto lease = rt::CacheLease::acquire(secondRelease, input.dump(), true);
            require(!lease.canReuse() && lease.compatibilityId() == id && secondRelease.cache_root != release.cache_root,
                "Equal inference identity crossed release boundary"); }
        auto forbidden = dev; forbidden.cache_root = L"D:/AIMe/cache";
        rejects([&] { rt::CacheLease::acquire(forbidden, input.dump(), true); }, "CTX_PROTECTED_ROOT");
        const auto model = rt::detail::objectFromFile(rt::pathFromUtf8(AIME_MODEL_CONTRACT_FILE));
        auto moved = model; moved["model_path"] = "models/移动包/固定 模型.onnx"; moved["model_id"] = "moved-label";
        require(rt::modelSemanticsId(model.dump()) == rt::modelSemanticsId(moved.dump()), "Model location changed inference semantics identity");
        moved = model; moved["output"]["shape"][1] = 301;
        require(rt::modelSemanticsId(model.dump()) != rt::modelSemanticsId(moved.dump()), "Changed tensor shape reused identity");
        moved = model; moved["input"]["shape"][0] = -1;
        rejects([&] { rt::modelSemanticsId(moved.dump()); }, "CACHE_MODEL_SEMANTICS");
        const auto sourceId = rt::inferenceSourceId(rt::pathFromUtf8(AIME_WORKSPACE_ROOT));
        require(sourceId.size() == 64, "Inference sources missing identity");
        const auto isolatedSources = dev.temp_root / "inference-source-fixture";
        const char *sourceFiles[] = {
#define AIME_INFERENCE_SOURCE(path) path,
#include "InferenceSources.inc"
#undef AIME_INFERENCE_SOURCE
        };
        for (const auto *file : sourceFiles) {
            const auto actual = rt::pathFromUtf8(AIME_WORKSPACE_ROOT) / file;
            std::ifstream stream(actual, std::ios::binary);
            const std::string bytes((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
            require(stream.eof() || stream.good(), "Source fixture read failed");
            sourceFixture(dev, isolatedSources / file, bytes);
        }
        require(rt::inferenceSourceId(isolatedSources) == sourceId, "Copied inference identity changed");
        sourceFixture(dev, isolatedSources / "desktop/app/MainWindow.cpp", "synthetic UI rebuild");
        sourceFixture(dev, isolatedSources / "src/TrackingConfig.cpp", "synthetic tracking rebuild");
        sourceFixture(dev, isolatedSources / "tools/AIMeBenchmark.py", "synthetic worker rebuild");
        require(rt::inferenceSourceId(isolatedSources) == sourceId, "UI/tracking/worker invalidated inference sources");
        sourceFixture(dev, isolatedSources / "src/detector/CudaTensorPipeline.cu", "synthetic preprocessing change");
        require(rt::inferenceSourceId(isolatedSources) != sourceId, "Preprocessing source failed to invalidate cache");
        std::cout << "D01 cache CPU checks passed: descriptor inputs, compatible dev reuse, failed/init state, lock, test/release isolation and boundaries.\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << "Cache checks failed: " << error.what() << '\n';
        return 1;
    }
}
