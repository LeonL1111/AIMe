# ControlClient

`isAttaching()` 从 `attach()` 开始到首个已验证状态返回期间为 true，包括身份已认证但状态尚未确认的阶段；断开、失败或状态确认后为 false。

`parametersRequestedAt()` 返回当前已验证参数快照对应请求的单调时钟起始时刻；断开后为空时刻。后续请求开始不会改变既有快照的时刻，消费者可据此排除重要生命周期事件之前发出的在途读取。

## Benchmark capabilities and protection

`refreshBenchmarkCapabilities()` requests the authenticated original get_benchmark_capabilities command. `benchmarkCapabilitiesReady(const QByteArray &)` returns its verified collection schema and fields separately; the ordinary command acknowledgement settles controller pending state, while the status snapshot remains unchanged. Worker negotiation validates the concrete field set.

`setBenchmarkProtected(bool)` controls the GUI's preparation/active-session guard; `benchmarkProtected() const noexcept` reads it. Activation cancels queued commands and rejects subsequent mutators, including parameter CAS, while capability reads and the nine original preview commands remain allowed. The worker independently owns the original Core parameter lease and heartbeat.

The nine original preview commands are whitelisted through PreviewOptions. `sendCommand` requires a QVariant Bool, rejects numeric/string coercion and emits a JSON boolean. Preview responses remain complete status acknowledgements. Existing pending, rejection, uncertainty and status reconciliation rules apply; an uncertain write is never automatically retried.

## Parameter snapshots

`refreshParameters()` queues a coalesced read of the original `get_tracking_parameters` command. At most one read is in flight and one further read is pending. It shares the authenticated route and 1 MiB frame limit; parameter reads use the separate 2000 ms default large-response/handshake budget. They do not overwrite status or acknowledge writes.

`parametersReady(QByteArray)` carries a stable response copy; `parametersJson()` returns the last routed snapshot, cleared on disconnect. ParameterEditModel checks all133 values, manifest/canonical SHA and exact uint64 revision before adopting it. Status reconciliation and control commands retain priority.

`applyParameters(uint64_t baseRevision, const QByteArray &parametersJson)` validates all133 typed values with Native ProfileCodec, then queues the original CAS command on the same authenticated channel. It preserves exact integer revision and double encoding. The source is fixed to `qt-profile`; callers cannot inject route fields or bypass the queue through `sendCommand`.

The original parameter ack has revision/manifest/profile/lock fields, independently of ordinary status. `commandAck` carries it without changing `statusJson` or inventing runtime values. A subsequent parameter read is coalesced automatically. Parameter CAS uses the separate large-response budget. After an unconfirmed CAS, writes are blocked until a parameter snapshot is read; the client does not retry the mutation. The operation coordinator must still verify expected hashes/revision and decide whether disk saving is permitted.

`sendCommand` carries the existing action-binding commands and `set_hotkey_key_tracking_toggle` with nonempty, NUL-free strings of at most64 UTF-8 bytes. `supportsKeyTrackingToggle()` reports the authenticated `key_tracking_toggle.v1` capability. `configureKeyTracking` sends the complete supported action set and the tracking trigger through the existing atomic command; peers without the new capability receive the previous action set. The coordinator validates complete Settings preferences before submission, and Core retains grammar and conflict validation. Each accepted response is still an authoritative status ack.

## Class Overview

`aime::desktop::ControlClient` provides authenticated asynchronous identity/status/parameter reads and controlled runtime commands for an identified AIMe v2 Core. It verifies ready identity first. Development contexts permit an independently rebuilt GUI; candidate and release contexts require frozen component identity.

## Project Structure and Dependencies

The class is defined in `ControlClient.hpp` and `ControlClient.cpp`. It uses Qt Core/Network, `CoreSupervisor`, the common `RuntimeContext`/`CoreInstance` validators, Native ProfileCodec from `aime_config` and the frozen nlohmann/json parser. It links no inference runtime.

## Class Hierarchy and Role

`QObject` → `ControlClient`. The service owns its socket, deadline timer and a non-owning Core process observer. It has no UI widgets.

## Public Constants

| Constant | Value | Meaning |
| --- | --- | --- |
| `interactionTimeout` | 350 milliseconds | Default status request deadline |
| `handshakeTimeout` | 2000 milliseconds | Default identity handshake deadline |
| `maximumRequestBytes` | 65536 | Request including LF |
| `maximumResponseBytes` | 1048576 | Response including LF |

