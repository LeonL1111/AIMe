/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "RuntimeContext.hpp"
#include <nlohmann/json.hpp>
#include <windows.h>
#include <objbase.h>
#include <algorithm>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace rt = aime::runtime;
namespace fs = std::filesystem;
using Json = nlohmann::json;
const std::string workspaceId = "525b0007-4d61-4d41-a1be-debb1493699c";
const std::string instanceId = "664f3615-3589-4b6c-9a17-8369ffba7d36";
fs::path fixtureRoot;
fs::path activeRoot;

void require(bool value, const char *message) {
    if (!value) throw std::runtime_error(message);
}
void write(const fs::path &path, const std::string &bytes) {
    require(rt::isWithin(path, fixtureRoot), "Fixture write outside isolated root");
    fs::create_directories(path.parent_path());
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    require(static_cast<bool>(stream), "Fixture open failed");
    stream.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    require(static_cast<bool>(stream), "Fixture write failed");
}
void writeJson(const fs::path &path, const Json &value) { write(path, value.dump()); }
std::string name(const fs::path &path) { return rt::pathToUtf8(path); }

struct Fixture {
    rt::LoadOptions options;
    Json context;
    Json manifest;
    fs::path file;
    fs::path manifestFile;
    void save() { writeJson(manifestFile, manifest); writeJson(file, context); }
};

Fixture fixture(const std::string &mode, const std::string &origin, const std::wstring &label) {
    Fixture value;
    const auto base = activeRoot / label;
    const auto developer = base / L"开发 根";
    fs::create_directories(developer);
    value.options.developer_root = developer;
    value.options.local_app_data_override = base / L"模拟 用户目录";
    const auto package = origin == "dev" ? developer / "build/run/dev-default/AIMe" : base / L"发布 包";
    const auto runtime = origin == "dev" ? developer / "shared/runtime/r2" : package / "core";
    const auto model = origin == "dev" ? developer / L"shared/models/模型 320.onnx" : package / L"models/模型 320.onnx";
    const auto contracts = origin == "dev" ? developer / "workspace/contracts" : package / "contracts";
    fs::create_directories(runtime);
    fs::create_directories(contracts);
    write(package / "AIMe.exe", "desktop fixture");
    write(package / "core/AIMeCore.exe", "core fixture");
    write(package / "tools/benchmark/source-manifest.json", "benchmark source fixture");
    write(model, "fixed synthetic model fixture");
    writeJson(developer / "AIMe.json", {{"application_id", "AIMe2"}, {"version", "v2.1.1"},
        {"runtime", "r2"}, {"workspace_id", workspaceId}});
    Json records;
    Json componentIds;
    for (const auto &[component, path] : std::map<std::string, std::string>{
            {"desktop", "AIMe.exe"}, {"core", "core/AIMeCore.exe"},
            {"benchmark", "tools/benchmark/source-manifest.json"}}) {
        const auto id = rt::sha256Text(component);
        componentIds[component] = id;
        records[component] = {{"component_id", id}, {"artifact_sha256", rt::sha256File(package / path)}, {"path", path}};
    }
    const auto modelHash = rt::sha256File(model);
    const Json snapshot{{"components", componentIds}, {"runtime_lock_sha256", rt::sha256Text("runtime lock")},
        {"model_sha256", modelHash}, {"contracts", {{"model", rt::sha256Text("model contract")},
        {"parameters", rt::sha256Text("parameter contract")}, {"settings", rt::sha256Text("settings contract")}}}};
    const auto buildId = rt::sha256Text(snapshot.dump());
    const Json release = origin == "dev" ? Json(nullptr) : Json("v2.1.1-b" + buildId.substr(0, 16));
    value.manifestFile = package / (origin == "dev" ? "dev-manifest.json" : "release.json");
    value.options.consumer_file = package / "AIMe.exe";
    value.manifest = {{"application_id", "AIMe2"}, {"app_version", "v2.1.1"}, {"runtime_id", "r2"},
        {"workspace_id", workspaceId}, {"release_id", release}, {"build_id", buildId},
        {"build_snapshot", snapshot}, {"components", records},
        {"paths", {{"core_exe", "core/AIMeCore.exe"},
            {"runtime_root", origin == "dev" ? "runtime/r2" : "core"},
            {"model_file", origin == "dev" ? "models/模型 320.onnx" : "models/模型 320.onnx"},
            {"contracts_dir", "contracts"}}}};
    value.manifest[origin == "dev" ? "schema" : "layout_schema"] =
        origin == "dev" ? "aime.v2.dev-manifest.v1" : "aime.v2.package.v1";
    fs::path data;
    std::string space;
    std::string policy;
    if (mode == "dev") {
        data = developer / "build/dev-data" / workspaceId / "default";
        space = "dev:" + workspaceId + ":default";
        policy = "dev-compatible";
    } else if (mode == "test") {
        data = developer / "build/test-data/test-001";
        space = "test:" + workspaceId + ":test-001";
        policy = "isolated-test";
    } else {
        data = value.options.local_app_data_override / "AIMe2/releases" / release.get<std::string>();
        space = "default";
        policy = "release-isolated";
    }
    const auto state = data / "state/instances" / instanceId;
    const auto cache = mode == "release" ? data / "cache/r2" / modelHash : data / "cache";
    value.file = state / "launch-context.json";
    value.context = {{"schema", "aime.v2.runtime-context.v1"}, {"mode", mode}, {"artifact_origin", origin},
        {"application_id", "AIMe2"}, {"app_version", "v2.1.1"}, {"runtime_id", "r2"}, {"workspace_id", workspaceId},
        {"dev_channel", origin == "dev" ? Json("default") : Json(nullptr)},
        {"test_run_id", mode == "test" ? Json("test-001") : Json(nullptr)}, {"release_id", release},
        {"build_id", buildId}, {"build_snapshot", snapshot}, {"namespace_id", space}, {"instance_id", instanceId},
        {"manifest_file", name(value.manifestFile)}, {"package_root", name(package)}, {"cache_policy", policy},
        {"settings_schema", "aime.v2.desktop-settings.v1"}, {"start_paused", true},
        {"launch_parameters", {{"target", "ct_head"}, {"game_sensitivity", 1.0},
            {"tracking_strength", 1.0}, {"aim_mapping", "adaptive_resolution"}}},
        {"paths", {{"core_exe", name(package / "core/AIMeCore.exe")}, {"runtime_root", name(runtime)},
            {"model_file", name(model)}, {"contracts_dir", name(contracts)}, {"data_root", name(data)},
            {"state_root", name(state)}, {"logs_root", name(data / "logs")}, {"benchmark_root", name(data / "benchmarks")},
            {"cache_root", name(cache)}, {"temp_root", name(data / "temp" / instanceId)},
            {"credentials_file", name(state / "credentials.json")}}}};
    value.save();
    return value;
}

