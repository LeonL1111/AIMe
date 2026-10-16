/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "MainWindow.hpp"
#include "BuildInfo.hpp"
#include "../ui/Pages.hpp"
#include "../ui/Theme.hpp"
#include "../ui/HotkeyEditor.hpp"
#include "../models/ParameterTableModel.hpp"
#include "../services/HotkeyCodec.hpp"
#include "../services/ControlClient.hpp"
#include "../services/ProfileCoordinator.hpp"
#include "../services/BenchmarkCoordinator.hpp"
#include "../ui/BenchmarkPage.hpp"
#include "../services/LogService.hpp"
#include "../services/DiagnosticService.hpp"
#include "../ui/BenchmarkResultsView.hpp"
#include "RuntimeLog.hpp"
#include "ErrorCode.hpp"
#include "CoreInstance.hpp"
#include "JsonSupport.hpp"
#include "AppController.hpp"
#include "BuildInfo.hpp"
#include <QApplication>
#include <QAccessibilityHints>
#include <QClipboard>
#include <QDesktopServices>
#include <QDir>
#include <QUrl>
#include <QSet>
#include <QListView>
#include <QListWidget>
#include <QItemSelectionModel>
#include <QComboBox>
#include <QMap>
#include <QVariant>
#include <QLineEdit>
#include <QSignalBlocker>
#include <QCloseEvent>
#include <utility>
#include <cmath>
#include <tuple>
#include <QFrame>
#include <QFileSystemWatcher>
#include <QFileDialog>
#include <QFileInfo>
#include <QMessageBox>
#include <QDialog>
#include <QDateTime>
#include "../services/PreviewOptions.hpp"
#include <QCheckBox>
#include <QGridLayout>
#include <QBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QProgressBar>
#include <QStyle>
#include <QStyleHints>
#include <QResizeEvent>
#include <QScreen>
#include <QScrollArea>
#include <QSlider>
#include <QSpinBox>
#include <QShortcut>
#include <QShowEvent>
#include <QStatusBar>
#include <QAbstractScrollArea>
#include <QHeaderView>
#include <QScrollBar>
#include <QTabWidget>
#include <QTableView>
#include <QTabBar>
#include <QVBoxLayout>
#include <QTimer>
#include <QEvent>
#include <algorithm>
#include <windows.h>

namespace aime::desktop {
namespace {
QLabel *textLabel(const QString &text, QWidget *parent, const char *role = nullptr) {
    auto *label = new QLabel(text, parent);
    label->setWordWrap(true);
    label->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Minimum);
    label->setTextFormat(Qt::PlainText);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    if (role)
        label->setProperty("role", role);
    return label;
}
QFrame *statusCard(const QString &name, const QString &value, const QString &reason, QWidget *parent) {
    auto *card = new QFrame(parent);
    card->setProperty("role", "statusCard");
    auto *layout = new QVBoxLayout(card);
    layout->setContentsMargins(16, 16, 16, 16);
    layout->setSpacing(8);
    layout->addWidget(textLabel(name, card, "secondary"));
    auto *metric = textLabel(value, card);
    metric->setObjectName(QStringLiteral("metricValue"));
    metric->setProperty("metricUnavailable", true);
    metric->setToolTip(value + QLatin1Char('\n') + reason);
    metric->setAccessibleDescription(metric->toolTip());
    layout->addWidget(metric);
    return card;
}
}

MainWindow::MainWindow(QWidget *parent) : QMainWindow(parent),
    parameter_edit_model_(new ParameterEditModel(parameter_config_, this)),
    state_(new RuntimeStateModel(this)), controller_(new AppController(this)),
    poll_timer_(new QTimer(this)), freshness_timer_(new QTimer(this)), parameter_timer_(new QTimer(this)),
    instance_watcher_(new QFileSystemWatcher(this)) {
    setObjectName(QStringLiteral("mainWindow"));
    connect(QGuiApplication::styleHints()->accessibility(), &QAccessibilityHints::contrastPreferenceChanged,
        this, [this] { refreshTheme(); }, Qt::QueuedConnection);
    const auto version = aime::build::version();
    setWindowTitle(QStringLiteral("AIMe ") + QString::fromUtf8(version.data(), version.size()));
    auto *root = new QWidget(this);
    root->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    auto *layout = new QVBoxLayout(root);
    layout->setSizeConstraint(QLayout::SetNoConstraint);
    layout->setContentsMargins(20, 16, 20, 16);
    layout->setSpacing(16);
    auto *summaryScroll = new QScrollArea(root);
    summaryScroll->setObjectName(QStringLiteral("summaryArea"));
    summaryScroll->setAccessibleName(tr("连接、运行与配置状态"));
    summaryScroll->setFrameShape(QFrame::NoFrame); summaryScroll->setWidgetResizable(true);
    summaryScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    summaryScroll->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Maximum);
    auto *summaryContent = new QWidget(summaryScroll);
    auto *summaryLayout = new QVBoxLayout(summaryContent);
    summaryLayout->setSizeConstraint(QLayout::SetMinimumSize);
    summaryLayout->setContentsMargins(0, 0, 0, 0); summaryLayout->setSpacing(8);
    summaryScroll->setWidget(summaryContent);
    auto *header = new QGridLayout;
    header->setObjectName(QStringLiteral("summaryHeaderLayout"));
    auto *title = textLabel(windowTitle(), root);
    title->setObjectName(QStringLiteral("windowTitleLabel"));
    auto titleFont = title->font();
    titleFont.setPointSizeF(titleFont.pointSizeF() * 1.25);
    titleFont.setWeight(QFont::DemiBold);
    title->setFont(titleFont);
    header->addWidget(title, 0, 0);
    auto *connection = textLabel(tr("未连接"), root);
    connection->setObjectName(QStringLiteral("connectionState"));
    connection->setAccessibleName(tr("实例连接状态：未连接"));
    auto *core = textLabel(tr("Core 状态未知"), root, "secondary");
    core->setObjectName(QStringLiteral("coreState"));
    auto *saved = textLabel(tr("尚未加载设置"), root, "secondary");
    saved->setObjectName(QStringLiteral("saveState"));
    header->addWidget(connection, 0, 1);
    header->setColumnStretch(1, 1);
    summaryLayout->addLayout(header);
    layout->addWidget(summaryScroll);
    auto *connecting = new QProgressBar(root);
    connecting->setObjectName(QStringLiteral("connectingProgress"));
    connecting->setRange(0, 0); connecting->setTextVisible(false); connecting->setMaximumHeight(4);
    connecting->setAccessibleName(tr("正在连接 Core，阶段见实例连接状态"));
    connecting->hide(); summaryLayout->addWidget(connecting);
    auto *errorBanner = textLabel({}, root, "errorBanner");
    errorBanner->setObjectName(QStringLiteral("instanceErrorBanner"));
    errorBanner->setAccessibleName(tr("实例错误")); errorBanner->hide(); summaryLayout->addWidget(errorBanner);
    auto *actions = new QGridLayout;
    actions->setObjectName(QStringLiteral("runPrimaryActionsLayout"));
    actions->setHorizontalSpacing(8); actions->setVerticalSpacing(8);
    const QList<std::pair<QString, QString>> topActions = {
        {tr("连接"), QStringLiteral("connectCoreButton")},
        {tr("启动"), QStringLiteral("startCoreButton")},
        {tr("停止"), QStringLiteral("stopCoreButton")},
        {tr("暂停"), QStringLiteral("pauseCoreButton")},
        {tr("继续"), QStringLiteral("resumeCoreButton")}};
    for (const auto &[name, objectName] : topActions) {
        auto *button = unavailableAction(name, root);
        button->setObjectName(objectName);
        actions->addWidget(button, actions->count(), 0);
    }
    auto *operation = textLabel({}, root, "secondary");
    operation->setObjectName(QStringLiteral("operationState"));
    operation->hide();
    summaryLayout->addWidget(operation);
    cards_ = new QWidget(root);
    cards_->setObjectName(QStringLiteral("summaryCards"));
    cardLayout_ = new QGridLayout(cards_);
    cardLayout_->setContentsMargins(0, 0, 0, 0);
    cardLayout_->setSpacing(12);
    statusCards_ = {
        statusCard(tr("性能"), QStringLiteral("—"), tr("暂无 Core 遥测"), cards_),
        statusCard(tr("延迟"), QStringLiteral("—"), tr("尚无延迟测量"), cards_),
        statusCard(QStringLiteral("GPU / Runtime"), tr("未知"), tr("尚未获取运行环境"), cards_),
        statusCard(tr("捕获 / 跟踪"), tr("未知"), tr("暂无捕获与跟踪状态"), cards_)};
    statusCards_.at(2)->findChild<QLabel *>(QStringLiteral("metricValue"))->setProperty("metricDetail", true);
    compactSummary_ = textLabel(tr("性能 —  ·  延迟 —  ·  GPU / Runtime 未知  ·  捕获 / 跟踪 未知"), root, "secondary");
    compactSummary_->setObjectName(QStringLiteral("compactSummary"));
    auto *tabs = new QTabWidget(root);
    tabs->setObjectName(QStringLiteral("pageTabs"));
    tabs->setAccessibleName(tr("控制面板页面"));
    tabs->setAccessibleDescription(tr("Ctrl+1 至 Ctrl+7 切换页面；左侧导航方向键选择页面。"));
    tabs->setUsesScrollButtons(true);
    tabs->addTab(createRunPage(tabs), tr("运行"));
    tabs->addTab(createPreviewPage(tabs), tr("实时预览"));
    tabs->addTab(createTrackingPage(tabs, parameter_edit_model_), tr("跟踪参数"));
    tabs->addTab(createOtherFeaturesPage(tabs), tr("其它功能"));
    tabs->addTab(createBenchmarkPage(tabs), tr("性能测试"));
    tabs->addTab(createHotkeysPage(tabs), tr("热键"));
    tabs->addTab(createDiagnosticsPage(tabs), tr("诊断"));
    auto *runControls = findChild<QWidget *>(QStringLiteral("runControls"));
    auto *runControlsLayout = qobject_cast<QVBoxLayout *>(runControls->layout());
    runControlsLayout->insertWidget(0, core);
    runControlsLayout->insertLayout(1, actions);
    findChild<QWidget *>(QStringLiteral("runBasicSettings"))->layout()->addWidget(saved);
    saved->hide();
    auto *runPage = qobject_cast<QScrollArea *>(tabs->widget(0));
    runPage->viewport()->installEventFilter(this);
    findChild<QScrollArea *>(QStringLiteral("previewPage"))->viewport()->installEventFilter(this);
    findChild<QScrollArea *>(QStringLiteral("otherFeaturesPage"))->viewport()->installEventFilter(this);
    findChild<QScrollArea *>(QStringLiteral("hotkeysPage"))->viewport()->installEventFilter(this);
    findChild<QScrollArea *>(QStringLiteral("trackingContentScroll"))->viewport()->installEventFilter(this);
    findChild<QTableView *>(QStringLiteral("parameterTable"))->viewport()->installEventFilter(this);
    auto *runLayout = qobject_cast<QVBoxLayout *>(runPage->widget()->layout());
    runLayout->insertWidget(runLayout->count() - 1, cards_);
    runLayout->insertWidget(runLayout->count() - 1, compactSummary_);
    tabs->tabBar()->hide();
    tabs->tabBar()->setFocusPolicy(Qt::NoFocus);
    tabs->setFocusProxy(nullptr);
    tabs->setFocusPolicy(Qt::NoFocus);
    auto *navigation = new QListWidget(root);
    navigation->setObjectName(QStringLiteral("pageNavigation"));
    navigation->setAccessibleName(tr("页面导航"));
    navigation->setAccessibleDescription(tr("方向键切换七个页面；Ctrl+1至Ctrl+7可直接选择。"));
    navigation->setFixedWidth((std::max)(136, navigation->fontMetrics().horizontalAdvance(tr("实时预览")) + 32));
    navigation->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    for (int index = 0; index < tabs->count(); ++index) {
        auto *item = new QListWidgetItem(tabs->tabText(index), navigation);
        item->setData(Qt::UserRole, tabs->widget(index)->objectName());
        item->setSizeHint(QSize(0, (std::max)(36, navigation->fontMetrics().height() + 12)));
    }
    connect(navigation, &QListWidget::currentRowChanged, tabs, [tabs, navigation](int row) {
        if (row < 0) return;
        const auto id = navigation->item(row)->data(Qt::UserRole).toString();
        auto *page = tabs->findChild<QWidget *>(id);
        if (page) tabs->setCurrentWidget(page);
    });
    connect(navigation, &QListWidget::itemSelectionChanged, navigation, [navigation] {
        const auto selected = navigation->selectedItems();
        if (selected.size() == 1 && navigation->currentItem() != selected.first())
            navigation->setCurrentItem(selected.first());
    });
    connect(tabs, &QTabWidget::currentChanged, navigation, [tabs, navigation](int index) {
        if (index < 0) return;
        const auto id = tabs->widget(index)->objectName();
        for (int row = 0; row < navigation->count(); ++row)
            if (navigation->item(row)->data(Qt::UserRole).toString() == id) navigation->setCurrentRow(row);
    });
    connect(tabs, &QTabWidget::currentChanged, this, [this] {
        QTimer::singleShot(0, this, &MainWindow::updateSummary);
    });
    navigation->setCurrentRow(0);
    auto *body = new QHBoxLayout;
    body->setSpacing(12);
    body->addWidget(navigation);
    body->addWidget(tabs, 1);
    layout->addLayout(body, 1);
    for (int index = 0; index < tabs->count(); ++index) {
        auto *shortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+%1").arg(index + 1)), this);
        connect(shortcut, &QShortcut::activated, tabs, [tabs, index] { tabs->setCurrentIndex(index); });
    }
    setCentralWidget(root);
    for (const auto *name : {"openPreviewButton", "applyParameterDraftButton", "applyBodyHeightButton",
            "applyHotkeysButton", "startBenchmarkButton"})
        findChild<QPushButton *>(QString::fromLatin1(name))->setProperty("primaryAction", true);
    statusBar()->setSizeGripEnabled(true);
    statusBar()->addPermanentWidget(textLabel(QString::fromLatin1(aime::build::version().data()), this));
    auto *diagnostics = findChild<QPushButton *>(QStringLiteral("exportDiagnosticsButton"));
    diagnostics_ = new DiagnosticService(this);
    connect(diagnostics, &QPushButton::clicked, this, [this] { exportDiagnostics(false); });
    connect(findChild<QPushButton *>(QStringLiteral("exportSelectedDiagnosticsButton")), &QPushButton::clicked,
        this, [this] { exportDiagnostics(true); });
    connect(diagnostics_, &DiagnosticService::changed, this, [this] {
        const bool enabled = context_.has_value() && !diagnostics_->busy();
        findChild<QPushButton *>(QStringLiteral("exportDiagnosticsButton"))->setEnabled(enabled);
        renderDiagnosticSelection();
    });
    connect(diagnostics_, &DiagnosticService::exported, this, [this](const QString &file) {
        const auto summary = diagnostic_export_summary_;
        diagnostic_export_summary_.clear();
        auto *dialog = new QDialog(this);
        dialog->setObjectName(QStringLiteral("diagnosticExportResult"));
        dialog->setWindowTitle(tr("诊断已导出")); dialog->setAttribute(Qt::WA_DeleteOnClose);
        auto *layout = new QVBoxLayout(dialog);
        const auto path = QDir::toNativeSeparators(file);
        auto *result = textLabel(summary.isEmpty() ? tr("诊断已导出") : summary, dialog, "pageTitle");
        result->setObjectName(QStringLiteral("diagnosticExportSummary"));
        result->setAccessibleDescription(result->text());
        layout->addWidget(result);
        layout->addWidget(textLabel(tr("保存位置"), dialog));
        auto *location = textLabel(path, dialog);
        location->setObjectName(QStringLiteral("diagnosticExportPath"));
        location->setAccessibleName(tr("保存位置"));
        location->setAccessibleDescription(location->text()); location->setFocusPolicy(Qt::StrongFocus);
        layout->addWidget(location);
        auto *feedback = textLabel({}, dialog); feedback->setObjectName(QStringLiteral("diagnosticExportFeedback"));
        feedback->hide(); layout->addWidget(feedback);
        auto *actions = new QHBoxLayout;
        auto *copy = new QPushButton(tr("复制路径"), dialog); copy->setObjectName(QStringLiteral("copyDiagnosticPathButton"));
        auto *open = new QPushButton(tr("打开所在文件夹"), dialog); open->setObjectName(QStringLiteral("openDiagnosticDirectoryButton"));
        auto *close = new QPushButton(tr("关闭"), dialog); close->setObjectName(QStringLiteral("closeDiagnosticExportButton"));
        for (auto *button : {copy, open, close}) {
            button->setAccessibleName(button->text()); button->setAccessibleDescription(button->text());
            actions->addWidget(button);
        }
        layout->addLayout(actions);
        connect(copy, &QPushButton::clicked, dialog, [path] { QApplication::clipboard()->setText(path); });
        connect(open, &QPushButton::clicked, dialog, [this, path, feedback] {
            const auto directory = QFileInfo(path).absolutePath();
            if (!QFileInfo(directory).isDir() || !QDesktopServices::openUrl(QUrl::fromLocalFile(directory))) {
                setStatusText(feedback, tr("无法打开文件夹，请复制路径后手动打开。"));
                feedback->setAccessibleDescription(feedback->text()); feedback->show();
                presentError(QStringLiteral("DIAGNOSTIC_OPEN_DIRECTORY_FAILED"), QStringLiteral("diagnostic-open"));
            }
        });
        connect(close, &QPushButton::clicked, dialog, &QDialog::accept);
        applyTypography(*dialog);
        dialog->open();
    });
    connect(diagnostics_, &DiagnosticService::failed, this, [this](const QString &code) {
        diagnostic_export_summary_.clear();
        presentError(code, QStringLiteral("diagnostic-export"));
    });
    connect(controller_, &AppController::errorOccurred, this, [this](const QString &code, const QString &stage) {
        if (closing_) {
            closing_ = false; close_requested_ = false; close_waiting_ = false; close_save_discarded_ = false;
            background_requested_ = false; renderControls();
        }
        if (stage == QStringLiteral("core-exit")) {
            if (context_ && context_->components.contains("core")) {
                try {
                    const auto identity = runtime::detail::objectFromFile(context_->state_root / "instance.json");
                    const auto &core = context_->components.at("core");
                    if (identity.at("schema") == "aime.v2.instance.v1" && identity.at("instance_id") == context_->instance_id &&
                        identity.at("namespace_id") == context_->namespace_id && identity.at("release_id") == context_->release_id &&
                        identity.at("core_artifact_sha256") == core.artifact_sha256 && identity.at("component_ids").at("core") == core.component_id) {
                        auto terminal = *context_;
                        terminal.build_id = identity.at("build_id").get<std::string>();
                        logs_->setCoreContext(terminal);
                    }
                } catch (const std::exception &) { log_error_ = QStringLiteral("LOG_CORE_IDENTITY_UNAVAILABLE"); }
            }
            logs_->poll(true);
            QTimer::singleShot(250, this, [this] { logs_->poll(true); });
            QTimer::singleShot(500, this, [this, code, stage] { presentError(code, stage); });
        } else if (stage == QStringLiteral("input-control")) {
            QTimer::singleShot(0, this, [this, code, stage] {
                const bool hasSource = std::any_of(errors_.begin(), errors_.end(), [&](const PresentedError &source) {
                    return source.event && source.event->module != runtime::ErrorModule::Desktop && source.code == code;
                });
                if (!hasSource) presentError(code, stage);
            });
        } else if (stage == QStringLiteral("core-control") && code.startsWith(QStringLiteral("CONTROL_"))) {
            QTimer::singleShot(0, this, [this, code, stage] {
                if (errors_.isEmpty() || errors_.last().code != code || errors_.last().requestId.isEmpty())
                    presentError(code, stage);
            });
        } else presentError(code, stage);
    });
    connect(findChild<BenchmarkResultsView *>(), &BenchmarkResultsView::reportFailed, this,
        [this](const QString &code) { cancelBenchmarkClose(); presentError(code, QStringLiteral("benchmark-report")); });
    connect(findChild<BenchmarkResultsView *>(), &BenchmarkResultsView::reportLoaded, this, &MainWindow::finishCloseWait);
    const auto available = screen()->availableGeometry();
    const QSize initial((std::min)(1120, available.width()), (std::min)(860, available.height()));
    resize(initial);
    move(available.center() - QPoint(width() / 2, height() / 2));
    updateSummary();
    poll_timer_->setInterval(std::chrono::seconds(1));
    freshness_timer_->setInterval(std::chrono::seconds(1));
    connect(poll_timer_, &QTimer::timeout, this, &MainWindow::pollRuntime);
    connect(freshness_timer_, &QTimer::timeout, state_, &RuntimeStateModel::refreshFreshness);
    connect(parameter_timer_, &QTimer::timeout, this, [this] {
        if (client_ && client_->isConnected()) client_->refreshParameters();
    });
    connect(parameter_edit_model_, &ParameterEditModel::refreshRequested, this, [this] {
        if (client_ && client_->isConnected()) client_->refreshParameters();
    });
    connect(tabs, &QTabWidget::currentChanged, this, [this] { updatePollingBudget(); updateSummary(); });
    connect(state_, &RuntimeStateModel::changed, this, &MainWindow::renderRuntime);
    connect(state_, &RuntimeStateModel::changed, this, [this] {
        if (state_->connection() != RuntimeStateModel::Connection::Connected)
            parameter_edit_model_->setRuntimeConnected(false);
    });
    connect(instance_watcher_, &QFileSystemWatcher::directoryChanged, this, [this] { pollRuntime(); });
    connect(instance_watcher_, &QFileSystemWatcher::fileChanged, this, [this] { pollRuntime(); });
    connect(parameter_edit_model_, &ParameterEditModel::changed, this, [this] {
        if (profiles_) { renderProfile(); configureStartup(); }
    });
    logs_ = new LogService(this); log_model_ = new LogModel(this); log_filter_ = new LogFilterModel(this);
    log_filter_->setSourceModel(log_model_);
    auto *logView = findChild<QListView *>(QStringLiteral("logView")); logView->setModel(log_filter_);
    connect(logs_, &LogService::batchReady, log_model_, &LogModel::appendBatch);
    connect(logs_, &LogService::batchReady, this, [this](const QList<LogEntry> &entries) {
        for (const auto &entry : entries) {
            if (entry.producer != QStringLiteral("core") || !entry.event ||
                entry.event->result == runtime::ErrorResult::Succeeded ||
                entry.event->result == runtime::ErrorResult::Cancelled) continue;
            presentError(ErrorPresenter::describe(*entry.event, entry.instance));
        }
    });
    connect(logs_, &LogService::changed, this, &MainWindow::renderLogs);
    connect(logs_, &LogService::errorOccurred, this,
        [this](const QString &code) { presentError(code, QStringLiteral("log-read")); });
    log_filter_->setMinimumLevel(1);
    auto *producer = findChild<QComboBox *>(QStringLiteral("logProducerFilter"));
    connect(producer, &QComboBox::currentIndexChanged, this, [this, producer] {
        findChild<QListView *>(QStringLiteral("logView"))->selectionModel()->clearSelection();
        log_filter_->setProducerFilter(producer->currentData().toString());
    });
    const auto followLogs = [this, logView] {
        if (log_following_ && logView->selectionModel()->selectedRows().isEmpty())
            QTimer::singleShot(0, this, [this, logView] {
                if (log_following_ && logView->selectionModel()->selectedRows().isEmpty()) logView->scrollToBottom();
            });
    };
    connect(log_filter_, &QAbstractItemModel::rowsInserted, this, followLogs);
    connect(logView->verticalScrollBar(), &QScrollBar::valueChanged, this, [this, logView](int value) {
        log_following_ = value == logView->verticalScrollBar()->maximum();
    });
    connect(logView->selectionModel(), &QItemSelectionModel::selectionChanged, this, &MainWindow::renderDiagnosticSelection);
    connect(log_filter_, &QAbstractItemModel::rowsRemoved, this, &MainWindow::renderDiagnosticSelection);
    connect(log_filter_, &QAbstractItemModel::modelReset, this, &MainWindow::renderDiagnosticSelection);
    auto *copyLog = findChild<QPushButton *>(QStringLiteral("copyLogButton"));
    connect(copyLog, &QPushButton::clicked, this, [logView] {
        auto rows = logView->selectionModel()->selectedRows();
        std::sort(rows.begin(), rows.end(), [](const QModelIndex &left, const QModelIndex &right) { return left.row() < right.row(); });
        QStringList text; for (const auto &row : std::as_const(rows)) text.append(row.data().toString());
        if (!text.isEmpty()) QApplication::clipboard()->setText(text.join(QLatin1Char('\n')));
    });
    connect(findChild<QPushButton *>(QStringLiteral("copyErrorCodeButton")), &QPushButton::clicked, this, [this] {
        if (const auto error = selectedDiagnosticError()) QApplication::clipboard()->setText(error->code);
    });
    auto *details = new QDialog(this);
    details->setObjectName(QStringLiteral("diagnosticDetailsDialog")); details->setWindowTitle(tr("错误详情"));
    details->resize(680, 440);
    auto *detailLayout = new QVBoxLayout(details);
    auto *detailScroll = new QScrollArea(details); detailScroll->setWidgetResizable(true);
    auto *detailContent = new QWidget(detailScroll);
    auto *detailContentLayout = new QVBoxLayout(detailContent);
    detailContentLayout->setContentsMargins(0, 0, 0, 0);
    auto *reason = textLabel({}, detailContent, "pageTitle"); reason->setObjectName(QStringLiteral("diagnosticErrorReason"));
    auto *action = textLabel({}, detailContent); action->setObjectName(QStringLiteral("diagnosticErrorAction"));
    auto *divider = new QFrame(detailContent); divider->setFrameShape(QFrame::HLine);
    auto *detailText = textLabel({}, detailContent, "secondary"); detailText->setObjectName(QStringLiteral("diagnosticErrorDetails"));
    for (auto *label : {reason, action, detailText}) label->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    detailContentLayout->addWidget(reason); detailContentLayout->addWidget(action);
    detailContentLayout->addWidget(divider); detailContentLayout->addWidget(detailText); detailContentLayout->addStretch();
    detailText->setFocusPolicy(Qt::StrongFocus); detailScroll->setWidget(detailContent); detailLayout->addWidget(detailScroll, 1);
    for (const auto &[name, caption] : {std::pair{"retryLogitechButton", "重新检测 Logitech"},
            std::pair{"switchWindowsInputButton", "切换至 Windows Standard Input"}, std::pair{"verifyCurrentInputButton", "验证当前输入"}}) {
        auto *button = new QPushButton(tr(caption), details); button->setObjectName(QString::fromLatin1(name));
        button->setAccessibleName(button->text()); button->setAccessibleDescription(button->text());
        button->setEnabled(false); detailLayout->addWidget(button, 0, Qt::AlignLeft);
    }
    auto *closeDetails = new QPushButton(tr("关闭"), details);
    closeDetails->setObjectName(QStringLiteral("closeDiagnosticDetailsButton"));
    closeDetails->setAccessibleName(closeDetails->text()); closeDetails->setAccessibleDescription(tr("关闭当前错误详情"));
    detailLayout->addWidget(closeDetails, 0, Qt::AlignRight);
    connect(closeDetails, &QPushButton::clicked, details, &QDialog::reject);
    connect(findChild<QPushButton *>(QStringLiteral("errorDetailsButton")), &QPushButton::clicked, this, &MainWindow::showDiagnosticDetails);
    connectActions();
    applyTypography(*this);
    renderBodyHeight();
    renderAxisControls();
}
MainWindow::~MainWindow() {
    finishHotkeyRecording();
    if (log_writer_) (void)log_writer_->write(runtime::LogLevel::Info, "desktop.lifecycle", "GUI closing");
}

