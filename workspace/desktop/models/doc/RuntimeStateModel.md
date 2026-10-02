# RuntimeStateModel

## Class Overview

`aime::desktop::RuntimeStateModel` stores immutable Core telemetry while keeping connection, Core execution and freshness independent. Missing values and zero-sample distributions are unavailable rather than invented measurements.

## Project Structure and Dependencies

The header/implementation use Qt Core and the common strict nlohmann/json parser. `MainWindow` consumes the state. The model performs no network request and modifies no configuration or editor value.

## Class Hierarchy and Role

`QObject` → `RuntimeStateModel`. It is a state service, not a `QAbstractItemModel`. Snapshots use `std::shared_ptr<const nlohmann::json>` and preserve integer types.

## Enumerations

| Connection | Meaning |
| --- | --- |
| Disconnected | No verified connection |
| Connecting | Instance verification in progress |
| Connected | Ready identity verified; freshness checked separately |
| ConnectionLost | A previously usable connection/sample failed |
| Failed | Initial identity/connection validation failed |

## Signals

| Signal | Meaning |
| --- | --- |
| `changed()` | Snapshot, connection or freshness presentation changed |
| `validationFailed(const QString &code)` | Identity/sample route or required type was rejected |

## Public Methods

| Method | Behavior |
| --- | --- |
| `beginConnecting(instanceId)` | Selects expected instance; changing instance clears old data |
| `acceptIdentity(identity)` | Accepts the selected ready v2 identity from ControlClient |
| `acceptStatus(status)` | Validates route/types and replaces the immutable snapshot |
| `setConnection(connection, reason)` | Changes connection without inventing an execution state |
| `setFreshnessBudget(milliseconds)` | Sets a 1 ms–2 minute freshness budget |
| `refreshFreshness()` | Emits change only on a freshness transition |
| `connection()` / `isFresh()` | Returns independent connection/freshness facts |
| `connectionText()` / `coreText()` | Formats connection and execution; stale execution is unknown |
| `sourceText()` / `instanceText()` | Gives source, local receipt time and selected instance |
| `groupNames()` / `groupText(index)` | Original eight groups; indexes 0–7 |
| `cardValue(index)` | Four summary values; indexes 0–3 |
| `snapshot()` | Returns the immutable latest snapshot |

## State Mapping

| Group | Core fields |
| --- | --- |
| Connection | Verified instance, connection and execution |
| Runtime | backend, driver, uptime, model_id |
| Performance | capture_fps, infer_fps, infer_capacity_fps, control_hz |
| Tracking | lock_state, target, track_id, candidate_count, switches, sensitivity/strength and confidence/NMS |
| Latency | target_age_ms, infer_pipeline_ms_p95, near_target_jitter_rms_px |
| Capture | requested/effective mode, window/PID, output/configuration, fallback, crop and overwrite/drop counters |
| GPU optimization | requested/active mode, self-test, fallback and compatible-cache reuse |
| Errors | last_error and connection diagnostics |

Searching/lost tracking marks the retained track as historical. Future state strings remain visible. Display strings are capped at 512 characters with a truncation label; snapshots retain the full bounded source. Integer counters use locale-aware integer formatting without double conversion; fractional counters are invalid. Pipeline P95, inference capacity and jitter require positive corresponding sample counts. Target age requires a currently locked target. UTC receipt time is shown locally, while freshness uses a monotonic clock.

## Ownership and Lifecycle

Old immutable snapshots survive later updates. Connection loss retains them as historical; a new instance clears them. The caller owns network/process lifetime and invokes freshness checks.

## Thread Safety

Public APIs require the owning QObject thread. Snapshots are immutable and may outlive the model.

## Inter-Class Interactions

ControlClient verifies actual process/artifact/contract/authentication before forwarding identity/status. MainWindow chooses polling budgets and changes labels only; draft and saved-settings state remain independent.

## Usage Example

```cpp
#include "RuntimeStateModel.hpp"
#include "ControlClient.hpp"
#include <QObject>

void bindState(aime::desktop::RuntimeStateModel &state,
               aime::desktop::ControlClient &client, const QString &instanceId) {
    state.beginConnecting(instanceId);
    QObject::connect(&client, &aime::desktop::ControlClient::identityReady, &state,
        [&state](const QByteArray &bytes) { state.acceptIdentity(bytes); });
    QObject::connect(&client, &aime::desktop::ControlClient::statusReady, &state,
        [&state](const QByteArray &bytes) { state.acceptStatus(bytes); });
}
```