## Signals

| Signal | Meaning |
| --- | --- |
| `identityReady(const QByteArray &identityJson)` | Verified ready identity as canonical UTF-8 JSON |
| `statusReady(const QByteArray &statusJson)` | Authenticated status with its v2 route fields; integer types are preserved |
| `operationFailed(const QString &code)` | Stable diagnostic code; connection state and pending requests are cleared |

Signal arguments are independent snapshots, so a receiver can disconnect or request another status without altering arguments delivered to other receivers. Failure diagnostics contain neither credentials nor raw response/parser text.

## Public Methods

| Method | Behavior |
| --- | --- |
| `ControlClient(QObject *parent = nullptr)` | Creates the timer and process observer |
| `attach(const RuntimeContext &context)` | Accepts a validated context, checks the ready instance file, actual Core artifact, process identity and private credentials, then starts a handshake; returns whether initiation succeeded |
| `refreshStatus()` | Requests status after identity is verified; repeated requests while busy coalesce into one pending refresh; returns false while disconnected |
| `disconnectCore()` | Cancels requests, clears snapshots/credentials and releases the peer handle |
| `setTimeouts(std::chrono::milliseconds interaction, std::chrono::milliseconds handshake)` | Changes budgets while inactive; accepts 1–10000 ms interaction and 1–120000 ms handshake, otherwise throws |
| `isConnected() const` | Returns whether the identity handshake is currently verified |
| `identityJson() const` | Returns the verified identity snapshot |
| `statusJson() const` | Returns the latest verified status snapshot |

`attach` returns before TCP completion. A successful identity handshake emits `identityReady`, then automatically reads status. `isConnected()` becomes false after any transport, process or validation failure. Reconnection requires an explicit new `attach`.

## Ownership and Lifecycle

QObject parenting owns timers and sockets. Completed sockets are disconnected from callbacks, aborted and deleted with `deleteLater`. `CoreSupervisor` holds a query/synchronize peer handle; disconnecting or destroying this client does not terminate Core. Stored credential bytes are cleared on disconnect/destruction and credentials are not exposed through the API.

## Thread Safety

All public methods and destruction belong to the object's owning thread, normally the GUI thread. Methods reject calls from another thread. Network progress is driven by Qt signals and timer deadlines; no synchronous socket wait is used.

## Inter-Class Interactions

`RuntimeContext` defines the exact instance, credential and artifact paths. `verifyCoreIdentityJson` checks modes, namespaces, actual Core component, model/parameter hashes and PID/creation FILETIME/image. `CoreSupervisor` observes process exit without taking termination ownership. UI state consumers parse returned bytes with an integer-preserving parser.

## External Communication

Only IPv4 loopback at the validated dynamic port is used; proxies are disabled and port 47639 is rejected by identity validation. Each TCP connection carries one UTF-8 JSON request plus LF and receives one bounded JSON reply. Requests contain private routing credentials internally and issue only `get_identity` or `get_status`.

Responses must match protocol, instance and request IDs. The common parser rejects invalid UTF-8, duplicate keys, excessive depth and invalid JSON numbers. Status requires boolean `paused`/`running` and unsigned `aim_anchor_revision`; uint64 values are not converted through QJson double. Refresh coalescing bounds the current read-only queue to one pending request. Timeouts do not retry requests or terminate Core.

## Usage Example

```cpp
#include "ControlClient.hpp"
#include "JsonSupport.hpp"
#include <QObject>

void connectReadOnly(aime::desktop::ControlClient &client,
                     const aime::runtime::RuntimeContext &validatedContext,
                     QObject &receiver) {
    QObject::connect(&client, &aime::desktop::ControlClient::statusReady, &receiver,
        [](const QByteArray &bytes) {
            const auto status = aime::runtime::detail::objectFromJson(bytes.toStdString());
            const bool paused = status.at("paused").get<bool>();
            static_cast<void>(paused);
        });
    QObject::connect(&client, &aime::desktop::ControlClient::operationFailed, &receiver,
        [](const QString &code) { qWarning("Core read failed: %s", qPrintable(code)); });
    client.attach(validatedContext);
}
```