RuntimeStateModel *MainWindow::runtimeState() noexcept { return state_; }
const RuntimeStateModel *MainWindow::runtimeState() const noexcept { return state_; }
ParameterEditModel *MainWindow::parameterEditModel() noexcept { return parameter_edit_model_; }
const ParameterEditModel *MainWindow::parameterEditModel() const noexcept { return parameter_edit_model_; }
std::chrono::milliseconds MainWindow::parameterPollingInterval() const { return parameter_timer_->intervalAsDuration(); }
std::chrono::milliseconds MainWindow::pollingInterval() const { return poll_timer_->intervalAsDuration(); }
void MainWindow::connectActions() {
    for (const auto *axis : {"X", "Y"}) {
        auto *check = findChild<QCheckBox *>(QStringLiteral("axis") + QString::fromLatin1(axis) + QStringLiteral("Enabled"));
        const auto name = "control." + QString::fromLatin1(axis).toLower().toStdString() + "_enabled";
        connect(check, &QCheckBox::clicked, this, [this, check, name](bool enabled) {
            if (!check->isEnabled() || !profiles_) { renderAxisControls(); return; }
            axis_request_ = std::make_pair(name, enabled); axis_message_.clear();
            if (!profiles_->applySingleParameter(name, enabled)) {
                axis_request_.reset(); axis_message_ = tr("修改未提交，请核对配置状态。");
            }
            renderAxisControls();
        });
        const auto prefix = QStringLiteral("axis") + QString::fromLatin1(axis);
        const auto ratioName = "control." + QString::fromLatin1(axis).toLower().toStdString() + "_tracking_ratio";
        auto *ratio = findChild<QLineEdit *>(prefix + QStringLiteral("RatioEditor"));
        connect(ratio, &QLineEdit::textEdited, this, [this, ratio] {
            ratio->setProperty("draftDirty", true); axis_message_.clear(); renderControls();
        });
        auto *apply = findChild<QPushButton *>(prefix + QStringLiteral("ApplyButton"));
        connect(apply, &QPushButton::clicked, this, [this, ratio, apply, ratioName] {
            if (!apply->isEnabled() || !profiles_ || !ratio->hasAcceptableInput()) return;
            bool valid = false; const auto value = ratio->text().toDouble(&valid);
            if (!valid || !std::isfinite(value) || value < 0.5 || value > 1.5) return;
            axis_request_ = std::make_pair(ratioName, value); axis_message_.clear();
            if (!profiles_->applySingleParameter(ratioName, value)) {
                axis_request_.reset(); axis_message_ = tr("比例未提交，输入已保留，请核对配置状态。");
            }
            renderControls();
        });
        connect(findChild<QPushButton *>(prefix + QStringLiteral("DiscardButton")), &QPushButton::clicked,
            this, [this, ratio, ratioName] {
                if (axis_request_) return;
                const auto *value = parameter_edit_model_->currentValue(ratioName);
                const QSignalBlocker blocker(ratio);
                ratio->setText(value ? parameter_edit_model_->valueText(ratioName, *value) : QString{});
                ratio->setProperty("draftDirty", false); axis_message_.clear(); renderControls();
            });
    }
    connect(findChild<QPushButton *>(QStringLiteral("retryAxisSaveButton")), &QPushButton::clicked, this, [this] {
        if (profiles_) profiles_->retrySave();
    });
    auto *adaptive = findChild<QCheckBox *>(QStringLiteral("headBodyAdaptiveCheck"));
    connect(adaptive, &QCheckBox::clicked, this, [this, adaptive](bool enabled) {
        if (!adaptive->isEnabled() || !profiles_) { renderBodyHeight(); return; }
        head_body_request_ = enabled; body_height_message_.clear();
        if (!profiles_->applySingleParameter("selection.body_first_head_fallback_enabled", enabled)) {
            head_body_request_.reset(); body_height_message_ = tr("修改未提交，请核对配置状态。");
        }
        renderBodyHeight();
    });
    auto *height = findChild<QSlider *>(QStringLiteral("bodyHeightSlider"));
    auto *percent = findChild<QSpinBox *>(QStringLiteral("bodyHeightPercent"));
    const auto edited = [this, height, percent](int value) {
        const QSignalBlocker sliderBlocker(height), spinBlocker(percent);
        if (height->value() != value) height->setValue(value);
        if (percent->value() != value) percent->setValue(value);
        body_height_dirty_ = true; body_height_message_.clear(); renderControls();
    };
    connect(height, &QSlider::valueChanged, this, edited);
    connect(percent, &QSpinBox::valueChanged, this, edited);
    connect(percent->findChild<QLineEdit *>(), &QLineEdit::textEdited, this, [this] {
        body_height_dirty_ = true; body_height_message_.clear(); renderControls();
    });
    connect(findChild<QPushButton *>(QStringLiteral("applyBodyHeightButton")), &QPushButton::clicked, this, [this, percent] {
        if (!percent->hasAcceptableInput()) return;
        percent->interpretText();
        renderBodyHeight();
        if (!findChild<QPushButton *>(QStringLiteral("applyBodyHeightButton"))->isEnabled()) return;
        const double offset = (50 - percent->value()) / 100.0;
        body_height_request_ = offset;
        if (!profiles_->applySingleParameter("control.body_anchor_offset_ratio", offset)) {
            body_height_request_.reset(); body_height_message_ = tr("请求未开始，选择值已保留，请核对当前状态。");
        }
        renderBodyHeight();
    });
    connect(findChild<QPushButton *>(QStringLiteral("discardBodyHeightButton")), &QPushButton::clicked, this, [this] {
        body_height_dirty_ = false; body_height_message_.clear(); renderControls();
    });
    connect(findChild<QPushButton *>(QStringLiteral("retryBodyHeightSaveButton")), &QPushButton::clicked, this, [this] {
        if (profiles_) profiles_->retrySave();
    });
    for (const auto &[button, module, parameter] : {
            std::tuple{"bodyParameterButton", "control", "control.body_anchor_offset_ratio"},
            std::tuple{"headBodyParameterButton", "selection", "selection.body_first_head_fallback_enabled"}}) {
        connect(findChild<QPushButton *>(QString::fromLatin1(button)), &QPushButton::clicked, this,
            [this, module, parameter] {
                auto *tabs = findChild<QTabWidget *>(QStringLiteral("pageTabs"));
                tabs->setCurrentWidget(findChild<QWidget *>(QStringLiteral("trackingPage")));
                auto *filter = findChild<QComboBox *>(QStringLiteral("parameterModuleFilter"));
                filter->setCurrentIndex(filter->findData(QString::fromLatin1(module)));
                findChild<QLineEdit *>(QStringLiteral("parameterSearch"))->setText(QString::fromLatin1(parameter));
            });
    }
    const auto action = [this](const char *name, auto method) {
        auto *button = findChild<QPushButton *>(QString::fromLatin1(name));
        if (!button) throw std::runtime_error("WINDOW_CONTROL_WIDGETS");
        connect(button, &QPushButton::clicked, this, [this, method] {
            renderControls();
            if (!(controller_->*method)()) {
                findChild<QLabel *>(QStringLiteral("operationState"))->setText(tr("当前操作不可用，请等待状态确认"));
            }
        });
    };
    action("startCoreButton", &AppController::start); action("pauseCoreButton", &AppController::pause);
    action("resumeCoreButton", &AppController::resume); action("stopCoreButton", &AppController::stop);
    action("restartCoreButton", &AppController::restart); action("refreshStatusButton", &AppController::refresh);
    connect(findChild<QPushButton *>(QStringLiteral("closeBackgroundButton")), &QPushButton::clicked, this, [this] {
        background_requested_ = true; close();
    });
    for (const auto &option : previewOptions) {
        auto *check = findChild<QCheckBox *>(QString::fromLatin1(option.field));
        connect(check, &QCheckBox::clicked, this, [this, command = QString::fromLatin1(option.command)](bool enabled) {
            changePreview(command, enabled);
        });
    }
    for (const auto &[name, enabled] : {std::pair{"openPreviewButton", true}, std::pair{"closePreviewButton", false}})
        connect(findChild<QPushButton *>(QString::fromLatin1(name)), &QPushButton::clicked, this, [this, enabled] {
            changePreview(QStringLiteral("set_preview_enabled"), enabled);
        });
    connect(findChild<QPushButton *>(QStringLiteral("restoreDefaultsButton")), &QPushButton::clicked, this, [this] {
        if (!profiles_) return;
        auto values = runtime::detail::objectFromJson(profiles_->preferences().toStdString());
        values["target"] = "ct_head"; values["game_sensitivity"] = 1.0; values["tracking_strength"] = 1.0;
        profiles_->applyPreferences(QByteArray::fromStdString(values.dump()));
    });
    connect(findChild<QPushButton *>(QStringLiteral("connectCoreButton")), &QPushButton::clicked, this, &MainWindow::pollRuntime);
    connect(findChild<QComboBox *>(QStringLiteral("targetEditor")), &QComboBox::activated, this, [this] {
        changePreference("target", findChild<QComboBox *>(QStringLiteral("targetEditor"))->currentData());
    });
    const auto numeric = [this](const char *name, const char *key) {
        auto *editor = findChild<QLineEdit *>(QString::fromLatin1(name));
        if (!editor) throw std::runtime_error("WINDOW_CONTROL_WIDGETS");
        connect(editor, &QLineEdit::textEdited, this, [this, editor] { editor->setProperty("draftDirty", true); renderControls(); });
        connect(editor, &QLineEdit::editingFinished, this, [this, editor, key] {
            if (close_dialog_ || close_requested_) return;
            bool ok = false;
            const auto number = editor->text().toDouble(&ok);
            if (!editor->hasAcceptableInput() || !ok || !std::isfinite(number))
                findChild<QLabel *>(QStringLiteral("operationState"))->setText(tr("输入无效或请求尚未确认，草稿已保留"));
            else changePreference(key, number);
        });
    };
    numeric("gameSensitivityEditor", "game_sensitivity");
    numeric("trackingStrengthEditor", "tracking_strength");
    recording_timer_ = new QTimer(this);
    recording_timer_->setInterval(500);
    connect(recording_timer_, &QTimer::timeout, this, [this] {
        if (!hotkeyCaptureActive() || !client_ ||
            !client_->sendCommand(QStringLiteral("set_hotkey_recording"), true)) {
            for (const auto &option : hotkeyOptions)
                findChild<HotkeyEditor *>(QString::fromLatin1(option.field) + QStringLiteral("Editor"))->cancelCapture();
            finishHotkeyRecording();
        }
    });
    connect(findChild<QCheckBox *>(QStringLiteral("hotkeyVoiceCheck")), &QCheckBox::clicked, this, [this](bool enabled) {
        if (canEditHotkeys() && client_->supportsHotkeyVoice() && !hotkeyCaptureActive() && !recording_pending_)
            changePreference("hotkey_voice_enabled", enabled);
        renderControls();
    });
    connect(findChild<QCheckBox *>(QStringLiteral("keyTrackingCheck")), &QCheckBox::clicked, this, [this](bool enabled) {
        const auto status = state_->snapshot();
        if (!profiles_ || !profiles_->canApply() || !status || !client_->supportsKeyTracking()
            || (enabled && (!status->contains("hotkey_tracking_trigger") || status->at("hotkey_tracking_trigger") == "none"))) {
            findChild<QLabel *>(QStringLiteral("keyTrackingState"))->setText(tr("请先在热键页设置并保存跟踪触发键。"));
            renderFeaturePreferences(); return;
        }
        changePreference("key_tracking_enabled", enabled);
        renderControls();
    });
    for (const auto &option : hotkeyOptions) {
        const auto name = QString::fromLatin1(option.field);
        auto *editor = findChild<HotkeyEditor *>(name + QStringLiteral("Editor"));
        connect(editor, &QLineEdit::textEdited, this, [this, editor] {
            editor->setProperty("draftDirty", true); hotkey_message_.clear(); renderControls();
        });
        connect(editor, &HotkeyEditor::recorded, this, [this, editor] {
            editor->setProperty("draftDirty", true); hotkey_message_ = tr("录制完成，等待应用并保存。"); renderControls();
        });
        connect(editor, &HotkeyEditor::capturingChanged, this, [this](bool active) {
            if (!active && !hotkeyCaptureActive()) finishHotkeyRecording();
            renderControls();
        });
        connect(editor, &HotkeyEditor::captureRejected, this, [this](const QString &reason) {
            hotkey_message_ = reason; renderControls();
        });
        connect(editor, &QLineEdit::returnPressed, this, &MainWindow::applyHotkeys);
        connect(findChild<QPushButton *>(name + QStringLiteral("RecordButton")), &QPushButton::clicked, this, [this, editor] {
            if (!canEditHotkeys() || hotkeyCaptureActive() || recording_pending_) return;
            QStringList others;
            for (const auto &binding : hotkeyOptions) {
                auto *other = findChild<HotkeyEditor *>(QString::fromLatin1(binding.field) + QStringLiteral("Editor"));
                if (other != editor) others.append(other->text());
            }
            if (!client_->supportsKeyTracking()) {
                hotkey_message_ = tr("当前 Core 不支持受保护的热键录制。"); renderControls(); return;
            }
            recording_editor_ = editor; recording_others_ = others; recording_pending_ = true; recording_release_pending_ = false;
            if (!client_->sendCommand(QStringLiteral("set_hotkey_recording"), true)) {
                recording_pending_ = false; finishHotkeyRecording();
                hotkey_message_ = tr("无法请求 Core 录制保护。");
            }
            renderControls();
        });
        connect(findChild<QPushButton *>(name + QStringLiteral("ClearButton")), &QPushButton::clicked, this, [this, editor] {
            if (!canEditHotkeys() || hotkeyCaptureActive()) return;
            editor->setText(tr("未设置")); editor->setProperty("draftDirty", true);
            hotkey_message_.clear(); renderControls();
        });
    }
    connect(findChild<QPushButton *>(QStringLiteral("applyHotkeysButton")), &QPushButton::clicked, this, &MainWindow::applyHotkeys);
    connect(findChild<QPushButton *>(QStringLiteral("cancelHotkeysButton")), &QPushButton::clicked, this, &MainWindow::cancelHotkeyDraft);
    connect(controller_, &AppController::ownedReady, this, [this] { startup_pending_ = true; configureStartup(); });
    connect(controller_, &AppController::changed, this, &MainWindow::renderControls);
    connect(findChild<QPushButton *>(QStringLiteral("retryLogitechButton")), &QPushButton::clicked, this, [this] {
        if (findChild<QPushButton *>(QStringLiteral("retryLogitechButton"))->isEnabled())
            (void)controller_->setInputBackend(QStringLiteral("logitech"));
    });
    connect(findChild<QPushButton *>(QStringLiteral("switchWindowsInputButton")), &QPushButton::clicked,
        this, [this] { promptWindowsInput(); });
    connect(findChild<QPushButton *>(QStringLiteral("verifyCurrentInputButton")), &QPushButton::clicked,
        this, &MainWindow::verifyCurrentInput);
    connect(controller_, &AppController::inputBackendChanged, this, [this](const QByteArray &snapshot) {
        renderInputBackend();
        const auto value = runtime::detail::objectFromJson(snapshot.toStdString());
        if (value.at("event").is_null()) return;
        const auto event = runtime::parseErrorEvent(value.at("event").dump());
        if (event.result == runtime::ErrorResult::Succeeded || event.result == runtime::ErrorResult::Cancelled) return;
        const auto id = QString::fromStdString(event.event_id);
        if (input_failure_events_.contains(id)) return;
        if (input_failure_events_.size() == 64) input_failure_events_.removeFirst();
        input_failure_events_.append(id);
        presentError(ErrorPresenter::describe(event, context_ ? QString::fromStdString(context_->instance_id) : QString{}));
        if (value.at("stage") == "unavailable" && value.at("requested_backend") == "logitech"
                && (event.code == "INPUT_DEVICE_NOT_FOUND" || event.code == "INPUT_DEVICE_OPEN_FAILED"
                    || event.code == "INPUT_BACKEND_INIT_FAILED" || event.code == "INPUT_BACKEND_SWITCH_FAILED"
                    || (event.code == "INPUT_LIBRARY_LOAD_FAILED"
                        && event.native_domain == runtime::NativeErrorDomain::IbInputSimulator))) {
            pending_input_failure_ = id;
            renderInputBackend();
        }
    });
    connect(controller_, &AppController::inputOperationFinished, this, [this](const QString &) {
        if (input_verification_window_) {
            auto *result = input_verification_window_->findChild<QLabel *>(QStringLiteral("inputVerificationResult"));
            result->setText(tr("验证操作已结束；正在读取最终证据。可关闭窗口并查看诊断页。"));
        }
    });
    connect(controller_, &AppController::instanceChanged, this, [this] {
        input_failure_events_.clear(); pending_input_failure_.clear();
        if (log_model_) log_model_->clear();
        errors_.clear(); log_health_message_.clear(); log_following_ = true;
        findChild<QDialog *>(QStringLiteral("diagnosticDetailsDialog"))->reject();
        if (input_dialog_) input_dialog_->close();
        if (input_verification_window_) input_verification_window_->close();
        QPointer<MainWindow> guard(this);
        startup_attempted_ = false;
        context_ = controller_->context(); attaching_ = false;
        if (benchmark_) benchmark_->setContext(*context_);
        if (!guard) return;
        if (log_writer_) {
            (void)log_writer_->refreshSecrets(*context_);
            logs_->awaitCoreIdentity();
            renderLogs();
        }
        if (!instance_watcher_->directories().isEmpty()) instance_watcher_->removePaths(instance_watcher_->directories());
        state_->beginConnecting(QString::fromStdString(context_->instance_id));
    });
    connect(controller_, &AppController::stopped, this, [this](quint32, bool) {
        state_->setConnection(RuntimeStateModel::Connection::Disconnected);
        if (closing_) { close_confirmed_ = true; close(); }
    });
}
void MainWindow::bindRuntime(ControlClient &client, const runtime::RuntimeContext &context, bool automaticPolling,
                             const QString &contextFile, const runtime::LoadOptions &options, bool automaticConfiguration) {
    if (client_) throw std::runtime_error("WINDOW_RUNTIME_ALREADY_BOUND");
    client_ = &client; context_ = context; automatic_polling_ = automaticPolling;
    desktop_instance_id_ = QString::fromStdString(context.instance_id);
    connect(&client, &ControlClient::commandAck, this, [this](const QString &command, const QByteArray &response, bool accepted) {
        if (command != QStringLiteral("set_hotkey_recording")) return;
        const auto value = runtime::detail::objectFromJson(response.toStdString());
        const bool protectedInput = accepted && value.at("hotkey_recording").get<bool>();
        if (accepted && !protectedInput) recording_release_pending_ = false;
        if (recording_pending_ && accepted && !protectedInput) return; // Earlier cancellation may finish before the new start.
        if (recording_pending_) {
            recording_pending_ = false;
            if (protectedInput && recording_editor_ && canEditHotkeys()) {
                renderControls(); recording_timer_->start();
                if (recording_editor_->beginCapture(recording_others_)) return;
            }
            hotkey_message_ = tr("Core 未确认录制保护，录制未开始。");
            finishHotkeyRecording();
        } else if (hotkeyCaptureActive() && !protectedInput) {
            for (const auto &option : hotkeyOptions)
                findChild<HotkeyEditor *>(QString::fromLatin1(option.field) + QStringLiteral("Editor"))->cancelCapture();
            finishHotkeyRecording();
        }
    });
    connect(&client, &ControlClient::operationFailed, this, [this](const QString &) {
        for (const auto &option : hotkeyOptions)
            findChild<HotkeyEditor *>(QString::fromLatin1(option.field) + QStringLiteral("Editor"))->cancelCapture();
        finishHotkeyRecording();
    });
    connect(&client, &ControlClient::commandUncertain, this, [this](const QString &command) {
        if (command != QStringLiteral("set_hotkey_recording")) return;
        for (const auto &option : hotkeyOptions)
            findChild<HotkeyEditor *>(QString::fromLatin1(option.field) + QStringLiteral("Editor"))->cancelCapture();
        finishHotkeyRecording();
        hotkey_message_ = tr("录制保护未确认，录制已取消。"); renderControls();
    });
    connect(&client, &ControlClient::statusReady, this, [this](const QByteArray &) {
        if (recording_release_pending_ && !hotkeyCaptureActive() && !recording_pending_ && client_ && client_->canWrite())
            (void)client_->sendCommand(QStringLiteral("set_hotkey_recording"), false);
    });
    findChild<QPushButton *>(QStringLiteral("exportDiagnosticsButton"))->setEnabled(true);
    renderDiagnosticSelection();
    if (!context.logs_root.empty()) {
        try {
            log_writer_ = std::make_unique<runtime::RuntimeLog>(context, "desktop");
            if (!log_writer_->refreshSecrets()) log_error_ = QStringLiteral("LOG_CREDENTIAL_READ_FAILED");
            logs_->bind(context, log_writer_->file());
            (void)log_writer_->write(runtime::LogLevel::Info, "desktop.lifecycle", "GUI logger initialized");
        } catch (const std::exception &) { log_error_ = QStringLiteral("LOG_INITIALIZATION_FAILED"); }
        renderLogs();
    }
    controller_->bind(client, context, contextFile, options);
    controller_->requireStartupConfiguration(automaticPolling && automaticConfiguration);
    state_->beginConnecting(QString::fromStdString(context.instance_id));
    connect(&client, &ControlClient::identityReady, this, [this](const QByteArray &identity) {
        if (log_writer_ && context_) {
            (void)log_writer_->refreshSecrets(*context_);
            try {
                runtime::verifyCoreIdentityJson(identity.toStdString(), *context_);
                auto core = *context_;
                core.build_id = runtime::detail::objectFromJson(identity.toStdString()).at("build_id").get<std::string>();
                logs_->setCoreContext(core);
            } catch (const std::exception &) { log_error_ = QStringLiteral("LOG_CORE_IDENTITY_INVALID"); }
        }
        attaching_ = false; state_->acceptIdentity(identity);
        if (client_) client_->refreshParameters();
    });
    connect(&client, &ControlClient::commandAck, this, [this](const QString &command, const QByteArray &bytes, bool accepted) {
        const auto result = runtime::detail::objectFromJson(bytes.toStdString());
        if (result.contains("control_event") && !result.at("control_event").is_null())
            presentError(ErrorPresenter::describe(runtime::parseErrorEvent(result.at("control_event").dump()),
                context_ ? QString::fromStdString(context_->instance_id) : QString{}));
        if (!accepted) return;
        const auto name = command == QStringLiteral("set_game_sensitivity") ? QStringLiteral("gameSensitivityEditor")
            : command == QStringLiteral("set_tracking_strength") ? QStringLiteral("trackingStrengthEditor") : QString{};
        if (!name.isEmpty()) {
            auto *editor = findChild<QLineEdit *>(name);
            bool valid = false; const auto number = editor->text().toDouble(&valid);
            const auto key = command == QStringLiteral("set_game_sensitivity") ? "game_sensitivity" : "tracking_strength";
            const auto response = runtime::detail::objectFromJson(bytes.toStdString());
            if (valid && editor->hasAcceptableInput() && std::isfinite(number)
                    && response.contains(key) && response.at(key).is_number()
                    && static_cast<float>(number) == response.at(key).get<float>()) editor->setProperty("draftDirty", false);
        }
    });
    connect(&client, &ControlClient::statusReady, this, [this](const QByteArray &status) {
        state_->acceptStatus(status);
        try {
            const auto value = runtime::detail::objectFromJson(status.toStdString());
            for (const auto *field : {"runtime_failure_event", "hotkey_voice_event", "trigger_monitor_event", "control_event"}) {
                if (!value.contains(field) || value.at(field).is_null()) continue;
                const auto event = runtime::parseErrorEvent(value.at(field).dump());
                const auto id = QString::fromStdString(event.event_id);
                const bool presented = std::any_of(errors_.begin(), errors_.end(),
                    [&](const PresentedError &error) { return error.eventId == id; });
                if (!presented) presentError(ErrorPresenter::describe(event,
                    context_ ? QString::fromStdString(context_->instance_id) : QString{}));
            }
            if (value.contains("last_error") && value.at("last_error").is_string()) {
                const auto raw = value.at("last_error").get<std::string>();
                const auto code = raw.empty() ? QString{} : QString::fromStdString(runtime::stableErrorCode(raw, "CORE_RUNTIME_FAILED"));
                const bool changed = code != last_core_error_;
                last_core_error_ = code;
                const bool structuredInput = value.contains("input_backend") && value.at("input_backend").is_object()
                    && !value.at("input_backend").at("event").is_null()
                    && value.at("input_backend").at("event").at("code") == code.section(QLatin1Char(':'), 0, 0).toStdString();
                const bool structuredRuntime = value.contains("runtime_failure_event") && !value.at("runtime_failure_event").is_null()
                    && value.at("runtime_failure_event").at("code") == code.section(QLatin1Char(':'), 0, 0).toStdString();
                if (!code.isEmpty() && changed && !structuredInput && !structuredRuntime) presentError(code, QStringLiteral("core-runtime"));
            }
        } catch (const std::exception &) { presentError(QStringLiteral("STATE_STATUS_INVALID"), QStringLiteral("core-status")); }
    });
    connect(&client, &ControlClient::parametersReady, this, [this](const QByteArray &response) {
        if (!context_) return;
        parameter_edit_model_->acceptRuntimeResponse(response, QString::fromStdString(context_->instance_id));
    });
    connect(&client, &ControlClient::operationFailed, this, [this](const QString &code) {
        attaching_ = false;
        parameter_edit_model_->setRuntimeConnected(false);
        state_->setConnection(state_->snapshot() ? RuntimeStateModel::Connection::ConnectionLost : RuntimeStateModel::Connection::Failed, code);
    });
    connect(&client, &ControlClient::requestFailed, this,
        [this](const QString &code, const QString &request, const QString &operation) {
            if (log_writer_) (void)log_writer_->write(runtime::LogLevel::Info, "desktop.control",
                "request=" + ErrorPresenter::identifier(request).toStdString() +
                " result=" + runtime::stableErrorCode(code.toStdString(), "CONTROL_REQUEST_FAILED") +
                " elapsed_ms=" + std::to_string(client_ ? client_->requestElapsedMs() : 0));
            QTimer::singleShot(0, this, [this, code, request, operation] {
                const bool sourcePresented = std::any_of(errors_.begin(), errors_.end(),
                    [&](const PresentedError &error) { return error.event && error.requestId == request; });
                if (!sourcePresented) presentError(code, QStringLiteral("control-request"), request, operation);
            });
        });
    connect(&client, &QObject::destroyed, this, [this] {
        poll_timer_->stop(); freshness_timer_->stop(); parameter_timer_->stop(); attaching_ = false;
        parameter_edit_model_->setRuntimeConnected(false);
        state_->setConnection(RuntimeStateModel::Connection::ConnectionLost, QStringLiteral("CONTROL_CLIENT_DESTROYED"));
    });
    if (automaticPolling && automaticConfiguration) {
        profiles_ = new ProfileCoordinator(*parameter_edit_model_, parameter_config_, this);
        profiles_->bind(client, context);
        connect(profiles_, &ProfileCoordinator::changed, this, &MainWindow::renderProfile);
        connect(profiles_, &ProfileCoordinator::profileConverted, this, [this](const QString &identity) {
            if (log_writer_ && !log_writer_->write(runtime::LogLevel::Info,
                    "profile.conversion", identity.toStdString())) {
                log_error_ = QStringLiteral("LOG_PROFILE_CONVERSION_WRITE_FAILED");
                renderLogs();
            }
        });
        const auto trackingStatus = [this](const QString &text, const QString &severity) {
            auto *label = findChild<QLabel *>(QStringLiteral("trackingFileStatus"));
            label->setProperty("pending", false); label->setProperty("draftMessage", false);
            label->setToolTip({});
            setStatusText(label, text); statusProperties(label, severity); label->show();
        };
        connect(profiles_, &ProfileCoordinator::errorOccurred, this,
            [this, trackingStatus](const QString &code, const QString &stage) {
                QPointer<MainWindow> guard(this);
                presentError(code, stage);
                if (guard && findChild<QLabel *>(QStringLiteral("trackingFileStatus"))->property("pending").toBool())
                    trackingStatus(code == QStringLiteral("PACKAGE_CANCELLED")
                        ? tr("导入已取消，已有草稿和原文件保持")
                        : ErrorPresenter::text(ErrorPresenter::describe(code, stage)),
                        code == QStringLiteral("PACKAGE_CANCELLED") ? QString{} : QStringLiteral("error"));
            });
        connect(profiles_, &ProfileCoordinator::trackingDraftLoaded, this, [this, trackingStatus](const QString &path) {
            trackingStatus(tr("已载入 %1 的完整跟踪草稿；核对“当前运行值 / 本地草稿”后，再应用并保存")
                .arg(QFileInfo(path).fileName()), QStringLiteral("warning"));
            findChild<QLabel *>(QStringLiteral("trackingFileStatus"))->setProperty("draftMessage", true);
        });
        connect(profiles_, &ProfileCoordinator::trackingProfileExported, this,
            [this, trackingStatus](const QString &path, const QString &hash) {
                trackingStatus(tr("已导出最后成功保存的完整跟踪配置：%1").arg(QFileInfo(path).fileName()), {});
                findChild<QLabel *>(QStringLiteral("trackingFileStatus"))->setToolTip(tr("文档 SHA256：%1").arg(hash));
            });
        connect(profiles_, &ProfileCoordinator::trackingImportCancelled, this, [trackingStatus] {
            trackingStatus(QObject::tr("导入已取消，已有草稿和原文件保持"), {});
        });
        connect(profiles_, &ProfileCoordinator::loaded, this, [this](bool valid) {
            if (valid) {
                const auto values = runtime::detail::objectFromJson(profiles_->preferences().toStdString());
                auto *editor = findChild<QLineEdit *>(QStringLiteral("gameSensitivityEditor"));
                if (!editor->hasFocus() && !editor->property("draftDirty").toBool())
                    editor->setText(QString::number(values.at("game_sensitivity").get<double>(), 'g', 17));
                editor = findChild<QLineEdit *>(QStringLiteral("trackingStrengthEditor"));
                if (!editor->hasFocus() && !editor->property("draftDirty").toBool())
                    editor->setText(QString::number(values.at("tracking_strength").get<double>(), 'g', 17));
                auto *target = findChild<QComboBox *>(QStringLiteral("targetEditor"));
                if (!target->hasFocus()) target->setCurrentIndex(target->findData(QString::fromStdString(values.at("target").get<std::string>())));
                for (const auto &option : hotkeyOptions) {
                    auto *hotkey = findChild<HotkeyEditor *>(QString::fromLatin1(option.field) + QStringLiteral("Editor"));
                    if (!hotkey->hasFocus() && !hotkey->isCapturing() && !hotkey->property("draftDirty").toBool())
                        hotkey->setText(QString::fromStdString(values.at(option.field).get<std::string>()));
                }
            }
            renderProfile(); configureStartup(); pollRuntime();
        });
        connect(profiles_, &ProfileCoordinator::startupFinished, this, [this](bool) {
            startup_pending_ = false;
            renderProfile();
        });
        const auto profileAction = [this](const char *name, auto method) {
            connect(findChild<QPushButton *>(QString::fromLatin1(name)), &QPushButton::clicked, this,
                    [this, method] { (profiles_->*method)(); });
        };
        connect(findChild<QPushButton *>(QStringLiteral("applyParameterDraftButton")), &QPushButton::clicked, this, [this] {
            if (state_->isFresh() && !controller_->inputOperationActive() && !startup_pending_ && !closing_ && !close_waiting_ && !close_requested_)
                profiles_->applyDraft();
            renderControls();
        });
        profileAction("retrySettingsButton", &ProfileCoordinator::retrySave);
        profileAction("restoreSavedSettingsButton", &ProfileCoordinator::restoreSaved);
        connect(findChild<QPushButton *>(QStringLiteral("adoptDefaultConfigurationButton")), &QPushButton::clicked, this, [this] {
            if (!close_requested_ && !closing_ && !close_waiting_ && !startup_pending_
                    && state_->isFresh() && !basicDraftActive(true, true, false)) profiles_->adoptDefaultConfiguration();
        });
        connect(findChild<QPushButton *>(QStringLiteral("importTrackingProfileButton")), &QPushButton::clicked, this,
            [this, trackingStatus] {
                if (!profiles_->canLoadTrackingDraft() || close_requested_) return;
                QPointer<MainWindow> guard(this);
                const auto selected = QFileDialog::getOpenFileName(this, tr("选择完整跟踪 Profile 或分析 ZIP"),
                    {}, tr("跟踪配置 (*.json *.zip);;所有文件 (*)"));
                if (!guard || selected.isEmpty() || close_requested_) return;
                if (profiles_->importTrackingDraft(runtime::fs::path(selected.toStdWString())) && guard) {
                    trackingStatus(tr("正在校验跟踪配置；完成后载入草稿，等待明确应用"), QStringLiteral("warning"));
                    findChild<QLabel *>(QStringLiteral("trackingFileStatus"))->setProperty("pending", true);
                    renderProfile();
                } else if (guard) trackingStatus(
                    tr("当前状态已变化，无法导入；请检查草稿、活动编辑或测试保护后重试"), QStringLiteral("warning"));
            });
        connect(findChild<QPushButton *>(QStringLiteral("exportSavedProfileButton")), &QPushButton::clicked, this,
            [this, trackingStatus] {
                if (!profiles_->canExportSavedProfile() || close_requested_) return;
                QPointer<MainWindow> guard(this);
                const auto selected = QFileDialog::getSaveFileName(this, tr("导出已保存跟踪配置：选择新文件"),
                    QStringLiteral("tracking-profile.json"), tr("Profile JSON (*.json)"), nullptr, QFileDialog::DontConfirmOverwrite);
                if (!guard || selected.isEmpty() || close_requested_) return;
                if (profiles_->exportSavedProfile(runtime::fs::path(selected.toStdWString())) && guard) {
                    trackingStatus(tr("正在导出最后成功保存的完整跟踪配置"), QStringLiteral("warning"));
                    findChild<QLabel *>(QStringLiteral("trackingFileStatus"))->setProperty("pending", true);
                } else if (guard) trackingStatus(
                    tr("当前状态已变化，无法导出；请等待当前操作结束并确认已有成功保存的配置"), QStringLiteral("warning"));
            });
        connect(findChild<QPushButton *>(QStringLiteral("restoreTrackingDefaultsButton")), &QPushButton::clicked, this,
            [this, trackingStatus] {
                QPointer<MainWindow> guard(this);
                if (!close_requested_ && profiles_->restoreTrackingDefaults() && guard) {
                    trackingStatus(tr("跟踪默认值已载入完整草稿；核对差异后再应用并保存"), QStringLiteral("warning"));
                    findChild<QLabel *>(QStringLiteral("trackingFileStatus"))->setProperty("draftMessage", true);
                }
            });
        connect(findChild<QPushButton *>(QStringLiteral("cancelTrackingImportButton")), &QPushButton::clicked, this,
            [this, trackingStatus] {
                QPointer<MainWindow> guard(this);
                if (profiles_->cancelTrackingImport() && guard) {
                    trackingStatus(tr("正在取消导入，等待文件读取结束"), QStringLiteral("warning"));
                    findChild<QLabel *>(QStringLiteral("trackingFileStatus"))->setProperty("pending", true);
                }
            });
        connect(findChild<QPushButton *>(QStringLiteral("importV1SettingsButton")), &QPushButton::clicked, this, [this] {
            if (!profiles_->canImport() || basicDraftActive() || close_requested_) return;
            const auto selected = QFileDialog::getOpenFileName(this, tr("选择 v1 settings.json"), {}, tr("JSON 配置 (*.json)"));
            if (!selected.isEmpty() && !close_requested_ && !basicDraftActive())
                profiles_->importV1(runtime::fs::path(selected.toStdWString()));
        });
    }
    benchmark_ = new BenchmarkCoordinator(this);
    connect(benchmark_, &BenchmarkCoordinator::errorOccurred, this,
        [this](const QString &code, const QString &stage, const QString &operation) {
            cancelBenchmarkClose(); presentError(code, stage, {}, operation);
        });
    connect(benchmark_, &BenchmarkCoordinator::workerLogReady, this, [this](const QString &sessionId) {
        if (!context_ || !log_writer_) return;
        QPointer<MainWindow> guard(this);
        try { logs_->setWorkerSession(*context_, sessionId); }
        catch (const std::exception &) { if (guard) log_error_ = QStringLiteral("LOG_WORKER_IDENTITY_INVALID"); }
        if (guard) renderLogs();
    });
    benchmark_->bind(client, context, contextFile, options);
    findChild<BenchmarkPage *>()->bind(*benchmark_, profiles_, client, [this]() -> QString {
        if (close_requested_ || closing_ || close_waiting_) return tr("正在关闭窗口，请先完成或取消关闭。");
        if (startup_pending_ || controller_->isBusy() || controller_->inputOperationActive()) return tr("运行操作正在进行，请等待 Core 确认。");
        if (!state_->isFresh()) return tr("等待当前 Core 的新鲜状态；请检查连接。");
        if (basicDraftActive()) return tr("运行页有未保存设置，请先应用或还原。");
        if (parameter_edit_model_->hasDraft() || parameter_edit_model_->hasActiveEditor())
            return tr("跟踪参数有草稿或正在编辑，请先应用保存或取消。");
        if (!profiles_ || !profiles_->canResume()) return tr("Profile 尚未就绪，请处理配置保存、冲突或恢复提示。");
        return {};
    });
    connect(benchmark_, &BenchmarkCoordinator::changed, this, &MainWindow::renderControls);
    connect(benchmark_, &BenchmarkCoordinator::changed, this, &MainWindow::finishCloseWait);
    connect(benchmark_, &BenchmarkCoordinator::protectionChanged, this, [this] { renderProfile(); updatePollingBudget(); });
    freshness_timer_->start(); renderControls(); renderProfile();
    if (automaticPolling) { poll_timer_->start(); QTimer::singleShot(0, this, &MainWindow::pollRuntime); }
}
void MainWindow::changePreference(const char *key, const QVariant &value) {
    if (!profiles_ || !state_->isFresh() || !client_ || !client_->canWrite() || controller_->inputOperationActive()) return;
    auto preferences = runtime::detail::objectFromJson(profiles_->preferences().toStdString());
    const auto status = state_->snapshot();
    if (!status) return;
    for (const auto *field : {"target", "game_sensitivity", "tracking_strength", "hotkey_pause", "hotkey_resume", "hotkey_ct_head", "hotkey_t_head", "hotkey_head_body_adaptive",
                            "hotkey_key_tracking_toggle", "key_tracking_enabled", "hotkey_tracking_trigger", "hotkey_voice_enabled"}) {
        if (!status->contains(field) && (std::string_view(field) == "key_tracking_enabled"
            || std::string_view(field) == "hotkey_tracking_trigger" || std::string_view(field) == "hotkey_voice_enabled"
            || std::string_view(field) == "hotkey_key_tracking_toggle")) continue;
        if (!status->contains(field)) return;
        preferences[field] = status->at(field);
    }
    if (value.metaType().id() == QMetaType::QString) preferences[key] = value.toString().toStdString();
    else if (value.metaType().id() == QMetaType::Bool) preferences[key] = value.toBool();
    else preferences[key] = value.toDouble();
    if (!profiles_->applyPreferences(QByteArray::fromStdString(preferences.dump())))
        findChild<QLabel *>(QStringLiteral("operationState"))->setText(tr("设置未提交，请先处理跟踪草稿、冲突或输入"));
}
void MainWindow::presentError(const QString &code, const QString &stage, const QString &request, const QString &operation) {
    const auto instance = desktop_instance_id_;
    const auto coreInstance = context_ ? QString::fromStdString(controller_->context().instance_id) : QString{};
    auto error = ErrorPresenter::describe(code, stage, instance, request, operation);
    if (stage == QStringLiteral("core-exit") && std::any_of(errors_.begin(), errors_.end(),
            [&](const PresentedError &source) { return source.instanceId == coreInstance && source.event && source.code == error.code; })) return;
    runtime::ErrorEvent event;
    event.event_id = error.eventId.toStdString();
    event.module = runtime::ErrorModule::Desktop;
    event.stage = stage.startsWith(QStringLiteral("control")) ? runtime::ErrorStage::Connect
        : stage.contains(QStringLiteral("save")) ? runtime::ErrorStage::Save
        : stage.contains(QStringLiteral("export")) ? runtime::ErrorStage::Export
        : stage.contains(QStringLiteral("startup")) ? runtime::ErrorStage::Launch
        : stage == QStringLiteral("core-exit") ? runtime::ErrorStage::Shutdown : runtime::ErrorStage::Apply;
    event.code = error.code.toStdString();
    bool nativeValid = false;
    const auto native = error.nativeCode.toLongLong(&nativeValid);
    if (nativeValid) {
        for (std::size_t index = 1; index < runtime::nativeErrorDomainNames.size(); ++index)
            if (error.nativeDomain == QString::fromLatin1(runtime::nativeErrorDomainNames[index])) {
                event.native_domain = static_cast<runtime::NativeErrorDomain>(index); event.native_value = native; break;
            }
    }
    event.request_id = error.requestId.toStdString(); event.operation_id = error.operationId.toStdString();
    for (auto it = errors_.crbegin(); it != errors_.crend(); ++it) {
        if (it->instanceId == coreInstance && it->event && it->event->module != runtime::ErrorModule::Desktop) {
            event.parent_event_id = it->eventId.toStdString(); break;
        }
    }
    if (log_writer_) (void)log_writer_->writeEvent(event);
    error.event = event; error.eventId = QString::fromStdString(event.event_id);
    presentError(error);
}
void MainWindow::presentError(const PresentedError &error) {
    if (std::any_of(errors_.begin(), errors_.end(), [&](const PresentedError &old) { return old.eventId == error.eventId; })) return;
    const auto &code = error.code;
    const auto &stage = error.stage;
    if (errors_.size() == 64) errors_.removeFirst();
    errors_.append(error);
    bool alreadyLoaded = false;
    if (log_model_ && error.event) {
        for (int row = 0; row < log_model_->rowCount(); ++row) {
            const auto index = log_model_->index(row);
            if (index.data(LogModel::InstanceRole).toString() == error.instanceId
                    && index.data(LogModel::EventIdRole).toString() == error.eventId) { alreadyLoaded = true; break; }
        }
    }
    if (log_model_ && error.event && !alreadyLoaded) {
        LogEntry entry;
        entry.time = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
        entry.level = QStringLiteral("error");
        entry.module = QString::fromLatin1(runtime::errorName(error.event->module));
        entry.producer = error.event->module == runtime::ErrorModule::Desktop ? QStringLiteral("desktop") : QStringLiteral("core");
        entry.instance = error.instanceId; entry.message = error.code;
        entry.event = error.event; entry.sourceSchema = QStringLiteral("aime.v2.log.v2");
        log_model_->appendBatch({entry});
    }
    if (stage == QStringLiteral("core-startup") || code.startsWith(QStringLiteral("STATE_"))
            || code == QStringLiteral("CONTROL_AUTHENTICATION")
            || code.startsWith(QStringLiteral("CTRL_AUTH")) || code.startsWith(QStringLiteral("CTRL_PROTOCOL"))) {
        auto *banner = findChild<QLabel *>(QStringLiteral("instanceErrorBanner"));
        setStatusText(banner, tr("%1 · %2\n%3 下一步：诊断（Ctrl+7）").arg(error.stage).arg(error.code).arg(error.reason));
        statusProperties(banner, QStringLiteral("error")); banner->show();
        findChild<QScrollArea *>(QStringLiteral("summaryArea"))->ensureWidgetVisible(banner);
    }
}
std::optional<PresentedError> MainWindow::selectedDiagnosticError() const {
    const auto rows = findChild<QListView *>(QStringLiteral("logView"))->selectionModel()->selectedRows();
    if (rows.size() != 1) return std::nullopt;
    const auto entry = rows.first().data(LogModel::EntryRole).value<LogEntry>();
    return entry.event ? std::optional{ErrorPresenter::describe(*entry.event, entry.instance)} : std::nullopt;
}
void MainWindow::renderDiagnosticSelection() {
    const bool selected = !findChild<QListView *>(QStringLiteral("logView"))->selectionModel()->selectedRows().isEmpty();
    findChild<QPushButton *>(QStringLiteral("copyLogButton"))->setEnabled(selected);
    findChild<QPushButton *>(QStringLiteral("copyErrorCodeButton"))->setEnabled(selectedDiagnosticError().has_value());
    findChild<QPushButton *>(QStringLiteral("errorDetailsButton"))->setEnabled(selectedDiagnosticError().has_value());
    findChild<QPushButton *>(QStringLiteral("exportSelectedDiagnosticsButton"))->setEnabled(selected && context_ && !diagnostics_->busy());
}
void MainWindow::showDiagnosticDetails() {
    const auto error = selectedDiagnosticError();
    if (!error) return;
    for (const auto &[name, text] : {std::pair{QStringLiteral("diagnosticErrorReason"), error->reason},
            std::pair{QStringLiteral("diagnosticErrorAction"), tr("下一步：%1").arg(error->action)}}) {
        auto *label = findChild<QLabel *>(name);
        setStatusText(label, text); label->setAccessibleDescription(text);
    }
    auto text = ErrorPresenter::text(*error).section(QLatin1Char('\n'), 0, 0)
        + tr("\n事件：%1\n实例：%2").arg(error->eventId, error->instanceId);
    if (!error->requestId.isEmpty()) text += tr("\n请求：%1").arg(error->requestId);
    if (!error->operationId.isEmpty()) text += tr("\n操作：%1").arg(error->operationId);
    if (error->event && !error->event->parent_event_id.empty())
        text += tr("\n关联事件：%1").arg(QString::fromStdString(error->event->parent_event_id));
    auto *label = findChild<QLabel *>(QStringLiteral("diagnosticErrorDetails"));
    setStatusText(label, text);
    label->setAccessibleDescription(text);
    auto *dialog = findChild<QDialog *>(QStringLiteral("diagnosticDetailsDialog"));
    for (const auto *name : {"retryLogitechButton", "switchWindowsInputButton", "verifyCurrentInputButton"})
        findChild<QPushButton *>(QString::fromLatin1(name))->setVisible(error->event && error->event->module == runtime::ErrorModule::Input);
    renderInputBackend();
    dialog->show(); dialog->raise(); dialog->activateWindow();
}
void MainWindow::exportDiagnostics(bool includeSelectedLogs) {
    if (!context_ || diagnostics_->busy()) return;
    QList<LogEntry> selected;
    if (includeSelectedLogs) {
        const auto *view = findChild<QListView *>(QStringLiteral("logView"));
        auto rows = view->selectionModel()->selectedRows();
        if (rows.isEmpty()) return;
        std::sort(rows.begin(), rows.end(), [](const QModelIndex &left, const QModelIndex &right) { return left.row() < right.row(); });
        for (const auto &row : rows) {
            selected.append(row.data(LogModel::EntryRole).value<LogEntry>());
        }
    } else {
        for (int row = 0; row < log_model_->rowCount(); ++row)
            selected.append(log_model_->index(row).data(LogModel::EntryRole).value<LogEntry>());
    }
    QList<PresentedError> associated;
    QSet<QString> identities;
    for (auto &entry : selected) {
        if (log_writer_) entry.message = QString::fromStdString(log_writer_->redact(entry.message.toUtf8().toStdString()));
        if (!entry.event) continue;
        const auto identity = entry.instance + QChar(u'\0') + QString::fromStdString(entry.event->event_id);
        if (identities.contains(identity)) continue;
        identities.insert(identity);
        associated.append(ErrorPresenter::describe(*entry.event, entry.instance));
    }
    const DiagnosticRange range{includeSelectedLogs, log_model_->rowCount(), log_model_->evictedCount()};
    diagnostic_export_summary_ = (includeSelectedLogs ? tr("所选记录：%1 条 · 关联事件：%2 个")
        : tr("全部已加载记录：%1 条 · 关联事件：%2 个")).arg(selected.size()).arg(associated.size());
    (void)diagnostics_->exportSelected(controller_->context(), associated, selected, range);
}
void MainWindow::renderInputBackend() {
    const auto snapshot = controller_->inputBackendJson();
    auto text = tr("等待验证结果");
    if (!snapshot.isEmpty()) {
        const auto value = runtime::detail::objectFromJson(snapshot.toStdString());
        if (value.contains("event") && !value.at("event").is_null()) {
            const auto event = runtime::parseErrorEvent(value.at("event").dump());
            const auto error = ErrorPresenter::describe(event);
            text = error.code + QStringLiteral(" · ") + error.reason;
        } else if (value.at("effect") == "desktop_observed") text = tr("已观察到桌面位移；游戏接收仍待验证。");
        else if (value.at("stage") == "ready") text = tr("输入后端已初始化，实际效果尚未确认。");
    }
    if (input_verification_window_ && !input_verification_window_->property("operationId").toString().isEmpty())
        input_verification_window_->findChild<QLabel *>(QStringLiteral("inputVerificationResult"))->setText(text);
    const bool available = client_ && client_->canWrite() && client_->supportsInputBackend() && state_->isFresh()
        && !controller_->isBusy() && !controller_->hasPending() && !snapshot.isEmpty()
        && !startup_pending_ && !closing_ && !close_waiting_ && !close_requested_
        && !client_->benchmarkProtected() && (!benchmark_ || !benchmark_->protectedSession())
        && (!profiles_ || !profiles_->isBusy()) && !parameter_edit_model_->runtimeLocked();
    const bool mutableInput = available && !input_dialog_ && !input_verification_window_;
    findChild<QPushButton *>(QStringLiteral("retryLogitechButton"))->setEnabled(mutableInput);
    findChild<QPushButton *>(QStringLiteral("switchWindowsInputButton"))->setEnabled(mutableInput);
    const auto status = state_->snapshot();
    const bool paused = status && status->at("paused").get<bool>();
    const bool initialized = !snapshot.isEmpty() && runtime::detail::objectFromJson(snapshot.toStdString()).at("stage") == "ready";
    auto *verify = findChild<QPushButton *>(QStringLiteral("verifyCurrentInputButton"));
    verify->setEnabled(mutableInput && paused && initialized);
    const auto reason = tr("需要已暂停的 Core、已初始化后端，且无 Benchmark、配置事务或输入操作。验证仅代表桌面观察证据。");
    verify->setToolTip(reason); verify->setAccessibleDescription(reason);
    if (mutableInput && !pending_input_failure_.isEmpty()) {
        const auto id = std::exchange(pending_input_failure_, {});
        QTimer::singleShot(0, this, [this, id] { promptWindowsInput(id); });
    }
}
void MainWindow::promptWindowsInput(const QString &eventId) {
    if (input_dialog_ || !findChild<QPushButton *>(QStringLiteral("switchWindowsInputButton"))->isEnabled()) return;
    if (!eventId.isEmpty()) {
        const auto value = runtime::detail::objectFromJson(controller_->inputBackendJson().toStdString());
        if (value.at("stage") != "unavailable" || value.at("event").is_null()
                || value.at("event").at("event_id") != eventId.toStdString()) return;
    }
    auto *dialog = new QMessageBox(QMessageBox::Question, tr("输入后端选择"),
        tr("是否切换至 Windows Standard Input？本次选择只作用于当前实例，暂停状态保持。")
            + (eventId.isEmpty() ? QString{} : tr("\nLogitech 初始化未完成，请核对所选事件的错误详情。")),
        QMessageBox::NoButton, this);
    dialog->setObjectName(QStringLiteral("inputBackendConfirmation"));
    dialog->setTextFormat(Qt::PlainText); dialog->setAttribute(Qt::WA_DeleteOnClose);
    auto *keep = dialog->addButton(tr("保持当前状态"), QMessageBox::RejectRole);
    auto *confirm = dialog->addButton(tr("切换至 Windows Standard Input"), QMessageBox::AcceptRole);
    dialog->setDefaultButton(keep); dialog->setEscapeButton(keep);
    input_dialog_ = dialog;
    connect(dialog, &QMessageBox::finished, this, [this, dialog, confirm] {
        const bool accepted = dialog->clickedButton() == confirm;
        input_dialog_.clear();
        if (accepted && !controller_->setInputBackend(QStringLiteral("windows_standard"), true))
            presentError(QStringLiteral("INPUT_OPERATION_BUSY"), QStringLiteral("input-control"));
        renderControls();
    });
    renderControls(); dialog->open();
}
void MainWindow::verifyCurrentInput() {
    if (input_verification_window_ || !findChild<QPushButton *>(QStringLiteral("verifyCurrentInputButton"))->isEnabled()) return;
    auto *window = new QDialog(this, Qt::Window);
    window->setWindowTitle(QStringLiteral("AIMe 输入诊断"));
    window->setObjectName(QStringLiteral("inputVerificationWindow")); window->setAttribute(Qt::WA_DeleteOnClose);
    window->resize(560, 360);
    auto *layout = new QVBoxLayout(window);
    layout->addWidget(textLabel(tr("请释放全部鼠标按钮并保持鼠标静止。Core 将在本窗口前台观察有限的水平和垂直位移，随后恢复鼠标位置。切走焦点或关闭窗口会中止。"), window));
    auto *result = textLabel(tr("等待诊断窗口前台确认"), window);
    result->setObjectName(QStringLiteral("inputVerificationResult")); result->setAccessibleName(tr("输入验证证据"));
    layout->addWidget(result); layout->addStretch();
    auto *close = new QPushButton(tr("关闭诊断窗口"), window); close->setAccessibleName(close->text());
    layout->addWidget(close); connect(close, &QPushButton::clicked, window, &QDialog::reject);
    input_verification_window_ = window;
    connect(window, &QDialog::finished, this, [this, window] {
        const auto id = window->property("operationId").toString();
        if (!id.isEmpty() && id == controller_->inputOperationId()) (void)controller_->cancelInputVerification();
        input_verification_window_.clear(); renderControls();
    });
    window->show(); window->raise(); window->activateWindow();
    QTimer::singleShot(0, window, [this, window, result] {
        const auto handle = reinterpret_cast<HWND>(window->winId());
        if (GetForegroundWindow() != handle || !controller_->verifyCurrentInput(
                static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(handle)), GetCurrentProcessId())) {
            result->setText(tr("验证未开始：请确认窗口位于前台、Core 已暂停且没有保护或配置事务。"));
        } else window->setProperty("operationId", controller_->inputOperationId());
        renderControls();
    });
    renderControls();
}
void MainWindow::configureStartup() {
    if (close_requested_ || !startup_pending_ || startup_attempted_ || !profiles_ || !profiles_->isLoaded()
            || profiles_->isBusy() || !parameter_edit_model_->runtimeConnected() || !state_->isFresh()) return;
    startup_attempted_ = true;
    if (!profiles_->configureStartup(controller_->context())) {
        startup_pending_ = false;
        findChild<QLabel *>(QStringLiteral("operationState"))->setText(tr("启动配置未确认，Core 保持暂停，请核对并恢复已保存配置"));
    }
}
void MainWindow::renderProfile() {
    if (!profiles_) return;
    auto *label = findChild<QLabel *>(QStringLiteral("saveState"));
    const auto text = profiles_->stateText();
    setStatusText(label, text);
    const auto state = profiles_->state();
    if (state == ProfileCoordinator::State::Idle) close_save_failed_ = false;
    const bool unsaved = state == ProfileCoordinator::State::AppliedUnsaved || state == ProfileCoordinator::State::DraftUnsaved;
    const bool error = state == ProfileCoordinator::State::Conflict || state == ProfileCoordinator::State::RecoveryRequired;
    label->setVisible(error || unsaved || profiles_->isBusy() || parameter_edit_model_->hasDraft());
    statusProperties(label, error ? QStringLiteral("error") : unsaved || profiles_->isBusy() || parameter_edit_model_->hasDraft()
        ? QStringLiteral("warning") : QString{}, profiles_->isBusy(), unsaved || parameter_edit_model_->hasDraft());
    findChild<QPushButton *>(QStringLiteral("retrySettingsButton"))->setEnabled(profiles_->canRetrySave() && !closing_ && !close_waiting_);
    findChild<QPushButton *>(QStringLiteral("restoreSavedSettingsButton"))->setEnabled(profiles_->canRestoreSaved()
        && client_ && client_->canWrite() && !parameter_edit_model_->runtimeLocked()
        && !parameter_edit_model_->hasActiveEditor() && !startup_pending_ && !closing_ && !close_waiting_);
    const bool fileActions = !startup_pending_ && !close_requested_ && !closing_ && !close_waiting_;
    for (const auto *name : {"importTrackingProfileButton", "restoreTrackingDefaultsButton"})
        findChild<QPushButton *>(QString::fromLatin1(name))->setEnabled(fileActions && profiles_->canLoadTrackingDraft());
    findChild<QPushButton *>(QStringLiteral("exportSavedProfileButton"))->setEnabled(fileActions && profiles_->canExportSavedProfile());
    auto *cancelImport = findChild<QPushButton *>(QStringLiteral("cancelTrackingImportButton"));
    cancelImport->setVisible(profiles_->canCancelTrackingImport());
    cancelImport->setEnabled(!closing_ && profiles_->canCancelTrackingImport());
    auto *fileStatus = findChild<QLabel *>(QStringLiteral("trackingFileStatus"));
    if (fileStatus->property("draftMessage").toBool() && !parameter_edit_model_->hasDraft()) {
        fileStatus->setProperty("draftMessage", false); fileStatus->clear(); fileStatus->hide();
    }
    renderControls();
    finishCloseWait();
}
void MainWindow::finishCloseWait() {
    if (!close_waiting_ || close_dialog_ || (profiles_ && profiles_->isBusy()) || (benchmark_ && benchmark_->preparing())) return;
    if (close_benchmark_pending_ && benchmark_ && benchmark_->protectedSession()) {
        if (!close_benchmark_stop_sent_ && benchmark_->canStop()) {
            close_benchmark_stop_sent_ = true;
            if (!benchmark_->stop()) cancelBenchmarkClose();
        }
        return;
    }
    if (close_benchmark_pending_ && findChild<BenchmarkResultsView *>()->loading()) return;
    if (close_save_pending_) {
        close_save_pending_ = false;
        if (!profiles_ || profiles_->state() != ProfileCoordinator::State::Idle) {
            close_waiting_ = false; close_requested_ = false; background_requested_ = false;
            close_save_failed_ = true; renderControls(); return;
        }
    }
    if (profiles_ && profiles_->state() == ProfileCoordinator::State::DraftUnsaved) {
        close_waiting_ = false; close_requested_ = false; background_requested_ = false; close_save_failed_ = true; renderControls();
        return;
    }
    QTimer::singleShot(0, this, [this] {
        if (!close_waiting_) return;
        if (close_benchmark_pending_ && ((benchmark_ && (benchmark_->protectedSession() || benchmark_->preparing()))
                || findChild<BenchmarkResultsView *>()->loading())) return;
        close_benchmark_pending_ = false; close_benchmark_stop_sent_ = false;
        if (close_benchmark_deadline_) close_benchmark_deadline_->stop();
        close_waiting_ = false; close();
    });
}
bool MainWindow::basicDraftActive(bool includeBodyHeight, bool includeAxes, bool requireValidInputs) const {
    for (const auto *name : {"gameSensitivityEditor", "trackingStrengthEditor"}) {
        const auto *editor = findChild<QLineEdit *>(QString::fromLatin1(name));
        if (editor->hasFocus() || editor->property("draftDirty").toBool()
                || (requireValidInputs && !editor->hasAcceptableInput())) return true;
    }
    if (includeAxes)
        for (const auto *axis : {"X", "Y"})
            if (findChild<QLineEdit *>(QStringLiteral("axis") + QString::fromLatin1(axis)
                    + QStringLiteral("RatioEditor"))->property("draftDirty").toBool()) return true;
    return hotkeyDraftActive() || (includeBodyHeight && body_height_dirty_);
}
bool MainWindow::hotkeyCaptureActive() const {
    for (const auto &option : hotkeyOptions)
        if (findChild<HotkeyEditor *>(QString::fromLatin1(option.field) + QStringLiteral("Editor"))->isCapturing()) return true;
    return false;
}
bool MainWindow::hotkeyDraftActive() const {
    if (recording_pending_) return true;
    for (const auto &option : hotkeyOptions) {
        const auto *editor = findChild<HotkeyEditor *>(QString::fromLatin1(option.field) + QStringLiteral("Editor"));
        if (editor->isCapturing() || editor->hasFocus() || editor->property("draftDirty").toBool()) return true;
    }
    return false;
}
bool MainWindow::canEditHotkeys() const {
    const bool available = profiles_ && profiles_->isLoaded() && !profiles_->isBusy()
        && profiles_->state() != ProfileCoordinator::State::AppliedUnsaved
        && profiles_->state() != ProfileCoordinator::State::DraftUnsaved
        && profiles_->state() != ProfileCoordinator::State::RecoveryRequired
        && client_ && client_->canWrite() && !client_->benchmarkProtected() && state_->isFresh()
        && state_->connection() == RuntimeStateModel::Connection::Connected
        && !controller_->isBusy() && !controller_->inputOperationActive() && !parameter_edit_model_->runtimeLocked()
        && !startup_pending_ && !close_requested_ && !closing_ && !close_waiting_;
    if (!available) return false;
    const auto status = state_->snapshot();
    if (!status) return false;
    HotkeyValues values;
    for (std::size_t index = 0; index < hotkeyOptions.size(); ++index) {
        const auto *field = hotkeyOptions[index].field;
        if (std::string_view(field) == "hotkey_key_tracking_toggle" && !client_->supportsKeyTrackingToggle()
            && !status->contains(field)) { values[index] = QStringLiteral("none"); continue; }
        if (!status->contains(field) || !status->at(field).is_string()) return false;
        values[index] = QString::fromStdString(status->at(field).get<std::string>());
    }
    try { return normalizeHotkeySet(values) == values; }
    catch (const std::invalid_argument &) { return false; }
}
void MainWindow::finishHotkeyRecording() {
    const bool requested = recording_editor_ || recording_pending_;
    if (recording_timer_) recording_timer_->stop();
    recording_pending_ = false; recording_editor_.clear(); recording_others_.clear();
    if (requested) recording_release_pending_ = true;
    if (recording_release_pending_ && client_ && client_->canWrite())
        (void)client_->sendCommand(QStringLiteral("set_hotkey_recording"), false);
}

