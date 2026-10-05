/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once
#include "RuntimeContext.hpp"
#include <memory>
#include <optional>

namespace aime::desktop {
struct ChildProcessLaunch {
    runtime::RuntimeContext context;
    runtime::fs::path executable;
    runtime::fs::path working_directory;
    std::vector<std::wstring> arguments;
    std::map<std::wstring, std::wstring> environment;
    runtime::fs::path stdout_file;
    runtime::fs::path stderr_file;
};
struct ChildProcessIdentity {
    std::uint32_t pid = 0;
    std::uint64_t creation_filetime = 0;
    runtime::fs::path executable;
};
class WindowsChildProcess final {
public:
    static WindowsChildProcess launch(const ChildProcessLaunch &options);
    static WindowsChildProcess openPeer(const ChildProcessIdentity &expected);
    static std::optional<WindowsChildProcess> observePeer(const ChildProcessIdentity &expected);
    ~WindowsChildProcess();
    WindowsChildProcess(WindowsChildProcess &&) noexcept;
    WindowsChildProcess &operator=(WindowsChildProcess &&) noexcept;
    WindowsChildProcess(const WindowsChildProcess &) = delete;
    WindowsChildProcess &operator=(const WindowsChildProcess &) = delete;
    const ChildProcessIdentity &identity() const;
    bool isOwned() const noexcept;
    void *handle() const noexcept;
    std::optional<std::uint32_t> exitCode() const;
    void terminateOwned(std::uint32_t exitCode);
    void close() noexcept;
private:
    struct State;
    explicit WindowsChildProcess(std::unique_ptr<State> state);
    std::unique_ptr<State> state_;
};
}
