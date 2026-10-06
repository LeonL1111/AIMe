/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "RuntimeContext.hpp"
#include "JsonSupport.hpp"
#include "BuildInfo.hpp"
#include <nlohmann/json.hpp>
#include <windows.h>
#include <bcrypt.h>
#include <shlobj.h>
#include <algorithm>
#include <array>
#include <fstream>
#include <memory>
#include <regex>
#include <set>
#include <stdexcept>
#include <utility>

namespace aime::runtime {
namespace {
using Json = nlohmann::json;
constexpr std::size_t documentLimit = 1024 * 1024;
constexpr std::size_t artifactLimit = 64 * 1024 * 1024;

[[noreturn]] void fail(const char *code) { throw std::runtime_error(code); }

struct ReadHandle {
    HANDLE value;
    ReadHandle(const ReadHandle &) = delete;
    ReadHandle &operator=(const ReadHandle &) = delete;
    explicit ReadHandle(HANDLE handle) : value(handle) {}
    ~ReadHandle() { if (value != INVALID_HANDLE_VALUE) CloseHandle(value); }
};

void validatePart(const std::wstring &part) {
    if (part.empty() || part == L"." || part == L".." || part.back() == L'.' || part.back() == L' ')
        fail("CTX_PATH_COMPONENT");
    for (const auto character : part)
        if (character < 32 || std::wstring_view(L"<>:\"|?*").find(character) != std::wstring_view::npos)
            fail("CTX_PATH_COMPONENT");
    std::wstring stem = part.substr(0, part.find(L'.'));
    std::transform(stem.begin(), stem.end(), stem.begin(), [](wchar_t c) {
        return c >= L'a' && c <= L'z' ? c - L'a' + L'A' : c;
    });
    if (stem == L"CON" || stem == L"PRN" || stem == L"AUX" || stem == L"NUL"
            || (stem.size() == 4 && (stem.starts_with(L"COM") || stem.starts_with(L"LPT"))
                && ((stem[3] >= L'1' && stem[3] <= L'9') || stem[3] == L'¹'
                    || stem[3] == L'²' || stem[3] == L'³')))
        fail("CTX_PATH_COMPONENT");
}

std::string bytes(const fs::path &file, std::size_t limit) {
    const auto checked = checkedAbsolutePath(file);
    std::error_code error;
    const auto size = fs::file_size(fs::path(detail::windowsApiPath(checked)), error);
    if (error || size > limit) fail("CTX_FILE_SIZE");
    std::ifstream input(fs::path(detail::windowsApiPath(checked)), std::ios::binary);
    if (!input) fail("CTX_FILE_READ");
    std::string value(static_cast<std::size_t>(size), '\0');
    if (!value.empty() && !input.read(value.data(), static_cast<std::streamsize>(value.size())))
        fail("CTX_FILE_READ");
    if (input.peek() != std::char_traits<char>::eof()) fail("CTX_FILE_CHANGED");
    return value;
}

Json readJson(const fs::path &file) {
    return detail::objectFromJson(bytes(file, documentLimit), "CTX");
}

std::string text(const Json &object, const char *key, std::size_t limit = 32760) {
    if (!object.contains(key) || !object.at(key).is_string()) fail("CTX_FIELD_TYPE");
    const auto value = object.at(key).get<std::string>();
    if (value.empty() || value.size() > limit || value.find('\0') != std::string::npos)
        fail("CTX_FIELD_STRING");
    return value;
}

std::string nullable(const Json &object, const char *key) {
    if (!object.contains(key)) fail("CTX_FIELD_MISSING");
    return object.at(key).is_null() ? std::string{} : text(object, key, 128);
}

void uuid(const std::string &value) {
    static const std::regex pattern("[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}");
    if (!std::regex_match(value, pattern)) fail("CTX_UUID");
    if (value == "00000000-0000-0000-0000-000000000000") fail("CTX_UUID");
}

void hash(const std::string &value) {
    if (value.size() != 64 || value.find_first_not_of("0123456789abcdef") != std::string::npos)
        fail("CTX_HASH");
}

void identifier(const std::string &value) {
    static const std::regex pattern("[A-Za-z0-9][A-Za-z0-9._-]{0,63}");
    if (!std::regex_match(value, pattern)) fail("CTX_IDENTIFIER");
    validatePart(pathFromUtf8(value).native());
}

void exactKeys(const Json &value, const std::set<std::string> &expected) {
    if (!value.is_object() || value.size() != expected.size()) fail("CTX_FIELDS");
    for (const auto &[key, unused] : value.items())
        if (!expected.contains(key)) fail("CTX_FIELDS");
}

fs::path child(const fs::path &root, const std::string &relative) {
    auto path = pathFromUtf8(relative);
    if (path.is_absolute() || path.has_root_name()) fail("CTX_RELATIVE_PATH");
    for (const auto &part : path) validatePart(part.native());
    const auto result = checkedAbsolutePath(root / path);
    if (!isWithin(result, root)) fail("CTX_PATH_ESCAPE");
    return result;
}

void directory(const fs::path &path) {
    std::error_code error;
    if (!fs::is_directory(fs::path(detail::windowsApiPath(path)), error) || error) fail("CTX_DIRECTORY_MISSING");
}

void samePath(const fs::path &actual, const fs::path &expected) {
    if (!isWithin(actual, expected) || !isWithin(expected, actual)) fail("CTX_PATH_MISMATCH");
}

void noCredentials(const Json &value) {
    if (value.is_object()) {
        for (const auto &[key, item] : value.items()) {
            auto normalized = key;
            std::transform(normalized.begin(), normalized.end(), normalized.begin(), [](unsigned char c) {
                return c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c;
            });
            if (normalized == "auth_token" || normalized == "private_key"
                    || normalized == "access_token" || normalized == "lease_token") fail("CTX_INLINE_CREDENTIAL");
            noCredentials(item);
        }
    } else if (value.is_array()) {
        for (const auto &item : value) noCredentials(item);
    }
}
}

fs::path pathFromUtf8(std::string_view value) {
    if (value.empty() || value.size() > 32760 || value.find('\0') != std::string_view::npos)
        fail("CTX_UTF8_PATH");
    const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
                                         static_cast<int>(value.size()), nullptr, 0);
    if (!size) fail("CTX_UTF8_PATH");
    std::wstring wide(size, L'\0');
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
            static_cast<int>(value.size()), wide.data(), size) != size) fail("CTX_UTF8_PATH");
    return fs::path(wide);
}

