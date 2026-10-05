# LogService

`aime::desktop::LogService` reads producer JSONL files without modifying them. It owns a 200 ms `QTimer` and a one-thread `QThreadPool`; at most one file job runs at a time. Call public methods on its QObject thread. Destruction stops polling and waits for the bounded worker job before releasing QObject state.

## Public API

| Signature | Behavior |
| --- | --- |
| `LogService(QObject *parent = nullptr)` | Creates an initially unbound service. Copy/move are disabled. |
| `void bind(const RuntimeContext &, const fs::path &desktopFile)` | Validates namespace paths, replaces both cursors and begins reading desktop logs. The Core cursor waits for authenticated identity. |
| `void awaitCoreIdentity()` | Suspends the Core cursor when switching instances; desktop logs continue. |
| `void setCoreContext(const RuntimeContext &)` | Replaces the Core cursor when instance/build changes. The caller supplies the context adopted from authenticated Core identity. Namespace, release and data/logs roots must match the owner; frozen builds must match. Compatible dev Core build identities can differ from the desktop build. |
| `void setPaused(bool)` / `bool isPaused() const` | Pauses/resumes reading and display. Producer disk writes remain independent. |
| `QString stateText() const` | Waiting/paused/reading state and cumulative errors/rotation count. |
| `quint64 errorCount() const` / `quint64 rotationCount() const` | Cumulative reader diagnostics. |
| `void poll()` | Starts one job if bound, unpaused and idle. |

`batchReady(const QList<LogEntry> &)` emits validated, sanitized entries on the QObject thread. `changed()` updates reader state. MainWindow connects batches to LogModel and displays state alongside producer health; this service does not infer that Core has stopped from a missing log file.

`errorOccurred(const QString &code)` emits a new nonempty reader error after a completed file job; repeating the same error does not flood the error history. QPointer guards delivery when a batch/state/error receiver destroys the service. MainWindow presents it with the `log-read` stage.

## Reading and validation

Each job reads at most 128 KiB per source. Windows handles allow read/write/delete sharing so the producer can rotate while GUI reads. File volume/index identity and shrinkage reset the cursor and increment rotation count. A completed job from an earlier binding or pause generation is discarded.

Lines retain up to 65536 bytes, including partial UTF-8 across reads. Only newline-terminated records are decoded. Oversized lines are discarded through their newline with an explicit error; malformed or mismatched records also increment the error count. No unbounded replay of rotated history occurs. Long pauses or rotation can leave a gap in the recent GUI view; retained disk logs remain the independent source.

The reader verifies final HANDLE path, file type/hardlink count, protected roots, schema/field types and expected producer/instance/namespace/release/build identity. Current credentials are loaded from validated state roots and used with shared generic field sanitization. Module and message limits are checked again after sanitization, before Qt model delivery. Missing files wait for their producer; access/format failures are visible and subsequent polls can recover.

The worker receives copied state and never touches a model or widget. MainWindow validates received Core identity with `verifyCoreIdentityJson` before adopting its actual build identity. Default diagnostic contexts with no logs root remain unbound.

Dependencies are RuntimeContext, RuntimeLog's sanitizer, JsonSupport, Windows APIs, LogEntry, Qt Core and Qt model interfaces. No Python or network transport participates in log viewing.
