/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once

#include "ParameterEditModel.hpp"
#include <QAbstractTableModel>
#include <QJsonObject>
#include <QSortFilterProxyModel>

namespace aime::desktop {
class ParameterTableModel final : public QAbstractTableModel {
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(ParameterTableModel)
public:
    enum Column : int { NameColumn, CurrentColumn, DraftColumn, DetailsColumn, StateColumn, ColumnCount };
    enum Role : int {
        ParameterNameRole = Qt::UserRole + 1,
        SearchTextRole,
        ModuleRole,
        ModuleLabelRole,
        TypeRole,
        ReadOnlyRole,
        DirtyRole,
        ConflictRole,
        CurrentValueRole,
        DraftValueRole,
        MinimumRole,
        MaximumRole,
        StepRole,
        ValidationErrorRole,
        ExactTextRole,
    };

    explicit ParameterTableModel(ParameterEditModel &editModel, QObject *parent = nullptr);
    [[nodiscard]] int rowCount(const QModelIndex &parent = {}) const override;
    [[nodiscard]] int columnCount(const QModelIndex &parent = {}) const override;
    [[nodiscard]] QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    [[nodiscard]] QVariant headerData(int section, Qt::Orientation orientation,
                                      int role = Qt::DisplayRole) const override;
    [[nodiscard]] Qt::ItemFlags flags(const QModelIndex &index) const override;
    bool setData(const QModelIndex &index, const QVariant &value,
                 int role = Qt::EditRole) override;
    [[nodiscard]] ParameterEditModel &editModel() const noexcept;
    [[nodiscard]] QString moduleLabel(const QString &moduleId) const;
signals:
    void editRejected(const QString &parameter, const QString &reason);

private:
    [[nodiscard]] const TrackingParameterDefinition *definitionAt(int row) const;
    [[nodiscard]] QString presentationText(const TrackingParameterDefinition &definition, const char *field) const;
    [[nodiscard]] QString unitLabel(std::string_view unit) const;
    [[nodiscard]] QString formatValue(std::string_view name, const TrackingParameterValue *value) const;
    [[nodiscard]] QVariant valueVariant(const TrackingParameterValue &value) const;
    [[nodiscard]] QString rowSearchText(const TrackingParameterDefinition &definition) const;
    [[nodiscard]] QString rowTooltip(const TrackingParameterDefinition &definition) const;
    void refreshAll();

    ParameterEditModel &edit_model_;
    TrackingConfigValidationResult validation_;
    QJsonObject parameter_labels_;
    QJsonObject module_labels_;
    QJsonObject unit_labels_;
};

class ParameterFilterProxyModel final : public QSortFilterProxyModel {
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(ParameterFilterProxyModel)
public:
    explicit ParameterFilterProxyModel(QObject *parent = nullptr);
    void setSearchText(const QString &text);
    void setModuleId(const QString &id);
    [[nodiscard]] QString searchText() const;
    [[nodiscard]] QString moduleId() const;

protected:
    [[nodiscard]] bool filterAcceptsRow(int sourceRow,
                                        const QModelIndex &sourceParent) const override;
    [[nodiscard]] bool lessThan(const QModelIndex &sourceLeft,
                                const QModelIndex &sourceRight) const override;

private:
    QString search_text_;
    QString module_id_;
};
}
