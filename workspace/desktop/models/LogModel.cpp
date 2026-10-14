/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "LogModel.hpp"
#include "../services/ErrorPresenter.hpp"
#include <QSet>
#include <QThread>
#include <stdexcept>
#include <utility>
#include <algorithm>

namespace aime::desktop {
namespace {
int severity(const QString &level) {
    if (level == QStringLiteral("debug")) return 0;
    if (level == QStringLiteral("info")) return 1;
    if (level == QStringLiteral("warning")) return 2;
    if (level == QStringLiteral("error")) return 3;
    return -1;
}
}
LogModel::LogModel(QObject *parent) : QAbstractListModel(parent) {}
int LogModel::rowCount(const QModelIndex &parent) const { return parent.isValid() ? 0 : static_cast<int>(entries_.size()); }
QVariant LogModel::data(const QModelIndex &index, int role) const {
    if (!index.isValid() || index.model() != this || index.column() != 0 || index.row() < 0 || index.row() >= entries_.size()) return {};
    const auto &entry = entries_.at(index.row());
    switch (role) {
    case TimeRole: return entry.time;
    case LevelRole: return entry.level;
    case ModuleRole: return entry.module;
    case ProducerRole: return entry.producer;
    case InstanceRole: return entry.instance;
    case MessageRole: return entry.message;
    case EventIdRole: return entry.event ? QString::fromStdString(entry.event->event_id) : QString{};
    case ErrorCodeRole: return entry.event ? QString::fromStdString(entry.event->code) : QString{};
    case EntryRole: return QVariant::fromValue(entry);
    case Qt::DisplayRole: case Qt::AccessibleTextRole: {
        const auto message = entry.event
            ? QString::fromStdString(entry.event->code) + QStringLiteral(" · ") + ErrorPresenter::describe(*entry.event, entry.instance).reason
            : entry.message;
        return QStringLiteral("%1 · %2 · %3/%4").arg(entry.time).arg(entry.level).arg(entry.producer).arg(entry.module)
            + QLatin1Char('\n') + message + (entry.truncated ? tr(" [内容截断]") : QString{})
            + (entry.encodingReplaced ? tr(" [编码已修复]") : QString{});
    }
    case Qt::ToolTipRole: return tr("实例：%1").arg(entry.instance);
    }
    return {};
}
QHash<int, QByteArray> LogModel::roleNames() const {
    static const QHash<int, QByteArray> names = {{TimeRole, "time"}, {LevelRole, "level"}, {ModuleRole, "module"},
        {ProducerRole, "producer"}, {InstanceRole, "instance"}, {MessageRole, "message"},
        {EventIdRole, "eventId"}, {ErrorCodeRole, "errorCode"}, {EntryRole, "entry"}};
    return names;
}
void LogModel::appendBatch(QList<LogEntry> entries) {
    if (QThread::currentThread() != thread()) throw std::runtime_error("LOG_MODEL_THREAD");
    if (entries.isEmpty()) return;
    for (const auto &entry : std::as_const(entries)) {
        if (severity(entry.level) < 0 || entry.message.size() > 65536 || entry.time.size() > 64 || entry.module.size() > 64
                || entry.producer.size() > 32 || entry.instance.size() > 128
                || (!entry.sourceSchema.isEmpty() && entry.sourceSchema != QStringLiteral("aime.v2.log.v1")
                    && entry.sourceSchema != QStringLiteral("aime.v2.log.v2") && entry.sourceSchema != QStringLiteral("benchmark.process.v1")))
            throw std::invalid_argument("LOG_MODEL_ENTRY");
        if (entry.event) {
            runtime::validateErrorEvent(*entry.event);
            if (entry.module != QString::fromLatin1(runtime::errorName(entry.event->module))
                    || entry.sourceSchema != QStringLiteral("aime.v2.log.v2")) throw std::invalid_argument("LOG_MODEL_EVENT");
        }
    }
    auto combined = entries_;
    const auto oldSize = rowCount();
    QHash<QString, qsizetype> eventRows;
    QSet<int> changed;
    const auto identity = [](const LogEntry &entry) {
        return entry.instance + QChar(u'\0') + QString::fromStdString(entry.event->event_id);
    };
    for (qsizetype row = 0; row < combined.size(); ++row)
        if (combined.at(row).event) eventRows.insert(identity(combined.at(row)), row);
    for (auto &entry : entries) {
        if (entry.event) {
            const auto key = identity(entry);
            const auto found = eventRows.constFind(key);
            if (found != eventRows.cend()) {
                const auto row = found.value();
                entry.event->occurrence_count = (std::max)(entry.event->occurrence_count, combined.at(row).event->occurrence_count);
                combined[row] = std::move(entry);
                if (row < oldSize) changed.insert(static_cast<int>(row));
                continue;
            }
            eventRows.insert(key, combined.size());
        }
        combined.append(std::move(entry));
    }
    const auto remove = (std::max)(qsizetype{0}, combined.size() - maximumEntries);
    const auto removeExisting = static_cast<int>((std::min)(remove, qsizetype{oldSize}));
    if (removeExisting > 0) {
        beginRemoveRows({}, 0, removeExisting - 1); entries_.remove(0, removeExisting); endRemoveRows();
    }
    evicted_ += static_cast<quint64>(remove);
    for (const auto row : std::as_const(changed)) {
        if (row < removeExisting) continue;
        const auto current = row - removeExisting;
        entries_[current] = std::move(combined[row]);
        emit dataChanged(index(current), index(current));
    }
    auto added = combined.sliced((std::max)(remove, qsizetype{oldSize}));
    if (!added.isEmpty()) {
        const auto first = rowCount();
        beginInsertRows({}, first, first + static_cast<int>(added.size()) - 1);
        entries_.append(std::move(added)); endInsertRows();
    }
}
void LogModel::clear() {
    if (QThread::currentThread() != thread()) throw std::runtime_error("LOG_MODEL_THREAD");
    if (entries_.isEmpty() && evicted_ == 0) return;
    beginResetModel(); entries_.clear(); evicted_ = 0; endResetModel();
}
quint64 LogModel::evictedCount() const { return evicted_; }
LogFilterModel::LogFilterModel(QObject *parent) : QSortFilterProxyModel(parent) {}
void LogFilterModel::setMinimumLevel(int level) {
    if (level < 0 || level > 3) throw std::invalid_argument("LOG_FILTER_LEVEL");
    if (minimum_ == level) return;
    beginFilterChange(); minimum_ = level; endFilterChange(Direction::Rows);
}
void LogFilterModel::setModuleFilter(const QString &module) {
    if (module.size() > 128) throw std::invalid_argument("LOG_FILTER_MODULE");
    if (module_ == module) return;
    beginFilterChange(); module_ = module; endFilterChange(Direction::Rows);
}
void LogFilterModel::setProducerFilter(const QString &producer) {
    if (producer.size() > 128) throw std::invalid_argument("LOG_FILTER_PRODUCER");
    if (producer_ == producer) return;
    beginFilterChange(); producer_ = producer; endFilterChange(Direction::Rows);
}
bool LogFilterModel::filterAcceptsRow(int row, const QModelIndex &parent) const {
    if (!sourceModel()) return false;
    const auto index = sourceModel()->index(row, 0, parent);
    return index.isValid() && severity(sourceModel()->data(index, LogModel::LevelRole).toString()) >= minimum_
        && sourceModel()->data(index, LogModel::ModuleRole).toString().contains(module_, Qt::CaseInsensitive)
        && (producer_.isEmpty() || sourceModel()->data(index, LogModel::ProducerRole).toString() == producer_);
}
}
