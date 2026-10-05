# DiagnosticService

`aime::desktop::DiagnosticService` publishes a bounded support document in the current validated data namespace. It depends on ErrorPresenter, RuntimeContext, StoreFiles, JsonSupport and LogEntry. It neither reads arbitrary log files nor starts a network client.

## Public API and signals

| Member | Behavior |
| --- | --- |
| `DiagnosticService(QObject *parent = nullptr)` | Owns a one-thread QThreadPool. Copy/move are disabled. |
| `~DiagnosticService()` | Waits for the bounded file job before QObject destruction removes pending callbacks. |
| `exportSelected(context, errors, selected)` | Owner-thread call. Copies the validated context and selected values into one worker. Returns false when busy or limits are exceeded. |
| `busy() const noexcept` | Reports the outstanding export; used to disable both export actions. |
| `write(context, errors, selected, observer = {})` | Synchronous file operation used by the worker and deterministic fault tests. Returns the published filename; failure throws a stable code. The optional StoreFiles observer is empty in production. |
| `exported(const QString &file)` | Owner-thread completion, only after atomic commit and byte readback. |
| `failed(const QString &code)` | Owner-thread failure; no success signal accompanies failure. |
| `changed()` | Busy-state notification. Completion receivers may destroy the service; a QPointer protects the subsequent notification. |

## Document and limits

`diagnostics/<event_uuid>/diagnostic.json` uses `aime.v2.diagnostic.v1`. Its top-level allowlist is schema, event ID, UTC creation timestamp, identity, components, dependency hashes, errors and selected logs. Identity contains app/runtime/build/release/namespace/instance/mode and Qt/MSVC versions. Components contain only IDs and artifact SHA-256; dependency hashes cover the payload manifest and model/parameter contracts. Paths and full manifests are not serialized.

At most 64 errors, 64 components and 1000 explicitly selected GUI log entries are accepted. Each string is sanitized and bounded; the final file cannot exceed 1 MiB. A large selection fails visibly rather than being represented as a complete export. A fresh UUID directory and QSaveFile commit keep completed files atomic. Failed writes can leave an empty event directory, but no completed JSON file.

The current credential file is read only for exact-secret removal, with schema/namespace/instance validation. Corrupt or inaccessible credentials prevent export. MainWindow additionally sanitizes selected log fields through its active RuntimeLog, which remembers earlier instance credentials. Error DTO prose is reconstructed from stable codes. Screenshots, memory dumps, Profile bodies, raw runtime contexts, active credentials, arbitrary filesystem contents and third-party application data are outside the document allowlist.

The footer action exports errors and version metadata with zero log entries. The logs-page action includes only selected model rows after filtering. All filesystem work stays on the worker; model selection happens on the GUI thread. No automatic upload occurs.

## Usage

```cpp
auto *diagnostics = new aime::desktop::DiagnosticService(window);
QObject::connect(diagnostics, &aime::desktop::DiagnosticService::failed,
    window, [](const QString &code) { qWarning() << code; });
diagnostics->exportSelected(context, errors, selectedEntries);
```
