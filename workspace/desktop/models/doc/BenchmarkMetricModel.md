# BenchmarkMetricModel

## Class overview and dependencies

`aime::desktop::BenchmarkMetricModel` is a read-only `QAbstractTableModel` over an owned BenchmarkResult. Qt Core supplies model notifications and locale formatting. BenchmarkResultsView owns the model and filters it through QSortFilterProxyModel; rows are generic metric IDs rather than an application-specific metric enum.

## Public API

| Method | Contract |
| --- | --- |
| `BenchmarkMetricModel(QObject *parent = nullptr)` | Creates a QObject parent-owned flat model. |
| `setResult(BenchmarkResult result)` | Replaces the owned report between beginResetModel/endResetModel. Existing indexes become invalid. |
| `result() const noexcept` | Borrows the current DTO; the reference remains valid only until the next replacement or destruction. |
| `rowCount(parent)`, `columnCount(parent)` | Return metric rows and six columns for the root; child indexes have no rows or columns. |
| `data(index, role)` | Display/accessibility text; escaped, bounded definition tooltip; exact numeric JSON under Qt::UserRole in Value. Invalid/foreign indexes return an empty QVariant. |
| `headerData(section, orientation, role)` | Translated horizontal titles and numbered vertical rows for DisplayRole. |
| `flags(index)` | Valid rows are enabled/selectable; edits are unavailable. |

## Columns and roles

| Column | Integer | Value |
| --- | --- | --- |
| MetricId | 0 | Original stable metric ID. |
| Value | 1 | Locale-formatted recorded number; missing value displays an em dash. |
| Unit | 2 | Original unit. |
| Status | 3 | Translated known data statuses or an unknown status's original text. |
| SampleCount | 4 | Exact nonnegative integer count or em dash. |
| Definition | 5 | Original definition as plain text; tooltip is HTML-escaped and capped at 4096 characters. |
| ColumnCount | 6 | Column-count sentinel. |

Numbers retain signed/unsigned 64-bit precision and double round-trip precision. Zero and negative sentinels are displayed as recorded; missing values are never substituted with zero. Sorting/comparability and recomputation are not model responsibilities.

## Ownership and thread safety

Use and replace the model only on its GUI thread. QObject's parent owns it; its DTO is stored by value. The inherited model reset signals provide the only structural notification required for full-report replacement.

## Usage example

```cpp
#include "BenchmarkMetricModel.hpp"
#include <QObject>

void showRecordedValue(QObject &owner) {
    auto *model = new aime::desktop::BenchmarkMetricModel(&owner);
    aime::desktop::BenchmarkResult report;
    report.metrics.push_back({"capture_fps_avg", 60.0, "available", "frames/s", std::uint64_t{10}, {}});
    model->setResult(std::move(report));
}
```
