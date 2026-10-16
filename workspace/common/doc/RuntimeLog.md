# RuntimeLog

`aime::runtime::RuntimeLog` provides a Qt-free, independent JSONL log producer. It uses the locked static spdlog 1.17.0 library and bundled fmt, a dedicated one-thread pool and no process-wide default logger registry.

## Types and construction

| API | Contract |
| --- | --- |
| `LogLevel` | `Debug`, `Info`, `Warning`, `Error` |
| `LogHealth` | Cumulative `overrun`, `errors`, `truncated`, `critical`; bounded UTF-8 `last_error` and `last_critical_error` |
| `LogOptions` | Default queue 8192, file 10 MiB, five retained files including active, message 16384 bytes, flush timeout 5000 ms |
| `RuntimeLog(context, producer, options = {})` | Validated writable namespace paths; ASCII producer/instance identifiers. Non-copyable and non-movable. |

Options admit queue 2–65536, file 2048 bytes–1 GiB, retention 2–16, message 16–65536 bytes and timeout 50–30000 ms. Invalid configuration throws. `before_write` is an optional deterministic IO fault/delay observer; `event_clock` optionally supplies a monotonic clock for deterministic event aggregation tests. `error_channel` defaults to the original `std::cerr` buffer. A supplied channel must outlive the logger and support synchronous writes.

Core writes `core-<instance>.log`; desktop writes `desktop-<instance>-<pid>.log`. Rotation stays in the same logs root. An open directory handle prevents moving that root while the sink is active. Each record carries schema `aime.v2.log.v2`, producer, instance, namespace, release/build identity, UTC time, level, module, message, truncation/encoding flags, queue overrun count and `event`. Ordinary `write()` records have `event=null`.

`LogService` strictly accepts the original v1 field set and the v2 field set with its required `event` field. It rejects unknown versions, extra/missing fields, malformed events and event/module mismatches. Existing v1 records keep their original representation and have no structured event.

## Public operations

| Signature | Behavior |
| --- | --- |
| `bool write(LogLevel, std::string_view module, std::string_view message, bool source_truncated = false)` | Redacts and bounds input. Information/debug/warning use the asynchronous queue with `overrun_oldest`; errors write synchronously and retain the last critical message in health. Returns false for an observed submission/IO error. Asynchronous IO failures can become visible later. |
| `bool writeEvent(ErrorEvent &event)` | Validates and submits a structured event using the same file and failure path. On success, replaces `event` with the canonical event ID and cumulative occurrence count, including when a repetition is suppressed. Callers must use this returned event for runtime state, presentation and export. Returns false for validation or observed submission/IO failure. |
| `bool flush()` | Sends a uniquely numbered barrier through the dedicated FIFO and waits up to the configured timeout. Nonblocking barrier submission may displace a queued record; overrun health records that loss. A prior timed-out barrier cannot confirm a later barrier. False indicates timeout or an observed error. |
| `bool refreshSecrets()` | Loads validated credentials for the producer context; missing credentials are allowed before Core startup. |
| `bool refreshSecrets(const RuntimeContext &source)` | Adds credentials from another instance in the same namespace/data root. Reports invalid or unreadable credentials through health. |
| `void addSecret(std::string_view)` | Adds an exact secret of 8–256 bytes; retains at most eight, removing the oldest when needed. |
| `std::string redact(std::string_view) const` | Uses this producer's exact secrets and generic sensitive-field removal. |
| `LogHealth health() const` | Thread-safe health snapshot, independent of file retention. |
| `const fs::path &file() const` | Stable active file path for this producer. |
| `std::string redactLogText(std::string_view, const std::vector<std::string> &secrets = {})` | Shared bounded sanitizer; accepts at most eight secrets, removes auth_token/private_key/password/authorization values including escaped quoted strings, and removes private-key material. Inputs above 65536 bytes become an explicit truncation marker. |

Record size stays within the file limit; invalid UTF-8 is replaced and marked. A critical write flushes its own file operation and bypasses the asynchronous queue. Ordinary submissions do not prove future IO success: consumers also inspect health. IO errors use the original synchronous error channel and never recurse through the bridge.