std::string pathToUtf8(const fs::path &value) {
    const auto &wide = value.native();
    if (wide.empty() || wide.size() > 32760 || wide.find(L'\0') != std::wstring::npos)
        fail("CTX_UTF16_PATH");
    const int size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide.data(),
        static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    if (!size) fail("CTX_UTF16_PATH");
    std::string utf8(size, '\0');
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide.data(),
        static_cast<int>(wide.size()), utf8.data(), size, nullptr, nullptr) != size) fail("CTX_UTF16_PATH");
    return utf8;
}

fs::path currentExecutable() {
    std::wstring buffer(32768, L'\0');
    const auto size = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (!size || size >= buffer.size()) fail("CTX_EXECUTABLE");
    buffer.resize(size);
    return checkedAbsolutePath(detail::ordinaryWindowsPath(fs::path(buffer)));
}

fs::path localAppData() {
    PWSTR value = nullptr;
    const auto status = SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_DONT_VERIFY, nullptr, &value);
    const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> owner(value, &CoTaskMemFree);
    if (FAILED(status) || !value) fail("CTX_KNOWN_FOLDER");
    const fs::path result(value);
    return checkedAbsolutePath(result);
}

static fs::path checkedAbsolutePathInternal(const fs::path &value, bool allowReadOnlyHardlinks) {
    pathToUtf8(value);
    if (!value.is_absolute()) fail("CTX_ABSOLUTE_PATH");
    const auto native = value.native();
    if (native.starts_with(L"\\\\.\\") || native.starts_with(L"\\\\?\\"))
        fail("CTX_DEVICE_PATH");
    for (const auto &part : value.relative_path()) validatePart(part.native());
    auto existing = value;
    std::vector<fs::path> missing;
    for (;;) {
        const DWORD attributes = GetFileAttributesW(detail::windowsApiPath(existing).c_str());
        if (attributes != INVALID_FILE_ATTRIBUTES) {
            if (attributes & FILE_ATTRIBUTE_REPARSE_POINT) fail("CTX_REPARSE_POINT");
            if (!missing.empty() && !(attributes & FILE_ATTRIBUTE_DIRECTORY)) fail("CTX_DIRECTORY_MISSING");
            break;
        }
        const auto error = GetLastError();
        if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) fail("CTX_PATH_ACCESS");
        if (existing == existing.root_path()) fail("CTX_PATH_ROOT");
        missing.push_back(existing.filename());
        existing = existing.parent_path();
    }
    for (auto parent = existing; !parent.empty(); parent = parent.parent_path()) {
        const auto attributes = GetFileAttributesW(detail::windowsApiPath(parent).c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES || attributes & FILE_ATTRIBUTE_REPARSE_POINT)
            fail("CTX_REPARSE_POINT");
        if (parent == parent.root_path()) break;
    }
    ReadHandle handle = ReadHandle{CreateFileW(detail::windowsApiPath(existing).c_str(), FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
    if (handle.value == INVALID_HANDLE_VALUE) fail("CTX_PATH_ACCESS");
    BY_HANDLE_FILE_INFORMATION information = {};
    if (!GetFileInformationByHandle(handle.value, &information)) fail("CTX_PATH_INFO");
    if (!allowReadOnlyHardlinks && !(information.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && information.nNumberOfLinks > 1)
        fail("CTX_HARDLINK");
    const auto needed = GetFinalPathNameByHandleW(handle.value, nullptr, 0, FILE_NAME_NORMALIZED);
    if (!needed || needed > 32760) fail("CTX_PATH_FINAL");
    std::wstring finalName(needed + 1, L'\0');
    const auto length = GetFinalPathNameByHandleW(handle.value, finalName.data(),
        static_cast<DWORD>(finalName.size()), FILE_NAME_NORMALIZED);
    if (!length || length >= finalName.size()) fail("CTX_PATH_FINAL");
    finalName.resize(length);
    if (finalName.starts_with(L"\\\\?\\UNC\\")) finalName = L"\\\\" + finalName.substr(8);
    else if (finalName.starts_with(L"\\\\?\\")) finalName.erase(0, 4);
    fs::path result(finalName);
    for (auto iterator = missing.rbegin(); iterator != missing.rend(); ++iterator) result /= *iterator;
    return result;
}

fs::path checkedAbsolutePath(const fs::path &value) { return checkedAbsolutePathInternal(value, false); }

bool isWithin(const fs::path &value, const fs::path &root) {
    const auto path = checkedAbsolutePath(value).native();
    auto base = checkedAbsolutePath(root).native();
    if (CompareStringOrdinal(path.c_str(), static_cast<int>(path.size()),
            base.c_str(), static_cast<int>(base.size()), TRUE) == CSTR_EQUAL) return true;
    if (base.back() != L'\\') base += L'\\';
    return path.size() >= base.size()
        && CompareStringOrdinal(path.data(), static_cast<int>(base.size()),
            base.data(), static_cast<int>(base.size()), TRUE) == CSTR_EQUAL;
}

void requireUnprotectedPath(const fs::path &value, const std::vector<fs::path> &protectedRoots) {
    checkedAbsolutePath(value);
    for (const auto &root : protectedRoots) {
        if (!root.is_absolute()) fail("CTX_ABSOLUTE_PATH");
        if (GetFileAttributesW(detail::windowsApiPath(root.root_path()).c_str()) == INVALID_FILE_ATTRIBUTES) {
            const auto error = GetLastError();
            if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND || error == ERROR_INVALID_DRIVE)
                continue;
            fail("CTX_PATH_ACCESS");
        }
        if (isWithin(value, root)) fail("CTX_PROTECTED_ROOT");
    }
}

void requireWritablePath(const RuntimeContext &context, const fs::path &value) {
    requireUnprotectedPath(value, context.protected_roots);
    if (!isWithin(value, context.data_root) || isWithin(value, context.package_root))
        fail("CTX_WRITE_BOUNDARY");
}

std::string sha256Text(std::string_view value) {
    if (value.size() > artifactLimit) fail("CTX_HASH_SIZE");
    std::array<unsigned char, 32> digest{};
    const auto status = BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0,
        reinterpret_cast<PUCHAR>(const_cast<char *>(value.data())),
        static_cast<ULONG>(value.size()), digest.data(), static_cast<ULONG>(digest.size()));
    if (status < 0) fail("CTX_HASH_FAILURE");
    constexpr char hex[] = "0123456789abcdef";
    std::string result;
    result.reserve(64);
    for (const auto byte : digest) { result += hex[byte >> 4]; result += hex[byte & 15]; }
    return result;
}