void MainWindow::renderFeaturePreferences() {
    const auto status = state_->snapshot();
    const bool fresh = status && state_->isFresh();
    auto *voice = findChild<QCheckBox *>(QStringLiteral("hotkeyVoiceCheck"));
    auto *voiceState = findChild<QLabel *>(QStringLiteral("hotkeyVoiceState"));
    const bool voiceKnown = fresh && status->contains("hotkey_voice_enabled") && status->at("hotkey_voice_enabled").is_boolean();
    if (voiceKnown) {
        QSignalBlocker blocker(voice); voice->setChecked(status->at("hotkey_voice_enabled").get<bool>());
    }
    voice->setEnabled(voiceKnown && canEditHotkeys() && client_->supportsHotkeyVoice()
        && profiles_->canApply() && !parameter_edit_model_->hasDraft()
        && !hotkeyCaptureActive() && !recording_pending_);
    voice->setToolTip(voice->isEnabled() ? tr("确认后保存语音偏好")
        : tr("请先处理参数草稿、配置事务或运行保护；热键草稿保持"));
    QString voiceText = tr("等待 Core 确认。");
    if (client_ && client_->isConnected() && !client_->supportsHotkeyVoice()) voiceText = tr("当前 Core 不支持语音提示。");
    else if (voiceKnown && (status->at("hotkey_voice_enabled") == false || status->value("hotkey_voice_available", false))) voiceText.clear();
    else if (voiceKnown) {
        const auto code = status->value("hotkey_voice_error_code", std::string{});
        voiceText = code == "VOICE_ZH_CN_UNAVAILABLE" ? tr("未找到可用中文语音；启用偏好已保留。")
            : code == "VOICE_INITIALIZATION_FAILED" ? tr("中文语音初始化失败；启用偏好已保留。")
            : code == "VOICE_PLAYBACK_FAILED" ? tr("语音输出设备或播放失败；启用偏好已保留。")
            : tr("正在确认中文语音可用状态。");
    }
    if (profiles_ && profiles_->state() == ProfileCoordinator::State::AppliedUnsaved)
        voiceText += tr(" 当前配置已应用，保存失败，可重试保存。");
    else if (profiles_ && profiles_->isBusy()) voiceText = tr("正在确认并保存设置…");
    voiceState->setText(voiceText); voiceState->setAccessibleDescription(voiceText);
    voiceState->setVisible(!voiceText.isEmpty());

    auto *hold = findChild<QCheckBox *>(QStringLiteral("keyTrackingCheck"));
    auto *holdState = findChild<QLabel *>(QStringLiteral("keyTrackingState"));
    const bool known = fresh && status->contains("key_tracking_enabled") && status->at("key_tracking_enabled").is_boolean();
    if (known) { QSignalBlocker blocker(hold); hold->setChecked(status->at("key_tracking_enabled").get<bool>()); }
    const bool triggerSet = fresh && status->contains("hotkey_tracking_trigger") && status->at("hotkey_tracking_trigger") != "none";
    hold->setEnabled(known && client_ && client_->supportsKeyTracking() && profiles_ && profiles_->canApply()
        && !basicDraftActive() && !hotkeyCaptureActive() && !recording_pending_ && !controller_->inputOperationActive()
        && (triggerSet || status->at("key_tracking_enabled") == true));
    QString holdText = !known ? tr("等待 Core 确认。") : !client_ || !client_->supportsKeyTracking() ? tr("当前 Core 不支持按键跟踪。")
        : !triggerSet ? tr("请先在热键页设置并保存跟踪触发键。")
        : QString{};
    if (known && status->at("key_tracking_enabled") == true && status->contains("output_permission")) {
        const auto phase = status->at("output_permission").value("phase", std::string{});
        if (phase == "waiting_release") holdText = tr("请先释放触发键，再重新按住。");
    }
    if (profiles_ && profiles_->state() == ProfileCoordinator::State::AppliedUnsaved) holdText += tr(" 当前配置已应用，等待重试保存。");
    holdState->setText(holdText); holdState->setAccessibleDescription(holdText);
    holdState->setVisible(!holdText.isEmpty());
    auto *protection = findChild<QLabel *>(QStringLiteral("previewOutputProtection"));
    protection->setText(fresh ? QString::fromStdString(status->value("preview_output_message", std::string{}))
        : tr("辅助输出保护等待 Core 确认。"));
    protection->setAccessibleDescription(protection->text());
    protection->setVisible(!protection->text().isEmpty());
}

