/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once
#include "../models/BenchmarkMetricModel.hpp"
#include <QWidget>
#include <atomic>
#include <memory>
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QProgressBar;
class QThread;
class QTableView;
class QSortFilterProxyModel;
namespace aime::desktop {
class BenchmarkResultsView final : public QWidget {
    Q_OBJECT
public:
    explicit BenchmarkResultsView(QWidget *parent = nullptr);
    ~BenchmarkResultsView() override;
    void loadPath(const QString &path);
    void displayResult(BenchmarkResult result, const QString &path = {}, const QString &preview = {});
    bool loading() const noexcept;
    BenchmarkMetricModel *metricModel() const noexcept;
signals:
    void reportLoaded();
    void reportFailed(const QString &error);
private:
    void cancelRead();
    void setLoading(bool loading);
    QString summaryText(const BenchmarkResult &result) const;
    BenchmarkMetricModel *model_;
    QSortFilterProxyModel *proxy_;
    QTableView *table_;
    QLabel *state_;
    QLabel *summary_;
    QLabel *versions_;
    QLabel *path_;
    QPlainTextEdit *source_;
    QPlainTextEdit *raw_;
    QPushButton *open_;
    QPushButton *cancel_;
    QProgressBar *progress_;
    QWidget *content_;
    QThread *worker_ = nullptr;
    QString pending_path_;
    std::shared_ptr<std::atomic_bool> cancellation_;
};
}