static std::string sha256FileInternal(const fs::path &file, std::uint64_t maximumBytes, bool allowReadOnlyHardlinks) {
    if (!maximumBytes || maximumBytes > 2ULL * 1024 * 1024 * 1024) fail("CTX_HASH_LIMIT");
    const auto path = checkedAbsolutePathInternal(file, allowReadOnlyHardlinks);
    ReadHandle input = ReadHandle{CreateFileW(detail::windowsApiPath(path).c_str(), GENERIC_READ,
        FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, nullptr)};
    if (input.value == INVALID_HANDLE_VALUE) fail("CTX_FILE_READ");
    LARGE_INTEGER size = {};
    if (!GetFileSizeEx(input.value, &size) || size.QuadPart < 0
            || static_cast<std::uint64_t>(size.QuadPart) > maximumBytes) fail("CTX_FILE_SIZE");
    BY_HANDLE_FILE_INFORMATION info = {};
    if (!GetFileInformationByHandle(input.value, &info)) fail("CTX_PATH_INFO");
    if (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) fail("CTX_REPARSE_POINT");
    if (!allowReadOnlyHardlinks && info.nNumberOfLinks > 1) fail("CTX_HARDLINK");
    struct HashHandle {
        BCRYPT_HASH_HANDLE value = nullptr;
        ~HashHandle() { if (value) BCryptDestroyHash(value); }
        HashHandle() = default;
        HashHandle(const HashHandle &) = delete;
        HashHandle &operator=(const HashHandle &) = delete;
    } hash;
    if (BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE, &hash.value, nullptr, 0, nullptr, 0, 0) < 0)
        fail("CTX_HASH_FAILURE");
    std::array<unsigned char, 64 * 1024> buffer{};
    std::uint64_t total = 0;
    for (;;) {
        DWORD count = 0;
        if (!ReadFile(input.value, buffer.data(), static_cast<DWORD>(buffer.size()), &count, nullptr)) fail("CTX_FILE_READ");
        if (!count) break;
        total += count;
        if (total > maximumBytes || total > static_cast<std::uint64_t>(size.QuadPart)) fail("CTX_FILE_CHANGED");
        if (BCryptHashData(hash.value, buffer.data(), count, 0) < 0) fail("CTX_HASH_FAILURE");
    }
    if (total != static_cast<std::uint64_t>(size.QuadPart)) fail("CTX_FILE_CHANGED");
    std::array<unsigned char, 32> digest{};
    if (BCryptFinishHash(hash.value, digest.data(), static_cast<ULONG>(digest.size()), 0) < 0) fail("CTX_HASH_FAILURE");
    constexpr char hex[] = "0123456789abcdef";
    std::string result;
    result.reserve(64);
    for (const auto byte : digest) { result += hex[byte >> 4]; result += hex[byte & 15]; }
    return result;
}