void MainWindow::renderHotkeys() {
    const auto status = state_->snapshot();
    const bool fresh = status && state_->isFresh()
        && state_->connection() == RuntimeStateModel::Connection::Connected;
    const auto saved = profiles_ && profiles_->isLoaded()
        ? runtime::detail::objectFromJson(profiles_->preferences().toStdString()) : runtime::detail::Json::object();
    bool allKnown = fresh;
    bool savedMatches = fresh && profiles_ && profiles_->state() == ProfileCoordinator::State::Idle;
    bool submissionMatches = hotkey_apply_pending_ && submitted_hotkeys_.has_value();
    std::size_t hotkeyIndex = 0;
    for (const auto &option : hotkeyOptions) {
        auto *editor = findChild<HotkeyEditor *>(QString::fromLatin1(option.field) + QStringLiteral("Editor"));
        QString current;
        const bool allowPrimaryMouse = std::string_view(option.field) == "hotkey_tracking_trigger";
        bool known = false;
        if (fresh && std::string_view(option.field) == "hotkey_key_tracking_toggle"
            && client_ && !client_->supportsKeyTrackingToggle() && !status->contains(option.field)) {
            current = QStringLiteral("none"); known = true;
        }
        if (fresh && status->contains(option.field) && status->at(option.field).is_string()) {
            current = QString::fromStdString(status->at(option.field).get<std::string>());
            try { known = normalizeHotkey(current, allowPrimaryMouse) == current; }
            catch (const std::invalid_argument &) { known = false; }
        }
        allKnown = allKnown && known;
        savedMatches = savedMatches && known && saved.contains(option.field)
            && saved.at(option.field) == current.toStdString();
        submissionMatches = submissionMatches && known && current == (*submitted_hotkeys_)[hotkeyIndex];
        if (submissionMatches) {
            try { submissionMatches = normalizeHotkey(editor->text(), allowPrimaryMouse) == (*submitted_hotkeys_)[hotkeyIndex]; }
            catch (const std::invalid_argument &) { submissionMatches = false; }
        }
        ++hotkeyIndex;
        if (known) {
            editor->setProperty("confirmedHotkey", current);
            if (!editor->hasFocus() && !editor->isCapturing() && !editor->property("draftDirty").toBool())
                editor->setText(current == QStringLiteral("none") ? tr("未设置") : current);
        }
    }
    if (hotkey_apply_pending_ && savedMatches && submissionMatches && !profiles_->isBusy()) {
        hotkey_apply_pending_ = false; hotkey_message_.clear();
        submitted_hotkeys_.reset();
        for (const auto &option : hotkeyOptions) {
            auto *editor = findChild<HotkeyEditor *>(QString::fromLatin1(option.field) + QStringLiteral("Editor"));
            editor->setProperty("draftDirty", false);
            const auto binding = QString::fromStdString(saved.at(option.field).get<std::string>());
            editor->setText(binding == QStringLiteral("none") ? tr("未设置") : binding);
        }
    }
    if (hotkey_apply_pending_ && profiles_ && (profiles_->state() == ProfileCoordinator::State::Conflict
            || profiles_->state() == ProfileCoordinator::State::RecoveryRequired)) {
        hotkey_apply_pending_ = false; submitted_hotkeys_.reset();
        hotkey_message_ = profiles_->stateText() + tr("；热键草稿保留。");
    }
    const bool ready = canEditHotkeys() && allKnown;
    if (!ready && hotkeyCaptureActive()) {
        for (const auto &option : hotkeyOptions)
            findChild<HotkeyEditor *>(QString::fromLatin1(option.field) + QStringLiteral("Editor"))->cancelCapture();
        return;
    }
    const bool capturing = hotkeyCaptureActive();
    bool dirty = false;
    HotkeyValues values;
    for (std::size_t index = 0; index < hotkeyOptions.size(); ++index) {
        const auto name = QString::fromLatin1(hotkeyOptions[index].field);
        auto *editor = findChild<HotkeyEditor *>(name + QStringLiteral("Editor"));
        const bool supported = client_ && (name == QStringLiteral("hotkey_tracking_trigger") ? client_->supportsKeyTracking()
            : name == QStringLiteral("hotkey_key_tracking_toggle") ? client_->supportsKeyTrackingToggle() : true);
        dirty = dirty || editor->property("draftDirty").toBool(); values[index] = editor->text();
        editor->setEnabled(ready && supported && !recording_pending_ && (!capturing || editor->isCapturing()));
        findChild<QPushButton *>(name + QStringLiteral("RecordButton"))->setEnabled(ready && supported && client_->supportsKeyTracking() && !capturing && !recording_pending_);
        findChild<QPushButton *>(name + QStringLiteral("ClearButton"))->setEnabled(ready && supported && !capturing && !recording_pending_);
    }
    QString validation;
    if (!capturing) {
        try {
            (void)normalizeHotkeySet(values);
        }
        catch (const std::invalid_argument &error) { validation = QString::fromUtf8(error.what()); }
    }
    bool numericDraft = false;
    for (const auto *name : {"gameSensitivityEditor", "trackingStrengthEditor"}) {
        const auto *editor = findChild<QLineEdit *>(QString::fromLatin1(name));
        numericDraft = numericDraft || editor->hasFocus() || editor->property("draftDirty").toBool() || !editor->hasAcceptableInput();
    }
    findChild<QPushButton *>(QStringLiteral("applyHotkeysButton"))->setEnabled(ready && dirty && !capturing
        && validation.isEmpty() && profiles_->canApply() && !numericDraft && !parameter_edit_model_->hasDraft());
    findChild<QPushButton *>(QStringLiteral("cancelHotkeysButton"))->setEnabled((dirty || capturing)
        && (!profiles_ || !profiles_->isBusy()));
    const auto text = capturing ? tr("正在录制 · Esc 取消")
        : !validation.isEmpty() && dirty ? validation
        : hotkey_apply_pending_ ? profiles_->stateText()
        : !hotkey_message_.isEmpty() ? hotkey_message_
        : dirty ? tr("热键未保存")
        : !allKnown ? tr("等待热键确认")
        : !savedMatches ? tr("当前绑定尚未保存")
        : QString{};
    auto *label = findChild<QLabel *>(QStringLiteral("hotkeyDraftState"));
    label->setText(text); label->setAccessibleDescription(text);
    label->setVisible(!text.isEmpty());
}
void MainWindow::applyHotkeys() {
    if (!canEditHotkeys() || hotkeyCaptureActive() || !profiles_->canApply() || parameter_edit_model_->hasDraft()) return;
    for (const auto *name : {"gameSensitivityEditor", "trackingStrengthEditor"}) {
        const auto *editor = findChild<QLineEdit *>(QString::fromLatin1(name));
        if (editor->hasFocus() || editor->property("draftDirty").toBool() || !editor->hasAcceptableInput()) return;
    }
    try {
        HotkeyValues values;
        for (std::size_t index = 0; index < hotkeyOptions.size(); ++index)
            values[index] = findChild<HotkeyEditor *>(QString::fromLatin1(hotkeyOptions[index].field) + QStringLiteral("Editor"))->text();
        values = normalizeHotkeySet(values);
        auto preferences = runtime::detail::objectFromJson(profiles_->preferences().toStdString());
        const auto status = state_->snapshot();
        for (const auto *field : {"target", "game_sensitivity", "tracking_strength"}) {
            if (!status || !status->contains(field)) throw std::invalid_argument("Core 基本设置尚未确认");
            preferences[field] = status->at(field);
        }
        for (std::size_t index = 0; index < hotkeyOptions.size(); ++index)
            preferences[hotkeyOptions[index].field] = values[index].toStdString();
        preferences["hotkey_voice_enabled"] = status->value("hotkey_voice_enabled", false);
        preferences["key_tracking_enabled"] = status->value("key_tracking_enabled", false) && values[trackingTriggerIndex] != QStringLiteral("none");
        if (profiles_->applyPreferences(QByteArray::fromStdString(preferences.dump()))) {
            submitted_hotkeys_ = values; hotkey_apply_pending_ = true; hotkey_message_.clear();
        } else hotkey_message_ = tr("热键未提交，请核对状态或草稿冲突。");
    } catch (const std::invalid_argument &error) { hotkey_message_ = QString::fromUtf8(error.what()); }
    renderControls();
}
void MainWindow::cancelHotkeyDraft() {
    if (profiles_ && profiles_->isBusy()) return;
    const auto saved = profiles_ && profiles_->isLoaded()
        ? runtime::detail::objectFromJson(profiles_->preferences().toStdString()) : runtime::detail::Json::object();
    finishHotkeyRecording();
    for (const auto &option : hotkeyOptions) {
        auto *editor = findChild<HotkeyEditor *>(QString::fromLatin1(option.field) + QStringLiteral("Editor"));
        editor->cancelCapture();
        const auto binding = editor->property("confirmedHotkey").isValid() ? editor->property("confirmedHotkey").toString()
            : saved.contains(option.field) ? QString::fromStdString(saved.at(option.field).get<std::string>()) : QString{};
        editor->setText(binding == QStringLiteral("none") ? tr("未设置") : binding);
        editor->setProperty("draftDirty", false);
    }
    hotkey_apply_pending_ = false; submitted_hotkeys_.reset();
    hotkey_message_.clear(); renderControls();
}
void MainWindow::changePreview(const QString &command, bool enabled) {
    const auto *option = previewOption(command.toStdString());
    const auto status = state_->snapshot();
    const bool available = option && status && state_->isFresh()
        && state_->connection() == RuntimeStateModel::Connection::Connected
        && client_ && client_->canWrite() && !controller_->isBusy()
        && !close_requested_ && !closing_ && !close_waiting_
        && status->contains(option->field) && status->at(option->field).is_boolean()
        && !controller_->hasPending(command);
    if (!available || !controller_->setPreview(command, enabled))
        findChild<QLabel *>(QStringLiteral("operationState"))->setText(tr("预览请求不可用，请等待状态确认"));
    renderPreview();
}
void MainWindow::renderPreview() {
    const auto status = state_->snapshot();
    const bool fresh = status && state_->isFresh()
        && state_->connection() == RuntimeStateModel::Connection::Connected;
    const bool ready = fresh && client_ && client_->canWrite() && !controller_->isBusy()
        && !close_requested_ && !closing_ && !close_waiting_;
    const auto updateLabel = [this](const char *name, const QString &text) {
        auto *label = findChild<QLabel *>(QString::fromLatin1(name));
        if (!label) throw std::runtime_error("WINDOW_PREVIEW_LABEL");
        if (label->text() != text) label->setText(text);
        label->setAccessibleDescription(text);
    };
    for (const auto &option : previewOptions) {
        auto *check = findChild<QCheckBox *>(QString::fromLatin1(option.field));
        if (!check) throw std::runtime_error("WINDOW_PREVIEW_OPTION");
        const bool known = fresh && status->contains(option.field) && status->at(option.field).is_boolean();
        const bool pending = controller_->hasPending(QString::fromLatin1(option.command));
        const QSignalBlocker blocker(check);
        check->setTristate(!known);
        check->setCheckState(known ? (status->at(option.field).get<bool>() ? Qt::Checked : Qt::Unchecked) : Qt::PartiallyChecked);
        check->setEnabled(ready && known && !pending);
        const auto reason = !fresh ? tr("等待当前实例的新鲜状态")
            : !known ? tr("Core 未返回有效布尔状态") : pending ? tr("请求已发送，等待 Core 确认")
            : !ready ? tr("等待连接或运行操作结束") : tr("已由 Core 确认；预览可在运行保护期间调整");
        check->setToolTip(reason); check->setAccessibleDescription(reason);
    }
    const bool enabledKnown = fresh && status->contains("preview_enabled") && status->at("preview_enabled").is_boolean();
    for (const auto &[name, desired] : {std::pair{"openPreviewButton", true}, std::pair{"closePreviewButton", false}}) {
        auto *button = findChild<QPushButton *>(QString::fromLatin1(name));
        if (!button) throw std::runtime_error("WINDOW_PREVIEW_BUTTON");
        const bool available = ready && enabledKnown && !controller_->hasPending(QStringLiteral("set_preview_enabled"))
            && status->at("preview_enabled").get<bool>() != desired;
        button->setEnabled(available);
        const auto reason = available ? tr("控制 Core 的独立 Win32 预览窗口")
            : !enabledKnown ? tr("等待 Core 确认预览开关") : tr("当前状态或待确认请求不允许此操作");
        button->setToolTip(reason); button->setAccessibleDescription(reason);
    }
    const auto metric = [&status, fresh](const char *field) {
        if (!fresh || !status->contains(field)) return QStringLiteral("未知");
        const auto &value = status->at(field);
        if (value.is_number_unsigned()) return QString::number(value.get<std::uint64_t>());
        if (value.is_number_integer() && value.get<std::int64_t>() >= 0) return QString::number(value.get<std::int64_t>());
        return QStringLiteral("未知");
    };
    QStringList issues;
    if (fresh && status->contains("preview_error") && status->at("preview_error").is_string()
            && !status->at("preview_error").get_ref<const std::string &>().empty())
        issues.push_back(tr("%1：预览异常，请查看诊断。").arg(QString::fromStdString(status->at("preview_error").get<std::string>()).left(512)));
    if (fresh && status->contains("capture_config_valid") && status->at("capture_config_valid").is_boolean()
            && !status->at("capture_config_valid").get<bool>()) {
        issues.push_back(tr("捕获配置无效；请核对目标窗口和输出，原因见捕获与帧详情。"));
    }
    if (!fresh) issues.push_back(state_->connection() == RuntimeStateModel::Connection::Connected
        ? tr("状态已过期，请刷新。") : tr("未连接，预览操作不可用。"));
    else if (!ready) issues.push_back(tr("操作待确认，预览暂不可操作。"));
    updateLabel("previewFeedback", issues.join(QLatin1Char('\n')));
    findChild<QLabel *>(QStringLiteral("previewFeedback"))->setVisible(!issues.isEmpty());
    updateLabel("previewCaptureState", tr("捕获状态：%1").arg(state_->groupText(5)));
    updateLabel("previewCounters", tr("发布 %1 · 覆盖 %2 · 克隆 %3\n%4")
        .arg(metric("preview_publish_count"), metric("preview_overwrite_count"), metric("preview_clone_count"), state_->sourceText()));
}
void MainWindow::renderAxisControls() {
    const bool fresh = state_->isFresh() && parameter_edit_model_->runtimeConnected();
    if (axis_request_ && profiles_ && !profiles_->isBusy()) {
        const auto *value = parameter_edit_model_->currentValue(axis_request_->first);
        const bool confirmed = fresh && value && *value == axis_request_->second;
        axis_message_ = confirmed
            ? QString{} : tr("修改尚未确认，请核对配置状态。");
        if (confirmed)
            for (const auto *axis : {"X", "Y"})
                if (axis_request_->first == "control." + QString::fromLatin1(axis).toLower().toStdString() + "_tracking_ratio")
                    findChild<QLineEdit *>(QStringLiteral("axis") + QString::fromLatin1(axis)
                        + QStringLiteral("RatioEditor"))->setProperty("draftDirty", false);
        axis_request_.reset();
    }
    const bool available = profiles_ && profiles_->canApply() && fresh && !controller_->hasPending()
        && !controller_->isBusy() && !parameter_edit_model_->hasDraft() && !basicDraftActive(true, false)
        && !startup_pending_ && !closing_ && !close_requested_ && !close_waiting_ && !axis_request_;
    QString ratioMessage;
    for (const auto *axis : {"X", "Y"}) {
        const auto prefix = QStringLiteral("axis") + QString::fromLatin1(axis);
        const auto parameter = "control." + QString::fromLatin1(axis).toLower().toStdString();
        auto *check = findChild<QCheckBox *>(prefix + QStringLiteral("Enabled"));
        const auto *value = parameter_edit_model_->currentValue(parameter + "_enabled");
        const auto *enabled = value ? std::get_if<bool>(value) : nullptr;
        const QSignalBlocker blocker(check);
        check->setTristate(!fresh || !enabled);
        check->setCheckState(fresh && enabled ? *enabled ? Qt::Checked : Qt::Unchecked : Qt::PartiallyChecked);
        check->setEnabled(available && enabled && !basicDraftActive());
        const auto help = check->isEnabled() ? tr("仅改变本轴辅助输出，等待确认后保存；另一轴保持原值。")
            : tr("需要确认运行配置，且没有草稿、活动编辑或测试保护。");
        check->setToolTip(help); check->setAccessibleDescription(help);
        const auto *ratioValue = parameter_edit_model_->currentValue(parameter + "_tracking_ratio");
        auto *editor = findChild<QLineEdit *>(prefix + QStringLiteral("RatioEditor"));
        const auto *currentRatio = ratioValue ? std::get_if<double>(ratioValue) : nullptr;
        if (editor->property("draftDirty").toBool() && close_save_pending_ && profiles_ && !profiles_->isBusy()
                && (profiles_->state() == ProfileCoordinator::State::Idle || profiles_->state() == ProfileCoordinator::State::AppliedUnsaved)) {
            bool valid = false; const auto candidate = editor->text().toDouble(&valid);
            if (fresh && valid && currentRatio && *currentRatio == candidate) editor->setProperty("draftDirty", false);
        }
        if (!editor->property("draftDirty").toBool() && !editor->hasFocus()) {
            const QSignalBlocker editorBlocker(editor);
            const auto text = currentRatio ? parameter_edit_model_->valueText(parameter + "_tracking_ratio", *ratioValue) : QString{};
            if (editor->text() != text) editor->setText(text);
        }
        const bool dirty = editor->property("draftDirty").toBool();
        editor->setEnabled(available && currentRatio);
        findChild<QPushButton *>(prefix + QStringLiteral("ApplyButton"))->setEnabled(available && currentRatio && dirty && editor->hasAcceptableInput());
        findChild<QPushButton *>(prefix + QStringLiteral("DiscardButton"))->setEnabled(dirty && !axis_request_);
        if (dirty) ratioMessage = editor->hasAcceptableInput()
            ? tr("比例输入尚未应用；明确应用或恢复当前比例")
            : tr("请输入0.5～1.5的有限数值；当前输入已保留");
    }
    auto *retry = findChild<QPushButton *>(QStringLiteral("retryAxisSaveButton"));
    const bool retrySave = profiles_ && profiles_->canRetrySave();
    retry->setVisible(retrySave); retry->setEnabled(retrySave && !closing_ && !close_requested_);
    if (!ratioMessage.isEmpty() && !axis_message_.isEmpty()) ratioMessage += QLatin1Char(' ') + axis_message_;
    auto text = retrySave ? tr("已应用，保存失败；当前运行值已确认，可重试保存")
        : axis_request_ ? tr("正在应用本轴设置，等待完整确认与保存")
        : !ratioMessage.isEmpty() ? ratioMessage
        : !available ? tr("请先确认运行配置并处理草稿或测试保护")
        : axis_message_;
    if (profiles_ && (profiles_->state() == ProfileCoordinator::State::Conflict
            || profiles_->state() == ProfileCoordinator::State::RecoveryRequired)) text += QLatin1Char(' ') + profiles_->stateText();
    auto *feedback = findChild<QLabel *>(QStringLiteral("axisControlFeedback"));
    setStatusText(feedback, text); feedback->setVisible(!text.isEmpty());
    statusProperties(feedback, retrySave || axis_request_ || !ratioMessage.isEmpty() ? QStringLiteral("warning") : QString{},
        axis_request_.has_value(), !ratioMessage.isEmpty());
}
void MainWindow::renderBodyHeight() {
    auto *adaptive = findChild<QCheckBox *>(QStringLiteral("headBodyAdaptiveCheck"));
    auto *height = findChild<QSlider *>(QStringLiteral("bodyHeightSlider"));
    auto *percent = findChild<QSpinBox *>(QStringLiteral("bodyHeightPercent"));
    auto *feedback = findChild<QLabel *>(QStringLiteral("bodyHeightFeedback"));
    const auto *value = parameter_edit_model_->currentValue("control.body_anchor_offset_ratio");
    const auto *offset = value ? std::get_if<double>(value) : nullptr;
    const bool validCurrent = offset && std::isfinite(*offset) && *offset >= -0.4 && *offset <= 0.4;
    if (body_height_request_ && profiles_ && !profiles_->isBusy()) {
        const bool confirmed = validCurrent && parameter_edit_model_->runtimeConnected() && *offset == *body_height_request_;
        if (confirmed) body_height_dirty_ = false;
        body_height_message_ = confirmed ? QString{} : tr("本次修改尚未确认，选择值已保留，请核对配置状态。");
        body_height_request_.reset();
    }
    if (!body_height_dirty_) {
        const QSignalBlocker sliderBlocker(height), spinBlocker(percent);
        const auto rounded = validCurrent ? static_cast<int>(std::lround((0.5 - *offset) * 100.0)) : 28;
        height->setValue(rounded); percent->setValue(rounded);
    }
    const bool fresh = state_->isFresh() && parameter_edit_model_->runtimeConnected();
    const auto *adaptiveValue = parameter_edit_model_->currentValue("selection.body_first_head_fallback_enabled");
    const auto *enabled = adaptiveValue ? std::get_if<bool>(adaptiveValue) : nullptr;
    if (head_body_request_ && profiles_ && !profiles_->isBusy()) {
        const bool confirmed = fresh && enabled && *enabled == *head_body_request_;
        body_height_message_ = confirmed ? QString{} : tr("修改尚未确认，请核对配置状态。");
        head_body_request_.reset();
    }
    {
        const QSignalBlocker blocker(adaptive);
        adaptive->setTristate(!fresh || !enabled);
        adaptive->setCheckState(fresh && enabled ? *enabled ? Qt::Checked : Qt::Unchecked : Qt::PartiallyChecked);
    }
    const bool available = profiles_ && profiles_->canApply() && fresh && validCurrent && !controller_->hasPending()
        && !controller_->isBusy() && !parameter_edit_model_->hasDraft() && !basicDraftActive(false)
        && !startup_pending_ && !closing_ && !close_requested_ && !close_waiting_ && !body_height_request_ && !head_body_request_;
    adaptive->setEnabled(available && enabled && !body_height_dirty_);
    const auto adaptiveHelp = adaptive->isEnabled() ? tr("身体优先，同一目标身体框不可用时回退头框。")
        : body_height_dirty_ ? tr("请先应用或恢复身体高度") : tr("需要确认运行配置，且没有草稿或测试保护。");
    adaptive->setToolTip(adaptiveHelp); adaptive->setAccessibleDescription(adaptiveHelp);
    height->setEnabled(available); percent->setEnabled(available);
    findChild<QPushButton *>(QStringLiteral("applyBodyHeightButton"))->setEnabled(available && body_height_dirty_ && percent->hasAcceptableInput());
    findChild<QPushButton *>(QStringLiteral("discardBodyHeightButton"))->setEnabled(body_height_dirty_ && !body_height_request_);
    auto *retry = findChild<QPushButton *>(QStringLiteral("retryBodyHeightSaveButton"));
    retry->setVisible(profiles_ && profiles_->canRetrySave());
    retry->setEnabled(profiles_ && profiles_->canRetrySave() && !closing_ && !close_requested_);
    auto text = !percent->hasAcceptableInput() ? tr("请输入10%～90%的整数")
        : parameter_edit_model_->hasDraft() || parameter_edit_model_->hasActiveEditor() ? tr("请先处理参数草稿")
        : body_height_request_ || head_body_request_ ? tr("正在应用…")
        : body_height_dirty_ ? fresh ? tr("未应用") : tr("连接中断，修改值已保留")
        : QString{};
    if (!body_height_message_.isEmpty()) text += QLatin1Char(' ') + body_height_message_;
    if (profiles_ && profiles_->canRetrySave()) text = tr("已应用，保存失败");
    else if (profiles_ && (profiles_->state() == ProfileCoordinator::State::Conflict
            || profiles_->state() == ProfileCoordinator::State::RecoveryRequired)) text += QLatin1Char(' ') + profiles_->stateText();
    setStatusText(feedback, text.trimmed());
    feedback->setVisible(!text.trimmed().isEmpty());
    statusProperties(feedback, body_height_dirty_ || body_height_request_ || head_body_request_ || (profiles_ && profiles_->canRetrySave()) ? QStringLiteral("warning") : QString{},
        body_height_request_.has_value() || head_body_request_.has_value(), body_height_dirty_);
    for (auto *widget : {static_cast<QWidget *>(height), static_cast<QWidget *>(percent),
            static_cast<QWidget *>(findChild<QPushButton *>(QStringLiteral("applyBodyHeightButton")))}) {
        const auto help = available ? tr("10%～90%，默认28%；仅调整身体框瞄点。")
            : tr("需要连接并确认运行配置；请先处理参数草稿或测试保护。");
        widget->setToolTip(help); widget->setAccessibleDescription(help);
    }
}