## Structured events

`ErrorCode.hpp` defines `ErrorEvent`, the added stable-code directory and restricted module, stage, native-domain, backend, state and result enums. Existing machine-code strings remain accepted with the original uppercase code syntax; arbitrary exception prose is rejected. Event, parent, request and operation references are bounded ASCII identifiers. An event cannot be its own parent, and the occurrence count must be positive. Credential-bearing references are rejected rather than rewritten into broken links.

The event object has exactly `event_id`, `module`, `stage`, `code`, `native_domain`, `native_value`, `state`, `result`, `backend`, `parent_event_id`, `operation_id`, `request_id` and `occurrence_count`. `serializeErrorEvent()` and `parseErrorEvent()` share strict validation. Native values are canonical decimal strings representing signed 64-bit integers, or JSON null when the domain is `none`. Win32, NTSTATUS, HRESULT and IbInputSimulator remain distinct; signed HRESULT values and unsigned 32-bit statuses are preserved. No domain is inferred by the event reader or presenter.

The first occurrence is written immediately. Repetitions match by code, module, stage, backend and native domain/value; unchanged state/result and request/operation/parent references share the first event ID and a cumulative count. A subsequent occurrence after at least five seconds writes the current summary. State, result or association changes write immediately and start a fresh count. Summaries are driven by incoming occurrences, with no background event timer. Aggregation retains at most 128 keys; the oldest written key is evicted when full, so a later occurrence of that evicted key begins a new group.

Failed first writes do not enter the aggregation table, so an explicit retry after IO recovery can write the event immediately. The logger does not automatically replay failed records. Failed summaries keep their pending count for a later retry. Failure counters remain cumulative after recovery. Succeeded/cancelled events use the ordinary asynchronous path; other results use the synchronous critical path. Every event still obeys the existing record/file size limits.

`LogEntry` carries the source schema, complete event and truncation/encoding flags. `LogModel::EntryRole` returns that complete entry through proxy models, and diagnostic export uses it. `ErrorPresenter::describe(const ErrorEvent &, instance)` keeps the canonical event ID and true native domain/value while generating fixed Chinese explanations. `DiagnosticService` writes `aime.v2.diagnostic.v3`: frozen full/selected logs and associated typed errors have explicit range/count/eviction metadata. Legacy v1 and worker records remain exportable with their source schema and `event=null`, while structured errors and logs retain the same event object and ID.

Destruction attempts a final barrier and joins the dedicated worker. An OS file operation that remains stalled can delay shutdown; a reported flush timeout does not forcibly cancel that operation. Producers are responsible for ending concurrent writes before destruction.

## ConsoleLogBridge

`ConsoleLogBridge(RuntimeLog &, bool mirror_stdout = false)` redirects first-party `std::cout` and `std::cerr` into info/error records. Install one bridge after credentials are available and remove it before its logger. It publishes complete lines, retaining at most 16384 bytes. Overlong lines become a truncation marker; multiline PEM bodies are removed. The final partial line is published at bridge destruction. `cerr` unit-buffer flushes do not split a message into separate records.

The optional stdout mirror supports existing Core smoke protocols and contains sanitized complete lines. Raw vendor writes to the OS stderr handle are outside this C++ stream bridge. The Core integration retains explicit vendor loading/return errors through its first-party error paths.

## Integration

Core constructs the producer before initialization, refreshes credentials after `CoreInstance` creates them, then installs the bridge. `ControlServer` records authenticated business command names and exposes the six `runtime_log_*` health fields. GUI owns a separate producer and reads files through `LogService`; closing a reader cannot block Core through an anonymous output pipe.

```cpp
#include "RuntimeLog.hpp"
void recordReady(const aime::runtime::RuntimeContext &context) {
    aime::runtime::RuntimeLog log(context, "core");
    if (!log.refreshSecrets()) return;
    (void)log.write(aime::runtime::LogLevel::Info, "startup", "Core ready");
    (void)log.flush();
}
```
