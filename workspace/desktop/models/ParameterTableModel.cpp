/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "ParameterTableModel.hpp"
#include <QFile>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QLocale>
#include <QPalette>
#include <QFont>
#include <QStringList>
#include <algorithm>
#include <cmath>
#include <charconv>
#include <stdexcept>

namespace aime::desktop {
namespace {
QString fromUtf8(const std::string_view value) {
    return QString::fromUtf8(value.data(), static_cast<qsizetype>(value.size()));
}
}

ParameterTableModel::ParameterTableModel(ParameterEditModel &editModel, QObject *parent)
    : QAbstractTableModel(parent), edit_model_(editModel), validation_(editModel.validateDraft()) {
    QFile resource(QStringLiteral(":/aime/resources/tracking-parameters.zh-CN.json"));
    if (!resource.open(QIODevice::ReadOnly)) throw std::runtime_error("PARAMETER_PRESENTATION_RESOURCE");
    QJsonParseError error;
    const auto document = QJsonDocument::fromJson(resource.readAll(), &error);
    if (error.error != QJsonParseError::NoError || !document.isObject())
        throw std::runtime_error("PARAMETER_PRESENTATION_JSON");
    const auto catalog = document.object();
    parameter_labels_ = catalog.value(QStringLiteral("parameters")).toObject();
    module_labels_ = catalog.value(QStringLiteral("modules")).toObject();
    unit_labels_ = catalog.value(QStringLiteral("units")).toObject();
    if (parameter_labels_.size() != static_cast<qsizetype>(edit_model_.definitions().size())
            || module_labels_.size() != static_cast<qsizetype>(edit_model_.modules().size()))
        throw std::runtime_error("PARAMETER_PRESENTATION_COVERAGE");
    for (const auto &definition : edit_model_.definitions()) {
        if (presentationText(definition, "name").isEmpty() || presentationText(definition, "description").isEmpty()
                || unitLabel(definition.unit).isEmpty() || moduleLabel(fromUtf8(definition.module)).isEmpty())
            throw std::runtime_error("PARAMETER_PRESENTATION_ENTRY");
    }
    connect(&edit_model_, &ParameterEditModel::changed, this, &ParameterTableModel::refreshAll);
}

int ParameterTableModel::rowCount(const QModelIndex &parent) const {
    return parent.isValid() ? 0 : static_cast<int>(edit_model_.definitions().size());
}

int ParameterTableModel::columnCount(const QModelIndex &parent) const {
    return parent.isValid() ? 0 : ColumnCount;
}

const TrackingParameterDefinition *ParameterTableModel::definitionAt(const int row) const {
    const auto &definitions = edit_model_.definitions();
    if (row < 0 || row >= static_cast<int>(definitions.size())) return nullptr;
    return &definitions[static_cast<std::size_t>(row)];
}

QString ParameterTableModel::moduleLabel(const QString &moduleId) const {
    return module_labels_.value(moduleId).toString();
}

QString ParameterTableModel::presentationText(const TrackingParameterDefinition &definition, const char *field) const {
    return parameter_labels_.value(fromUtf8(definition.name)).toObject().value(QString::fromLatin1(field)).toString();
}

QString ParameterTableModel::unitLabel(const std::string_view unit) const {
    return unit_labels_.value(fromUtf8(unit)).toString();
}

QString ParameterTableModel::formatValue(const std::string_view name, const TrackingParameterValue *value) const {
    if (!value) return QStringLiteral("—");
    if (const auto *boolean = std::get_if<bool>(value))
        return *boolean ? tr("启用") : tr("关闭");
    if (const auto *real = std::get_if<double>(value))
        return QLocale::c().toString(*real, 'g', 6);
    return edit_model_.valueText(name, *value);
}

QVariant ParameterTableModel::valueVariant(const TrackingParameterValue &value) const {
    if (const auto *boolean = std::get_if<bool>(&value)) return *boolean;
    if (const auto *integer = std::get_if<std::int64_t>(&value))
        return QVariant::fromValue<qlonglong>(static_cast<qlonglong>(*integer));
    return std::get<double>(value);
}

QString ParameterTableModel::rowSearchText(const TrackingParameterDefinition &definition) const {
    QStringList values = {fromUtf8(definition.name), presentationText(definition, "name"),
                       presentationText(definition, "description"), unitLabel(definition.unit), fromUtf8(definition.labelZh),
                       moduleLabel(fromUtf8(definition.module)), fromUtf8(definition.module),
                       fromUtf8(definition.unit), fromUtf8(definition.coordinateSpace),
                       fromUtf8(definition.source), fromUtf8(definition.conversionReason)};
    for (const auto &constraint : definition.constraints) values.push_back(fromUtf8(constraint));
    return values.join(QLatin1Char(' '));
}

QString ParameterTableModel::rowTooltip(const TrackingParameterDefinition &definition) const {
    QStringList lines = {tr("名称：%1").arg(presentationText(definition, "name")),
                      tr("技术 ID：%1").arg(fromUtf8(definition.name)),
                      tr("模块：%1").arg(moduleLabel(fromUtf8(definition.module))),
                      tr("类型：%1").arg(definition.type == TrackingParameterType::Boolean ? tr("开关")
                          : definition.type == TrackingParameterType::Integer ? tr("整数") : tr("实数")),
                      tr("说明：%1").arg(presentationText(definition, "description")),
                      tr("默认值：%1").arg(edit_model_.valueText(definition.name, definition.defaultValue))};
    if (!definition.unit.empty()) lines.push_back(tr("单位：%1（%2）").arg(unitLabel(definition.unit), fromUtf8(definition.unit)));
    if (definition.minimum && definition.maximum)
        lines.push_back(tr("范围：%1～%2").arg(QLocale::c().toString(*definition.minimum, 'g', QLocale::FloatingPointShortest),
            QLocale::c().toString(*definition.maximum, 'g', QLocale::FloatingPointShortest)));
    if (definition.step) lines.push_back(tr("建议步进：%1").arg(QLocale::c().toString(*definition.step, 'g', QLocale::FloatingPointShortest)));
    lines.push_back(definition.derived ? tr("状态：派生，只读；根据关联参数自动计算")
        : definition.readOnly ? tr("状态：固定契约，只读")
        : definition.hotReload ? tr("生效：编辑草稿后应用运行；保存当前运行为默认后可在下次启动恢复")
        : tr("生效：按 Core 确认的配置流程执行"));
    if (!definition.source.empty()) lines.push_back(tr("来源：%1").arg(fromUtf8(definition.source)));
    if (!definition.constraints.empty()) {
        QStringList constraints;
        for (const auto &constraint : definition.constraints) constraints.push_back(fromUtf8(constraint));
        lines.push_back(tr("约束：%1").arg(constraints.join(QStringLiteral("、"))));
    }
    return lines.join(QLatin1Char('\n'));
}

QVariant ParameterTableModel::data(const QModelIndex &index, const int role) const {
    if (!index.isValid() || index.model() != this || index.column() >= ColumnCount) return {};
    const auto *definition = definitionAt(index.row());
    if (!definition) return {};
    const auto key = std::string_view(definition->name);
    const auto *current = edit_model_.currentValue(key);
    const auto *draft = edit_model_.draftValue(key);
    const auto exact = [this, key](const TrackingParameterValue *value) {
        return value ? edit_model_.valueText(key, *value) : QStringLiteral("—");
    };
    const auto draftText = [&] { return edit_model_.hasInvalidText(key) ? edit_model_.invalidText(key) : exact(draft); };
    if (role == ExactTextRole) {
        if (index.column() == CurrentColumn) return exact(current);
        if (index.column() == DraftColumn) return draftText();
        return data(index, Qt::DisplayRole);
    }
    QString validationMessage;
    if (role == ValidationErrorRole ||
        (role == Qt::DisplayRole && index.column() == StateColumn)) {
        for (const auto &error : validation_.errors) {
            if (error.parameter == definition->name ||
                (error.code == TrackingConfigErrorCode::ConstraintViolation &&
                 std::find(definition->constraints.cbegin(), definition->constraints.cend(), error.constraint) !=
                     definition->constraints.cend())) {
                validationMessage = tr("参数组合暂不符合约束");
                break;
            }
        }
    }

    if (role == ParameterNameRole) return fromUtf8(definition->name);
    if (role == SearchTextRole) return rowSearchText(*definition);
    if (role == ModuleRole) return fromUtf8(definition->module);
    if (role == ModuleLabelRole) return moduleLabel(fromUtf8(definition->module));
    if (role == TypeRole) return static_cast<int>(definition->type);
    if (role == ReadOnlyRole) return definition->readOnly;
    if (role == DirtyRole) return edit_model_.isDirty(key);
    if (role == ConflictRole) return edit_model_.isConflicted(key);
    if (role == CurrentValueRole) return current ? valueVariant(*current) : QVariant{};
    if (role == DraftValueRole) return draft ? valueVariant(*draft) : QVariant{};
    if (role == MinimumRole) return definition->minimum ? QVariant(*definition->minimum) : QVariant{};
    if (role == MaximumRole) return definition->maximum ? QVariant(*definition->maximum) : QVariant{};
    if (role == StepRole) return definition->step ? QVariant(*definition->step) : QVariant{};
    if (role == ValidationErrorRole) return validationMessage;
    if (role == Qt::ToolTipRole || role == Qt::AccessibleDescriptionRole)
        return rowTooltip(*definition) + tr("\n当前精确值：%1\n草稿精确值：%2\n表格实数显示六位有效数字；编辑与复制保留精确文本。")
            .arg(exact(current)).arg(draftText());
    if (role == Qt::AccessibleTextRole)
        return tr("%1，当前运行值 %2，草稿 %3，%4")
            .arg(presentationText(*definition, "name"), formatValue(key, current),
                 edit_model_.hasInvalidText(key) ? edit_model_.invalidText(key) : formatValue(key, draft),
                 edit_model_.hasInvalidText(key) ? tr("输入错误") : definition->readOnly ? tr("只读") : tr("可编辑"));
    if (role == Qt::TextAlignmentRole && index.column() == StateColumn)
        return static_cast<int>(Qt::AlignLeft | Qt::AlignVCenter);
    if (role == Qt::TextAlignmentRole && index.column() != NameColumn && index.column() != DetailsColumn)
        return static_cast<int>(Qt::AlignRight | Qt::AlignVCenter);
    if (role == Qt::FontRole && edit_model_.isDirty(key)) {
        auto font = QFont(); font.setWeight(QFont::DemiBold); return font;
    }
    if (role == Qt::DisplayRole) {
        switch (index.column()) {
        case NameColumn: return presentationText(*definition, "name");
        case CurrentColumn: return formatValue(key, current);
        case DraftColumn: return edit_model_.hasInvalidText(key) ? edit_model_.invalidText(key) : formatValue(key, draft);
        case DetailsColumn:
            return !definition->unit.empty() ? unitLabel(definition->unit) :
                fromUtf8(definition->coordinateSpace);
        case StateColumn:
            if (edit_model_.hasInvalidText(key)) return tr("输入错误");
            if (edit_model_.isConflicted(key)) return tr("版本冲突");
            if (!validationMessage.isEmpty()) return tr("需调整约束");
            if (definition->derived) return tr("派生 · 只读");
            if (definition->readOnly) return tr("只读");
            if (edit_model_.isDirty(key)) return tr("本地草稿");
            return tr("未修改");
        default: return {};
        }
    }
    if (role == Qt::EditRole && index.column() == DraftColumn && draft)
        return edit_model_.hasInvalidText(key) ? QVariant(edit_model_.invalidText(key)) : valueVariant(*draft);
    return {};
}

QVariant ParameterTableModel::headerData(const int section, const Qt::Orientation orientation,
                                         const int role) const {
    if (orientation == Qt::Horizontal && role == Qt::TextAlignmentRole && section == StateColumn)
        return static_cast<int>(Qt::AlignLeft | Qt::AlignVCenter);
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole) return {};
    switch (section) {
    case NameColumn: return tr("参数");
    case CurrentColumn: return tr("当前运行值");
    case DraftColumn: return tr("草稿（双击编辑）");
    case DetailsColumn: return tr("单位 / 坐标");
    case StateColumn: return tr("状态");
    default: return {};
    }
}