void MainWindow::renderControls() {
    renderPreview();
    renderHotkeys();
    renderFeaturePreferences();
    renderInputBackend();
    auto *apply = findChild<QPushButton *>(QStringLiteral("applyParameterDraftButton"));
    const bool fresh = state_->isFresh();
    apply->setEnabled(profiles_ && profiles_->canApply() && fresh && !controller_->inputOperationActive()
        && !startup_pending_ && !closing_ && !close_waiting_ && !close_requested_);
    const auto applyReason = !fresh ? tr("等待当前实例的新鲜状态；参数草稿保留")
        : startup_pending_ || closing_ || close_waiting_ || close_requested_ ? tr("等待启动或关闭流程结束；参数草稿保留")
        : tr("在完整当前基线上应用草稿，等待 Core 确认后保存；请先处理编辑、冲突或保护状态。");
    apply->setToolTip(applyReason); apply->setAccessibleDescription(applyReason);
    const bool ready = client_ && client_->canWrite() && state_->isFresh()
        && state_->connection() == RuntimeStateModel::Connection::Connected && !controller_->isBusy();
    const bool protectedSession = benchmark_ && benchmark_->protectedSession();
    const bool editable = ready && !controller_->inputOperationActive() && !protectedSession && (!profiles_ || (!profiles_->isBusy() && !startup_pending_
        && profiles_->state() != ProfileCoordinator::State::AppliedUnsaved
        && profiles_->state() != ProfileCoordinator::State::DraftUnsaved
        && profiles_->state() != ProfileCoordinator::State::RecoveryRequired));
    const auto enable = [this](const char *name, bool value) {
        auto *widget = findChild<QWidget *>(QString::fromLatin1(name));
        if (!widget) throw std::runtime_error("WINDOW_CONTROL_WIDGETS");
        const QSignalBlocker blocker(widget);
        widget->setEnabled(value);
        const auto explanation = value ? tr("作用于当前已验证实例")
            : benchmark_ && benchmark_->protectedSession() ? tr("Benchmark 保护期间不可操作；请先停止测试并等待收尾")
            : tr("等待实例、状态或请求确认");
        widget->setToolTip(explanation); widget->setAccessibleDescription(explanation);
    };
    enable("connectCoreButton", client_ && !client_->isConnected() && !controller_->isBusy() && !attaching_);
    enable("startCoreButton", controller_->canStart() && !attaching_ && !close_requested_
        && (!profiles_ || (profiles_->isLoaded() && !profiles_->isBusy()
            && (profiles_->state() != ProfileCoordinator::State::RecoveryRequired || profiles_->needsDefaultConfigurationChoice()))));
    enable("stopCoreButton", !protectedSession && (ready || controller_->ownsCore()) && !closing_);
    enable("pauseCoreButton", ready && !protectedSession && !controller_->hasPending(QStringLiteral("pause")));
    const bool settingsPending = controller_->hasPending(QStringLiteral("set_target"))
        || controller_->hasPending(QStringLiteral("set_game_sensitivity")) || controller_->hasPending(QStringLiteral("set_tracking_strength"));
    const bool profileReady = !profiles_ || (!startup_pending_ && profiles_->canResume() && !basicDraftActive() && !close_requested_);
    controller_->setConfigurationReady(profileReady);
    auto *adoptDefaults = findChild<QPushButton *>(QStringLiteral("adoptDefaultConfigurationButton"));
    adoptDefaults->setVisible(profiles_ && profiles_->needsDefaultConfigurationChoice());
    // This full default transaction replaces untouched unknown inputs, not edited candidates.
    adoptDefaults->setEnabled(ready && profiles_ && profiles_->canAdoptDefaultConfiguration() && !basicDraftActive(true, true, false)
        && !startup_pending_ && !close_requested_ && !closing_ && !close_waiting_);
    enable("importV1SettingsButton", profiles_ && profiles_->canImport() && !basicDraftActive()
        && !startup_pending_ && !close_requested_ && !closing_ && !close_waiting_ && editable);
    enable("resumeCoreButton", ready && profileReady && !settingsPending && !controller_->inputOperationActive()
        && !controller_->hasPending(QStringLiteral("resume")));
    enable("restartCoreButton", editable && !settingsPending);
    enable("closeBackgroundButton", ready && controller_->ownsCore() && !settingsPending
        && !controller_->inputOperationActive()
        && !startup_pending_ && !close_requested_ && !closing_ && !close_waiting_
        && !parameter_edit_model_->hasDraft() && !basicDraftActive()
        && (!profiles_ || (!profiles_->isBusy() && profiles_->state() == ProfileCoordinator::State::Idle)));
    auto *background = findChild<QPushButton *>(QStringLiteral("closeBackgroundButton"));
    const auto backgroundReason = background->isEnabled()
        ? tr("关闭窗口并让当前受管 Core 在后台继续；可重新打开窗口连接")
        : tr("后台继续需要已确认的受管 Core，且配置事务和草稿已处理");
    background->setToolTip(backgroundReason); background->setAccessibleDescription(backgroundReason);
    enable("refreshStatusButton", ready);
    const bool basicsEditable = editable && !parameter_edit_model_->hasDraft();
    enable("restoreDefaultsButton", basicsEditable && !settingsPending);
    enable("targetEditor", basicsEditable && !controller_->hasPending(QStringLiteral("set_target")));
    enable("gameSensitivityEditor", basicsEditable && !controller_->hasPending(QStringLiteral("set_game_sensitivity")));
    enable("trackingStrengthEditor", basicsEditable && !controller_->hasPending(QStringLiteral("set_tracking_strength")));
    if (parameter_edit_model_->hasDraft()) {
        const auto reason = tr("请先在跟踪参数页应用或取消草稿");
        for (const auto *name : {"targetEditor", "gameSensitivityEditor", "trackingStrengthEditor", "restoreDefaultsButton"}) {
            auto *widget = findChild<QWidget *>(QString::fromLatin1(name));
            widget->setToolTip(reason); widget->setAccessibleDescription(reason);
        }
    }
    auto *operation = findChild<QLabel *>(QStringLiteral("operationState"));
    const bool pendingOperation = controller_->isBusy() || controller_->hasPending();
    auto operationSummary = pendingOperation ? tr("操作待确认，请稍候")
        : protectedSession ? tr("性能测试保护中，请等待收尾") : QString{};
    if (close_save_failed_) operationSummary += tr(" · 关闭已取消：配置尚未保存");
    if (close_benchmark_failed_) operationSummary += tr(" · 关闭已取消：测试收尾未确认");
    setStatusText(operation, operationSummary);
    statusProperties(operation, pendingOperation || protectedSession ? QStringLiteral("warning") : QString{}, pendingOperation);
    updateSummary();
    renderAxisControls();
    findChild<BenchmarkPage *>()->render();
    const auto status = state_->snapshot();
    if (!ready || !status) { renderBodyHeight(); return; }
    auto *target = findChild<QComboBox *>(QStringLiteral("targetEditor"));
    if (!target->hasFocus() && !controller_->hasPending(QStringLiteral("set_target")) && status->contains("target") && status->at("target").is_string()) {
        const QSignalBlocker blocker(target);
        target->setCurrentIndex(target->findData(QString::fromStdString(status->at("target").get<std::string>())));
    }
    for (const auto &[name, key, command] : {std::tuple{"gameSensitivityEditor", "game_sensitivity", "set_game_sensitivity"},
                                           std::tuple{"trackingStrengthEditor", "tracking_strength", "set_tracking_strength"}}) {
        auto *editor = findChild<QLineEdit *>(QString::fromLatin1(name));
        if (!editor->hasFocus() && !editor->property("draftDirty").toBool()
                && !controller_->hasPending(QString::fromLatin1(command)) && status->contains(key) && status->at(key).is_number()) {
            const QSignalBlocker blocker(editor);
            editor->setText(QString::number(status->at(key).get<double>(), 'g', 17));
        }
    }
    renderBodyHeight();
}
void MainWindow::closeEvent(QCloseEvent *event) {
    if (close_dialog_) {
        event->ignore(); close_dialog_->raise(); close_dialog_->activateWindow(); return;
    }
    if (hotkeyCaptureActive()) {
        for (const auto &option : hotkeyOptions)
            findChild<HotkeyEditor *>(QString::fromLatin1(option.field) + QStringLiteral("Editor"))->cancelCapture();
        background_requested_ = false;
        event->ignore(); return;
    }
    if (profiles_ && !profiles_->isBusy() && !close_save_discarded_
            && (trackingCloseDraftActive() || profiles_->state() == ProfileCoordinator::State::AppliedUnsaved
                || profiles_->state() == ProfileCoordinator::State::DraftUnsaved
                || (close_save_failed_ && (profiles_->state() == ProfileCoordinator::State::Conflict
                    || profiles_->state() == ProfileCoordinator::State::RecoveryRequired)))) {
        event->ignore(); promptUnsavedClose(); return;
    }
    close_requested_ = true;
    auto *benchmarkPage = findChild<BenchmarkPage *>();
    if (benchmarkPage->hasUnsavedDraft() && profiles_ && !profiles_->isBusy() && !close_save_discarded_) {
        if (!benchmarkPage->saveDraft()) {
            close_requested_ = false; background_requested_ = false; event->ignore(); return;
        }
    }
    if (profiles_ && profiles_->isBusy()) {
        close_waiting_ = true; event->ignore();
        renderControls();
        findChild<QLabel *>(QStringLiteral("operationState"))->setText(tr("正在等待配置事务结束后关闭"));
        return;
    }
    if (benchmark_ && (benchmark_->protectedSession() || benchmark_->preparing() || close_benchmark_pending_) && !background_requested_) {
        event->ignore();
        promptBenchmarkClose();
        return;
    }
    if (benchmark_ && benchmark_->preparing()) {
        close_waiting_ = true; event->ignore();
        findChild<QLabel *>(QStringLiteral("operationState"))->setText(tr("正在等待 worker 启动确认，窗口保持打开"));
        return;
    }
    if (background_requested_) {
        if (controller_->detachCoreForBackground()) { event->accept(); return; }
        background_requested_ = false; close_requested_ = false; close_save_discarded_ = false;
        event->ignore(); renderControls();
        findChild<QLabel *>(QStringLiteral("operationState"))->setText(tr("后台继续未确认，窗口保持打开，请核对当前实例与请求状态"));
        return;
    }
    if (!close_confirmed_ && controller_->ownsCore()) {
        event->ignore();
        if (!closing_) {
            closing_ = true;
            if (!controller_->stop()) {
                closing_ = false; close_requested_ = false; close_save_discarded_ = false;
                renderControls();
                findChild<QLabel *>(QStringLiteral("operationState"))->setText(tr("停止请求未开始，窗口保持打开，请核对运行保护或连接状态"));
            } else renderControls();
        }
        return;
    }
    if (client_ && client_->isAttaching()) (void)controller_->stop();
    if (client_) client_->disconnectCore();
    event->accept();
}