std::string sha256File(const fs::path &file, std::uint64_t maximumBytes) {
    return sha256FileInternal(file, maximumBytes, false);
}

LoadedSystemModuleIdentity identifyLoadedSystemModule(void *moduleHandle, std::uint64_t maximumBytes) {
    if (!moduleHandle) fail("CTX_SYSTEM_MODULE_HANDLE");
    std::array<wchar_t, 32768> moduleName{}, directory{};
    const auto count = GetModuleFileNameW(static_cast<HMODULE>(moduleHandle), moduleName.data(), static_cast<DWORD>(moduleName.size()));
    if (!count || count >= moduleName.size()) fail("CTX_SYSTEM_MODULE_HANDLE");
    const auto directoryCount = GetSystemDirectoryW(directory.data(), static_cast<UINT>(directory.size()));
    if (!directoryCount || directoryCount >= directory.size()) fail("CTX_SYSTEM_DIRECTORY");
    const auto file = checkedAbsolutePathInternal(detail::ordinaryWindowsPath(fs::path(std::wstring(moduleName.data(), count))), true);
    const auto systemRoot = checkedAbsolutePath(fs::path(std::wstring(directory.data(), directoryCount)));
    const auto &name = file.native(); const auto &root = systemRoot.native();
    if (name.size() <= root.size() || (name[root.size()] != L'\\' && name[root.size()] != L'/')
            || CompareStringOrdinal(name.c_str(), static_cast<int>(root.size()), root.c_str(), static_cast<int>(root.size()), TRUE) != CSTR_EQUAL)
        fail("CTX_SYSTEM_MODULE_PATH");
    return {file, sha256FileInternal(file, maximumBytes, true)};
}

