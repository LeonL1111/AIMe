# LogModel and LogFilterModel

These Qt list/proxy models present validated recent logs. They are QObject-owned, non-copyable and non-movable. Use them on their owning GUI thread.

## Entries and roles

`LogModel::summary(entry)` is shared by display/copy and diagnostic export. Typed events use ErrorPresenter; a finite set of recognized informational Core initialization/control records use Chinese summaries. Unknown commands, rejected operations, other producers and unmatched formats retain their original text. `MessageRole`, `EntryRole` and the exported `message` retain the original record; a summary never claims persistence or verified capture/input effect.

`LogEntry` stores QString `time`, `level`, `module`, `producer`, `instance`, `message` and boolean `truncated`/`encodingReplaced` flags. Supported levels are debug/info/warning/error. LogService validates identity, input size and secrets before emitting entries.

`LogModel::Role` maps TimeRole, LevelRole, ModuleRole, ProducerRole, InstanceRole and MessageRole to those values; EventIdRole/ErrorCodeRole identify typed events and EntryRole retains the original event/native evidence. DisplayRole and AccessibleTextRole render time/level/source and `summary(entry)` on the same Console line, with natural wrapping and explicit truncation and encoding labels. Errors have a leading Chinese level marker and a bold FontRole; native palette and the view's fixed font remain in use. ToolTipRole exposes instance identity. Unsupported roles or invalid/foreign/nonzero-column indices return an invalid QVariant.

## Public API

| API | Contract |
| --- | --- |
| `LogModel(QObject *parent = nullptr)` | Empty list model. |
| `rowCount(const QModelIndex &parent = {}) const` | Entry count; valid parents have zero children. |
| `data(const QModelIndex &, int role = Qt::DisplayRole) const` | Validated index and role access. |
| `static QString summary(const LogEntry &)` | Chinese typed/recognized informational summary; otherwise original text, without changing the source entry. |
| `roleNames() const` | Stable named roles for model consumers. |
| `void appendBatch(QList<LogEntry>)` | Validates the entire batch before mutation. Merges typed events by instance/event ID with the maximum occurrence count, emits data changes for existing events and proper remove/insert notifications. Retains at most `maximumEntries = 1000`; excess oldest entries are removed. Ordinary messages are not merged. |
| `void clear()` | Resets entries, eviction count and selections on the owning GUI thread when the managed instance changes. |
| `quint64 evictedCount() const` | Cumulative entries removed from the recent window. |
| `LogFilterModel(QObject *parent = nullptr)` | QSortFilterProxyModel that preserves source identity. |
| `void setMinimumLevel(int)` | 0 debug, 1 info, 2 warning, 3 error. Invalid values throw. |
| `void setModuleFilter(const QString &)` | Case-insensitive substring filter, maximum 128 characters; empty accepts all modules. |
| `void setProducerFilter(const QString &)` | Exact source identity filter, maximum 128 characters; empty accepts all producers. Combines with level and module filters. |

Filtering uses source roles and Qt 6.11's begin/endFilterChange notification. The diagnostic view starts at info and above; its only visible filter maps GUI/Core/Worker to desktop/core/benchmark identities and clears selection when changed. MainWindow's QListView selects proxy indices and copies their sanitized display text, sorted in visible row order. The view follows the bottom while no record is selected; reading earlier rows suspends following. Level/module filtering remains a model API for existing consumers. Source filtering does not start file reads, write producer files or control Core.

Dependencies: Qt Core item-model APIs, QString/QList and LogService's validated batches. Colors inherit the existing Widgets palette, including high-contrast mode.