void MainWindow::cancelBenchmarkClose() {
    if (!close_benchmark_pending_ && !(background_requested_ && close_waiting_)) return;
    close_benchmark_pending_ = false; close_benchmark_stop_sent_ = false; close_benchmark_failed_ = true;
    if (close_benchmark_deadline_) close_benchmark_deadline_->stop();
    close_waiting_ = false; close_requested_ = false; background_requested_ = false; close_save_discarded_ = false;
    renderControls();
}
void MainWindow::promptBenchmarkClose() {
    auto *dialog = new QMessageBox(QMessageBox::Warning, tr("退出程序"), tr("性能测试尚未结束。"), QMessageBox::NoButton, this);
    dialog->setObjectName(QStringLiteral("benchmarkCloseDialog")); dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowModality(Qt::WindowModal);
    auto *end = dialog->addButton(tr("结束测试并退出"), QMessageBox::AcceptRole);
    auto *background = dialog->addButton(tr("后台继续"), QMessageBox::ActionRole);
    auto *cancel = dialog->addButton(tr("取消"), QMessageBox::RejectRole);
    end->setObjectName(QStringLiteral("endBenchmarkBeforeCloseButton"));
    background->setObjectName(QStringLiteral("backgroundBenchmarkCloseButton"));
    cancel->setObjectName(QStringLiteral("cancelBenchmarkCloseButton"));
    dialog->setDefaultButton(cancel); dialog->setEscapeButton(cancel);
    const auto update = [this, dialog, end, background] {
        end->setEnabled(benchmark_ && benchmark_->panelOwnedSession());
        background->setEnabled(client_ && client_->isConnected() && !controller_->isBusy()
            && (!controller_->hasPending() || (benchmark_ && benchmark_->preparing())));
        dialog->setInformativeText((benchmark_ && !benchmark_->panelOwnedSession()
            ? tr("此测试由外部会话管理，面板不能结束它。\n")
            : tr("结束并退出：等待测试停止、结果写入及保护释放，再停止受管 Core；失败时保留窗口。\n"))
            + tr("后台继续：关闭面板，测试与 Core 继续运行；结果自动写入。重新打开同一实例的面板可查看结果；仅面板启动的测试可由面板停止。"));
    };
    update(); connect(benchmark_, &BenchmarkCoordinator::changed, dialog, update);
    connect(controller_, &AppController::changed, dialog, update);
    close_requested_ = false; close_dialog_ = dialog;
    connect(dialog, &QDialog::finished, this, [this, dialog, end, background] {
        close_dialog_.clear();
        if (dialog->clickedButton() == background && client_ && client_->isConnected()
                && !controller_->isBusy() && (!controller_->hasPending() || (benchmark_ && benchmark_->preparing()))) {
            close_benchmark_pending_ = false; close_benchmark_stop_sent_ = false; close_waiting_ = false;
            if (close_benchmark_deadline_) close_benchmark_deadline_->stop();
            close_benchmark_failed_ = false; background_requested_ = true; close(); return;
        }
        if (dialog->clickedButton() == end && benchmark_ && benchmark_->panelOwnedSession()) {
            if (!close_benchmark_deadline_) {
                close_benchmark_deadline_ = new QTimer(this);
                close_benchmark_deadline_->setObjectName(QStringLiteral("benchmarkCloseDeadline"));
                close_benchmark_deadline_->setSingleShot(true);
                connect(close_benchmark_deadline_, &QTimer::timeout, this, [this] {
                    cancelBenchmarkClose(); presentError(QStringLiteral("BENCH_STOP_TIMEOUT"), QStringLiteral("benchmark-close"));
                });
            }
            // Preparation has a 30 s budget; worker finalization has a further 60 s budget.
            close_benchmark_deadline_->start(std::chrono::seconds(90));
            close_benchmark_failed_ = false; close_benchmark_pending_ = true; close_benchmark_stop_sent_ = false;
            close_requested_ = true; close_waiting_ = true; renderControls(); finishCloseWait(); return;
        }
        close_benchmark_pending_ = false; close_benchmark_stop_sent_ = false; close_waiting_ = false;
        if (close_benchmark_deadline_) close_benchmark_deadline_->stop();
        close_requested_ = false; background_requested_ = false; close_save_discarded_ = false; renderControls();
    });
    renderControls(); dialog->open();
}

