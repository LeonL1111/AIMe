/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "BenchmarkResultsView.hpp"
#include "../services/ErrorPresenter.hpp"
#include "../services/AnalysisPackageReader.hpp"
#include "JsonSupport.hpp"
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProgressBar>
#include <QPushButton>
#include <QSortFilterProxyModel>
#include <QTableView>
#include <QTabWidget>
#include <QThread>
#include <QVBoxLayout>
#include <stdexcept>
namespace aime::desktop {
namespace {
using runtime::detail::Json;
struct ReportJob {
    BenchmarkResult result;
    QString preview;
    QString error;
};
QByteArray readFile(const QString &name, const std::shared_ptr<std::atomic_bool> &cancelled,
        qint64 limit, bool previewOnly = false, std::string *sha = nullptr, std::uint64_t *size = nullptr) {
    const auto path = runtime::checkedAbsolutePath(runtime::pathFromUtf8(name.toUtf8().toStdString()));
    QFile file(QString::fromStdWString(path.native()));
    if (!file.open(QIODevice::ReadOnly) || file.isSequential() || file.size() < 0 || file.size() > limit)
        throw std::runtime_error("BENCH_FILE_READ_SIZE");
    const auto declared = file.size();
    QByteArray result;
    QCryptographicHash digest(QCryptographicHash::Sha256);
    qint64 consumed = 0;
    while (!file.atEnd()) {
        if (cancelled->load()) throw std::runtime_error("PACKAGE_CANCELLED");
        const auto chunk = file.read(64 * 1024);
        if (chunk.isEmpty() || (consumed += chunk.size()) > limit) throw std::runtime_error("BENCH_FILE_READ_SIZE");
        digest.addData(chunk);
        if (!previewOnly || result.isEmpty()) result.append(chunk);
    }
    if (file.error() != QFileDevice::NoError || consumed != declared || file.size() != declared)
        throw std::runtime_error("BENCH_FILE_CHANGED");
    if (cancelled->load()) throw std::runtime_error("PACKAGE_CANCELLED");
    if (sha) *sha = digest.result().toHex().toStdString();
    if (size) *size = static_cast<std::uint64_t>(consumed);
    return result;
}
void readReport(ReportJob &job, const QString &path, const std::shared_ptr<std::atomic_bool> &cancelled) {
    const auto native = runtime::checkedAbsolutePath(runtime::pathFromUtf8(path.toUtf8().toStdString()));
    const auto stop = [&] { return cancelled->load(); };
    const auto extension = QFileInfo(path).suffix().toLower();
    if (extension == QStringLiteral("zip")) {
        const aimer::TrackingConfig config;
        auto package = AnalysisPackageReader::read(native, config, stop);
        job.result = package.result ? std::move(*package.result) : BenchmarkResultReader::read("{}");
        if (package.profile) job.result.profile_document = std::move(package.profile_document);
    } else if (extension == QStringLiteral("json")) {
        const auto bytes = readFile(path, cancelled, 1024 * 1024);
        auto first = BenchmarkResultReader::read(bytes.toStdString());
        if (first.read_state == BenchmarkReadState::Current) {
            const auto definition = QFileInfo(path).dir().filePath(QStringLiteral("metrics_spec.json"));
            if (QFileInfo::exists(definition)) first = BenchmarkResultReader::read(bytes.toStdString(), readFile(definition, cancelled, 1024 * 1024).toStdString());
        }
        job.result = std::move(first);
    } else if (extension == QStringLiteral("csv") || extension == QStringLiteral("md")) {
        std::string sha;
        std::uint64_t size = 0;
        const auto prefix = readFile(path, cancelled, 2LL * 1024 * 1024 * 1024, true, &sha, &size);
        job.result = BenchmarkResultReader::read("{}");
        job.result.source_document = Json({{"file", path.toUtf8().toStdString()}, {"sha256", sha}, {"size", size},
            {"format", extension.toStdString()}, {"preview_limit_bytes", 64 * 1024}}).dump();
        job.preview = QString::fromUtf8(prefix);
    } else throw std::runtime_error("BENCH_FILE_FORMAT");
}
}
BenchmarkResultsView::BenchmarkResultsView(QWidget *parent) : QWidget(parent),
    model_(new BenchmarkMetricModel(this)), proxy_(new QSortFilterProxyModel(this)) {
    setObjectName(QStringLiteral("benchmarkResultsView"));
    auto *layout = new QVBoxLayout(this);
    auto *actions = new QHBoxLayout;
    open_ = new QPushButton(tr("打开报告…"), this);
    open_->setObjectName(QStringLiteral("benchmarkOpenReportButton"));
    open_->setAccessibleName(tr("打开 Benchmark 当前或历史报告"));
    open_->setAccessibleDescription(tr("只读校验选中的报告；可以在未连接 Core 时使用。"));
    cancel_ = new QPushButton(tr("取消读取"), this);
    cancel_->setEnabled(false);
    cancel_->hide();
    cancel_->setObjectName(QStringLiteral("benchmarkCancelReadButton"));
    cancel_->setAccessibleName(tr("取消报告读取"));
    cancel_->setAccessibleDescription(tr("停止当前报告校验，保留上次打开的内容。"));
    actions->addWidget(open_); actions->addWidget(cancel_); actions->addStretch();
    layout->addLayout(actions);
    path_ = new QLabel(tr("尚未打开报告。"), this);
    path_->setTextFormat(Qt::PlainText); path_->setWordWrap(true);
    path_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    path_->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    path_->setObjectName(QStringLiteral("benchmarkResultPath"));
    path_->hide();
    layout->addWidget(path_);
    state_ = new QLabel(tr("打开当前或历史报告，查看结果、原判定与配置。\n无需连接 Core。"), this);
    state_->setTextFormat(Qt::PlainText); state_->setWordWrap(true);
    state_->setObjectName(QStringLiteral("benchmarkResultState"));
    layout->addWidget(state_);
    content_ = new QWidget(this); content_->setObjectName(QStringLiteral("benchmarkReportContent"));
    auto *contentLayout = new QVBoxLayout(content_); contentLayout->setContentsMargins(0, 0, 0, 0);
    content_->hide();
    versions_ = new QLabel(tr("指标版本：未确认。"), content_);
    versions_->setTextFormat(Qt::PlainText); versions_->setWordWrap(true);
    versions_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    versions_->setAccessibleDescription(tr("SHA-256 分组显示，完整连续值保留在原始数据。"));
    versions_->setObjectName(QStringLiteral("benchmarkResultVersions"));
    progress_ = new QProgressBar(this); progress_->setRange(0, 0); progress_->hide();
    progress_->setAccessibleName(tr("报告校验进度")); layout->addWidget(progress_);
    auto *tabs = new QTabWidget(content_);
    tabs->setObjectName(QStringLiteral("benchmarkReportDetails"));
    auto *overview = new QWidget(tabs); auto *overviewLayout = new QVBoxLayout(overview);
    summary_ = new QLabel(overview); summary_->setTextFormat(Qt::PlainText); summary_->setWordWrap(true);
    summary_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    summary_->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    summary_->setObjectName(QStringLiteral("benchmarkResultSummary")); summary_->setAccessibleName(tr("报告概要与原受测策略"));
    overviewLayout->addWidget(summary_); overviewLayout->addStretch(); tabs->addTab(overview, tr("概要"));
    auto *metrics = new QWidget(tabs); auto *metricsLayout = new QVBoxLayout(metrics);
    auto *filter = new QLineEdit(metrics); filter->setClearButtonEnabled(true);
    filter->setPlaceholderText(tr("按 metric_id、单位或状态筛选")); filter->setAccessibleName(tr("筛选报告指标"));
    filter->setObjectName(QStringLiteral("benchmarkMetricFilter")); metricsLayout->addWidget(filter);
    proxy_->setSourceModel(model_); proxy_->setFilterKeyColumn(-1); proxy_->setFilterCaseSensitivity(Qt::CaseInsensitive);
    connect(filter, &QLineEdit::textChanged, proxy_, &QSortFilterProxyModel::setFilterFixedString);
    table_ = new QTableView(metrics); table_->setModel(proxy_); table_->setAlternatingRowColors(true);
    table_->setTabKeyNavigation(false);
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers); table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setAccessibleName(tr("报告原始指标、单位和数据状态")); table_->setObjectName(QStringLiteral("benchmarkMetricTable"));
    table_->setMinimumHeight(220); table_->horizontalHeader()->setStretchLastSection(true);
    table_->setColumnWidth(BenchmarkMetricModel::MetricId, 260); table_->setColumnWidth(BenchmarkMetricModel::Value, 160);
    metricsLayout->addWidget(table_); tabs->addTab(metrics, tr("指标"));
    auto *provenance = new QWidget(tabs); auto *provenanceLayout = new QVBoxLayout(provenance);
    provenanceLayout->addWidget(versions_);
    source_ = new QPlainTextEdit(provenance); source_->setReadOnly(true); source_->setAccessibleName(tr("报告来源与原判定"));
    source_->setObjectName(QStringLiteral("benchmarkResultSource")); provenanceLayout->addWidget(source_);
    tabs->addTab(provenance, tr("来源与原判定"));
    raw_ = new QPlainTextEdit(tabs); raw_->setReadOnly(true); raw_->setAccessibleName(tr("原始结果 JSON 或历史内容预览"));
    raw_->setObjectName(QStringLiteral("benchmarkResultRaw")); tabs->addTab(raw_, tr("原始数据")); contentLayout->addWidget(tabs);
    layout->addWidget(content_, 1); layout->addStretch();
    connect(open_, &QPushButton::clicked, this, [this] {
        const auto name = QFileDialog::getOpenFileName(this, tr("打开 Benchmark 报告"), {},
            tr("Benchmark 报告 (*.zip *.json *.csv *.md)"));
        if (!name.isEmpty()) loadPath(name);
    });
    connect(cancel_, &QPushButton::clicked, this, &BenchmarkResultsView::cancelRead);
}
BenchmarkResultsView::~BenchmarkResultsView() {
    cancelRead();
    if (worker_) worker_->wait();
}
bool BenchmarkResultsView::loading() const noexcept { return worker_ != nullptr; }
BenchmarkMetricModel *BenchmarkResultsView::metricModel() const noexcept { return model_; }
void BenchmarkResultsView::cancelRead() { pending_path_.clear(); if (cancellation_) cancellation_->store(true); }
void BenchmarkResultsView::setLoading(bool loading) {
    open_->setEnabled(!loading); cancel_->setEnabled(loading); cancel_->setVisible(loading); progress_->setVisible(loading);
}
void BenchmarkResultsView::loadPath(const QString &path) {
    if (loading()) { cancelRead(); pending_path_ = path; return; }
    cancellation_ = std::make_shared<std::atomic_bool>(false);
    const auto cancelled = cancellation_;
    const auto job = std::make_shared<ReportJob>();
    worker_ = QThread::create([job, path, cancelled] {
        try { readReport(*job, path, cancelled); }
        catch (const std::exception &error) { job->error = QString::fromUtf8(error.what()); }
    });
    auto *worker = worker_; worker->setParent(this);
    setLoading(true); state_->setText(tr("正在校验报告的版本、路径与 Hash…"));
    connect(worker, &QThread::finished, this, [this, worker, job, path] {
        worker->deleteLater();
        worker_ = nullptr; setLoading(false);
        if (!pending_path_.isEmpty()) {
            const auto next = pending_path_; pending_path_.clear(); loadPath(next); return;
        }
        if (job->error.isEmpty()) {
            const QPointer<BenchmarkResultsView> guard(this);
            displayResult(std::move(job->result), path, job->preview);
            if (guard) emit reportLoaded();
        }
        else {
            state_->setText(ErrorPresenter::text(ErrorPresenter::describe(job->error, QStringLiteral("benchmark-report")))
                + (content_->isHidden() ? tr("\n尚未打开报告，请重新选择。") : tr("\n当前内容来自上次打开的报告。")));
            emit reportFailed(job->error);
        }
    });
    worker->start();
}
void BenchmarkResultsView::displayResult(BenchmarkResult result, const QString &path, const QString &preview) {
    content_->show(); path_->show();
    path_->setText(path.isEmpty() ? tr("报告结果") : path);
    QString format;
    switch (result.read_state) {
    case BenchmarkReadState::Current: format = tr("当前结果格式"); break;
    case BenchmarkReadState::Legacy: format = tr("历史结果格式"); break;
    case BenchmarkReadState::Unversioned: format = tr("未版本化历史数据"); break;
    case BenchmarkReadState::UnsupportedMajor: format = tr("不支持此主版本；仅显示安全来源"); break;
    }
    state_->setText(format + QStringLiteral(" · ") + (result.definition_verified ? tr("定义已识别") : tr("定义未确认")));
    if (!result.read_error.empty()) state_->setText(state_->text() + tr(" · 历史结果未读取：%1").arg(QString::fromStdString(result.read_error)));
    if (!result.state.empty()) {
        QString terminal = QString::fromStdString(result.state);
        if (result.state == "complete") terminal = tr("完成");
        else if (result.state == "interrupted") terminal = tr("中断");
        else if (result.state == "failed") terminal = tr("失败");
        state_->setText(state_->text() + tr(" · 报告状态：%1").arg(terminal));
    }
    QStringList versions;
    for (const auto &[family, reference] : result.versions) {
        const auto hash = QString::fromStdString(reference.definition_sha256);
        QStringList groups;
        for (qsizetype start = 0; start < hash.size(); start += 16) groups.append(hash.mid(start, 16));
        versions.append(QString::fromStdString(family + ": " + reference.version) + QStringLiteral(" /\n")
            + groups.join(QChar(' ')));
    }
    versions_->setText(versions.isEmpty() ? tr("指标版本：未确认。") : versions.join(QChar('\n')));
    summary_->setText(summaryText(result));
    source_->setPlainText(QString::fromStdString(result.source_document) + tr("\n\n原判定（报告记录）：\n")
        + QString::fromStdString(result.verdicts_document)
        + (result.profile_document.empty() ? QString{} : tr("\n\n原受测 Profile（包内身份已校验）：\n")
            + QString::fromStdString(result.profile_document)));
    if (result.read_state == BenchmarkReadState::UnsupportedMajor) {
        raw_->clear();
        raw_->setPlaceholderText(tr("此主版本尚未支持，原文件保留在来源路径。"));
    } else {
        raw_->setPlaceholderText({});
        raw_->setPlainText(preview.isNull() ? QString::fromStdString(result.run_document) : tr("历史内容预览（最多 64 KiB）：\n") + preview);
    }
    model_->setResult(std::move(result));
}
QString BenchmarkResultsView::summaryText(const BenchmarkResult &result) const {
    QStringList rows = {tr("指标：%1 项，原数值与数据状态保留。").arg(static_cast<qulonglong>(result.metrics.size()))};
    const auto recorded = [this](const Json &document, const char *key) {
        const auto value = document.find(key);
        return value != document.end() && value->is_string()
            ? QString::fromStdString(value->get<std::string>()).left(128) : tr("未记录");
    };
    const auto source = Json::parse(result.source_document, nullptr, false);
    if (source.is_object())
        rows.append(tr("来源版本：") + recorded(source, "app_version") + tr(" · 构建域：") + recorded(source, "mode")
            + tr(" · 产物来源：") + recorded(source, "artifact_origin"));
    else rows.append(tr("来源身份：未识别，不能据此确认可比较性。"));
    const auto verdicts = Json::parse(result.verdicts_document, nullptr, false);
    if (result.read_state != BenchmarkReadState::UnsupportedMajor && verdicts.is_object() && !verdicts.empty()) {
        rows.append(tr("原判定（报告记录）"));
        int count = 0;
        for (const auto &[key, value] : verdicts.items()) {
            if (count++ == 8) { rows.append(tr("其余判定见“来源与原判定”。")); break; }
            QString label = QString::fromStdString(key).left(128);
            if (key == "DATA_SUFFICIENT") label = tr("数据充分性");
            else if (key == "PERFORMANCE_PASS") label = tr("性能");
            else if (key == "TRACKING_QUALITY_PASS") label = tr("跟踪质量");
            else if (key == "ACQUISITION_DIAGNOSTIC_ONLY") label = tr("捕获诊断");
            QString verdict = QString::fromStdString(value.is_string() ? value.get<std::string>() : value.dump()).left(256);
            if (value == "PASS") verdict = tr("通过");
            else if (value == "FAIL") verdict = tr("失败");
            else if (value == "INCONCLUSIVE") verdict = tr("证据不足");
            rows.append(label + QStringLiteral("：") + verdict);
        }
    } else rows.append(tr("原判定：未记录或此格式未识别，查看原始数据。"));
    const auto profile = Json::parse(result.profile_document, nullptr, false);
    if (profile.is_object() && profile.contains("parameters") && profile["parameters"].is_object()
            && result.read_state != BenchmarkReadState::UnsupportedMajor) {
        const auto &parameters = profile["parameters"];
        rows.append(tr("原受测 Profile：") + recorded(profile, "version")
            + tr(" · %1 项（包内身份已校验）").arg(static_cast<qulonglong>(parameters.size())));
        for (const char axis : {'x', 'y'}) {
            const auto enabled = parameters.find(std::string("control.") + axis + "_enabled");
            const auto ratio = parameters.find(std::string("control.") + axis + "_tracking_ratio");
            const auto name = axis == 'x' ? tr("水平 X") : tr("垂直 Y");
            if (enabled != parameters.end() && enabled->is_boolean() && ratio != parameters.end() && ratio->is_number())
                rows.append(name + QStringLiteral("：") + (enabled->get<bool>() ? tr("开启") : tr("关闭"))
                    + tr(" · 跟踪需求比例 ") + QString::fromStdString(ratio->dump()));
            else rows.append(tr("%1：原 Profile 未记录独立轴参数。").arg(name));
        }
    } else rows.append(tr("受测策略：未取得已校验的原 Profile，不推断轴配置。"));
    rows.append(tr("\n报告可读不代表可直接比较。对照需相同受测策略或默认等价证据；原判定不变。"));
    return rows.join(QChar('\n'));
}
}