Qt::ItemFlags ParameterTableModel::flags(const QModelIndex &index) const {
    if (!index.isValid() || index.model() != this) return Qt::NoItemFlags;
    auto result = QAbstractTableModel::flags(index);
    const auto *definition = definitionAt(index.row());
    if (definition && index.column() == DraftColumn && !definition->readOnly) {
        result |= Qt::ItemIsEditable;
    }
    return result;
}

bool ParameterTableModel::setData(const QModelIndex &index, const QVariant &value, const int role) {
    if (!index.isValid() || index.model() != this || index.column() != DraftColumn ||
        (role != Qt::EditRole && role != Qt::CheckStateRole)) return false;
    const auto *definition = definitionAt(index.row());
    if (!definition || definition->readOnly) return false;
    const auto reject = [this, definition, &value] {
        if (value.metaType().id() == QMetaType::QString)
            edit_model_.setInvalidText(definition->name, value.toString());
        emit editRejected(fromUtf8(definition->name), tr("请输入完整、有限且类型正确的数值"));
        return false;
    };
    TrackingParameterValue parsed;
    if (definition->type == TrackingParameterType::Boolean) {
        if (role == Qt::CheckStateRole) {
            if (value.metaType().id() != QMetaType::Int ||
                    (value.toInt() != Qt::Checked && value.toInt() != Qt::Unchecked)) return reject();
            parsed = value.toInt() == Qt::Checked;
        }
        else if (value.metaType().id() == QMetaType::Bool) parsed = value.toBool();
        else return reject();
    } else if (definition->type == TrackingParameterType::Integer) {
        qlonglong number = 0;
        if (value.metaType().id() == QMetaType::QString) {
            const auto text = value.toString().trimmed().toStdString();
            auto input = std::string_view(text);
            if (!input.empty() && input.front() == '+') {
                input.remove_prefix(1);
                if (!input.empty() && (input.front() == '+' || input.front() == '-')) return reject();
            }
            const auto result = std::from_chars(input.data(), input.data() + input.size(), number, 10);
            if (input.empty() || result.ec != std::errc{} || result.ptr != input.data() + input.size()) return reject();
        } else if (value.metaType().id() == QMetaType::LongLong ||
                   value.metaType().id() == QMetaType::Int) {
            number = value.toLongLong();
        } else return reject();
        parsed = static_cast<std::int64_t>(number);
    } else {
        double number = 0.0;
        if (value.metaType().id() == QMetaType::QString) {
            const auto text = value.toString().trimmed().toStdString();
            auto input = std::string_view(text);
            if (!input.empty() && input.front() == '+') {
                input.remove_prefix(1);
                if (!input.empty() && (input.front() == '+' || input.front() == '-')) return reject();
            }
            const auto result = std::from_chars(input.data(), input.data() + input.size(), number, std::chars_format::general);
            if (input.empty() || result.ec != std::errc{} || result.ptr != input.data() + input.size()) return reject();
        } else if (value.metaType().id() == QMetaType::Double) {
            number = value.toDouble();
        } else return reject();
        parsed = number;
    }
    if (edit_model_.setDraftValue(definition->name, std::move(parsed))) return true;
    if (value.metaType().id() == QMetaType::QString)
        edit_model_.setInvalidText(definition->name, value.toString());
    return false;
}