void MainWindow::promptUnsavedClose() {
    const auto pendingState = profiles_->state();
    const bool trackingDraft = trackingCloseDraftActive()
        && pendingState != ProfileCoordinator::State::AppliedUnsaved
        && pendingState != ProfileCoordinator::State::DraftUnsaved;
    auto *dialog = new QMessageBox(QMessageBox::Warning, tr("退出程序"),
        pendingState == ProfileCoordinator::State::AppliedUnsaved
            ? tr("当前运行已应用，配置尚未保存。") : tr("配置草稿尚未保存。"), QMessageBox::NoButton, this);
    dialog->setObjectName(QStringLiteral("unsavedCloseDialog"));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    auto *save = dialog->addButton(tr("保存并退出"), QMessageBox::AcceptRole);
    auto *discard = dialog->addButton(tr("放弃保存并退出"), QMessageBox::DestructiveRole);
    auto *cancel = dialog->addButton(tr("取消"), QMessageBox::RejectRole);
    save->setObjectName(QStringLiteral("saveBeforeCloseButton"));
    discard->setObjectName(QStringLiteral("discardBeforeCloseButton"));
    cancel->setObjectName(QStringLiteral("cancelCloseButton"));
    dialog->setDefaultButton(cancel); dialog->setEscapeButton(cancel);
    auto *page = findChild<BenchmarkPage *>();
    const auto updateSave = [this, dialog, save, trackingDraft, pendingState, page] {
        const bool allowed = trackingDraft ? canSaveTrackingCloseDraft()
            : pendingState == ProfileCoordinator::State::AppliedUnsaved ? profiles_->canRetrySave()
            : pendingState == ProfileCoordinator::State::DraftUnsaved && page->hasUnsavedDraft();
        save->setEnabled(allowed);
        auto text = trackingDraft ? tr("保存：应用有效配置草稿并写入磁盘。")
            : pendingState == ProfileCoordinator::State::AppliedUnsaved ? tr("保存：将当前已应用的配置写入磁盘。")
            : tr("保存：将性能测试设置写入磁盘。");
        text += tr("\n放弃保存：本次未保存的参数、热键或测试设置不会写入磁盘，原已保存配置保持不变。");
        text += background_requested_ ? tr("\n已选择后台运行，退出后 Core 继续运行；重新打开面板可连接。")
            : benchmark_ && (benchmark_->protectedSession() || benchmark_->preparing())
            ? tr("\n性能测试的退出方式将在下一步选择。")
            : tr("\n退出会停止此面板启动的 Core；外部 Core 不会被停止。");
        if (trackingDraft && !allowed) text += tr("\n保存暂不可用：请先处理输入、其它草稿或参数冲突。");
        dialog->setInformativeText(text);
    };
    updateSave();
    connect(profiles_, &ProfileCoordinator::changed, dialog, updateSave);
    QTimer::singleShot(0, dialog, updateSave);
    close_requested_ = false; close_dialog_ = dialog;
    connect(dialog, &QDialog::finished, this, [this, dialog, save, discard, pendingState, trackingDraft] {
        close_dialog_.clear();
        if (!profiles_ || profiles_->isBusy() || profiles_->state() != pendingState) {
            background_requested_ = false; renderControls(); return;
        }
        if (dialog->clickedButton() == discard) {
            close_save_discarded_ = true; close(); return;
        }
        if (dialog->clickedButton() != save) {
            background_requested_ = false; renderControls(); return;
        }
        close_requested_ = true;
        const bool submitted = trackingDraft ? saveTrackingCloseDraft()
            : pendingState == ProfileCoordinator::State::AppliedUnsaved
            ? profiles_->retrySave() : pendingState == ProfileCoordinator::State::DraftUnsaved
                && findChild<BenchmarkPage *>()->saveDraft();
        if (!submitted) {
            close_requested_ = false; close_waiting_ = false; close_save_pending_ = false; background_requested_ = false;
            close_save_failed_ = true;
        } else {
            close_waiting_ = true; close_save_pending_ = true;
        }
        renderControls(); finishCloseWait();
    });
    renderControls(); dialog->open();
}

bool MainWindow::trackingCloseDraftActive() const {
    return basicDraftActive() || parameter_edit_model_->hasDraft() || parameter_edit_model_->hasActiveEditor();
}
bool MainWindow::canSaveTrackingCloseDraft() const {
    if (!profiles_ || !profiles_->canApply() || !state_->isFresh() || controller_->isBusy()
            || controller_->hasPending() || startup_pending_ || hotkeyCaptureActive()
            || findChild<BenchmarkPage *>()->hasUnsavedDraft()) return false;
    try { (void)closeDraftPreferences(); }
    catch (const std::exception &) { return false; }
    for (const auto *axis : {"X", "Y"}) {
        const auto *editor = findChild<QLineEdit *>(QStringLiteral("axis") + QString::fromLatin1(axis) + QStringLiteral("RatioEditor"));
        if (!editor->property("draftDirty").toBool()) continue;
        bool valid = false; const auto candidate = editor->text().toDouble(&valid);
        if (!editor->hasAcceptableInput() || !valid || !std::isfinite(candidate) || candidate < 0.5 || candidate > 1.5) return false;
        const auto name = "control." + QString::fromLatin1(axis).toLower().toStdString() + "_tracking_ratio";
        const auto *draft = parameter_edit_model_->draftValue(name);
        const auto *ratio = draft ? std::get_if<double>(draft) : nullptr;
        if (parameter_edit_model_->isDirty(name) && (!ratio || *ratio != candidate)) return false;
    }
    if (!body_height_dirty_) return true;
    const auto *percent = findChild<QSpinBox *>(QStringLiteral("bodyHeightPercent"));
    if (!percent->hasAcceptableInput()) return false;
    const auto candidate = (50 - percent->value()) / 100.0;
    const auto *draft = parameter_edit_model_->draftValue("control.body_anchor_offset_ratio");
    const auto *offset = draft ? std::get_if<double>(draft) : nullptr;
    return !parameter_edit_model_->isDirty("control.body_anchor_offset_ratio")
        || (offset && *offset == candidate);
}
bool MainWindow::saveTrackingCloseDraft() {
    if (!canSaveTrackingCloseDraft()) return false;
    const auto preferences = closeDraftPreferences();
    for (const auto *axis : {"X", "Y"}) {
        const auto *editor = findChild<QLineEdit *>(QStringLiteral("axis") + QString::fromLatin1(axis) + QStringLiteral("RatioEditor"));
        if (editor->property("draftDirty").toBool() && !parameter_edit_model_->setDraftValue(
                "control." + QString::fromLatin1(axis).toLower().toStdString() + "_tracking_ratio", editor->text().toDouble())) return false;
    }
    if (body_height_dirty_) {
        const auto candidate = (50 - findChild<QSpinBox *>(QStringLiteral("bodyHeightPercent"))->value()) / 100.0;
        if (!parameter_edit_model_->setDraftValue("control.body_anchor_offset_ratio", candidate)) return false;
        body_height_request_ = candidate;
    }
    if (!profiles_->applyDraftAndPreferences(preferences)) return false;
    const auto values = runtime::detail::objectFromJson(preferences.toStdString());
    HotkeyValues hotkeys;
    for (std::size_t index = 0; index < hotkeyOptions.size(); ++index)
        hotkeys[index] = QString::fromStdString(values.at(hotkeyOptions[index].field).get<std::string>());
    submitted_hotkeys_ = hotkeys; hotkey_apply_pending_ = true; hotkey_message_.clear();
    return true;
}
QByteArray MainWindow::closeDraftPreferences() const {
    auto values = runtime::detail::objectFromJson(profiles_->preferences().toStdString());
    const auto status = state_->snapshot();
    if (!status) throw std::invalid_argument("PROFILE_STATUS_INCOMPLETE");
    for (const auto *field : {"target", "game_sensitivity", "tracking_strength"}) values[field] = status->at(field);
    for (const auto &[name, key] : {std::pair{"gameSensitivityEditor", "game_sensitivity"},
                                  std::pair{"trackingStrengthEditor", "tracking_strength"}}) {
        const auto *editor = findChild<QLineEdit *>(QString::fromLatin1(name));
        bool ok = false;
        const auto number = editor->text().toDouble(&ok);
        if (!editor->hasAcceptableInput() || !ok || !std::isfinite(number)) throw std::invalid_argument("PROFILE_PREFERENCES_INVALID");
        if (editor->property("draftDirty").toBool()) values[key] = number;
    }
    HotkeyValues hotkeys;
    for (std::size_t index = 0; index < hotkeyOptions.size(); ++index) {
        const auto *field = hotkeyOptions[index].field;
        const auto *editor = findChild<HotkeyEditor *>(QString::fromLatin1(field) + QStringLiteral("Editor"));
        hotkeys[index] = editor->property("draftDirty").toBool() ? editor->text()
            : QString::fromStdString(std::string_view(field) == "hotkey_key_tracking_toggle" && client_ && !client_->supportsKeyTrackingToggle()
                && !status->contains(field) ? std::string("none") : status->at(field).get<std::string>());
    }
    hotkeys = normalizeHotkeySet(hotkeys);
    for (std::size_t index = 0; index < hotkeyOptions.size(); ++index) values[hotkeyOptions[index].field] = hotkeys[index].toStdString();
    values["hotkey_voice_enabled"] = status->value("hotkey_voice_enabled", false);
    values["key_tracking_enabled"] = status->value("key_tracking_enabled", false) && hotkeys[trackingTriggerIndex] != QStringLiteral("none");
    return QByteArray::fromStdString(SettingsStore::validateValues(values.dump()));
}

void MainWindow::updatePollingBudget() {
    auto interval = isMinimized() ? std::chrono::milliseconds(5000) : std::chrono::milliseconds(1000);
    if (benchmark_ && benchmark_->protectedSession()) interval = std::chrono::seconds(10);
    const auto snapshot = state_->snapshot();
    if (snapshot && snapshot->contains("tracking_trace_recording") && snapshot->at("tracking_trace_recording").is_boolean()
            && snapshot->at("tracking_trace_recording").get<bool>()) interval = std::chrono::seconds(10);
    if (poll_timer_->intervalAsDuration() != interval) poll_timer_->setInterval(interval);
    state_->setFreshnessBudget(interval * 3);
    const auto *tabs = findChild<QTabWidget *>(QStringLiteral("pageTabs"));
    const auto parameterInterval = interval == std::chrono::seconds(10) ? interval : std::chrono::seconds(2);
    if (parameter_timer_->intervalAsDuration() != parameterInterval) parameter_timer_->setInterval(parameterInterval);
    if (automatic_polling_ && client_ && client_->isConnected() && !isMinimized()
            && tabs && tabs->currentWidget()
            && (tabs->currentWidget()->objectName() == QStringLiteral("trackingPage")
                || tabs->currentWidget()->objectName() == QStringLiteral("otherFeaturesPage"))) {
        if (!parameter_timer_->isActive()) parameter_timer_->start();
    }
    else parameter_timer_->stop();
}
void MainWindow::changeEvent(QEvent *event) {
    QMainWindow::changeEvent(event);
    if (event->type() == QEvent::WindowStateChange) updatePollingBudget();
    if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange) {
        applyTypography(*this);
        updateSummary();
    }
}
void MainWindow::refreshTheme() {
    try {
        applyTheme(*qApp, systemHighContrast());
        applyTypography(*this);
    } catch (const std::exception &) {
        presentError(QStringLiteral("GUI_THEME_UNAVAILABLE"), QStringLiteral("ui-theme"));
    }
}
bool MainWindow::nativeEvent(const QByteArray &eventType, void *message, qintptr *result) {
    const auto *native = static_cast<MSG *>(message);
    if (native && (native->message == WM_SETTINGCHANGE || native->message == WM_THEMECHANGED)) {
        QTimer::singleShot(0, this, &MainWindow::refreshTheme);
    }
    return QMainWindow::nativeEvent(eventType, message, result);
}
void MainWindow::pollRuntime() {
    if (close_requested_ || !automatic_polling_ || !client_ || !context_ || attaching_ || controller_->isBusy()) return;
    updatePollingBudget();
    if (client_->isConnected()) { client_->refreshStatus(); return; }
    try {
        const auto directory = QString::fromStdWString(context_->state_root.native());
        const auto file = context_->state_root / "instance.json";
        if (runtime::fs::exists(context_->state_root) && !instance_watcher_->directories().contains(directory))
            instance_watcher_->addPath(directory);
        if (!runtime::fs::exists(file)) {
            state_->setConnection(RuntimeStateModel::Connection::Disconnected);
            if (!automatic_start_attempted_ && profiles_ && profiles_->isLoaded() && !profiles_->isBusy()
                    && profiles_->state() != ProfileCoordinator::State::RecoveryRequired) {
                automatic_start_attempted_ = true; controller_->start();
            }
            return;
        }
        const auto identity = runtime::detail::objectFromFile(file);
        if (identity.at("instance_id") != context_->instance_id || identity.at("namespace_id") != context_->namespace_id
                || identity.at("schema") != "aime.v2.instance.v1") throw std::runtime_error("STATE_INSTANCE_IDENTITY");
        if (identity.at("stage") == "initializing" || identity.at("stage") == "self-test") {
            state_->setConnection(RuntimeStateModel::Connection::Connecting, QString::fromStdString(identity.at("stage").get<std::string>()));
            return;
        }
        if (identity.at("stage") != "ready") {
            state_->setConnection(state_->snapshot() ? RuntimeStateModel::Connection::ConnectionLost : RuntimeStateModel::Connection::Disconnected,
                                  QString::fromStdString(identity.at("stage").get<std::string>()));
            return;
        }
        state_->beginConnecting(QString::fromStdString(context_->instance_id));
        attaching_ = true;
        if (!client_->attach(*context_)) attaching_ = false;
    } catch (const std::exception &) { state_->setConnection(RuntimeStateModel::Connection::Failed, QStringLiteral("STATE_INSTANCE_FILE_INVALID")); }
}
void MainWindow::renderLogs() {
    if (!logs_) return;
    QStringList issues;
    if (!log_error_.isEmpty()) issues.append(log_error_);
    if (logs_->stateText().startsWith(tr("读取失败"))) issues.append(tr("日志文件读取失败"));
    const auto health = log_writer_ ? log_writer_->health() : runtime::LogHealth{};
    if (log_writer_) {
        if (health.overrun) issues.append(tr("GUI日志曾发生丢弃"));
        if (health.errors) issues.append(tr("GUI日志写入异常"));
        if (!health.last_error.empty()) issues.append(QString::fromStdString(health.last_error));
    }
    const auto status = state_->snapshot();
    if (state_->isFresh() && status && status->contains("runtime_log_overrun_count")
            && status->at("runtime_log_overrun_count").is_number_unsigned()
            && status->contains("runtime_log_error_count") && status->at("runtime_log_error_count").is_number_unsigned()) {
        if (status->at("runtime_log_overrun_count").get<std::uint64_t>()) issues.append(tr("Core日志曾发生丢弃"));
        if (status->at("runtime_log_error_count").get<std::uint64_t>()) issues.append(tr("Core日志写入异常"));
        for (const auto *key : {"runtime_log_last_error"}) {
            if (status->contains(key) && status->at(key).is_string()) {
                const auto value = QString::fromStdString(status->at(key).get<std::string>()).left(1024);
                if (!value.isEmpty()) issues.append(value);
            }
        }
    }
    const auto text = issues.join(QStringLiteral("；"));
    if (text != log_health_message_) {
        const bool recovering = text.isEmpty() && !log_health_message_.isEmpty();
        log_health_message_ = text;
        if (text.isEmpty() && !recovering) return;
        LogEntry entry;
        entry.time = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
        entry.level = recovering ? QStringLiteral("info") : QStringLiteral("warning"); entry.module = QStringLiteral("diagnostic");
        entry.producer = QStringLiteral("desktop"); entry.instance = context_ ? QString::fromStdString(context_->instance_id) : QString{};
        entry.message = recovering ? tr("LOG_SERVICE_RECOVERED · 当前日志读写异常已解除")
            : tr("LOG_SERVICE_DEGRADED · 日志读写异常；%1").arg(text);
        entry.message = ErrorPresenter::redact(entry.message);
        log_model_->appendBatch({entry});
    }
}
void MainWindow::renderRuntime() {
    renderLogs();
    const auto update = [this](const QString &name, const QString &text) {
        auto *label = findChild<QLabel *>(name);
        if (!label) throw std::runtime_error("WINDOW_STATE_LABEL");
        setStatusText(label, text);
        if (label->accessibleDescription() != label->text()) label->setAccessibleDescription(label->text());
        if (name == QStringLiteral("connectionState")) {
            const auto accessible = tr("实例连接状态：%1").arg(text);
            if (label->accessibleName() != accessible) label->setAccessibleName(accessible);
        }
    };
    update(QStringLiteral("connectionState"), state_->connectionText());
    update(QStringLiteral("coreState"), state_->coreText());
    const auto connection = state_->connection();
    const bool connecting = connection == RuntimeStateModel::Connection::Connecting;
    const bool connected = connection == RuntimeStateModel::Connection::Connected;
    statusProperties(findChild<QLabel *>(QStringLiteral("connectionState")), connection == RuntimeStateModel::Connection::Failed
        ? QStringLiteral("error") : connected ? QStringLiteral("success") : connection == RuntimeStateModel::Connection::Disconnected
        ? QString{} : QStringLiteral("warning"), connecting);
    const auto snapshot = state_->snapshot();
    const bool running = state_->isFresh() && snapshot && snapshot->at("running").get<bool>() && !snapshot->at("paused").get<bool>();
    statusProperties(findChild<QLabel *>(QStringLiteral("coreState")), running ? QStringLiteral("success") : QString{});
    const auto primaryAction = !state_->isFresh() || !snapshot ? QStringLiteral("connectCoreButton")
        : snapshot->at("paused").get<bool>() ? QStringLiteral("resumeCoreButton") : QStringLiteral("pauseCoreButton");
    for (const auto *name : {"connectCoreButton", "startCoreButton", "stopCoreButton", "pauseCoreButton", "resumeCoreButton"}) {
        auto *button = findChild<QPushButton *>(QString::fromLatin1(name));
        const bool primary = button->objectName() == primaryAction;
        if (button->property("primaryAction").toBool() != primary) {
            button->setProperty("primaryAction", primary);
            button->style()->unpolish(button); button->style()->polish(button);
        }
    }
    findChild<QProgressBar *>(QStringLiteral("connectingProgress"))->setVisible(connecting);
    if (connecting || connected) findChild<QLabel *>(QStringLiteral("instanceErrorBanner"))->hide();
    QStringList runIssues;
    bool runError = false;
    if (state_->isFresh() && snapshot) {
        if (!snapshot->contains("capture_config_valid") || !snapshot->at("capture_config_valid").is_boolean())
            runIssues.push_back(tr("捕获状态尚未确认；等待 Core 返回有效状态。"));
        else if (!snapshot->at("capture_config_valid").get<bool>())
            runIssues.push_back(tr("捕获配置无效；请核对目标窗口和捕获输出。"));
        const auto textField = [&snapshot](const char *key) {
            return snapshot->contains(key) && snapshot->at(key).is_string()
                ? QString::fromStdString(snapshot->at(key).get<std::string>()) : QString{};
        };
        const auto requested = textField("capture_requested_mode"), effective = textField("capture_effective_mode");
        const auto fallback = textField("capture_fallback_reason");
        if ((!requested.isEmpty() && !effective.isEmpty() && requested != effective)
                || (!fallback.isEmpty() && fallback != QStringLiteral("none")))
            runIssues.push_back(tr("捕获已回退；原因见运行环境与状态详情。"));
        const auto error = textField("last_error");
        if (!error.isEmpty()) { runError = true; runIssues.push_back(tr("Core 报告错误：%1；请查看诊断。").arg(error.left(512))); }
    }
    const auto issueText = runIssues.join(QLatin1Char('\n'));
    update(QStringLiteral("runIssueSummary"), issueText);
    auto *runIssue = findChild<QLabel *>(QStringLiteral("runIssueSummary"));
    runIssue->setVisible(!issueText.isEmpty());
    statusProperties(runIssue, runError ? QStringLiteral("error") : issueText.isEmpty() ? QString{} : QStringLiteral("warning"));
    const auto source = state_->sourceText();
    for (int index = 0; index < 8; ++index) update(QStringLiteral("statusDetail%1").arg(index), index == 0
        ? state_->connectionText() + tr(" · ") + state_->coreText() : state_->groupText(index));
    update(QStringLiteral("statusDataSource"), source);
    bool typographyChanged = false;
    for (int index = 0; index < 4; ++index) {
        auto *value = statusCards_.at(index)->findChild<QLabel *>(QStringLiteral("metricValue"));
        if (!value) throw std::runtime_error("WINDOW_STATE_CARD");
        const auto text = state_->cardValue(index);
        if (value->text() != text) value->setText(text);
        value->setToolTip(text + QLatin1Char('\n') + source);
        value->setAccessibleDescription(value->toolTip());
        const bool unavailable = !state_->isFresh() || text.contains(tr("未获取"));
        if (value->property("metricUnavailable").toBool() != unavailable) {
            value->setProperty("metricUnavailable", unavailable);
            typographyChanged = true;
        }
    }
    if (typographyChanged) applyTypography(*cards_);
    const auto compact = tr("性能 %1 · 延迟 %2 · GPU/Runtime %3 · 捕获/跟踪 %4")
        .arg(state_->cardValue(0), state_->cardValue(1), state_->cardValue(2), state_->cardValue(3));
    if (compactSummary_->text() != compact) compactSummary_->setText(compact);
    updatePollingBudget();
    renderControls();
}

