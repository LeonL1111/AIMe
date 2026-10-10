# LogModel and LogFilterModel

These Qt list/proxy models present validated recent logs. They are QObject-owned, non-copyable and non-movable. Use them on their owning GUI thread.

## Entries and roles

`LogEntry` stores QString `time`, `level`, `module`, `producer`, `instance`, `message` and boolean `truncated`/`encodingReplaced` flags. Supported levels are debug/info/warning/error. LogService validates identity, input size and secrets before emitting entries.

`LogModel::Role` maps TimeRole, LevelRole, ModuleRole, ProducerRole, InstanceRole and MessageRole to those values. DisplayRole and AccessibleTextRole render time/level/source/message with explicit truncation and encoding labels; ToolTipRole exposes instance identity. Unsupported roles or invalid/foreign/nonzero-column indices return an invalid QVariant.

## Public API

| API | Contract |
| --- | --- |
| `LogModel(QObject *parent = nullptr)` | Empty list model. |
| `rowCount(const QModelIndex &parent = {}) const` | Entry count; valid parents have zero children. |
| `data(const QModelIndex &, int role = Qt::DisplayRole) const` | Validated index and role access. |
| `roleNames() const` | Stable named roles for model consumers. |
| `void appendBatch(QList<LogEntry>)` | Validates entry sizes/levels and emits proper remove/insert row notifications. Retains at most `maximumEntries = 1000`; excess oldest entries are removed. |
| `quint64 evictedCount() const` | Cumulative entries removed from the recent window. |
| `LogFilterModel(QObject *parent = nullptr)` | QSortFilterProxyModel that preserves source identity. |
| `void setMinimumLevel(int)` | 0 debug, 1 info, 2 warning, 3 error. Invalid values throw. |
| `void setModuleFilter(const QString &)` | Case-insensitive substring filter, maximum 128 characters; empty accepts all modules. |
| `void setProducerFilter(const QString &)` | Exact source identity filter, maximum 128 characters; empty accepts all producers. Combines with level and module filters. |

Filtering uses source roles and Qt 6.11's begin/endFilterChange notification. The diagnostic view starts at info and above; its source choices map GUI/Core/Worker to desktop/core/benchmark identities. Choosing debug explicitly includes debug records. MainWindow's QListView selects proxy indices and copies their sanitized display text, sorted in visible row order. Follow scrolling, pause and clipboard actions remain local GUI operations; source filtering does not start file reads, write producer files or control Core.

Dependencies: Qt Core item-model APIs, QString/QList and LogService's validated batches. Colors inherit the existing Widgets palette, including high-contrast mode.
