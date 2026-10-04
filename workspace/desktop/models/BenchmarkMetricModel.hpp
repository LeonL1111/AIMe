/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once
#include "../services/BenchmarkResultReader.hpp"
#include <QAbstractTableModel>
namespace aime::desktop {
class BenchmarkMetricModel final : public QAbstractTableModel {
    Q_OBJECT
public:
    enum Column : int { MetricId, Value, Unit, Status, SampleCount, Definition, ColumnCount };
    explicit BenchmarkMetricModel(QObject *parent = nullptr);
    void setResult(BenchmarkResult result);
    const BenchmarkResult &result() const noexcept;
    int rowCount(const QModelIndex &parent = {}) const override;
    int columnCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role = Qt::DisplayRole) const override;
    Qt::ItemFlags flags(const QModelIndex &index) const override;
private:
    BenchmarkResult result_;
};
}
