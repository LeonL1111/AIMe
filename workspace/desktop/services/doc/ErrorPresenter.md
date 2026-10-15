# ErrorPresenter

`aime::desktop::ErrorPresenter` translates stable machine codes into a `PresentedError` value. It owns no QObject or process, performs no I/O, and can be called from any thread. Qt translation uses the `ErrorPresenter` context.

## Types

`PresentedError` contains `eventId`, `code`, `stage`, `reason`, `action`, `instanceId`, `requestId`, `operationId`, `nativeDomain` and `nativeCode`. Event IDs are independent UUIDs. Missing identifiers and native statuses remain empty; they are not inferred from stale telemetry.

## API

| Function | Behavior |
| --- | --- |
| `describe(code, stage, instance = {}, request = {}, operation = {})` | Accepts a complete stable machine code and optional numeric status. Creates static translated reason/action text for paths, resources, GPU, loader, model/contracts, identities, configuration conflicts, protected sessions, storage, packages, protocols and diagnostics. Unknown codes retain a generic actionable description. Arbitrary exception prose becomes `UNKNOWN_ERROR`. |
| `describe(const runtime::ErrorEvent &, instance = {})` | Validates and preserves the original event ID, native domain/value and request/operation/parent evidence. Chinese reason/action uses the actual result: cancellation is cancellation; successful initialization, backend switching, desktop verification and dispatch recovery have distinct meanings. Unknown successful codes receive a neutral completion explanation. |
| `text(const PresentedError &)` | Formats stage, code/native status, reason and next action for a plain-text label or startup message box. |
| `identifier(const QString &)` | Allows only 1–128 ASCII letters, digits, underscore, dot and hyphen. Invalid identifiers become empty. |
| `redact(const QString &, const vector<string> &secrets = {})` | Reuses RuntimeLog sanitization, removes absolute personal paths, bearer credentials and private-key blocks, and limits each exported string to 2048 UTF-16 code units. Exact supplied secrets must meet RuntimeLog's 8–256 byte constraint. |

QFileDevice statuses from storage writes remain numeric library errors; process API errors remain Win32 statuses, and process exit values use `ExitStatus`. Recovery text describes user actions and does not automatically restart, overwrite drafts, terminate foreign processes or upload diagnostics.

Port classification matches the complete underscore-delimited `PORT` token. Import/export codes do not imply a port failure. `IMPORT_JSON_INVALID` explains that the selected JSON is invalid and the current configuration is retained.

Control authentication failures identify the failed verification without inferring its cause. The main-window error banner retains the stage/code and directs users to Diagnostics (`Ctrl+7`), where the complete recovery guidance and event identifiers remain available.

AppController, ProfileCoordinator, BenchmarkCoordinator, ControlClient and BenchmarkResultsView publish failures through MainWindow. DiagnosticService reconstructs reason/action prose from codes at export, rather than trusting arbitrary DTO text.

## Usage

```cpp
const auto error = aime::desktop::ErrorPresenter::describe(
    QStringLiteral("STORE_WRITE:4"), QStringLiteral("settings-save"));
label->setTextFormat(Qt::PlainText);
label->setText(aime::desktop::ErrorPresenter::text(error));
```