static RuntimeContext validateRuntimeContext(const fs::path &contextFile, const Json &input, const LoadOptions &options) {
    try {
    const auto source = checkedAbsolutePath(contextFile);
    requireUnprotectedPath(source, options.protected_roots);
    exactKeys(input, {"schema", "mode", "artifact_origin", "application_id", "app_version", "runtime_id",
        "workspace_id", "dev_channel", "test_run_id", "release_id", "build_id", "build_snapshot",
        "namespace_id", "instance_id", "manifest_file", "package_root", "paths", "cache_policy",
        "settings_schema", "start_paused", "launch_parameters"});
    if (text(input, "schema") != "aime.v2.runtime-context.v1") fail("CTX_SCHEMA");
    RuntimeContext result;
    result.mode = text(input, "mode", 16);
    result.artifact_origin = text(input, "artifact_origin", 16);
    if ((result.mode != "dev" && result.mode != "test" && result.mode != "release")
            || (result.artifact_origin != "dev" && result.artifact_origin != "candidate")
            || (result.mode == "dev" && result.artifact_origin != "dev")
            || (result.mode == "release" && result.artifact_origin != "candidate")) fail("CTX_MODE");
    result.application_id = text(input, "application_id", 64);
    result.app_version = text(input, "app_version", 64);
    result.runtime_id = text(input, "runtime_id", 64);
    if (result.application_id != build::applicationId() || result.app_version != build::version()
            || result.runtime_id != build::runtime()) fail("CTX_APPLICATION_IDENTITY");
    result.workspace_id = text(input, "workspace_id", 128);
    uuid(result.workspace_id);
    result.instance_id = text(input, "instance_id", 128);
    uuid(result.instance_id);
    result.dev_channel = nullable(input, "dev_channel");
    result.test_run_id = nullable(input, "test_run_id");
    result.release_id = nullable(input, "release_id");
    result.build_id = text(input, "build_id", 64);
    hash(result.build_id);
    const auto &snapshot = input.at("build_snapshot");
    exactKeys(snapshot, {"components", "contracts", "runtime_lock_sha256", "model_sha256"});
    exactKeys(snapshot.at("components"), {"desktop", "core", "benchmark"});
    exactKeys(snapshot.at("contracts"), {"model", "parameters", "settings"});
    for (const auto &[key, value] : snapshot.at("components").items())
        if (!value.is_null()) hash(value.get<std::string>());
    for (const auto &[key, value] : snapshot.at("contracts").items()) hash(value.get<std::string>());
    hash(text(snapshot, "runtime_lock_sha256", 64));
    const auto modelHash = text(snapshot, "model_sha256", 64);
    hash(modelHash);
    if (sha256Text(snapshot.dump()) != result.build_id) fail("CTX_BUILD_IDENTITY");
    result.settings_schema = text(input, "settings_schema", 128);
    if (result.settings_schema != "aime.v2.desktop-settings.v1") fail("CTX_SETTINGS_SCHEMA");
    if (!input.at("start_paused").is_boolean() || !input.at("start_paused").get<bool>())
        fail("CTX_START_PAUSED");
    if (!input.at("launch_parameters").is_object()) fail("CTX_LAUNCH_PARAMETERS");
    noCredentials(input.at("launch_parameters"));
    result.launch_parameters_json = input.at("launch_parameters").dump();
    result.package_root = checkedAbsolutePath(pathFromUtf8(text(input, "package_root")));
    result.manifest_file = checkedAbsolutePath(pathFromUtf8(text(input, "manifest_file")));
    requireUnprotectedPath(result.package_root, options.protected_roots);
    samePath(result.manifest_file, result.package_root /
        (result.artifact_origin == "dev" ? "dev-manifest.json" : "release.json"));
    if (!fs::is_regular_file(fs::path(detail::windowsApiPath(result.manifest_file)))) fail("CTX_MANIFEST_MISSING");
    const auto manifest = readJson(result.manifest_file);
    for (const auto *field : {"application_id", "app_version", "runtime_id", "workspace_id", "build_id", "release_id"})
        if (!manifest.contains(field) || manifest.at(field) != input.at(field)) fail("CTX_MANIFEST_IDENTITY");
    if (!manifest.contains("build_snapshot") || manifest.at("build_snapshot") != snapshot)
        fail("CTX_MANIFEST_IDENTITY");
    if (result.artifact_origin == "candidate") {
        if (text(manifest, "layout_schema") != "aime.v2.package.v1"
                || result.release_id != result.app_version + "-b" + result.build_id.substr(0, 16))
            fail("CTX_RELEASE_IDENTITY");
        if (!result.dev_channel.empty()) fail("CTX_CHANNEL_MODE");
        for (const auto &[name, identity] : snapshot.at("components").items())
            if (identity.is_null()) fail("CTX_CANDIDATE_COMPONENT_MISSING");
    } else {
        if (text(manifest, "schema") != "aime.v2.dev-manifest.v1" || !result.release_id.empty())
            fail("CTX_MANIFEST_SCHEMA");
        identifier(result.dev_channel);
    }
    const auto &records = manifest.at("components");
    exactKeys(records, {"desktop", "core", "benchmark"});
    for (const auto &[name, component] : records.items()) {
        const auto &identity = snapshot.at("components").at(name);
        if (identity.is_null()) {
            if (!component.is_null()) fail("CTX_COMPONENT_IDENTITY");
            continue;
        }
        exactKeys(component, {"component_id", "artifact_sha256", "path"});
        ComponentIdentity entry = {text(component, "component_id", 64),
            text(component, "artifact_sha256", 64), child(result.package_root, text(component, "path"))};
        hash(entry.component_id);
        hash(entry.artifact_sha256);
        if (entry.component_id != identity.get<std::string>()) fail("CTX_COMPONENT_IDENTITY");
        if (entry.artifact_sha256 != sha256File(entry.file)) fail("CTX_ARTIFACT_IDENTITY");
        result.components.emplace(name, std::move(entry));
    }
    if (!result.components.contains(options.consumer)) fail("CTX_CONSUMER_MISSING");
    samePath(checkedAbsolutePath(options.consumer_file), result.components.at(options.consumer).file);
    const auto &program = manifest.at("paths");
    exactKeys(program, {"core_exe", "runtime_root", "model_file", "contracts_dir"});
    result.core_exe = child(result.package_root, text(program, "core_exe"));
    fs::path developer;
    if (result.artifact_origin == "dev") {
        developer = checkedAbsolutePath(options.developer_root);
        requireUnprotectedPath(developer, options.protected_roots);
        const auto owner = readJson(developer / "AIMe.json");
        if (text(owner, "application_id") != result.application_id
                || text(owner, "workspace_id") != result.workspace_id
                || text(owner, "version") != result.app_version || text(owner, "runtime") != result.runtime_id)
            fail("CTX_WORKSPACE_IDENTITY");
        samePath(result.package_root, developer / "build/run" / ("dev-" + result.dev_channel) / "AIMe");
        result.runtime_root = child(developer / "shared", text(program, "runtime_root"));
        result.model_file = child(developer / "shared", text(program, "model_file"));
        result.contracts_dir = child(developer / "workspace", text(program, "contracts_dir"));
        samePath(result.runtime_root, developer / "shared/runtime" / result.runtime_id);
        if (!isWithin(result.model_file, developer / "shared/models")) fail("CTX_MODEL_BOUNDARY");
    } else {
        result.runtime_root = child(result.package_root, text(program, "runtime_root"));
        result.model_file = child(result.package_root, text(program, "model_file"));
        result.contracts_dir = child(result.package_root, text(program, "contracts_dir"));
    }
    directory(result.package_root);
    directory(result.runtime_root);
    directory(result.contracts_dir);
    if (!fs::is_regular_file(fs::path(detail::windowsApiPath(result.model_file)))) fail("CTX_MODEL_MISSING");
    if (result.components.contains("core")) samePath(result.core_exe, result.components.at("core").file);
    if (result.mode == "dev") {
        if (!result.test_run_id.empty()) fail("CTX_TEST_RUN_MODE");
        result.namespace_id = "dev:" + result.workspace_id + ":" + result.dev_channel;
        result.data_root = checkedAbsolutePath(developer / "build/dev-data" / result.workspace_id / result.dev_channel);
        result.cache_policy = "dev-compatible";
    } else if (result.mode == "test") {
        identifier(result.test_run_id);
        const auto testRoot = checkedAbsolutePath(options.developer_root);
        requireUnprotectedPath(testRoot, options.protected_roots);
        const auto owner = readJson(testRoot / "AIMe.json");
        if (text(owner, "application_id") != result.application_id
                || text(owner, "workspace_id") != result.workspace_id)
            fail("CTX_WORKSPACE_IDENTITY");
        result.namespace_id = "test:" + result.workspace_id + ":" + result.test_run_id;
        result.data_root = checkedAbsolutePath(testRoot / "build/test-data" / result.test_run_id);
        result.cache_policy = "isolated-test";
    } else {
        if (!result.test_run_id.empty()) fail("CTX_TEST_RUN_MODE");
        result.namespace_id = "default";
        const auto parent = options.local_app_data_override.empty() ? localAppData()
            : checkedAbsolutePath(options.local_app_data_override);
        result.data_root = checkedAbsolutePath(parent / "AIMe2/releases" / result.release_id);
        result.cache_policy = "release-isolated";
    }
    if (text(input, "namespace_id", 256) != result.namespace_id
            || text(input, "cache_policy", 64) != result.cache_policy) fail("CTX_NAMESPACE");
    if (isWithin(result.data_root, result.package_root) || isWithin(result.package_root, result.data_root))
        fail("CTX_PAYLOAD_DATA_OVERLAP");
    result.state_root = checkedAbsolutePath(result.data_root / "state/instances" / result.instance_id);
    result.logs_root = checkedAbsolutePath(result.data_root / "logs");
    result.benchmark_root = checkedAbsolutePath(result.data_root / "benchmarks");
    result.cache_root = checkedAbsolutePath(result.data_root / "cache");
    if (result.mode == "release") result.cache_root /= fs::path(result.runtime_id) / modelHash;
    result.temp_root = checkedAbsolutePath(result.data_root / "temp" / result.instance_id);
    result.credentials_file = checkedAbsolutePath(result.state_root / "credentials.json");
    result.protected_roots = options.protected_roots;
    const auto &paths = input.at("paths");
    exactKeys(paths, {"core_exe", "runtime_root", "model_file", "contracts_dir", "data_root",
        "state_root", "logs_root", "benchmark_root", "cache_root", "temp_root", "credentials_file"});
    const std::map<std::string, fs::path> expected{{"core_exe", result.core_exe},
        {"runtime_root", result.runtime_root}, {"model_file", result.model_file}, {"contracts_dir", result.contracts_dir},
        {"data_root", result.data_root}, {"state_root", result.state_root}, {"logs_root", result.logs_root},
        {"benchmark_root", result.benchmark_root}, {"cache_root", result.cache_root}, {"temp_root", result.temp_root},
        {"credentials_file", result.credentials_file}};
    for (const auto &[name, path] : expected)
        samePath(checkedAbsolutePath(pathFromUtf8(text(paths, name.c_str()))), path);
    for (const auto &path : {result.data_root, result.state_root, result.logs_root, result.benchmark_root,
            result.cache_root, result.temp_root, result.credentials_file}) requireWritablePath(result, path);
    if (!isWithin(source, result.state_root)) fail("CTX_CONTEXT_LOCATION");
    return result;
    } catch (const Json::exception &) {
        fail("CTX_FIELD_TYPE");
    }
}