ParameterEditModel &ParameterTableModel::editModel() const noexcept { return edit_model_; }

void ParameterTableModel::refreshAll() {
    validation_ = edit_model_.validateDraft();
    if (rowCount() == 0) return;
    emit dataChanged(index(0, 0), index(rowCount() - 1, ColumnCount - 1),
        {Qt::DisplayRole, Qt::EditRole, Qt::FontRole, Qt::AccessibleTextRole, Qt::ToolTipRole, Qt::AccessibleDescriptionRole,
         DirtyRole, ConflictRole, CurrentValueRole, DraftValueRole, ValidationErrorRole, ExactTextRole});
}

ParameterFilterProxyModel::ParameterFilterProxyModel(QObject *parent) : QSortFilterProxyModel(parent) {
    setDynamicSortFilter(true);
    setSortCaseSensitivity(Qt::CaseInsensitive);
}

void ParameterFilterProxyModel::setSearchText(const QString &text) {
    if (search_text_ == text) return;
    beginFilterChange();
    search_text_ = text.trimmed();
    endFilterChange(Direction::Rows);
}

void ParameterFilterProxyModel::setModuleId(const QString &id) {
    if (module_id_ == id) return;
    beginFilterChange();
    module_id_ = id;
    endFilterChange(Direction::Rows);
}