template<class F> void rejects(F operation, const char *code) {
    try { operation(); }
    catch (const std::runtime_error &error) {
        require(std::string_view(error.what()).starts_with(code), "Unexpected rejection code");
        return;
    }
    throw std::runtime_error("Invalid context was accepted");
}

int main() {
    try {
        fixtureRoot = rt::pathFromUtf8(AIME_CONTEXT_FIXTURE_ROOT);
        require(!rt::isWithin(fixtureRoot, fs::path(L"D:/AIMe")), "Fixture root enters v1");
        fs::create_directories(fixtureRoot);
        GUID runId;
        require(SUCCEEDED(CoCreateGuid(&runId)), "Fixture GUID generation failed");
        wchar_t runName[40];
        require(StringFromGUID2(runId, runName, 40) > 0, "Fixture GUID formatting failed");
        activeRoot = fixtureRoot / (std::wstring(L"run-") + std::wstring(runName + 1, 36));
        require(rt::currentExecutable().filename() == L"RuntimeContextTests.exe", "Unicode module path");
        require(rt::localAppData().is_absolute(), "Known Folder absolute path");
        const auto systemModule = rt::identifyLoadedSystemModule(GetModuleHandleW(L"kernel32.dll"));
        require(systemModule.file.filename() == L"KERNEL32.DLL" || systemModule.file.filename() == L"kernel32.dll", "System module location");
        require(systemModule.sha256.size() == 64, "Loaded system module SHA256");
        rejects([&] { rt::identifyLoadedSystemModule(nullptr); }, "CTX_SYSTEM_MODULE_HANDLE");
        rejects([&] { rt::identifyLoadedSystemModule(GetModuleHandleW(nullptr)); }, "CTX_SYSTEM_MODULE_PATH");
        const auto volumes = GetLogicalDrives();
        require(volumes != 0, "Volume inventory failed");
        for (int drive = 25; drive >= 0; --drive) {
            if (!(volumes & (1UL << drive))) {
                const auto missingRoot = fs::path(std::wstring(1, static_cast<wchar_t>(L'A' + drive)) + L":/AIMe");
                rt::requireUnprotectedPath(fixtureRoot, {missingRoot});
                break;
            }
        }
        require(rt::sha256Text("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", "SHA256 vector");
        const auto hashFile = activeRoot / L"流式 Hash 字节.bin";
        write(hashFile, std::string(200003, 'x'));
        require(rt::sha256File(hashFile) == "3af64b4b65eec3cd213f040a6d0746dc151f5ed97c5a44dfc8d1990fe6757fe3",
            "Streaming SHA256 multi-buffer vector");
        require(rt::sha256File(hashFile, 200003) == rt::sha256Text(std::string(200003, 'x')), "Exact hash limit failed");
        rejects([&] { rt::sha256File(hashFile, 200002); }, "CTX_FILE_SIZE");
        rejects([&] { rt::sha256File(hashFile, 0); }, "CTX_HASH_LIMIT");
        rejects([&] { rt::sha256File(hashFile, 2ULL * 1024 * 1024 * 1024 + 1); }, "CTX_HASH_LIMIT");
        write(hashFile, "");
        require(rt::sha256File(hashFile) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", "Empty file hash failed");
        auto dev = fixture("dev", "dev", L"开发");
        auto test = fixture("test", "dev", L"测试");
        auto candidateTest = fixture("test", "candidate", L"候选 测试");
        auto release = fixture("release", "candidate", L"发布");
        const auto automatic = rt::createReleaseRuntimeContext(release.options,
            "361b0d6a-aed4-48a5-a8b7-3bd414d172a9");
        require(automatic.mode == "release" && automatic.start_paused
            && automatic.data_root == rt::pathFromUtf8(release.context["paths"]["data_root"].get<std::string>()),
            "Automatic release context identity/data");
        require(fs::exists(automatic.state_root / "context.json"), "Automatic release context persisted");
        rejects([&] { rt::createReleaseRuntimeContext(release.options, automatic.instance_id); }, "CTX_INSTANCE_EXISTS");
        require(rt::coreRuntimeFile(automatic, "CUDA 12.9/bin/cudart64_12.dll") == automatic.core_exe.parent_path() / "cudart64_12.dll",
            "Candidate flattened Core DLL");
        const auto developerContext = rt::loadRuntimeContext(dev.file, dev.options);
        require(rt::coreRuntimeFile(developerContext, "CUDA 12.9/bin/cudart64_12.dll")
            == developerContext.runtime_root / "CUDA 12.9/bin/cudart64_12.dll", "Development Core DLL unchanged");
        rejects([&] { rt::coreRuntimeFile(automatic, "../escape.dll"); }, "CTX_PATH_COMPONENT");
        rejects([&] { rt::coreRuntimeFile(automatic, "D:/outside.dll"); }, "CTX_RELATIVE_PATH");
        auto invalidRelease = fixture("release", "candidate", L"无效 自动上下文");
        invalidRelease.manifest["components"]["desktop"]["artifact_sha256"] = std::string(64, '0');
        invalidRelease.save();
        const auto freshInstance = "1502830c-7ae9-4b60-a802-77e8b4f17544";
        rejects([&] { rt::createReleaseRuntimeContext(invalidRelease.options, freshInstance); }, "CTX_ARTIFACT_IDENTITY");
        require(!fs::exists(rt::pathFromUtf8(invalidRelease.context["paths"]["data_root"].get<std::string>())
            / "state/instances" / freshInstance), "Rejected release created data");
        Json exported = Json::array();
        for (auto *item : {&dev, &test, &candidateTest, &release}) {
            const auto context = rt::loadRuntimeContext(item->file, item->options);
            require(context.start_paused && context.instance_id == instanceId, "Start identity mismatch");
            require(!rt::isWithin(context.data_root, context.package_root), "Payload/data overlap");
            rt::requireWritablePath(context, context.data_root / "settings.json");
            rejects([&] { rt::requireWritablePath(context, context.package_root / "AIMe.exe"); }, "CTX_WRITE_BOUNDARY");
            rejects([&] { rt::requireWritablePath(context, fs::path(L"D:/AIMe/forbidden.json")); }, "CTX_PROTECTED_ROOT");
            exported.push_back({{"file", name(item->file)}, {"consumer_file", name(item->options.consumer_file)},
                {"developer_root", name(item->options.developer_root)},
                {"local_app_data_override", name(item->options.local_app_data_override)},
                {"expected_data_root", name(context.data_root)}, {"expected_state_root", name(context.state_root)},
                {"expected_build_id", context.build_id}});
        }
        auto moved = fixture("release", "candidate", L"移动后的 中文 包");
        require(rt::loadRuntimeContext(moved.file, moved.options).build_id ==
            rt::loadRuntimeContext(release.file, release.options).build_id, "Moving payload changed input identity");
        const auto valid = dev.context;
        dev.context["app_version"] = "v2.0";
        dev.save();
        rejects([&] { rt::loadRuntimeContext(dev.file, dev.options); }, "CTX_APPLICATION_IDENTITY");
        dev.context = valid;
        dev.context["paths"]["logs_root"] = name(fixtureRoot / "outside");
        dev.save();
        rejects([&] { rt::loadRuntimeContext(dev.file, dev.options); }, "CTX_PATH_MISMATCH");
        dev.context = valid;
        dev.context["start_paused"] = false;
        dev.save();
        rejects([&] { rt::loadRuntimeContext(dev.file, dev.options); }, "CTX_START_PAUSED");
        dev.context = valid;
        dev.context["build_id"] = std::string(64, '0');
        dev.save();
        rejects([&] { rt::loadRuntimeContext(dev.file, dev.options); }, "CTX_BUILD_IDENTITY");
        dev.context = valid;
        dev.context["namespace_id"] = "default";
        dev.save();
        rejects([&] { rt::loadRuntimeContext(dev.file, dev.options); }, "CTX_NAMESPACE");
        dev.context = valid;
        dev.context["paths"]["data_root"] = "D:relative";
        dev.save();
        rejects([&] { rt::loadRuntimeContext(dev.file, dev.options); }, "CTX_ABSOLUTE_PATH");
        dev.context = valid;
        dev.save();
        auto secret = dev.context;
        secret["launch_parameters"]["nested"]["AUTH_TOKEN"] = "synthetic-public-test-value";
        writeJson(dev.file, secret);
        rejects([&] { rt::loadRuntimeContext(dev.file, dev.options); }, "CTX_INLINE_CREDENTIAL");
        dev.save();
        auto nil = dev.context;
        nil["instance_id"] = "00000000-0000-0000-0000-000000000000";
        writeJson(dev.file, nil);
        rejects([&] { rt::loadRuntimeContext(dev.file, dev.options); }, "CTX_UUID");
        dev.save();
        auto bad = dev.context.dump();
        bad.insert(1, "\"mode\":\"dev\",");
        write(dev.file, bad);
        rejects([&] { rt::loadRuntimeContext(dev.file, dev.options); }, "CTX_JSON_DUPLICATE_KEY");
        dev.save();
        rejects([&] { rt::pathFromUtf8(std::string("\xc0\xaf", 2)); }, "CTX_UTF8_PATH");
        rejects([&] { rt::checkedAbsolutePath(fixtureRoot / ".." / "escape"); }, "CTX_PATH_COMPONENT");
        for (const auto *device : {L"COM¹.txt", L"COM²", L"LPT³"})
            rejects([&] { rt::checkedAbsolutePath(fixtureRoot / device); }, "CTX_PATH_COMPONENT");
        rejects([&] { rt::checkedAbsolutePath(fs::path(L"\\\\?\\D:\\AIMe2.0")); }, "CTX_DEVICE_PATH");
        const auto manifest = release.manifestFile;
        require(rt::isWithin(manifest, fixtureRoot), "Fixture removal escapes root");
        fs::remove(manifest);
        rejects([&] { rt::loadRuntimeContext(release.file, release.options); }, "CTX_MANIFEST_MISSING");
        release.save();
        dev.manifest["components"]["desktop"]["artifact_sha256"] = std::string(64, '0');
        dev.save();
        rejects([&] { rt::loadRuntimeContext(dev.file, dev.options); }, "CTX_ARTIFACT_IDENTITY");
        dev.manifest["components"]["desktop"]["artifact_sha256"] = rt::sha256File(dev.options.consumer_file);
        dev.save();
        const auto linkSource = activeRoot / "link-source.txt";
        const auto linkAlias = activeRoot / "link-alias.txt";
        write(linkSource, "synthetic hardlink fixture");
        fs::create_hard_link(linkSource, linkAlias);
        rejects([&] { rt::checkedAbsolutePath(linkAlias); }, "CTX_HARDLINK");
        require(rt::isWithin(linkAlias.parent_path(), fixtureRoot), "Hardlink removal escapes root");
        fs::remove(linkAlias);
        writeJson(fixtureRoot / "cases.json", exported);
        std::cout << "RuntimeContext CPU checks passed: four modes, moved payload, Unicode, identity and rejected boundaries.\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << "RuntimeContext tests failed: " << error.what() << '\n';
        return 1;
    }
}
