/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace aime::runtime {
namespace fs = std::filesystem;

struct LoadOptions {
    fs::path consumer_file;
    std::string consumer = "desktop";
    fs::path developer_root;
    // Test injection; production leaves this empty and uses Windows Known Folder.
    fs::path local_app_data_override;
    std::vector<fs::path> protected_roots{fs::path(L"D:/AIMe")};
};

struct ComponentIdentity {
    std::string component_id;
    std::string artifact_sha256;
    fs::path file;
};

struct LoadedSystemModuleIdentity {
    fs::path file;
    std::string sha256;
};

struct RuntimeContext {
    std::string mode;
    std::string artifact_origin;
    std::string application_id;
    std::string app_version;
    std::string runtime_id;
    std::string workspace_id;
    std::string dev_channel;
    std::string test_run_id;
    std::string release_id;
    std::string build_id;
    std::string namespace_id;
    std::string instance_id;
    std::string cache_policy;
    std::string settings_schema;
    std::string launch_parameters_json;
    std::map<std::string, ComponentIdentity> components;
    fs::path package_root;
    fs::path manifest_file;
    fs::path core_exe;
    fs::path runtime_root;
    fs::path model_file;
    fs::path contracts_dir;
    fs::path data_root;
    fs::path state_root;
    fs::path logs_root;
    fs::path benchmark_root;
    fs::path cache_root;
    fs::path temp_root;
    fs::path credentials_file;
    std::vector<fs::path> protected_roots;
    bool start_paused = true;
};

fs::path pathFromUtf8(std::string_view value);
std::string pathToUtf8(const fs::path &value);
fs::path currentExecutable();
fs::path localAppData();
fs::path checkedAbsolutePath(const fs::path &value);
bool isWithin(const fs::path &value, const fs::path &root);
void requireUnprotectedPath(const fs::path &value, const std::vector<fs::path> &protectedRoots);
void requireWritablePath(const RuntimeContext &context, const fs::path &value);
std::string sha256Text(std::string_view value);
std::string sha256File(const fs::path &file, std::uint64_t maximumBytes = 64 * 1024 * 1024);
void writeRuntimeJson(const RuntimeContext &context, const fs::path &file, std::string_view document);
LoadedSystemModuleIdentity identifyLoadedSystemModule(void *moduleHandle,
    std::uint64_t maximumBytes = 2ULL * 1024 * 1024 * 1024);
RuntimeContext loadRuntimeContext(const fs::path &contextFile, const LoadOptions &options);
RuntimeContext createReleaseRuntimeContext(const LoadOptions &options, const std::string &instanceId);
fs::path coreRuntimeRoot(const RuntimeContext &context);
fs::path coreRuntimeFile(const RuntimeContext &context, std::string_view supplierRelativePath);
}