RuntimeContext loadRuntimeContext(const fs::path &contextFile, const LoadOptions &options) {
    const auto source = checkedAbsolutePath(contextFile);
    requireUnprotectedPath(source, options.protected_roots);
    if (!fs::is_regular_file(fs::path(detail::windowsApiPath(source)))) fail("CTX_CONTEXT_MISSING");
    return validateRuntimeContext(source, readJson(source), options);
}

RuntimeContext createReleaseRuntimeContext(const LoadOptions &options, const std::string &instanceId) {
    uuid(instanceId);
    const auto package = checkedAbsolutePath(options.consumer_file).parent_path();
    requireUnprotectedPath(package, options.protected_roots);
    const auto manifestFile = package / "release.json";
    const auto manifest = readJson(manifestFile);
    const auto release = text(manifest, "release_id", 64);
    identifier(release);
    const auto parent = options.local_app_data_override.empty() ? localAppData()
        : checkedAbsolutePath(options.local_app_data_override);
    const auto data = checkedAbsolutePath(parent / "AIMe2/releases" / release);
    const auto state = checkedAbsolutePath(data / "state/instances" / instanceId);
    const auto source = state / "context.json";
    Json input = {{"schema", "aime.v2.runtime-context.v1"}, {"mode", "release"},
        {"artifact_origin", "candidate"}, {"dev_channel", nullptr}, {"test_run_id", nullptr},
        {"namespace_id", "default"}, {"instance_id", instanceId},
        {"manifest_file", pathToUtf8(manifestFile)}, {"package_root", pathToUtf8(package)},
        {"cache_policy", "release-isolated"}, {"settings_schema", "aime.v2.desktop-settings.v1"},
        {"start_paused", true}, {"launch_parameters", Json::object()}};
    for (const auto *key : {"application_id", "app_version", "runtime_id", "workspace_id",
            "build_id", "release_id", "build_snapshot"}) input[key] = manifest.at(key);
    auto paths = Json::object();
    for (const auto *key : {"core_exe", "runtime_root", "model_file", "contracts_dir"})
        paths[key] = pathToUtf8(child(package, text(manifest.at("paths"), key)));
    for (const auto &[key, path] : std::map<std::string, fs::path>{
            {"data_root", data}, {"state_root", state}, {"logs_root", data / "logs"},
            {"benchmark_root", data / "benchmarks"},
            {"cache_root", data / "cache" / text(manifest, "runtime_id") /
                text(manifest.at("build_snapshot"), "model_sha256", 64)},
            {"temp_root", data / "temp" / instanceId}, {"credentials_file", state / "credentials.json"}})
        paths[key] = pathToUtf8(path);
    input["paths"] = std::move(paths);
    // Validate the complete document before creating any release data.
    const auto result = validateRuntimeContext(source, input, options);
    requireWritablePath(result, state);
    std::error_code error;
    fs::create_directories(fs::path(detail::windowsApiPath(state.parent_path())), error);
    if (error) fail("CTX_RELEASE_STATE_DIRECTORY");
    checkedAbsolutePath(state.parent_path());
    if (!fs::create_directory(fs::path(detail::windowsApiPath(state)), error)) {
        if (!error || error == std::errc::file_exists) fail("CTX_INSTANCE_EXISTS");
        fail("CTX_RELEASE_STATE_DIRECTORY");
    }
    checkedAbsolutePath(state);
    writeRuntimeJson(result, source, input.dump());
    return loadRuntimeContext(source, options);
}

fs::path coreRuntimeRoot(const RuntimeContext &context) {
    const auto root = checkedAbsolutePath(context.artifact_origin == "candidate"
        ? context.core_exe.parent_path() : context.runtime_root);
    requireUnprotectedPath(root, context.protected_roots);
    return root;
}

fs::path coreRuntimeFile(const RuntimeContext &context, std::string_view supplierRelativePath) {
    const auto relative = std::string(supplierRelativePath);
    // Validate every source component before flattening the candidate layout.
    child(context.runtime_root, relative);
    return child(coreRuntimeRoot(context), context.artifact_origin == "candidate"
        ? pathToUtf8(pathFromUtf8(relative).filename()) : relative);
}
}
