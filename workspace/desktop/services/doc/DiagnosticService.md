# DiagnosticService

`aime::desktop::DiagnosticService` publishes a bounded support document in the current validated data namespace. It depends on ErrorPresenter, RuntimeContext, StoreFiles, JsonSupport and LogEntry. It neither reads arbitrary log files nor starts a network client.

## Public API and signals

| Member | Behavior |
| --- | --- |
| `DiagnosticService(QObject *parent = nullptr)` | Owns a one-thread QThreadPool. Copy/move are disabled. |
| `~DiagnosticService()` | Waits for the bounded file job before QObject destruction removes pending callbacks. |
| `exportSelected(context, errors, logs, range)` | Owner-thread call. Copies the validated context, associated errors, frozen logs and DiagnosticRange into one worker. Returns false when busy or count limits are exceeded. |
| `busy() const noexcept` | Reports the outstanding export; used to disable both export actions. |
| `write(context, errors, logs, range, observer = {})` | Synchronous file operation used by the worker and deterministic fault tests. Validates range and per-record boundaries before publication; returns the published filename or throws a stable code. The optional StoreFiles observer is empty in production. |
| `exported(const QString &file)` | Owner-thread completion, only after atomic commit and byte readback. |
| `failed(const QString &code)` | Owner-thread failure; no success signal accompanies failure. |
| `changed()` | Busy-state notification. Completion receivers may destroy the service; a QPointer protects the subsequent notification. |

## Document and limits

`diagnostics/<event_uuid>/diagnostic.json` uses `aime.v2.diagnostic.v3`. Its top-level allowlist is `schema`, `event_id`, `created_at`, `identity`, `components`, `dependency_hashes`, `errors`, `logs` and `scope`. Identity contains app/runtime/build/release/namespace/instance/mode and Qt/MSVC versions. Components contain only IDs and artifact SHA-256; dependency hashes cover the payload manifest and model/parameter contracts. Paths and full manifests are not serialized. The v3 range is explicit; v2's `selected_logs` array is replaced by `logs`.

`DiagnosticRange{selectedOnly, loadedCount, evictedCount}` is required. `scope.kind` is `loaded_all` or `selected`; the remaining fields are `loaded_count`, `exported_count`, `evicted_count`, `truncated_count`, `encoding_replaced_count` and `disk_history_complete=false`. Full export requires loaded/exported counts to match; selected export requires at least one record and a loaded count covering the selection. The range describes the loaded model snapshot and never claims complete disk history.

At most 1000 errors, 64 components and 1000 logs are accepted. Log input follows model bounds: time64/module64/producer32/instance128/message65536 UTF-16 units and a supported level/schema. Export sanitizes strings to 2048 units; `summary` matches the typed code/Chinese reason or ordinary message, while `message` retains sanitized original text and `event` preserves validated native evidence. Truncation/encoding flags are counted explicitly. Each serialized log/error is below32 KiB, so 1000 of each plus bounded metadata fit `maximumOutputBytes=64 MiB`; atomic write and readback use this same finite limit. Default Settings/Profile limits remain1 MiB. Illegal inputs or oversized output fail explicitly. A fresh UUID directory and QSaveFile commit keep completed files atomic. Failed writes can leave an empty event directory, but no completed JSON file.

The current credential file is read only for exact-secret removal, with schema/namespace/instance validation. Corrupt or inaccessible credentials prevent export. MainWindow additionally sanitizes selected log fields through its active RuntimeLog, which remembers earlier instance credentials. Error DTO prose is reconstructed from stable codes. Screenshots, memory dumps, Profile bodies, raw runtime contexts, active credentials, arbitrary filesystem contents and third-party application data are outside the document allowlist.

MainWindow freezes the full source model for all export, including records hidden by display filters; selected export freezes only selected proxy rows in visible order and their associated typed events. It never adds the complete recent-error cache. All filesystem work stays on the worker; scope/selection happens on the GUI thread and remains unchanged by later logs, filtering or instance transitions. Completion uses a window-owned dialog with the real path, copy-path and open-folder actions; opening is explicit, and failure has local feedback plus a Console event. No automatic upload occurs.

## Usage

```cpp
auto *diagnostics = new aime::desktop::DiagnosticService(window);
QObject::connect(diagnostics, &aime::desktop::DiagnosticService::failed,
    window, [](const QString &code) { qWarning() << code; });
const aime::desktop::DiagnosticRange range{true, loadedCount, evictedCount};
diagnostics->exportSelected(context, associatedErrors, selectedEntries, range);
```