QString ParameterFilterProxyModel::searchText() const { return search_text_; }
QString ParameterFilterProxyModel::moduleId() const { return module_id_; }

bool ParameterFilterProxyModel::filterAcceptsRow(const int sourceRow,
                                                 const QModelIndex &sourceParent) const {
    if (!sourceModel()) return false;
    const auto sourceIndex = sourceModel()->index(sourceRow, 0, sourceParent);
    if (!module_id_.isEmpty() &&
        sourceModel()->data(sourceIndex, ParameterTableModel::ModuleRole).toString() != module_id_)
        return false;
    return search_text_.isEmpty() ||
        sourceModel()->data(sourceIndex, ParameterTableModel::SearchTextRole).toString()
            .contains(search_text_, Qt::CaseInsensitive);
}

bool ParameterFilterProxyModel::lessThan(const QModelIndex &sourceLeft,
                                         const QModelIndex &sourceRight) const {
    if (sourceLeft.column() == ParameterTableModel::CurrentColumn ||
        sourceLeft.column() == ParameterTableModel::DraftColumn) {
        const auto type = static_cast<TrackingParameterType>(
            sourceLeft.data(ParameterTableModel::TypeRole).toInt());
        const auto rightType = static_cast<TrackingParameterType>(
            sourceRight.data(ParameterTableModel::TypeRole).toInt());
        if (type != rightType) return type < rightType;
        const auto left = sourceLeft.data(sourceLeft.column() == ParameterTableModel::CurrentColumn
            ? ParameterTableModel::CurrentValueRole : ParameterTableModel::DraftValueRole);
        const auto right = sourceRight.data(sourceRight.column() == ParameterTableModel::CurrentColumn
            ? ParameterTableModel::CurrentValueRole : ParameterTableModel::DraftValueRole);
        if (!left.isValid()) return right.isValid();
        if (!right.isValid()) return false;
        if (type == TrackingParameterType::Boolean) return !left.toBool() && right.toBool();
        if (type == TrackingParameterType::Integer) return left.toLongLong() < right.toLongLong();
        return left.toDouble() < right.toDouble();
    }
    if (sourceLeft.column() == ParameterTableModel::NameColumn)
        return sourceLeft.data(ParameterTableModel::ParameterNameRole).toString() <
            sourceRight.data(ParameterTableModel::ParameterNameRole).toString();
    return QString::localeAwareCompare(sourceLeft.data(Qt::DisplayRole).toString(),
                                       sourceRight.data(Qt::DisplayRole).toString()) < 0;
}
}
