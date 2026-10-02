# CoreSupervisor

`aime::desktop::CoreSupervisor` is a QObject facade over WindowsChildProcess. It uses Qt Core's QWinEventNotifier to observe the real process handle asynchronously. It does not implement TCP handshake or Profile activation.

| API | Behavior |
| --- | --- |
| `explicit CoreSupervisor(QObject *parent = nullptr)` | Creates an inactive supervisor with a child single-shot deadline timer. |
| `~CoreSupervisor()` | Stops the timer, disables the notifier and closes retained handles without terminating the child. |
| `bool start(const ChildProcessLaunch &options)` | Requires no active process and the context's actual Core image/artifact SHA. Creates and watches the child. Reports startup failure through `operationFailed`; rolls back only a newly created owned process if watcher setup fails. |
| `bool attach(const ChildProcessIdentity &identity)` | Opens and watches a verified live peer without termination ownership. |
| `bool cancelOwned(std::uint32_t exitCode = 1)` | Requests force termination of the retained owned process; completion remains asynchronous. Attached peers reject force termination. |
| `bool terminateOwnedAfter(int milliseconds, std::uint32_t exitCode = 1)` | Arms a 1–120,000 ms owned-process termination deadline. Does not block the UI thread. |
| `void disarmDeadline()` | Stops the pending deadline. |
| `void detach()` | Disables notification and releases the process handle without termination. |
| `bool hasProcess() const noexcept` | Reports whether a process handle remains under observation. |
| `bool isOwned() const noexcept` | Reports launch ownership rather than mere observation. |
| `std::optional<ChildProcessIdentity> identity() const` | Returns a copy of the retained identity, or empty when disconnected. |

| Signal | Meaning |
| --- | --- |
| `void processStarted(quint32 pid, const QString &creationFiletime)` | A created/attached process has a retained verified handle; not a Core-ready handshake. Creation time is a decimal string. |
| `void processExited(quint32 exitCode)` | The process handle signaled and its exact exit code was read. The notifier has been disabled and the handle closed before emission. |
| `void operationFailed(const QString &code)` | A startup, ownership, deadline or process observation operation failed explicitly. |

Create, use and destroy on the GUI thread. QObject parent ownership covers the timer/notifier; the native owner covers the handle. Do not move the facade to a different thread or overlap calls/destruction. Copy/move follow QObject's deleted-copy ownership semantics. Notifier identity guards stale callbacks, and disabled notifiers are deleted through Qt's deferred deletion. A signaled process emits one exit notification.

Shutdown policy belongs to the controller: first request normal protocol shutdown, then arm a deadline only for an already identified owned handle. Destructor/detach provide background continuation. A11's controlled child tests cover argument/environment/handle isolation, PID creation mismatch, non-owned cancellation, notifier rearm, deadlines, parent exit and handle bounds.

## Usage example

```cpp
#include "CoreSupervisor.hpp"

bool startCore(aime::desktop::CoreSupervisor &supervisor,
               const aime::desktop::ChildProcessLaunch &options) {
    return supervisor.start(options);
}
```
