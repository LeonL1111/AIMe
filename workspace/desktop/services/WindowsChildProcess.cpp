/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "WindowsChildProcess.hpp"
#include "WindowsPath.hpp"
#include <windows.h>
#include <algorithm>
#include <array>
#include <stdexcept>
#include <utility>

namespace aime::desktop {
namespace {
[[noreturn]] void fail(const char *operation, DWORD error = GetLastError()) {
    throw std::runtime_error(std::string(operation) + ":" + std::to_string(error));
}
struct Closer { void operator()(void *value) const noexcept { CloseHandle(value); } };
using Handle = std::unique_ptr<void, Closer>;
Handle checkedHandle(HANDLE value, const char *code) {
    if (!value || value == INVALID_HANDLE_VALUE) fail(code);
    return Handle(value);
}
std::uint64_t creationTime(HANDLE process) {
    FILETIME created = {}, exited = {}, kernel = {}, user = {};
    if (!GetProcessTimes(process, &created, &exited, &kernel, &user)) fail("PROCESS_CREATION_TIME");
    return (static_cast<std::uint64_t>(created.dwHighDateTime) << 32) | created.dwLowDateTime;
}
runtime::fs::path image(HANDLE process) {
    std::array<wchar_t, 32768> bytes{};
    DWORD length = static_cast<DWORD>(bytes.size());
    if (!QueryFullProcessImageNameW(process, 0, bytes.data(), &length)) fail("PROCESS_IMAGE");
    return runtime::checkedAbsolutePath(runtime::detail::ordinaryWindowsPath(runtime::fs::path(std::wstring(bytes.data(), length))));
}
bool samePath(const runtime::fs::path &left, const runtime::fs::path &right) {
    return runtime::isWithin(left, right) && runtime::isWithin(right, left);
}
void validateText(std::wstring_view value) {
    if (value.find(L'\0') != std::wstring_view::npos || value.size() > 32766) fail("PROCESS_TEXT", ERROR_INVALID_PARAMETER);
    if (!value.empty()) runtime::pathToUtf8(runtime::fs::path(value));
}
std::wstring quote(std::wstring_view value) {
    validateText(value);
    std::wstring result = L"\"";
    std::size_t backslashes = 0;
    for (const auto c : value) {
        if (c == L'\\') { ++backslashes; continue; }
        result.append(c == L'\"' ? 2 * backslashes + 1 : backslashes, L'\\');
        backslashes = 0; result += c;
    }
    result.append(2 * backslashes, L'\\'); result += L'\"';
    return result;
}
std::vector<wchar_t> environmentBlock(const std::map<std::wstring, std::wstring> &values) {
    if (values.empty() || values.size() > 256) fail("PROCESS_ENVIRONMENT", ERROR_INVALID_PARAMETER);
    std::vector<std::pair<std::wstring, std::wstring>> sorted(values.begin(), values.end());
    const auto compare = [](const auto &left, const auto &right) {
        return CompareStringOrdinal(left.first.c_str(), static_cast<int>(left.first.size()),
            right.first.c_str(), static_cast<int>(right.first.size()), TRUE);
    };
    for (const auto &[key, value] : sorted) {
        validateText(key); validateText(value);
        if (key.empty() || key.find(L'=') != std::wstring::npos) fail("PROCESS_ENVIRONMENT", ERROR_INVALID_PARAMETER);
    }
    std::sort(sorted.begin(), sorted.end(), [&](const auto &left, const auto &right) { return compare(left, right) == CSTR_LESS_THAN; });
    std::vector<wchar_t> result;
    for (std::size_t index = 0; index < sorted.size(); ++index) {
        if (index && compare(sorted[index - 1], sorted[index]) == CSTR_EQUAL) fail("PROCESS_ENVIRONMENT_DUPLICATE", ERROR_INVALID_PARAMETER);
        const auto entry = sorted[index].first + L"=" + sorted[index].second;
        if (result.size() + entry.size() + 2 > 32767) fail("PROCESS_ENVIRONMENT_SIZE", ERROR_INVALID_PARAMETER);
        result.insert(result.end(), entry.begin(), entry.end()); result.push_back(L'\0');
    }
    result.push_back(L'\0'); return result;
}
Handle standardHandle(const ChildProcessLaunch &options, const runtime::fs::path &file, bool input) {
    std::wstring name = L"NUL";
    if (!file.empty()) {
        runtime::requireWritablePath(options.context, file);
        if (!runtime::isWithin(file, options.context.logs_root)) fail("PROCESS_LOG_BOUNDARY", ERROR_INVALID_PARAMETER);
        if (!runtime::fs::is_directory(file.parent_path())) fail("PROCESS_LOG_DIRECTORY", ERROR_PATH_NOT_FOUND);
        name = runtime::detail::windowsApiPath(file);
    }
    auto source = checkedHandle(CreateFileW(name.c_str(), input ? GENERIC_READ : FILE_APPEND_DATA,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, file.empty() ? OPEN_EXISTING : OPEN_ALWAYS,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr), "PROCESS_STANDARD_HANDLE");
    if (!file.empty()) {
        BY_HANDLE_FILE_INFORMATION information = {};
        if (!GetFileInformationByHandle(source.get(), &information) || information.nNumberOfLinks > 1
                || (information.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
            fail("PROCESS_LOG_FILE", ERROR_INVALID_DATA);
        runtime::requireWritablePath(options.context, file);
    }
    HANDLE duplicate = nullptr;
    if (!DuplicateHandle(GetCurrentProcess(), source.get(), GetCurrentProcess(), &duplicate, 0, TRUE, DUPLICATE_SAME_ACCESS)) fail("PROCESS_STANDARD_DUPLICATE");
    return checkedHandle(duplicate, "PROCESS_STANDARD_DUPLICATE");
}
}
struct WindowsChildProcess::State {
    Handle process;
    ChildProcessIdentity identity;
    bool owned = false;
};
WindowsChildProcess::WindowsChildProcess(std::unique_ptr<State> state) : state_(std::move(state)) {}
WindowsChildProcess::~WindowsChildProcess() = default;
WindowsChildProcess::WindowsChildProcess(WindowsChildProcess &&) noexcept = default;
WindowsChildProcess &WindowsChildProcess::operator=(WindowsChildProcess &&) noexcept = default;
WindowsChildProcess WindowsChildProcess::launch(const ChildProcessLaunch &options) {
    const auto executable = runtime::checkedAbsolutePath(options.executable);
    const auto directory = runtime::checkedAbsolutePath(options.working_directory);
    if (!runtime::isWithin(executable, options.context.package_root) && !runtime::isWithin(executable, options.context.runtime_root)) fail("PROCESS_EXECUTABLE_BOUNDARY", ERROR_INVALID_PARAMETER);
    if (!runtime::fs::is_regular_file(executable) || !runtime::fs::is_directory(directory)) fail("PROCESS_LAUNCH_PATH", ERROR_FILE_NOT_FOUND);
    if (options.arguments.size() > 256) fail("PROCESS_ARGUMENT_COUNT", ERROR_INVALID_PARAMETER);
    auto command = quote(executable.native());
    for (const auto &argument : options.arguments) {
        command += L' '; command += quote(argument);
        if (command.size() > 32766) fail("PROCESS_COMMAND_SIZE", ERROR_INVALID_PARAMETER);
    }
    auto environment = environmentBlock(options.environment);
    auto input = standardHandle(options, {}, true);
    auto output = standardHandle(options, options.stdout_file, false);
    auto error = standardHandle(options, options.stderr_file, false);
    const std::array<HANDLE, 3> inherited = {input.get(), output.get(), error.get()};
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    if (!size || size > 65536) fail("PROCESS_ATTRIBUTES");
    std::vector<unsigned char> buffer(size);
    auto attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(buffer.data());
    if (!InitializeProcThreadAttributeList(attributes, 1, 0, &size)) fail("PROCESS_ATTRIBUTES");
    struct Cleanup { LPPROC_THREAD_ATTRIBUTE_LIST value; ~Cleanup() { DeleteProcThreadAttributeList(value); } } cleanup = {attributes};
    if (!UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
        const_cast<HANDLE *>(inherited.data()), sizeof(inherited), nullptr, nullptr)) fail("PROCESS_HANDLE_LIST");
    STARTUPINFOEXW startup = {};
    startup.StartupInfo.cb = sizeof(startup); startup.lpAttributeList = attributes;
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = input.get(); startup.StartupInfo.hStdOutput = output.get(); startup.StartupInfo.hStdError = error.get();
    PROCESS_INFORMATION result = {};
    if (!CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, TRUE,
        CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT | CREATE_SUSPENDED,
        environment.data(), directory.c_str(), &startup.StartupInfo, &result)) fail("PROCESS_CREATE");
    auto process = checkedHandle(result.hProcess, "PROCESS_HANDLE");
    auto thread = checkedHandle(result.hThread, "PROCESS_THREAD_HANDLE");
    try {
        auto state = std::make_unique<State>();
        state->identity = {result.dwProcessId, creationTime(process.get()), image(process.get())};
        if (!samePath(state->identity.executable, executable)) fail("PROCESS_IMAGE_MISMATCH", ERROR_INVALID_DATA);
        if (ResumeThread(thread.get()) == static_cast<DWORD>(-1)) fail("PROCESS_RESUME");
        state->process = std::move(process); state->owned = true;
        return WindowsChildProcess(std::move(state));
    } catch (...) {
        if (!TerminateProcess(process.get(), ERROR_INVALID_DATA)) fail("PROCESS_ROLLBACK");
        throw;
    }
}
WindowsChildProcess WindowsChildProcess::openPeer(const ChildProcessIdentity &expected) {
    auto process = observePeer(expected);
    if (!process) fail("PROCESS_PEER_IDENTITY", ERROR_INVALID_DATA);
    auto peer = std::move(*process);
    return peer;
}
std::optional<WindowsChildProcess> WindowsChildProcess::observePeer(const ChildProcessIdentity &expected) {
    if (!expected.pid || !expected.creation_filetime) fail("PROCESS_PEER_IDENTITY", ERROR_INVALID_PARAMETER);
    const auto raw = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, expected.pid);
    if (!raw && GetLastError() == ERROR_INVALID_PARAMETER) return std::nullopt;
    auto process = checkedHandle(raw, "PROCESS_PEER_OPEN");
    const auto wait = WaitForSingleObject(process.get(), 0);
    if (wait == WAIT_OBJECT_0) return std::nullopt;
    if (wait != WAIT_TIMEOUT) fail("PROCESS_WAIT");
    if (creationTime(process.get()) != expected.creation_filetime
            || !samePath(image(process.get()), expected.executable)) fail("PROCESS_PEER_IDENTITY", ERROR_INVALID_DATA);
    auto state = std::make_unique<State>(); state->process = std::move(process); state->identity = expected;
    return WindowsChildProcess(std::move(state));
}
const ChildProcessIdentity &WindowsChildProcess::identity() const {
    if (!state_) fail("PROCESS_HANDLE_CLOSED", ERROR_INVALID_HANDLE);
    return state_->identity;
}
bool WindowsChildProcess::isOwned() const noexcept { return state_ && state_->owned; }
void *WindowsChildProcess::handle() const noexcept { return state_ ? state_->process.get() : nullptr; }
std::optional<std::uint32_t> WindowsChildProcess::exitCode() const {
    if (!state_) fail("PROCESS_HANDLE_CLOSED", ERROR_INVALID_HANDLE);
    const auto wait = WaitForSingleObject(state_->process.get(), 0);
    if (wait == WAIT_TIMEOUT) return std::nullopt;
    if (wait != WAIT_OBJECT_0) fail("PROCESS_WAIT");
    DWORD code = 0;
    if (!GetExitCodeProcess(state_->process.get(), &code)) fail("PROCESS_EXIT_CODE");
    return code;
}
void WindowsChildProcess::terminateOwned(std::uint32_t code) {
    if (!state_ || !state_->owned) fail("PROCESS_NOT_OWNED", ERROR_ACCESS_DENIED);
    if (exitCode()) return;
    if (!TerminateProcess(state_->process.get(), code)) fail("PROCESS_TERMINATE");
}
void WindowsChildProcess::close() noexcept { state_.reset(); }
}
