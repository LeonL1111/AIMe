# WindowsChildProcess

`aime::desktop::WindowsChildProcess` is a synchronous Windows process-handle owner without Qt or GPU dependencies. It starts an explicit image or opens a verified existing peer. Its destructor closes the handle and leaves the process alive.

| Type | Fields |
| --- | --- |
| `ChildProcessLaunch` | Validated `runtime::RuntimeContext context`; absolute `fs::path executable` and `working_directory`; `std::vector<std::wstring> arguments`; explicit `std::map<std::wstring, std::wstring> environment`; optional `fs::path stdout_file` and `stderr_file` under `context.logs_root`. |
| `ChildProcessIdentity` | `std::uint32_t pid`, `std::uint64_t creation_filetime`, canonical `fs::path executable`. Creation time is the exact native FILETIME value. |

| API | Contract |
| --- | --- |
| `static WindowsChildProcess launch(const ChildProcessLaunch &options)` | Requires a regular executable in the context package/runtime tree and an existing absolute working directory. Uses explicit `lpApplicationName`, Windows CRT argument quoting, a Unicode environment and a three-standard-handle whitelist. Starts suspended, obtains and validates identity, then resumes. Initialization failure terminates only this newly created process handle. |
| `static WindowsChildProcess openPeer(const ChildProcessIdentity &expected)` | Opens query/synchronize rights, requires a live process with matching PID creation time and image, and marks the handle as non-owned. Does not infer identity from a process name or PID alone. |
| `static std::optional<WindowsChildProcess> observePeer(const ChildProcessIdentity &expected)` | Returns an independently verified live peer, or nullopt when the PID is absent or the process has exited. Live creation-time/image mismatches, access failures and invalid identities remain errors; callers must not infer ownership from absence. |
| `~WindowsChildProcess()` | Closes the retained process handle without terminating it. |
| `WindowsChildProcess(WindowsChildProcess &&) noexcept` / `WindowsChildProcess &operator=(WindowsChildProcess &&) noexcept` | Transfer handle ownership; the moved-from value is closed. Assignment closes the previous handle without terminating that process. |
| `const ChildProcessIdentity &identity() const` | Returns the retained verified identity while the handle owner is open. |
| `bool isOwned() const noexcept` | True only for a handle returned by this object's launch path. |
| `void *handle() const noexcept` | Borrows the real Windows process HANDLE for event notification; null after close. Never close the borrowed handle. |
| `std::optional<std::uint32_t> exitCode() const` | Polls handle signaling without waiting. Empty means running; a signaled process may legitimately return 259. |
| `void terminateOwned(std::uint32_t exitCode)` | TerminateProcess on an owned retained handle only. Non-owned peers reject this operation. Already exited owned processes are left unchanged. |
| `void close() noexcept` | Releases the handle without termination; idempotent. |

Copy operations are deleted. The owner serializes access; methods do not race with move, close or destruction. Identity references and borrowed handles end at close/move/destruction.

Arguments preserve empty values, whitespace, quotes and trailing backslashes. Text rejects embedded NUL and malformed UTF-16. Arguments are limited to 256 and the encoded command to 32,766 characters. Environment keys are unique under Windows ordinal case-insensitive comparison; at most 256 entries and 32,767 characters including termination are accepted. Environment and command contents are excluded from error messages.

Standard input defaults to NUL. Standard output/error also default to NUL, so background progress does not depend on a GUI draining a pipe. Explicit test/diagnostic files require a writable logs path and a regular non-reparse, single-link file. Only duplicated standard handles are inheritable and included in STARTUPINFOEX. No credential, socket or GUI handle is inherited. The wrapper creates no kill-on-parent-close job.

## Usage example

```cpp
#include "WindowsChildProcess.hpp"

void releaseToBackground(const aime::desktop::ChildProcessLaunch &options) {
    auto process = aime::desktop::WindowsChildProcess::launch(options);
    process.close();
}
```