bool MainWindow::eventFilter(QObject *watched, QEvent *event) {
    if (event->type() == QEvent::Resize) {
        for (const auto *name : {"runPage", "previewPage", "otherFeaturesPage", "hotkeysPage", "trackingContentScroll", "parameterTable"}) {
            auto *page = findChild<QAbstractScrollArea *>(QString::fromLatin1(name));
            if (page && watched == page->viewport()) {
                QTimer::singleShot(0, this, &MainWindow::updateSummary);
                break;
            }
        }
    }
    return QMainWindow::eventFilter(watched, event);
}
void MainWindow::resizeEvent(QResizeEvent *event) {
    QMainWindow::resizeEvent(event);
    updateSummary();
}

void MainWindow::setDataLocation(const QString &path) {
    statusBar()->setAccessibleDescription(tr("数据位置：%1").arg(path));
}

void MainWindow::showEvent(QShowEvent *event) {
    QMainWindow::showEvent(event);
    if (!initialPlacement_)
        return;
    initialPlacement_ = false;
    const auto available = screen()->availableGeometry();
    const auto frameExtra = frameGeometry().size() - size();
    const QSize limit((std::max)(1, available.width() - frameExtra.width()),
                      (std::max)(1, available.height() - frameExtra.height()));
    resize(size().boundedTo(limit));
    const auto frameSize = frameGeometry().size();
    move(available.topLeft() + QPoint((std::max)(0, available.width() - frameSize.width()) / 2,
                                     (std::max)(0, available.height() - frameSize.height()) / 2));
}

void MainWindow::updateSummary() {
    if (!cards_ || !compactSummary_)
        return;
    auto *runPage = findChild<QScrollArea *>(QStringLiteral("runPage"));
    const auto runMargins = runPage->widget()->layout()->contentsMargins();
    const auto *runControls = findChild<QWidget *>(QStringLiteral("runControls"));
    const auto controlMargins = runControls->layout()->contentsMargins();
    const int availableRunWidth = runPage->viewport()->width() - runMargins.left() - runMargins.right()
        - controlMargins.left() - controlMargins.right() - runControls->contentsMargins().left()
        - runControls->contentsMargins().right();
    for (const auto &[name, buttons] : {
            std::pair{QStringLiteral("runPrimaryActionsLayout"), QStringList{QStringLiteral("connectCoreButton"),
                QStringLiteral("startCoreButton"), QStringLiteral("stopCoreButton"), QStringLiteral("pauseCoreButton"), QStringLiteral("resumeCoreButton")}},
            std::pair{QStringLiteral("runSecondaryActionsLayout"), QStringList{QStringLiteral("restartCoreButton"),
                QStringLiteral("refreshStatusButton"), QStringLiteral("restoreDefaultsButton"), QStringLiteral("closeBackgroundButton")}}}) {
        auto *grid = findChild<QGridLayout *>(name);
        int actionColumns = 1;
        for (const int candidate : {static_cast<int>(buttons.size()), 2, 1}) {
            QList<int> widths(candidate, 0);
            for (int index = 0; index < buttons.size(); ++index)
                widths[index % candidate] = (std::max)(widths[index % candidate], findChild<QPushButton *>(buttons.at(index))->sizeHint().width());
            int required = (candidate - 1) * grid->horizontalSpacing();
            for (const int width : widths) required += width;
            if (required <= availableRunWidth) { actionColumns = candidate; break; }
        }
        for (int index = 0; index < buttons.size(); ++index) {
            auto *button = findChild<QPushButton *>(buttons.at(index));
            grid->removeWidget(button); grid->addWidget(button, index / actionColumns, index % actionColumns);
        }
        for (int column = 0; column <= buttons.size(); ++column)
            grid->setColumnStretch(column, column == actionColumns ? 1 : 0);
    }
    for (const auto *name : {"targetEditor", "gameSensitivityEditor", "trackingStrengthEditor"}) {
        auto *editor = findChild<QWidget *>(QString::fromLatin1(name));
        editor->setMaximumWidth(editor->fontMetrics().horizontalAdvance(QStringLiteral("-1.2345678901234567e+308")) + 32);
    }
    const int columns = runPage->viewport()->width() < 960 ? 2 : 4;
    if (columns != columns_) {
        for (auto *card : statusCards_)
            cardLayout_->removeWidget(card);
        for (int index = 0; index < static_cast<int>(statusCards_.size()); ++index)
            cardLayout_->addWidget(statusCards_[index], index / columns, index % columns);
        for (int column = 0; column < 4; ++column)
            cardLayout_->setColumnStretch(column, column < columns ? 1 : 0);
        columns_ = columns;
        cards_->setProperty("columns", columns);
    }
    const bool compact = height() < 600;
    auto *summary = findChild<QScrollArea *>(QStringLiteral("summaryArea"));
    auto *operation = findChild<QLabel *>(QStringLiteral("operationState"));
    operation->setVisible(!operation->text().isEmpty());
    auto *header = findChild<QGridLayout *>(QStringLiteral("summaryHeaderLayout"));
    const QStringList headerNames = {QStringLiteral("windowTitleLabel"), QStringLiteral("connectionState")};
    int headerWidth = header->horizontalSpacing();
    for (const auto &name : headerNames) headerWidth += findChild<QLabel *>(name)->sizeHint().width();
    const bool wrapHeader = headerWidth > width() - 24;
    if (!header->property("wrapped").isValid() || header->property("wrapped").toBool() != wrapHeader) {
        for (int index = 0; index < headerNames.size(); ++index) {
            auto *label = findChild<QLabel *>(headerNames[index]);
            header->removeWidget(label); header->addWidget(label, wrapHeader ? index / 2 : 0, wrapHeader ? index % 2 : index);
        }
        header->setColumnStretch(1, 1);
        header->setProperty("wrapped", wrapHeader);
    }
    auto *summaryLayout = summary->widget()->layout();
    const auto wanted = (std::max)(summaryLayout->sizeHint().height(), summaryLayout->hasHeightForWidth()
        ? summaryLayout->heightForWidth(summary->viewport()->width()) : 0) + 4;
    summary->setFixedHeight((std::min)(wanted, (std::max)(fontMetrics().height() * 3, height() / 3)));
    auto *layout = centralWidget()->layout();
    layout->setContentsMargins(12, compact ? 8 : 12, 12, compact ? 8 : 12);
    layout->setSpacing(compact ? 8 : 12);
    cards_->setVisible(!compact);
    compactSummary_->setVisible(compact);
    auto *navigation = findChild<QListWidget *>(QStringLiteral("pageNavigation"));
    navigation->setFixedWidth((std::max)(136, navigation->fontMetrics().horizontalAdvance(tr("实时预览")) + 32));
    for (int row = 0; row < navigation->count(); ++row)
        navigation->item(row)->setSizeHint(QSize(0, (std::max)(36, navigation->fontMetrics().height() + 12)));
    for (const auto *name : {"runPage", "previewPage", "otherFeaturesPage", "hotkeysPage", "diagnosticsPage"}) {
        auto *page = findChild<QScrollArea *>(QString::fromLatin1(name));
        const bool small = compact || page->viewport()->height() < page->fontMetrics().height() * 16;
        findChild<QLabel *>(page->objectName() + QStringLiteral("Title"))->setVisible(!small);
        page->widget()->layout()->setContentsMargins(small ? 8 : 12, small ? 8 : 12, small ? 8 : 12, small ? 8 : 12);
        page->widget()->layout()->setSpacing(small ? 8 : 10);
    }
    auto *previewGrid = findChild<QGridLayout *>(QStringLiteral("previewOptionsLayout"));
    int optionWidth = 0;
    for (const auto &option : previewOptions)
        if (std::string_view(option.field) != "preview_enabled")
            optionWidth = (std::max)(optionWidth, findChild<QCheckBox *>(QString::fromLatin1(option.field))->sizeHint().width());
    auto *previewPage = findChild<QScrollArea *>(QStringLiteral("previewPage"));
    const int previewColumns = previewPage->viewport()->width() - 48 >= optionWidth * 2 + previewGrid->horizontalSpacing() ? 2 : 1;
    if (previewGrid->property("columns").toInt() != previewColumns) {
        int index = 0;
        for (const auto &option : previewOptions) {
            if (std::string_view(option.field) == "preview_enabled") continue;
            auto *check = findChild<QCheckBox *>(QString::fromLatin1(option.field));
            previewGrid->removeWidget(check); previewGrid->addWidget(check, index / previewColumns, index % previewColumns); ++index;
        }
        previewGrid->setProperty("columns", previewColumns);
    }
    for (const auto &option : hotkeyOptions) {
        auto *editor = findChild<HotkeyEditor *>(QString::fromLatin1(option.field) + QStringLiteral("Editor"));
        editor->setMaximumWidth(editor->fontMetrics().horizontalAdvance(QStringLiteral("Ctrl+Shift+NumPadEnter")) + 32);
    }
    const auto reflow = [this](const char *layoutName, const QStringList &names, int maximumColumns, int availableWidth) {
        auto *grid = findChild<QGridLayout *>(QString::fromLatin1(layoutName));
        int columns = 1;
        for (int candidate = maximumColumns; candidate > 1; --candidate) {
            QList<int> widths(candidate, 0);
            for (int index = 0; index < names.size(); ++index)
                widths[index % candidate] = (std::max)(widths[index % candidate],
                    findChild<QWidget *>(names[index])->sizeHint().width());
            int required = (candidate - 1) * grid->horizontalSpacing();
            for (int width : widths) required += width;
            if (required <= availableWidth) { columns = candidate; break; }
        }
        if (grid->property("columns").toInt() != columns) {
            for (int index = 0; index < names.size(); ++index) {
                auto *widget = findChild<QWidget *>(names[index]);
                grid->removeWidget(widget); grid->addWidget(widget, index / columns, index % columns);
            }
            for (int column = 0; column < maximumColumns; ++column)
                grid->setColumnStretch(column, column < columns ? 1 : 0);
            grid->setProperty("columns", columns);
        }
        return columns;
    };
    auto *otherPage = findChild<QScrollArea *>(QStringLiteral("otherFeaturesPage"));
    const int moduleColumns = reflow("otherFeatureModulesLayout",
        {QStringLiteral("headBodyGroup"), QStringLiteral("keyTrackingGroup"), QStringLiteral("hotkeyVoiceGroup")},
        3, otherPage->viewport()->width() - 32);
    auto *modules = findChild<QGridLayout *>(QStringLiteral("otherFeatureModulesLayout"));
    auto *axes = findChild<QWidget *>(QStringLiteral("axisControlsGroup"));
    modules->removeWidget(axes); modules->addWidget(axes, (3 + moduleColumns - 1) / moduleColumns, 0, 1, moduleColumns);
    const int axisColumns = reflow("axisControlsLayout", {QStringLiteral("axisXControls"), QStringLiteral("axisYControls")},
        2, otherPage->viewport()->width() - 64);
    auto *axisGrid = findChild<QGridLayout *>(QStringLiteral("axisControlsLayout"));
    for (int column = 0; column <= 2; ++column)
        axisGrid->setColumnStretch(column, column == axisColumns ? 1 : 0);
    QStringList bindingRows;
    for (auto index : hotkeyDisplayOrder)
        bindingRows.push_back(QString::fromLatin1(hotkeyOptions[index].field) + QStringLiteral("Row"));
    const int bindingColumns = reflow("hotkeyBindingsLayout", bindingRows, 2,
        findChild<QScrollArea *>(QStringLiteral("hotkeysPage"))->viewport()->width() - 64);
    auto *bindingGrid = findChild<QGridLayout *>(QStringLiteral("hotkeyBindingsLayout"));
    for (int column = 0; column <= 2; ++column)
        bindingGrid->setColumnStretch(column, column == bindingColumns ? 1 : 0);
    QWidget *previous = nullptr;
    for (auto index : hotkeyDisplayOrder)
        for (const auto *suffix : {"Editor", "RecordButton", "ClearButton"}) {
            auto *widget = findChild<QWidget *>(QString::fromLatin1(hotkeyOptions[index].field) + QString::fromLatin1(suffix));
            if (previous) QWidget::setTabOrder(previous, widget);
            previous = widget;
        }
    QWidget::setTabOrder(previous, findChild<QWidget *>(QStringLiteral("applyHotkeysButton")));
    reflow("diagnosticActionsLayout",
        {QStringLiteral("logProducerFilter"), QStringLiteral("copyLogButton"), QStringLiteral("copyErrorCodeButton"),
            QStringLiteral("errorDetailsButton"), QStringLiteral("exportDiagnosticsButton"), QStringLiteral("exportSelectedDiagnosticsButton")},
        6, findChild<QScrollArea *>(QStringLiteral("diagnosticsPage"))->viewport()->width() - 32);
    auto *benchmarkPage = findChild<QScrollArea *>(QStringLiteral("benchmarkPage"));
    const bool compactBenchmark = compact || benchmarkPage->viewport()->height() < benchmarkPage->fontMetrics().height() * 16;
    findChild<QLabel *>(QStringLiteral("benchmarkPageTitle"))->setVisible(!compactBenchmark);
    benchmarkPage->widget()->layout()->setContentsMargins(compactBenchmark ? 8 : 16, compactBenchmark ? 8 : 16,
        compactBenchmark ? 8 : 16, compactBenchmark ? 8 : 16);
    benchmarkPage->widget()->layout()->setSpacing(compactBenchmark ? 8 : 16);
    auto *tracking = findChild<QScrollArea *>(QStringLiteral("trackingPage"));
    const bool compactTracking = compact || tracking->viewport()->height() < tracking->fontMetrics().height() * 16;
    findChild<QLabel *>(QStringLiteral("trackingPageTitle"))->setVisible(!compactTracking);
    auto *trackingLayout = tracking->widget()->layout();
    trackingLayout->setContentsMargins(compactTracking ? 8 : 16, compactTracking ? 8 : 16,
        compactTracking ? 8 : 16, compactTracking ? 8 : 16);
    trackingLayout->setSpacing(compactTracking ? 8 : 16);
    auto *filesButton = findChild<QPushButton *>(QStringLiteral("trackingFilesButton"));
    filesButton->setVisible(compactTracking);
    findChild<QWidget *>(QStringLiteral("trackingFiles"))->setVisible(!compactTracking || filesButton->isChecked());
    findChild<QScrollArea *>(QStringLiteral("trackingContentScroll"))->widget()->layout()->setSpacing(compactTracking ? 4 : 12);
    auto *table = findChild<QTableView *>(QStringLiteral("parameterTable"));
    table->setMinimumHeight(table->verticalHeader()->defaultSectionSize() * 4
        + table->horizontalHeader()->height() + table->horizontalScrollBar()->sizeHint().height() + table->frameWidth() * 2);
    const int tableWidth = table->viewport()->width();
    if (tableWidth > 0 && table->property("layoutWidth").toInt() != tableWidth) {
        const bool narrowTable = tableWidth < 720;
        if (narrowTable || !table->property("narrowTable").isValid()
                || table->property("narrowTable").toBool() != narrowTable) {
            const int nameWidth = narrowTable ? tableWidth * 32 / 100 : 360;
            const int valueWidth = narrowTable ? (tableWidth - nameWidth) / 2 : 180;
            table->setColumnWidth(ParameterTableModel::NameColumn, nameWidth);
            table->setColumnWidth(ParameterTableModel::CurrentColumn, valueWidth);
            table->setColumnWidth(ParameterTableModel::DraftColumn, valueWidth);
        }
        table->setProperty("narrowTable", narrowTable);
        table->setProperty("layoutWidth", tableWidth);
    }
    auto *fileActions = findChild<QBoxLayout *>(QStringLiteral("trackingFileActionsLayout"));
    int requiredWidth = fileActions->spacing() * 2;
    for (const auto *name : {"importTrackingProfileButton", "exportSavedProfileButton", "restoreTrackingDefaultsButton"})
        requiredWidth += findChild<QPushButton *>(QString::fromLatin1(name))->sizeHint().width();
    const auto margins = trackingLayout->contentsMargins();
    auto *primary = findChild<QGridLayout *>(QStringLiteral("trackingPrimaryActionsLayout"));
    primary->setVerticalSpacing(compactTracking ? 4 : 8);
    const auto primaryNames = {"applyParameterDraftButton", "retrySettingsButton", "restoreSavedSettingsButton", "cancelDraftButton"};
    int primaryWidth = primary->horizontalSpacing() * 3;
    for (const auto *name : primaryNames) primaryWidth += findChild<QPushButton *>(QString::fromLatin1(name))->sizeHint().width();
    const int primaryColumns = tracking->viewport()->width() - margins.left() - margins.right() < primaryWidth ? 2 : 4;
    int primaryIndex = 0;
    for (const auto *name : primaryNames) {
        auto *button = findChild<QPushButton *>(QString::fromLatin1(name));
        primary->removeWidget(button); primary->addWidget(button, primaryIndex / primaryColumns, primaryIndex % primaryColumns);
        ++primaryIndex;
    }
    for (int column = 0; column < 5; ++column) primary->setColumnStretch(column, column == primaryColumns ? 1 : 0);
    const auto direction = tracking->viewport()->width() - margins.left() - margins.right() < requiredWidth
        ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight;
    if (fileActions->direction() != direction) fileActions->setDirection(direction);
}
}
