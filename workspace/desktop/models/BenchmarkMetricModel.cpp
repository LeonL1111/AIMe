/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "BenchmarkMetricModel.hpp"
#include <QLocale>
#include <limits>
#include <type_traits>
namespace aime::desktop {
BenchmarkMetricModel::BenchmarkMetricModel(QObject *parent) : QAbstractTableModel(parent) {}
void BenchmarkMetricModel::setResult(BenchmarkResult result) {
    beginResetModel();
    result_ = std::move(result);
    endResetModel();
}
const BenchmarkResult &BenchmarkMetricModel::result() const noexcept { return result_; }
int BenchmarkMetricModel::rowCount(const QModelIndex &parent) const {
    return parent.isValid() ? 0 : static_cast<int>(result_.metrics.size());
}
int BenchmarkMetricModel::columnCount(const QModelIndex &parent) const { return parent.isValid() ? 0 : ColumnCount; }
QVariant BenchmarkMetricModel::data(const QModelIndex &index, int role) const {
    if (!index.isValid() || index.model() != this || index.row() < 0 || index.row() >= rowCount()
            || index.column() < 0 || index.column() >= ColumnCount) return {};
    const auto &metric = result_.metrics[static_cast<std::size_t>(index.row())];
    if (role == Qt::ToolTipRole && index.column() == Definition)
        return QStringLiteral("<pre>%1</pre>").arg(QString::fromStdString(metric.definition_document).left(4096).toHtmlEscaped());
    if (role == Qt::UserRole && index.column() == Value)
        return metric.value ? QString::fromStdString(BenchmarkResultReader::numberText(*metric.value)) : QVariant{};
    if (role != Qt::DisplayRole && role != Qt::AccessibleTextRole) return {};
    switch (index.column()) {
    case MetricId: return QString::fromStdString(metric.metric_id);
    case Value:
        if (!metric.value) return tr("—");
        return std::visit([](const auto value) {
            using Number = decltype(value);
            if constexpr (std::is_floating_point_v<Number>) return QLocale().toString(value, 'g', std::numeric_limits<double>::max_digits10);
            else if constexpr (std::is_signed_v<Number>) return QLocale().toString(static_cast<qlonglong>(value));
            else return QLocale().toString(static_cast<qulonglong>(value));
        }, *metric.value);
    case Unit: return QString::fromStdString(metric.unit);
    case Status:
        if (metric.status == "available") return tr("可用");
        if (metric.status == "insufficient") return tr("数据不足");
        if (metric.status == "unavailable") return tr("不可用");
        if (metric.status == "legacy") return tr("历史值");
        return QString::fromStdString(metric.status);
    case SampleCount: return metric.valid_sample_count ? QLocale().toString(static_cast<qulonglong>(*metric.valid_sample_count)) : tr("—");
    case Definition: return QString::fromStdString(metric.definition_document);
    }
    return {};
}
QVariant BenchmarkMetricModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (role != Qt::DisplayRole) return {};
    if (orientation == Qt::Vertical) return section >= 0 && section < rowCount() ? QVariant(section + 1) : QVariant{};
    switch (section) {
    case MetricId: return tr("metric_id");
    case Value: return tr("原数值");
    case Unit: return tr("单位");
    case Status: return tr("数据状态");
    case SampleCount: return tr("有效样本数");
    case Definition: return tr("定义说明");
    }
    return {};
}
Qt::ItemFlags BenchmarkMetricModel::flags(const QModelIndex &index) const {
    return index.isValid() && index.model() == this && index.row() >= 0 && index.row() < rowCount()
        && index.column() >= 0 && index.column() < ColumnCount ? Qt::ItemIsEnabled | Qt::ItemIsSelectable : Qt::NoItemFlags;
}
}
