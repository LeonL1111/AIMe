/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once
#include <QAbstractListModel>
#include <QSortFilterProxyModel>
#include <QList>
#include <QString>
#include "ErrorCode.hpp"

namespace aime::desktop {
struct LogEntry {
    QString time, level, module, producer, instance, message;
    bool truncated = false, encodingReplaced = false;
    std::optional<runtime::ErrorEvent> event;
    QString sourceSchema;
};
class LogModel final : public QAbstractListModel {
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(LogModel)
public:
    enum Role : int { TimeRole = Qt::UserRole + 1, LevelRole, ModuleRole, ProducerRole, InstanceRole, MessageRole,
        EventIdRole, ErrorCodeRole, EntryRole };
    explicit LogModel(QObject *parent = nullptr);
    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;
    void appendBatch(QList<LogEntry> entries);
    void clear();
    quint64 evictedCount() const;
    static QString summary(const LogEntry &entry);
    static constexpr int maximumEntries = 1000;
private:
    QList<LogEntry> entries_;
    quint64 evicted_ = 0;
};
class LogFilterModel final : public QSortFilterProxyModel {
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(LogFilterModel)
public:
    explicit LogFilterModel(QObject *parent = nullptr);
    void setMinimumLevel(int level);
    void setModuleFilter(const QString &module);
    void setProducerFilter(const QString &producer);
protected:
    bool filterAcceptsRow(int row, const QModelIndex &parent) const override;
private:
    int minimum_ = 0;
    QString module_;
    QString producer_;
};
}
Q_DECLARE_METATYPE(aime::desktop::LogEntry)
