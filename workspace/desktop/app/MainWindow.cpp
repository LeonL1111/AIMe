/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "MainWindow.hpp"
#include "../ui/Pages.hpp"
#include "../services/ControlClient.hpp"
#include "BuildInfo.hpp"
#include <QApplication>
#include <QFrame>
#include <QFileSystemWatcher>
#include <QGridLayout>
#include <QLabel>
#include <QPushButton>
#include <QResizeEvent>
#include <QScreen>
#include <QShortcut>
#include <QShowEvent>
#include <QStatusBar>
#include <QTabWidget>
#include <QVBoxLayout>
#include <QTimer>
#include <QEvent>
#include <algorithm>

namespace aime::desktop {
namespace {
QLabel *textLabel(const QString &text, QWidget *parent, const char *role = nullptr) {
    auto *label = new QLabel(text, parent);
    label->setWordWrap(true);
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
    auto font = metric->font();
    font.setPointSizeF(font.pointSizeF() * 20.0 / 12.0);
    font.setWeight(QFont::DemiBold);
    metric->setFont(font);
    layout->addWidget(metric);
    auto *source = textLabel(reason, card, "secondary");
    source->setObjectName(QStringLiteral("metricSource"));
    layout->addWidget(source);
    return card;
}
}

MainWindow::MainWindow(QWidget *parent) : QMainWindow(parent), state_(new RuntimeStateModel(this)),
    poll_timer_(new QTimer(this)), freshness_timer_(new QTimer(this)), instance_watcher_(new QFileSystemWatcher(this)) {
    setObjectName(QStringLiteral("mainWindow"));
    setWindowTitle(QStringLiteral("AIMe v2.0"));
    auto *root = new QWidget(this);
    root->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    auto *layout = new QVBoxLayout(root);
    layout->setSizeConstraint(QLayout::SetNoConstraint);
    layout->setContentsMargins(20, 16, 20, 16);
    layout->setSpacing(16);
    auto *header = new QGridLayout;
    auto *title = textLabel(QStringLiteral("AIMe v2.0"), root);
    auto titleFont = title->font();
    titleFont.setPointSizeF(titleFont.pointSizeF() * 1.25);
    titleFont.setWeight(QFont::DemiBold);
    title->setFont(titleFont);
    header->addWidget(title, 0, 0, 1, 3);
    auto *connection = textLabel(tr("未连接 · Disconnected"), root);
    connection->setObjectName(QStringLiteral("connectionState"));
    connection->setAccessibleName(tr("实例连接状态：未连接"));
    auto *core = textLabel(tr("Core 状态未知"), root, "secondary");
    core->setObjectName(QStringLiteral("coreState"));
    auto *saved = textLabel(tr("尚未加载设置"), root, "secondary");
    saved->setObjectName(QStringLiteral("saveState"));
    header->addWidget(connection, 1, 0);
    header->addWidget(core, 1, 1);
    header->addWidget(saved, 1, 2);
    for (int column = 0; column < 3; ++column)
        header->setColumnStretch(column, 1);
    layout->addLayout(header);
    auto *actions = new QHBoxLayout;
    for (const auto &name : {tr("连接"), tr("启动"), tr("停止"), tr("暂停"), tr("继续")})
        actions->addWidget(unavailableAction(name, root));
    actions->addStretch();
    layout->addLayout(actions);
    layout->addWidget(textLabel(tr("Core 控制尚不可用，运行操作已禁用。"), root, "secondary"));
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
    layout->addWidget(cards_);
    compactSummary_ = textLabel(tr("性能 —  ·  延迟 —  ·  GPU / Runtime 未知  ·  捕获 / 跟踪 未知"), root, "secondary");
    compactSummary_->setObjectName(QStringLiteral("compactSummary"));
    layout->addWidget(compactSummary_);
    auto *tabs = new QTabWidget(root);
    tabs->setObjectName(QStringLiteral("pageTabs"));
    tabs->setAccessibleName(tr("控制面板页面"));
    tabs->setAccessibleDescription(tr("Ctrl+1 至 Ctrl+5 切换页面；方向键选择页面。"));
    tabs->setUsesScrollButtons(true);
    tabs->addTab(createRunPage(tabs), tr("运行与状态"));
    tabs->addTab(createPreviewPage(tabs), tr("实时预览"));
    tabs->addTab(createTrackingPage(tabs), tr("跟踪诊断"));
    tabs->addTab(createBenchmarkPage(tabs), QStringLiteral("Benchmark"));
    tabs->addTab(createHotkeysLogPage(tabs), tr("热键与日志"));
    layout->addWidget(tabs, 1);
    for (int index = 0; index < tabs->count(); ++index) {
        auto *shortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+%1").arg(index + 1)), this);
        connect(shortcut, &QShortcut::activated, tabs, [tabs, index] { tabs->setCurrentIndex(index); });
    }
    setCentralWidget(root);
    statusBar()->setSizeGripEnabled(true);
    instanceLocation_ = textLabel(tr("实例：未连接"), this);
    statusBar()->addWidget(instanceLocation_, 1);
    dataLocation_ = textLabel(tr("数据位置：尚未加载"), this, "secondary");
    statusBar()->addWidget(dataLocation_, 1);
    statusBar()->addPermanentWidget(textLabel(QString::fromLatin1(aime::build::version().data()), this));
    auto *diagnostics = unavailableAction(tr("诊断"), this);
    statusBar()->addPermanentWidget(diagnostics);
    const auto available = screen()->availableGeometry();
    const QSize initial((std::min)(1120, available.width()), (std::min)(860, available.height()));
    resize(initial);
    move(available.center() - QPoint(width() / 2, height() / 2));
    updateSummary();
    poll_timer_->setInterval(std::chrono::seconds(1));
    freshness_timer_->setInterval(std::chrono::seconds(1));
    connect(poll_timer_, &QTimer::timeout, this, &MainWindow::pollRuntime);
    connect(freshness_timer_, &QTimer::timeout, state_, &RuntimeStateModel::refreshFreshness);
    connect(state_, &RuntimeStateModel::changed, this, &MainWindow::renderRuntime);
    connect(instance_watcher_, &QFileSystemWatcher::directoryChanged, this, [this] { pollRuntime(); });
    connect(instance_watcher_, &QFileSystemWatcher::fileChanged, this, [this] { pollRuntime(); });
}

RuntimeStateModel *MainWindow::runtimeState() noexcept { return state_; }
const RuntimeStateModel *MainWindow::runtimeState() const noexcept { return state_; }
std::chrono::milliseconds MainWindow::pollingInterval() const { return poll_timer_->intervalAsDuration(); }
void MainWindow::bindRuntime(ControlClient &client, const runtime::RuntimeContext &context, bool automaticPolling) {
    if (client_) throw std::runtime_error("WINDOW_RUNTIME_ALREADY_BOUND");
    client_ = &client; context_ = context; automatic_polling_ = automaticPolling;
    state_->beginConnecting(QString::fromStdString(context.instance_id));
    connect(&client, &ControlClient::identityReady, this, [this](const QByteArray &identity) {
        attaching_ = false; state_->acceptIdentity(identity);
    });
    connect(&client, &ControlClient::statusReady, this, [this](const QByteArray &status) { state_->acceptStatus(status); });
    connect(&client, &ControlClient::operationFailed, this, [this](const QString &code) {
        attaching_ = false;
        state_->setConnection(state_->snapshot() ? RuntimeStateModel::Connection::ConnectionLost : RuntimeStateModel::Connection::Failed, code);
    });
    connect(&client, &QObject::destroyed, this, [this] {
        poll_timer_->stop(); freshness_timer_->stop(); attaching_ = false;
        state_->setConnection(RuntimeStateModel::Connection::ConnectionLost, QStringLiteral("CONTROL_CLIENT_DESTROYED"));
    });
    freshness_timer_->start();
    if (automaticPolling) { poll_timer_->start(); QTimer::singleShot(0, this, &MainWindow::pollRuntime); }
}
void MainWindow::updatePollingBudget() {
    auto interval = isMinimized() ? std::chrono::milliseconds(5000) : std::chrono::milliseconds(1000);
    const auto snapshot = state_->snapshot();
    if (snapshot && snapshot->contains("tracking_trace_recording") && snapshot->at("tracking_trace_recording").is_boolean()
            && snapshot->at("tracking_trace_recording").get<bool>()) interval = std::chrono::seconds(10);
    if (poll_timer_->intervalAsDuration() != interval) poll_timer_->setInterval(interval);
    state_->setFreshnessBudget(interval * 3);
}
void MainWindow::changeEvent(QEvent *event) {
    QMainWindow::changeEvent(event);
    if (event->type() == QEvent::WindowStateChange) updatePollingBudget();
}
void MainWindow::pollRuntime() {
    if (!automatic_polling_ || !client_ || !context_ || attaching_) return;
    updatePollingBudget();
    if (client_->isConnected()) { client_->refreshStatus(); return; }
    try {
        const auto directory = QString::fromStdWString(context_->state_root.native());
        const auto file = context_->state_root / "instance.json";
        if (runtime::fs::exists(context_->state_root) && !instance_watcher_->directories().contains(directory))
            instance_watcher_->addPath(directory);
        if (!runtime::fs::exists(file)) { state_->setConnection(RuntimeStateModel::Connection::Disconnected); return; }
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
void MainWindow::renderRuntime() {
    const auto update = [this](const QString &name, const QString &text) {
        auto *label = findChild<QLabel *>(name);
        if (!label) throw std::runtime_error("WINDOW_STATE_LABEL");
        if (label->text() != text) {
            label->setText(text); label->setAccessibleDescription(text);
            if (name == QStringLiteral("connectionState")) label->setAccessibleName(tr("实例连接状态：%1").arg(text));
        }
    };
    update(QStringLiteral("connectionState"), state_->connectionText());
    update(QStringLiteral("coreState"), state_->coreText());
    update(QStringLiteral("runStateSummary"), state_->connectionText() + tr(" · ") + state_->coreText() + tr("。运行写操作尚未接入。"));
    const auto source = state_->sourceText();
    for (int index = 0; index < 8; ++index) update(QStringLiteral("statusDetail%1").arg(index), state_->groupText(index));
    update(QStringLiteral("statusDataSource"), source);
    for (int index = 0; index < 4; ++index) {
        auto *value = statusCards_.at(index)->findChild<QLabel *>(QStringLiteral("metricValue"));
        auto *origin = statusCards_.at(index)->findChild<QLabel *>(QStringLiteral("metricSource"));
        if (!value || !origin) throw std::runtime_error("WINDOW_STATE_CARD");
        const auto text = state_->cardValue(index);
        if (value->text() != text) value->setText(text);
        if (origin->text() != source) origin->setText(source);
    }
    const auto compact = tr("性能 %1 · 延迟 %2 · GPU/Runtime %3 · 捕获/跟踪 %4 · %5")
        .arg(state_->cardValue(0), state_->cardValue(1), state_->cardValue(2), state_->cardValue(3), source);
    if (compactSummary_->text() != compact) compactSummary_->setText(compact);
    if (instanceLocation_->text() != state_->instanceText()) instanceLocation_->setText(state_->instanceText());
    updatePollingBudget();
}

void MainWindow::resizeEvent(QResizeEvent *event) {
    QMainWindow::resizeEvent(event);
    updateSummary();
}

void MainWindow::setDataLocation(const QString &path) {
    dataLocation_->setText(tr("数据位置：%1").arg(path));
    dataLocation_->setToolTip(path);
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
    move(available.center() - QPoint(frameGeometry().width() / 2, frameGeometry().height() / 2));
}

void MainWindow::updateSummary() {
    if (!cards_ || !compactSummary_ || !dataLocation_)
        return;
    const int columns = width() < 950 ? 2 : 4;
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
    cards_->setVisible(!compact);
    compactSummary_->setVisible(compact);
    dataLocation_->setVisible(width() >= 950);
}
}
