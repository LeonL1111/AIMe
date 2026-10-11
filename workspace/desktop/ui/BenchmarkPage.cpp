/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "BenchmarkPage.hpp"
#include "Theme.hpp"
#include "BenchmarkResultsView.hpp"
#include "JsonSupport.hpp"
#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QFormLayout>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QUrl>
#include <QVBoxLayout>
#include <QGridLayout>
#include <QScrollArea>
#include <QTabWidget>
#include <QEvent>
#include <QTimer>
#include <algorithm>

namespace aime::desktop {
namespace { using runtime::detail::Json; }
BenchmarkPage::BenchmarkPage(QWidget *parent) : QWidget(parent) {
    setObjectName(QStringLiteral("benchmarkWorkflow"));
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Ignored);
    auto *layout = new QVBoxLayout(this); layout->setContentsMargins(0, 0, 0, 0);
    views_ = new QTabWidget(this); views_->setObjectName(QStringLiteral("benchmarkViews"));
    views_->setAccessibleName(tr("性能测试与报告"));
    views_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Ignored); layout->addWidget(views_);
    auto *test = new QWidget(views_); test->setObjectName(QStringLiteral("benchmarkTestView"));
    auto *testLayout = new QVBoxLayout(test); testLayout->setContentsMargins(0, 0, 0, 0);
    auto *bodyScroll = new QScrollArea(test); bodyScroll->setObjectName(QStringLiteral("benchmarkTestScroll"));
    bodyScroll->setFrameShape(QFrame::NoFrame); bodyScroll->setWidgetResizable(true);
    bodyScroll->setFocusPolicy(Qt::NoFocus); bodyScroll->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Ignored);
    auto *body = new QWidget(bodyScroll); auto *bodyLayout = new QVBoxLayout(body);
    bodyLayout->setContentsMargins(0, 0, 0, 0); bodyLayout->setSizeConstraint(QLayout::SetMinAndMaxSize);
    bodyScroll->setWidget(body);
    auto *configuration = new QGroupBox(tr("测试配置"), body);
    configuration->setObjectName(QStringLiteral("benchmarkConfiguration"));
    auto *column = new QVBoxLayout(configuration);
    auto *hint = new QLabel(tr("测试前确认 Core 正在运行、灵敏度与跟踪强度均为 1.000，且 Profile 已确认保存。暖机 10 秒，采集 1–30 分钟。"), configuration);
    hint->setWordWrap(true); column->addWidget(hint);
    auto *form = new QFormLayout; form->setRowWrapPolicy(QFormLayout::WrapLongRows);
    const std::pair<const char *, const char *> fields[] = {{"scenario", "场景"}, {"target", "目标"}, {"duration_minutes", "时长（分钟）"},
        {"map_name", "地图（可留空）"}, {"weapon", "武器（可留空）"}, {"distance_m", "距离（米，可留空）"},
        {"game_fps_cap", "游戏帧率上限"}, {"resolution", "游戏分辨率"}, {"msaa", "MSAA"}, {"fsr_profile", "FSR"}};
    for (const auto &[key, title] : fields) {
        const auto name = QString::fromLatin1(key);
        QWidget *editor;
        if (name == QStringLiteral("target") || name == QStringLiteral("msaa") || name == QStringLiteral("fsr_profile")) {
            auto *choice = new QComboBox(configuration);
            if (name == QStringLiteral("target")) {
                choice->addItem(tr("CT 头部"), QStringLiteral("CT Head"));
                choice->addItem(tr("T 头部"), QStringLiteral("T Head"));
            }
            else if (name == QStringLiteral("msaa")) choice->addItems({tr("关闭"), QStringLiteral("2x"), QStringLiteral("4x"), QStringLiteral("8x")});
            else choice->addItems({tr("关闭"), tr("超高质量"), tr("质量"), tr("平衡"), tr("性能")});
            connect(choice, &QComboBox::currentIndexChanged, this, [this] { if (!loading_) { dirty_ = true; render(); } });
            editor = choice;
        } else {
            auto *text = new QLineEdit(configuration); text->setMaxLength(4096);
            connect(text, &QLineEdit::textEdited, this, [this] { dirty_ = true; render(); }); editor = text;
        }
        editor->setObjectName(QStringLiteral("benchmark_") + name); editor->setAccessibleName(QString::fromUtf8(title));
        editors_.emplace(key, editor); form->addRow(QString::fromUtf8(title), editor);
    }
    column->addLayout(form);
    auto *actions = new QGridLayout; actions->setObjectName(QStringLiteral("benchmarkPrimaryActionsLayout"));
    actions->setHorizontalSpacing(8); actions->setVerticalSpacing(4);
    start_ = new QPushButton(tr("开始测试"), test); start_->setObjectName(QStringLiteral("startBenchmarkButton"));
    stop_ = new QPushButton(tr("停止测试"), test); stop_->setObjectName(QStringLiteral("stopBenchmarkButton"));
    save_ = new QPushButton(tr("保存配置草稿"), test); save_->setObjectName(QStringLiteral("saveBenchmarkDraftButton"));
    actions->addWidget(start_, 0, 0); actions->addWidget(stop_, 1, 0); actions->addWidget(save_, 2, 0);
    testLayout->addLayout(actions);
    readiness_ = new QLabel(test); readiness_->setWordWrap(true);
    readiness_->setObjectName(QStringLiteral("benchmarkStartReadiness"));
    readiness_->setTextFormat(Qt::PlainText); testLayout->addWidget(readiness_);
    message_ = new QLabel(test); message_->setWordWrap(true); message_->setObjectName(QStringLiteral("benchmarkMessage")); testLayout->addWidget(message_);
    testLayout->addWidget(bodyScroll, 1);
    views_->addTab(test, tr("测试"));
    auto *session = new QGroupBox(tr("会话与结果"), body); auto *sessionLayout = new QVBoxLayout(session);
    session->setObjectName(QStringLiteral("benchmarkSession"));
    state_ = new QLabel(session); state_->setWordWrap(true); state_->setTextInteractionFlags(Qt::TextSelectableByMouse); state_->setObjectName(QStringLiteral("benchmarkState"));
    protection_ = new QLabel(session); protection_->setWordWrap(true); protection_->setObjectName(QStringLiteral("benchmarkProtection"));
    details_ = new QLabel(session); details_->setWordWrap(true); details_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    details_->setObjectName(QStringLiteral("benchmarkSessionIdentity"));
    for (auto *label : {hint, message_, state_, protection_, details_}) label->setTextFormat(Qt::PlainText);
    progress_ = new QProgressBar(session); progress_->setRange(0, 1000); progress_->setAccessibleName(tr("Benchmark 进度"));
    sessionLayout->addWidget(state_); sessionLayout->addWidget(protection_); sessionLayout->addWidget(progress_); sessionLayout->addWidget(details_);
    auto *outputs = new QHBoxLayout; report_ = new QPushButton(tr("查看报告"), session); directory_ = new QPushButton(tr("打开输出目录"), session);
    report_->setObjectName(QStringLiteral("benchmarkCurrentReportButton")); directory_->setObjectName(QStringLiteral("benchmarkOutputDirectoryButton"));
    outputs->addWidget(report_); outputs->addWidget(directory_); outputs->addStretch(); sessionLayout->addLayout(outputs); bodyLayout->addWidget(session);
    bodyLayout->addWidget(configuration); bodyLayout->addStretch();
    auto *reportScroll = new QScrollArea(views_); reportScroll->setObjectName(QStringLiteral("benchmarkReportScroll"));
    reportScroll->setFrameShape(QFrame::NoFrame); reportScroll->setWidgetResizable(true); reportScroll->setFocusPolicy(Qt::NoFocus);
    results_ = new BenchmarkResultsView(reportScroll); reportScroll->setWidget(results_);
    views_->addTab(reportScroll, tr("报告"));
    test->installEventFilter(this);
    start_->setProperty("requiresCore", true); stop_->setProperty("requiresCore", true);
    start_->setAccessibleDescription(tr("确认已保存 Profile、运行状态与采集能力后开始测试。"));
    stop_->setAccessibleDescription(tr("仅可停止当前已验证的面板会话；等待 worker 收尾。"));
    save_->setAccessibleDescription(tr("保存本地 Benchmark 草稿；配置事务或活动测试期间不可操作。"));
    report_->setAccessibleDescription(tr("当前会话结束并存在输出目录后，校验并显示报告。"));
    directory_->setAccessibleDescription(tr("存在当前会话输出目录时，使用系统文件管理器打开。"));
    for (auto *button : {start_, stop_, save_, report_, directory_}) {
        button->setMinimumHeight(36);
        button->setAccessibleName(button->text()); button->setToolTip(button->accessibleDescription());
    }
    connect(start_, &QPushButton::clicked, this, &BenchmarkPage::begin);
    connect(stop_, &QPushButton::clicked, this, [this] { if (coordinator_ && !coordinator_->stop()) setMessage(tr("停止请求不可用，请等待当前会话确认。")); });
    connect(save_, &QPushButton::clicked, this, [this] { (void)saveDraft(); });
    connect(report_, &QPushButton::clicked, this, [this] {
        if (coordinator_) {
            views_->setCurrentIndex(1);
            results_->loadPath(QDir(coordinator_->outputPath()).filePath(QStringLiteral("analysis_package.zip")));
        }
    });
    connect(directory_, &QPushButton::clicked, this, [this] {
        if (coordinator_ && !QDesktopServices::openUrl(QUrl::fromLocalFile(coordinator_->outputPath())))
            setMessage(tr("BENCH_OPEN_DIRECTORY：系统未能打开输出目录。"));
    });
    loading_ = true;
    const auto defaults = Json::parse(SettingsStore::defaultValues()).at("benchmark_draft");
    for (const auto &[key, editor] : editors_) {
        const auto value = QString::fromStdString(defaults.at(key).get<std::string>());
        if (auto *choice = qobject_cast<QComboBox *>(editor))
            choice->setCurrentIndex(key == "target" ? choice->findData(value) : choice->findText(value));
        else qobject_cast<QLineEdit *>(editor)->setText(value);
    }
    loading_ = false; render();
}
bool BenchmarkPage::eventFilter(QObject *watched, QEvent *event) {
    if (watched == views_->widget(0) && (event->type() == QEvent::Resize || event->type() == QEvent::FontChange))
        QTimer::singleShot(0, this, &BenchmarkPage::reflow);
    return QWidget::eventFilter(watched, event);
}
void BenchmarkPage::reflow() {
    for (const auto *name : {"benchmarkConfiguration", "benchmarkSession"}) {
        auto *box = findChild<QGroupBox *>(QString::fromLatin1(name));
        box->layout()->setContentsMargins(12, box->fontMetrics().height() + 8, 12, 12);
    }
    auto *test = views_->widget(0);
    auto *actions = test->findChild<QGridLayout *>(QStringLiteral("benchmarkPrimaryActionsLayout"));
    const QList<QPushButton *> buttons{start_, stop_, save_};
    int columns = 1;
    for (const int candidate : {3, 2, 1}) {
        QList<int> widths(candidate, 0);
        for (int index = 0; index < buttons.size(); ++index)
            widths[index % candidate] = (std::max)(widths[index % candidate], buttons.at(index)->sizeHint().width());
        int required = (candidate - 1) * actions->horizontalSpacing();
        for (const auto width : widths) required += width;
        if (required <= test->width()) { columns = candidate; break; }
    }
    for (int index = 0; index < buttons.size(); ++index) {
        actions->removeWidget(buttons.at(index)); actions->addWidget(buttons.at(index), index / columns, index % columns);
    }
    for (int column = 0; column < 4; ++column) actions->setColumnStretch(column, column == columns ? 1 : 0);
    for (const auto &[key, editor] : editors_) {
        const auto sample = key == "scenario" || key == "map_name" || key == "weapon"
            ? QStringLiteral("MMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMM") : QStringLiteral("MMMMMMMMMMMMMMMMMMMM");
        editor->setMaximumWidth(editor->fontMetrics().horizontalAdvance(sample) + 32);
    }
}
QByteArray BenchmarkPage::draft() const {
    Json result = Json::object();
    for (const auto &[key, editor] : editors_)
        if (auto *choice = qobject_cast<QComboBox *>(editor))
            result[key] = (key == "target" ? choice->currentData().toString() : choice->currentText()).toStdString();
        else result[key] = qobject_cast<QLineEdit *>(editor)->text().toStdString();
    return QByteArray::fromStdString(result.dump());
}
bool BenchmarkPage::hasUnsavedDraft() const noexcept { return dirty_; }
void BenchmarkPage::loadDraft() {
    if (!profiles_ || !profiles_->isLoaded() || dirty_) return;
    const auto values = runtime::detail::objectFromJson(profiles_->preferences().toStdString()).at("benchmark_draft");
    loading_ = true;
    for (const auto &[key, editor] : editors_) {
        const auto value = QString::fromStdString(values.at(key).get<std::string>());
        if (auto *choice = qobject_cast<QComboBox *>(editor)) {
            const int index = key == "target" ? choice->findData(value) : choice->findText(value);
            if (index < 0) {
                if (key == "target" && (value == QStringLiteral("ct_head") || value == QStringLiteral("t_head")))
                    choice->addItem(value == QStringLiteral("ct_head") ? tr("CT 头部") : tr("T 头部"), value);
                else choice->addItem(value, key == "target" ? QVariant(value) : QVariant{});
                choice->setCurrentIndex(choice->count() - 1);
            }
            else choice->setCurrentIndex(index);
        } else qobject_cast<QLineEdit *>(editor)->setText(value);
    }
    loading_ = false;
}
void BenchmarkPage::bind(BenchmarkCoordinator &coordinator, ProfileCoordinator *profiles, ControlClient &client,
        std::function<QString()> startBlocker) {
    if (coordinator_) throw std::logic_error("BENCH_PAGE_BOUND");
    coordinator_ = &coordinator; profiles_ = profiles; client_ = &client; start_blocker_ = std::move(startBlocker);
    connect(&coordinator, &BenchmarkCoordinator::changed, this, &BenchmarkPage::render);
    connect(&coordinator, &BenchmarkCoordinator::reportReady, results_, [this](const QString &directory) {
        views_->setCurrentIndex(1);
        results_->loadPath(QDir(directory).filePath(QStringLiteral("analysis_package.zip")));
    });
    connect(&client, &ControlClient::statusReady, this, &BenchmarkPage::render);
    connect(&client, &ControlClient::parametersReady, this, &BenchmarkPage::render);
    if (profiles) connect(profiles, &ProfileCoordinator::changed, this, [this] {
        if (!pending_draft_.isEmpty() && !profiles_->isBusy()) {
            const auto expected = pending_draft_; pending_draft_.clear();
            const auto saved = runtime::detail::objectFromJson(profiles_->preferences().toStdString()).at("benchmark_draft");
            if (profiles_->state() == ProfileCoordinator::State::Idle && saved.dump() == expected.toStdString()) {
                dirty_ = false;
                if (!this->startBlocker().isEmpty() || !coordinator_->start(expected)) setMessage(tr("草稿已保存；测试未启动，请核对 Core 状态。"));
            } else setMessage(profiles_->stateText());
        } else if (dirty_ && !profiles_->isBusy() && profiles_->state() == ProfileCoordinator::State::Idle) {
            const auto saved = runtime::detail::objectFromJson(profiles_->preferences().toStdString()).at("benchmark_draft");
            if (saved.dump() == draft().toStdString()) dirty_ = false;
        }
        loadDraft(); render();
    });
    loadDraft(); render();
}
bool BenchmarkPage::saveDraft() {
    if (!profiles_ || !dirty_) return !dirty_;
    if (!profiles_->saveBenchmarkDraft(draft())) { setMessage(tr("草稿尚未保存，请先确认 Profile 已保存且配置事务已结束。")); return false; }
    setMessage(tr("正在保存配置草稿。")); render(); return true;
}
void BenchmarkPage::setMessage(const QString &text) {
    setStatusText(message_, text);
    statusProperties(message_, text.contains(QStringLiteral("配置无效")) || text.contains(QStringLiteral("BENCH_"))
        ? QStringLiteral("error") : QStringLiteral("warning"));
    message_->setVisible(!text.isEmpty());
}
void BenchmarkPage::begin() {
    if (!startBlocker().isEmpty()) return;
    try {
        const auto values = BenchmarkCoordinator::configuration(draft()).draft;
        setMessage({});
        if (dirty_) {
            pending_draft_ = values;
            if (!saveDraft()) pending_draft_.clear();
        } else if (!coordinator_->start(values)) setMessage(tr("测试未启动，请核对 Core 与已保存配置。"));
    } catch (const std::exception &) { setMessage(tr("配置无效：检查场景、时长 1–30、距离 0.1–500、帧率 30–1000、分辨率 640×480–7680×4320 和文本长度。")); }
    render();
}
QString BenchmarkPage::startBlocker() const {
    if (!coordinator_ || !client_ || !profiles_ || !start_blocker_) return tr("请先连接 Core 并加载配置。");
    if (coordinator_->protectedSession()) return coordinator_->preparing()
        ? tr("测试正在准备，请等待能力校验完成。") : tr("已有测试会话，请先等待结束或停止当前测试。");
    if (!client_->canWrite()) return tr("等待已验证的 Core 连接。");
    if (!pending_draft_.isEmpty() || profiles_->isBusy()) return tr("配置正在保存或应用，请等待确认。");
    const auto blocker = start_blocker_();
    if (!blocker.isEmpty()) return blocker;
    const auto sessionBlocker = coordinator_->startBlocker();
    if (!sessionBlocker.isEmpty()) return sessionBlocker;
    try {
        const auto status = runtime::detail::objectFromJson(client_->statusJson().toStdString());
        if (status.contains("running") && status.at("running") != true) return tr("Core 未运行，请先在运行页启动。");
        if (status.contains("paused") && status.at("paused") == true) return tr("Core 已暂停，请在运行页继续。");
        if (status.contains("tracking_trace_recording") && status.at("tracking_trace_recording") == true)
            return tr("已有轨迹正在录制，请先结束录制。");
        BenchmarkCoordinator::validateRuntime(client_->statusJson());
    } catch (const std::exception &error) {
        if (QString::fromUtf8(error.what()) == QStringLiteral("BENCH_RUNTIME_SCALE"))
            return tr("请在运行页将灵敏度与跟踪强度均确认保存为 1.000。");
        return tr("Core 尚未返回有效采集状态，请检查连接。");
    }
    try { (void)BenchmarkCoordinator::configuration(draft()); }
    catch (const std::exception &) { return tr("请填写有效测试配置：场景、时长 1–30 分钟、帧率和分辨率。"); }
    return {};
}
void BenchmarkPage::render() {
    reflow();
    const bool protectedSession = coordinator_ && coordinator_->protectedSession();
    const bool busy = !pending_draft_.isEmpty() || (profiles_ && profiles_->isBusy()) || (coordinator_ && coordinator_->preparing());
    for (const auto &[key, editor] : editors_) editor->setEnabled(!protectedSession && !busy);
    const auto blocker = startBlocker();
    start_->setEnabled(blocker.isEmpty());
    setStatusText(readiness_, blocker.isEmpty() ? tr("可开始测试；启动时复核状态、版本与能力。") : blocker);
    start_->setToolTip(readiness_->text()); start_->setAccessibleDescription(readiness_->text());
    stop_->setEnabled(coordinator_ && coordinator_->canStop());
    save_->setEnabled(profiles_ && dirty_ && !busy && !protectedSession);
    setStatusText(state_, coordinator_ ? coordinator_->stateText() : tr("等待运行环境"));
    bool lease = false;
    try { if (client_ && !client_->parametersJson().isEmpty()) lease = runtime::detail::objectFromJson(client_->parametersJson().toStdString()).at("locked").get<bool>(); }
    catch (const std::exception &) { lease = false; }
    const auto closeText = !protectedSession ? QString{} : coordinator_->panelOwnedSession()
        ? tr("退出时需选择结束测试或明确后台继续。")
        : tr("此测试不由面板结束；关闭面板后原会话继续管理。");
    setStatusText(protection_, protectedSession
        ? lease ? tr("Core 参数租约已确认。运行、基础设置、Profile 与热键受保护；停止测试由 worker 收尾。") + closeText
                : tr("会话操作保护已启用，等待 worker 的 Core 租约确认。") + closeText
        : tr("没有活动 Benchmark 保护。开始测试前会核对四族版本与 Core 采集能力。"));
    const auto output = coordinator_ ? coordinator_->outputPath() : QString{};
    const bool hasSession = coordinator_ && (protectedSession || coordinator_->preparing()
        || !coordinator_->sessionJson().isEmpty() || !output.isEmpty());
    auto *sessionGroup = qobject_cast<QGroupBox *>(state_->parentWidget());
    auto *bodyLayout = qobject_cast<QBoxLayout *>(sessionGroup->parentWidget()->layout());
    const int sessionIndex = hasSession ? 0 : 1;
    if (bodyLayout->indexOf(sessionGroup) != sessionIndex) bodyLayout->insertWidget(sessionIndex, sessionGroup);
    for (auto *widget : QList<QWidget *>{protection_, progress_, details_, report_, directory_})
        widget->setVisible(hasSession);
    report_->setEnabled(!output.isEmpty() && !protectedSession); directory_->setEnabled(!output.isEmpty());
    progress_->setRange(0, protectedSession ? 0 : 1000);
    progress_->setValue(0); details_->setText(output);
    if (coordinator_ && !coordinator_->sessionJson().isEmpty()) {
        try {
            const auto session = runtime::detail::objectFromJson(coordinator_->sessionJson().toStdString());
            const auto phase = QString::fromStdString(session.at("phase").get<std::string>());
            const bool measured = phase == QStringLiteral("warmup") || phase == QStringLiteral("recording")
                || !protectedSession;
            progress_->setRange(0, measured ? 1000 : 0);
            if (measured) progress_->setValue(static_cast<int>(session.at("progress").get<double>() * 1000));
            const auto &timing = session.at("timing");
            auto text = tr("session：%1\nCore 实例：%2 · Core PID：%3 · worker PID：%4\n阶段：%5 · 已用 %6 秒")
                .arg(QString::fromStdString(session.at("session_id").get<std::string>()),
                     QString::fromStdString(session.at("instance_id").get<std::string>()))
                .arg(session.at("core_pid").get<std::uint32_t>()).arg(session.at("pid").get<std::uint32_t>())
                .arg(phase).arg(timing.at("elapsed_sec").get<double>(), 0, 'f', 1);
            if (measured) text += tr(" · 剩余 %1 秒").arg(timing.at("remaining_sec").get<double>(), 0, 'f', 1);
            text += tr("\n更新时间：%1\n输出：%2").arg(QString::fromStdString(session.value("updated_at", std::string("未知"))), output);
            if (client_ && client_->isConnected() && !client_->identityJson().isEmpty()) {
                const auto identity = runtime::detail::objectFromJson(client_->identityJson().toStdString());
                if (identity.at("instance_id") == session.at("instance_id")) {
                    text += tr("\n当前连接 Core 版本：%1").arg(QString::fromStdString(identity.value("app_version", std::string("未知"))));
                    if (!client_->statusJson().isEmpty()) {
                        const auto status = runtime::detail::objectFromJson(client_->statusJson().toStdString());
                        text += tr("\n当前运行 Profile SHA：%1").arg(QString::fromStdString(status.value("tracking_profile_sha256", std::string("未知"))));
                    }
                }
            }
            details_->setText(text); details_->setAccessibleDescription(text);
        } catch (const std::exception &) { setMessage(tr("BENCH_SESSION_FIELDS：会话进度字段不完整。")); }
    }
    statusProperties(protection_, protectedSession ? QStringLiteral("warning") : QString{}, protectedSession);
    statusProperties(state_, protectedSession || busy ? QStringLiteral("warning") : QString{}, busy);
    statusProperties(message_, message_->text().contains(QStringLiteral("配置无效")) || message_->text().contains(QStringLiteral("BENCH_"))
        ? QStringLiteral("error") : QStringLiteral("warning"), busy, dirty_);
    message_->setVisible(!message_->text().isEmpty());
}
}
