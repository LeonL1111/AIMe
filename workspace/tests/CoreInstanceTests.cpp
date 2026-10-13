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
#include <objbase.h>
#include <fstream>
#include <iostream>
#include <regex>

namespace rt = aime::runtime;
using rt::detail::Json;
void require(bool value, const char *message) { if (!value) throw std::runtime_error(message); }
template<class F> void rejects(F operation, const char *code) {
    try { operation(); }
    catch (const std::runtime_error &error) {
        require(std::string_view(error.what()).starts_with(code), "Unexpected rejection code"); return;
    }
    throw std::runtime_error("Invalid instance operation accepted");
}
rt::RuntimeContext fixture(const rt::fs::path &root) {
    rt::RuntimeContext ctx;
    ctx.mode = "dev"; ctx.artifact_origin = "dev"; ctx.application_id = "AIMe2";
    ctx.app_version = "v2.1.1"; ctx.runtime_id = "r2"; ctx.workspace_id = "synthetic-workspace";
    ctx.dev_channel = "instance-contract-tests"; ctx.namespace_id = "dev:synthetic-workspace:instance-contract-tests";
    ctx.instance_id = "synthetic-instance"; ctx.build_id = rt::sha256Text("synthetic build");
    ctx.settings_schema = "aime.v2.desktop-settings.v1";
    ctx.core_exe = rt::currentExecutable(); ctx.package_root = ctx.core_exe.parent_path();
    ctx.data_root = root; ctx.state_root = root / "state/instances/synthetic-instance";
    ctx.credentials_file = ctx.state_root / "credentials.json";
    ctx.contracts_dir = root / "contracts"; ctx.model_file = root / "synthetic-model.bin";
    ctx.components["core"] = {rt::sha256Text("synthetic Core"), rt::sha256File(ctx.core_exe), ctx.core_exe};
    for (const auto &[file, bytes] : std::map<rt::fs::path, std::string>{
            {ctx.model_file, "synthetic model"}, {ctx.contracts_dir / "MODEL_CONTRACT.json", "{}"},
            {ctx.contracts_dir / "TRACKING_PARAMETERS.json", "{}"}}) {
        rt::requireWritablePath(ctx, file);
        rt::fs::create_directories(file.parent_path());
        if (!rt::fs::exists(file)) {
            std::ofstream stream(file, std::ios::binary); stream << bytes;
            require(static_cast<bool>(stream), "Fixture creation failed");
        }
    }
    return ctx;
}
void privateAcl(const rt::fs::path &path, bool directory) {
    PSECURITY_DESCRIPTOR security = nullptr;
    PACL acl = nullptr;
    auto name = rt::detail::windowsApiPath(path);
    require(GetNamedSecurityInfoW(name.data(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
        nullptr, nullptr, &acl, nullptr, &security) == ERROR_SUCCESS, "Private ACL read failed");
    struct Free { PSECURITY_DESCRIPTOR value; ~Free() { LocalFree(value); } } owner = {security};
    require(acl && acl->AceCount == 2, "Private ACL must contain exactly user/System");
    SECURITY_DESCRIPTOR_CONTROL control = 0;
    DWORD revision = 0;
    require(GetSecurityDescriptorControl(security, &control, &revision), "Private ACL control failed");
    if (directory) require(control & SE_DACL_PROTECTED, "Private directory inherits broad permissions");
    HANDLE token = nullptr;
    require(OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token), "Test user token failed");
    std::array<unsigned char, 4096> bytes{};
    DWORD size = 0;
    const auto read = GetTokenInformation(token, TokenUser, bytes.data(), static_cast<DWORD>(bytes.size()), &size);
    CloseHandle(token);
    require(read, "Test SID read failed");
    const auto user = reinterpret_cast<TOKEN_USER *>(bytes.data())->User.Sid;
    bool foundUser = false, foundSystem = false;
    for (DWORD i = 0; i < acl->AceCount; ++i) {
        void *raw = nullptr; require(GetAce(acl, i, &raw), "Private ACE read failed");
        const auto ace = static_cast<ACCESS_ALLOWED_ACE *>(raw);
        require(ace->Header.AceType == ACCESS_ALLOWED_ACE_TYPE, "Unexpected private ACE");
        const auto sid = reinterpret_cast<PSID>(&ace->SidStart);
        if (EqualSid(sid, user)) foundUser = true;
        else if (IsWellKnownSid(sid, WinLocalSystemSid)) foundSystem = true;
        else throw std::runtime_error("Private ACL grants another principal");
    }
    require(foundUser && foundSystem, "Private ACL principals incomplete");
}
constexpr std::string_view capabilities = R"({"schema":"aime.v2.capture-capabilities.v1","samples_schema":"aime.benchmark.samples","samples_version":"1.0.0","samples_definition_sha256":"6b9c3f14b803dafadd39fe5bf9aa2ab1b175835cc7a5b3f30f15261759ccc4fc","commands":["get_status","start_tracking_trace","stop_tracking_trace","drain_tracking_trace","drain_acquisition_trace","drain_raw_input_trace"]})";
int wmain(int argc, wchar_t **argv) {
    try {
        if (argc == 3 && std::wstring_view(argv[1]) == L"--duplicate") {
            auto ctx = fixture(rt::checkedAbsolutePath(argv[2]));
            try { rt::CoreInstance instance(ctx, ctx.components.at("core").component_id, capabilities); }
            catch (const std::runtime_error &error) { return std::string_view(error.what()) == "CORE_HARDWARE_BUSY" ? 42 : 43; }
            return 44;
        }
        GUID id;
        require(SUCCEEDED(CoCreateGuid(&id)), "Fixture UUID failed");
        wchar_t uuid[40]; require(StringFromGUID2(id, uuid, 40) > 0, "Fixture UUID format failed");
        auto ctx = fixture(rt::pathFromUtf8(AIME_INSTANCE_FIXTURE_ROOT) / std::wstring(uuid + 1, 36));
        const auto component = ctx.components.at("core").component_id;
        {
            rt::CoreInstance instance(ctx, component, capabilities);
            privateAcl(ctx.state_root, true); privateAcl(ctx.credentials_file, false);
            const auto credentials = rt::detail::objectFromFile(ctx.credentials_file);
            const auto auth = credentials.at("auth_token").get<std::string>();
            require(std::regex_match(auth, std::regex("[A-Za-z0-9_-]{43}")), "Credential encoding/entropy length wrong");
            require(instance.identityJson().find(auth) == std::string::npos, "Identity leaked credentials");
            auto other = ctx; other.namespace_id = "dev:another-workspace:other-channel";
            rejects([&] { rt::CoreInstance duplicate(other, component, capabilities); }, "CORE_HARDWARE_BUSY");
            auto command = L"\"" + rt::currentExecutable().native() + L"\" --duplicate \"" + ctx.data_root.native() + L"\"";
            STARTUPINFOW startup = {}; startup.cb = sizeof(startup);
            PROCESS_INFORMATION child = {};
            require(CreateProcessW(rt::currentExecutable().c_str(), command.data(), nullptr, nullptr, FALSE,
                CREATE_NO_WINDOW, nullptr, nullptr, &startup, &child), "Duplicate child launch failed");
            CloseHandle(child.hThread);
            const auto wait = WaitForSingleObject(child.hProcess, 10000);
            DWORD exit = 0; const auto readExit = GetExitCodeProcess(child.hProcess, &exit);
            CloseHandle(child.hProcess);
            require(wait == WAIT_OBJECT_0 && readExit && exit == 42, "Cross-process hardware exclusion failed");
            rejects([&] { instance.publish("ready", 47639); }, "CORE_INSTANCE_PORT");
            instance.publish("ready", 50001);
            rt::verifyCoreIdentityJson(instance.identityJson(), ctx);
            auto newGui = ctx; newGui.build_id = rt::sha256Text("new GUI build");
            newGui.components["desktop"] = {rt::sha256Text("new GUI"), rt::sha256Text("GUI artifact"), {}};
            rt::verifyCoreIdentityJson(instance.identityJson(), newGui);
            auto changedCore = ctx; changedCore.components["core"].component_id = rt::sha256Text("new Core");
            rejects([&] { rt::verifyCoreIdentityJson(instance.identityJson(), changedCore); }, "CONTROL_CORE_CONTRACT");
            auto identity = Json::parse(instance.identityJson());
            identity["process_creation_filetime"] = "0";
            rejects([&] { rt::verifyCoreIdentityJson(identity.dump(), ctx); }, "CONTROL_CORE_PROCESS");
            Json request = {{"protocol_schema", rt::controlProtocolSchema}, {"instance_id", ctx.instance_id},
                {"request_id", "request-1"}, {"auth_token", auth}, {"command", "pause"}};
            const auto routed = instance.authorize(request.dump());
            require(routed.request_id == "request-1" && Json::parse(routed.payload_json) == Json({{"command", "pause"}}), "Route stripping altered business payload");
            auto bad = request; bad["auth_token"] = std::string(43, 'x');
            rejects([&] { instance.authorize(bad.dump()); }, "CONTROL_AUTHENTICATION");
            bad = request; bad["instance_id"] = "old-instance";
            rejects([&] { instance.authorize(bad.dump()); }, "CONTROL_INSTANCE_IDENTITY");
            bad = request; bad["protocol_schema"] = "old-protocol";
            rejects([&] { instance.authorize(bad.dump()); }, "CONTROL_PROTOCOL_SCHEMA");
            rejects([&] { instance.authorize("{\"auth_token\":\"x\",\"auth_token\":\"y\"}"); }, "CONTROL_JSON_DUPLICATE_KEY");
            rejects([&] { instance.authorize(std::string(65537, ' ')); }, "CONTROL_REQUEST_SIZE");
            const auto response = Json::parse(instance.response(routed.request_id, "{\"ok\":true,\"revision\":9007199254740993}"));
            require(response.at("revision").get<std::uint64_t>() == 9007199254740993ULL, "Response lost integer precision");
            rejects([&] { instance.response(routed.request_id, "{\"auth_token\":\"secret\"}"); }, "CONTROL_RESPONSE_FIELDS");
            rejects([&] { instance.response(routed.request_id, Json({{"message", auth}}).dump()); }, "CONTROL_RESPONSE_FIELDS");
            rejects([&] { instance.response(routed.request_id, "{\"ok\":true}", 10); }, "CONTROL_RESPONSE_SIZE");
        }
        require(rt::detail::objectFromFile(ctx.state_root / "instance.json").at("stage") == "exited", "Exit stage not persisted");
        rejects([&] { rt::CoreInstance replay(ctx, component, capabilities); }, "CORE_CREDENTIALS_EXISTS");
        auto frozen = fixture(ctx.data_root / "frozen-candidate");
        frozen.mode = "test"; frozen.artifact_origin = "candidate"; frozen.dev_channel.clear();
        frozen.test_run_id = "synthetic-candidate"; frozen.namespace_id = "test:synthetic:candidate";
        frozen.release_id = "v2.1.1-b" + frozen.build_id.substr(0, 16);
        frozen.components["desktop"] = {rt::sha256Text("frozen GUI"), rt::sha256Text("GUI bytes"), {}};
        frozen.components["benchmark"] = {rt::sha256Text("frozen worker"), rt::sha256Text("worker bytes"), {}};
        {
            rt::CoreInstance candidate(frozen, component, capabilities);
            candidate.publish("ready", 50002);
            rt::verifyCoreIdentityJson(candidate.identityJson(), frozen);
            auto otherBuild = frozen; otherBuild.build_id = rt::sha256Text("another frozen build");
            rejects([&] { rt::verifyCoreIdentityJson(candidate.identityJson(), otherBuild); }, "CONTROL_FROZEN_BUILD");
            auto otherGui = frozen; otherGui.components["desktop"].component_id = rt::sha256Text("another frozen GUI");
            rejects([&] { rt::verifyCoreIdentityJson(candidate.identityJson(), otherGui); }, "CONTROL_FROZEN_COMPONENT");
            require(rt::detail::objectFromFile(frozen.credentials_file).at("auth_token")
                    != rt::detail::objectFromFile(ctx.credentials_file).at("auth_token"), "Credentials must rotate between launches");
        }
        std::cout << "Core instance contracts passed: private ACL, CSPRNG, cross-process mutex, identity and authenticated routing.\n";
        return 0;
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
