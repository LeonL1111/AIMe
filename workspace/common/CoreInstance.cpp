/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "CoreInstance.hpp"
#include "JsonSupport.hpp"
#include <windows.h>
#include <aclapi.h>
#include <sddl.h>
#include <bcrypt.h>
#include <array>
#include <cstdio>
#include <mutex>
#include <utility>

namespace aime::runtime {
namespace {
using detail::Json;
[[noreturn]] void fail(const char *code) { throw std::runtime_error(code); }
struct HandleCloser { void operator()(void *value) const noexcept { CloseHandle(value); } };
struct LocalCloser { void operator()(void *value) const noexcept { LocalFree(value); } };
using Handle = std::unique_ptr<void, HandleCloser>;
using Local = std::unique_ptr<void, LocalCloser>;
std::wstring userSid() {
    HANDLE raw = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &raw)) fail("CORE_USER_TOKEN");
    Handle token(raw);
    DWORD size = 0;
    GetTokenInformation(token.get(), TokenUser, nullptr, 0, &size);
    if (!size || size > 4096) fail("CORE_USER_SID");
    std::vector<unsigned char> bytes(size);
    if (!GetTokenInformation(token.get(), TokenUser, bytes.data(), size, &size)) fail("CORE_USER_SID");
    LPWSTR text = nullptr;
    if (!ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER *>(bytes.data())->User.Sid, &text)) fail("CORE_USER_SID");
    Local owner(text);
    return text;
}
std::string creationTime(HANDLE process) {
    FILETIME created = {}, exited = {}, kernel = {}, user = {};
    if (!GetProcessTimes(process, &created, &exited, &kernel, &user)) fail("CORE_PROCESS_IDENTITY");
    return std::to_string((static_cast<std::uint64_t>(created.dwHighDateTime) << 32) | created.dwLowDateTime);
}
std::string token() {
    std::array<unsigned char, 32> bytes{};
    if (BCryptGenRandom(nullptr, bytes.data(), static_cast<ULONG>(bytes.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0)
        fail("CORE_CREDENTIAL_RANDOM");
    constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    std::string result;
    unsigned value = 0, bits = 0;
    for (const auto byte : bytes) {
        value = (value << 8) | byte; bits += 8;
        while (bits >= 6) { bits -= 6; result += alphabet[(value >> bits) & 63]; }
        value &= (1U << bits) - 1;
    }
    if (bits) result += alphabet[(value << (6 - bits)) & 63];
    SecureZeroMemory(bytes.data(), bytes.size());
    return result;
}
bool sameToken(std::string_view left, std::string_view right) {
    if (left.size() != right.size()) return false;
    unsigned difference = 0;
    for (std::size_t i = 0; i < left.size(); ++i)
        difference |= static_cast<unsigned char>(left[i]) ^ static_cast<unsigned char>(right[i]);
    return difference == 0;
}
bool requestId(std::string_view value) {
    if (value.empty() || value.size() > 64) return false;
    for (const auto c : value)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.')) return false;
    return true;
}
bool samePath(const fs::path &left, const fs::path &right) { return isWithin(left, right) && isWithin(right, left); }
}
struct CoreInstance::State {
    RuntimeContext context;
    Handle hardware;
    bool owns_hardware = false;
    std::string auth;
    Json identity;
    mutable std::mutex mutex;
    explicit State(RuntimeContext value) : context(std::move(value)) {}
    ~State() {
        if (!auth.empty()) SecureZeroMemory(auth.data(), auth.size());
        if (owns_hardware && !ReleaseMutex(hardware.get())) std::fputs("CORE_HARDWARE_RELEASE_FAILED\n", stderr);
    }
};
CoreInstance::CoreInstance(RuntimeContext context, std::string_view adoptedCoreComponentId,
                           std::string_view captureCapabilitiesJson)
    : state_(std::make_unique<State>(std::move(context))) {
    const auto &ctx = state_->context;
    if (!ctx.start_paused || ctx.application_id != "AIMe2" || ctx.runtime_id != "r2") fail("CORE_INSTANCE_CONTEXT");
    const auto core = ctx.components.find("core");
    if (core == ctx.components.end() || core->second.component_id != adoptedCoreComponentId
            || core->second.artifact_sha256 != sha256File(currentExecutable())
            || !samePath(core->second.file, currentExecutable()) || !samePath(ctx.core_exe, currentExecutable())) fail("CORE_COMPONENT_IDENTITY");
    const auto capabilities = detail::objectFromJson(captureCapabilitiesJson);
    if (capabilities.at("schema") != "aime.v2.capture-capabilities.v1") fail("CORE_CAPTURE_SCHEMA");
    const auto sid = userSid();
    const auto sddl = L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;" + sid + L")";
    PSECURITY_DESCRIPTOR rawSecurity = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &rawSecurity, nullptr)) fail("CORE_PRIVATE_SECURITY");
    Local security(rawSecurity);
    SECURITY_ATTRIBUTES attributes = {sizeof(SECURITY_ATTRIBUTES), security.get(), FALSE};
    const auto name = L"Local\\AIMe2.Core." + pathFromUtf8(sha256Text(pathToUtf8(fs::path(sid))).substr(0, 32)).native() + L".hardware";
    state_->hardware.reset(CreateMutexW(&attributes, TRUE, name.c_str()));
    const auto mutexError = GetLastError();
    if (!state_->hardware) fail("CORE_HARDWARE_MUTEX");
    if (mutexError == ERROR_ALREADY_EXISTS) fail("CORE_HARDWARE_BUSY");
    state_->owns_hardware = true;
    requireWritablePath(ctx, ctx.state_root);
    std::error_code error;
    fs::create_directories(fs::path(detail::windowsApiPath(ctx.state_root)), error);
    if (error) fail("CORE_PRIVATE_DIRECTORY");
    checkedAbsolutePath(ctx.state_root);
    BOOL present = FALSE, defaulted = FALSE;
    PACL dacl = nullptr;
    if (!GetSecurityDescriptorDacl(security.get(), &present, &dacl, &defaulted) || !present || !dacl)
        fail("CORE_PRIVATE_SECURITY");
    for (const auto &path : {ctx.data_root / "state", ctx.data_root / "state/instances", ctx.state_root}) {
        requireWritablePath(ctx, path);
        if (!isWithin(ctx.state_root, path)) fail("CORE_PRIVATE_BOUNDARY");
        auto directory = detail::windowsApiPath(checkedAbsolutePath(path));
        if (SetNamedSecurityInfoW(directory.data(), SE_FILE_OBJECT,
                DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, nullptr, nullptr, dacl, nullptr) != ERROR_SUCCESS)
            fail("CORE_PRIVATE_DIRECTORY");
    }
    requireWritablePath(ctx, ctx.credentials_file);
    if (fs::exists(fs::path(detail::windowsApiPath(ctx.credentials_file)))) fail("CORE_CREDENTIALS_EXISTS");
    state_->auth = token();
    writeRuntimeJson(ctx, ctx.credentials_file, Json({{"schema", "aime.v2.credentials.v1"},
        {"instance_id", ctx.instance_id}, {"namespace_id", ctx.namespace_id}, {"auth_token", state_->auth}}).dump());
    Json components = Json::object();
    for (const auto *role : {"desktop", "core", "benchmark"}) {
        const auto component = ctx.components.find(role);
        components[role] = component == ctx.components.end() ? Json(nullptr) : Json(component->second.component_id);
    }
    state_->identity = {{"schema", "aime.v2.instance.v1"}, {"protocol_schema", controlProtocolSchema},
        {"application_id", ctx.application_id}, {"app_version", ctx.app_version}, {"runtime_id", ctx.runtime_id},
        {"mode", ctx.mode}, {"artifact_origin", ctx.artifact_origin}, {"workspace_id", ctx.workspace_id},
        {"dev_channel", ctx.dev_channel}, {"release_id", ctx.release_id}, {"test_run_id", ctx.test_run_id},
        {"build_id", ctx.build_id}, {"namespace_id", ctx.namespace_id}, {"instance_id", ctx.instance_id},
        {"component_ids", components}, {"core_artifact_sha256", core->second.artifact_sha256},
        {"core_pid", GetCurrentProcessId()}, {"process_creation_filetime", creationTime(GetCurrentProcess())},
        {"core_exe", pathToUtf8(currentExecutable())}, {"package_root", pathToUtf8(ctx.package_root)},
        {"model_sha256", sha256File(ctx.model_file)}, {"model_contract_sha256", sha256File(ctx.contracts_dir / "MODEL_CONTRACT.json")},
        {"parameter_manifest_sha256", sha256File(ctx.contracts_dir / "TRACKING_PARAMETERS.json")},
        {"settings_schema", ctx.settings_schema}, {"control_host", "127.0.0.1"}, {"capture_capabilities", capabilities}};
    publish("initializing");
}
CoreInstance::~CoreInstance() {
    try {
        if (state_->identity.at("stage") != "failed") publish("exited");
    } catch (const std::exception &) { std::fputs("CORE_INSTANCE_EXIT_WRITE_FAILED\n", stderr); }
}
void CoreInstance::publish(std::string_view stage, unsigned short port, std::string_view errorCode) {
    if (stage != "initializing" && stage != "self-test" && stage != "ready" && stage != "failed" && stage != "exited") fail("CORE_INSTANCE_STAGE");
    if ((stage == "ready" && (!port || port == 47639)) || (stage != "ready" && port)) fail("CORE_INSTANCE_PORT");
    if (errorCode.size() > 128) fail("CORE_INSTANCE_ERROR");
    std::scoped_lock lock(state_->mutex);
    auto identity = state_->identity;
    identity["stage"] = stage; identity["ready"] = stage == "ready";
    identity["control_port"] = port; identity["error_code"] = errorCode;
    writeRuntimeJson(state_->context, state_->context.state_root / "instance.json", identity.dump());
    state_->identity = std::move(identity);
}
std::string CoreInstance::identityJson() const { std::scoped_lock lock(state_->mutex); return state_->identity.dump(); }
AuthorizedRequest CoreInstance::authorize(std::string_view request) const {
    if (request.size() > 64 * 1024) fail("CONTROL_REQUEST_SIZE");
    auto value = detail::objectFromJson(request, "CONTROL");
    for (const auto *key : {"protocol_schema", "instance_id", "request_id", "auth_token"})
        if (!value.contains(key) || !value.at(key).is_string()) fail("CONTROL_ROUTE_FIELDS");
    if (value.at("protocol_schema").get<std::string>() != controlProtocolSchema) fail("CONTROL_PROTOCOL_SCHEMA");
    if (value.at("instance_id") != state_->context.instance_id) fail("CONTROL_INSTANCE_IDENTITY");
    if (!sameToken(value.at("auth_token").get<std::string>(), state_->auth)) fail("CONTROL_AUTHENTICATION");
    const auto id = value.at("request_id").get<std::string>();
    if (!requestId(id)) fail("CONTROL_REQUEST_ID");
    for (const auto *key : {"protocol_schema", "instance_id", "request_id", "auth_token"}) value.erase(key);
    return {id, value.dump()};
}
std::string CoreInstance::response(std::string_view id, std::string_view payload, std::size_t maximumBytes) const {
    if (!requestId(id) || !maximumBytes || maximumBytes > 8 * 1024 * 1024 || payload.size() > maximumBytes) fail("CONTROL_RESPONSE_SIZE");
    auto value = Json::parse(payload);
    if (!value.is_object() || value.contains("auth_token")) fail("CONTROL_RESPONSE_FIELDS");
    value["protocol_schema"] = controlProtocolSchema;
    value["instance_id"] = state_->context.instance_id; value["request_id"] = id;
    auto result = value.dump();
    if (result.find(state_->auth) != std::string::npos) fail("CONTROL_RESPONSE_FIELDS");
    if (result.size() + 1 > maximumBytes) fail("CONTROL_RESPONSE_SIZE");
    return result + '\n';
}
void verifyCoreIdentityJson(std::string_view text, const RuntimeContext &expected) {
    const auto value = detail::objectFromJson(text, "CONTROL");
    if (value.at("schema") != "aime.v2.instance.v1" || value.at("protocol_schema").get<std::string>() != controlProtocolSchema
            || value.contains("auth_token") || value.at("ready") != true || value.at("stage") != "ready"
            || value.at("control_host") != "127.0.0.1" || !value.at("control_port").is_number_unsigned()) fail("CONTROL_CORE_IDENTITY");
    const auto port = value.at("control_port").get<std::uint64_t>();
    if (!port || port > 65535 || port == 47639) fail("CONTROL_CORE_PORT");
    for (const auto &[key, wanted] : std::map<std::string, std::string>{
            {"application_id", expected.application_id}, {"app_version", expected.app_version}, {"runtime_id", expected.runtime_id},
            {"mode", expected.mode}, {"artifact_origin", expected.artifact_origin}, {"workspace_id", expected.workspace_id},
            {"dev_channel", expected.dev_channel}, {"release_id", expected.release_id}, {"test_run_id", expected.test_run_id},
            {"namespace_id", expected.namespace_id}, {"instance_id", expected.instance_id}, {"settings_schema", expected.settings_schema}})
        if (value.at(key) != wanted) fail("CONTROL_CORE_IDENTITY");
    const auto core = expected.components.at("core");
    if (value.at("component_ids").at("core") != core.component_id || value.at("core_artifact_sha256") != core.artifact_sha256
            || value.at("model_sha256") != sha256File(expected.model_file)
            || value.at("model_contract_sha256") != sha256File(expected.contracts_dir / "MODEL_CONTRACT.json")
            || value.at("parameter_manifest_sha256") != sha256File(expected.contracts_dir / "TRACKING_PARAMETERS.json")) fail("CONTROL_CORE_CONTRACT");
    if (expected.artifact_origin != "dev") {
        if (value.at("build_id") != expected.build_id) fail("CONTROL_FROZEN_BUILD");
        for (const auto &[role, component] : expected.components)
            if (value.at("component_ids").at(role) != component.component_id) fail("CONTROL_FROZEN_COMPONENT");
    }
    if (!samePath(pathFromUtf8(value.at("core_exe").get<std::string>()), expected.core_exe)
            || !samePath(pathFromUtf8(value.at("package_root").get<std::string>()), expected.package_root)) fail("CONTROL_CORE_IMAGE");
    if (!value.at("core_pid").is_number_unsigned()) fail("CONTROL_CORE_PID");
    const auto pid = value.at("core_pid").get<std::uint64_t>();
    if (!pid || pid > MAXDWORD) fail("CONTROL_CORE_PID");
    Handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, static_cast<DWORD>(pid)));
    if (!process || WaitForSingleObject(process.get(), 0) != WAIT_TIMEOUT
            || value.at("process_creation_filetime") != creationTime(process.get())) fail("CONTROL_CORE_PROCESS");
    std::array<wchar_t, 32768> image{};
    DWORD length = static_cast<DWORD>(image.size());
    if (!QueryFullProcessImageNameW(process.get(), 0, image.data(), &length)
            || !samePath(fs::path(std::wstring(image.data(), length)), expected.core_exe)) fail("CONTROL_CORE_IMAGE");
}
}
