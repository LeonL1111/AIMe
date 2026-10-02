/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "Pages.hpp"
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleValidator>
#include <QLocale>
#include <limits>
#include <QGroupBox>
#include <QFormLayout>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QPushButton>
#include <QScrollArea>
#include <QSplitter>
#include <QStandardItemModel>
#include <QTableView>
#include <QVBoxLayout>

namespace aime::desktop {
namespace {
QLabel *description(const QString &text, QWidget *parent) {
    auto *label = new QLabel(text, parent);
    label->setWordWrap(true);
    label->setProperty("role", "secondary");
    label->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    return label;
}

QScrollArea *page(const QString &name, QWidget *parent, QWidget *&content, QVBoxLayout *&layout) {
    auto *scroll = new QScrollArea(parent);
    scroll->setObjectName(name);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    content = new QWidget(scroll);
    layout = new QVBoxLayout(content);
    layout->setContentsMargins(16, 16, 16, 16);
    layout->setSpacing(24);
    scroll->setWidget(content);
    return scroll;
}

QGroupBox *group(const QString &title, QWidget *parent, QVBoxLayout *&layout) {
    auto *box = new QGroupBox(title, parent);
    layout = new QVBoxLayout(box);
    layout->setSpacing(12);
    layout->setContentsMargins(16, 24, 16, 16);
    return box;
}

void actions(QVBoxLayout *layout, QWidget *parent, const QStringList &names) {
    auto *row = new QHBoxLayout;
    row->setSpacing(8);
    for (const auto &name : names)
        row->addWidget(unavailableAction(name, parent));
    row->addStretch();
    layout->addLayout(row);
}

QTableView *readOnlyTable(QWidget *parent, const QStringList &columns) {
    auto *table = new QTableView(parent);
    auto *model = new QStandardItemModel(0, columns.size(), table);
    model->setHorizontalHeaderLabels(columns);
    table->setModel(model);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    table->horizontalHeader()->setStretchLastSection(true);
    table->verticalHeader()->setDefaultSectionSize(32);
    table->setMinimumHeight(180);
    return table;
}
}

QPushButton *unavailableAction(const QString &text, QWidget *parent) {
    auto *button = new QPushButton(text, parent);
    button->setAccessibleName(text);
    button->setAccessibleDescription(QObject::tr("Core 控制尚不可用，当前操作已禁用。"));
    button->setToolTip(button->accessibleDescription());
    button->setProperty("requiresCore", true);
    button->setMinimumHeight(36);
    button->setEnabled(false);
    return button;
}

QWidget *createRunPage(QWidget *parent) {
    QWidget *content;
    QVBoxLayout *layout;
    auto *scroll = page(QStringLiteral("runPage"), parent, content, layout);
    auto *runtimeSummary = description(QObject::tr("Core 未连接。运行状态与当前设置尚未确认，运行操作暂不可用。"), content);
    runtimeSummary->setObjectName(QStringLiteral("runStateSummary"));
    layout->addWidget(runtimeSummary);
    QVBoxLayout *controls;
    auto *controlBox = group(QObject::tr("运行控制"), content, controls);
    auto *controlRow = new QHBoxLayout;
    const auto addControl = [controlRow, controlBox](const QString &name, const QString &objectName) {
        auto *button = unavailableAction(name, controlBox);
        button->setObjectName(objectName);
        controlRow->addWidget(button);
        return button;
    };
    addControl(QObject::tr("重启"), QStringLiteral("restartCoreButton"));
    addControl(QObject::tr("刷新"), QStringLiteral("refreshStatusButton"));
    addControl(QObject::tr("恢复基础设置默认值"), QStringLiteral("restoreDefaultsButton"));
    controlRow->addStretch();
    controls->addLayout(controlRow);
    layout->addWidget(controlBox);
    QVBoxLayout *settings;
    auto *settingsBox = group(QObject::tr("基础设置"), content, settings);
    auto *form = new QFormLayout;
    auto *target = new QComboBox(settingsBox);
    target->setObjectName(QStringLiteral("targetEditor"));
    target->setAccessibleName(QObject::tr("目标"));
    target->addItems({QStringLiteral("ct"), QStringLiteral("ct_head"), QStringLiteral("t"), QStringLiteral("t_head")});
    target->setCurrentIndex(-1);
    target->setEnabled(false);
    target->setProperty("requiresCore", true);
    form->addRow(QObject::tr("目标"), target);
    const auto numeric = [settingsBox](const QString &name, const QString &label, double minimum, double maximum) {
        auto *editor = new QLineEdit(settingsBox);
        editor->setObjectName(name); editor->setAccessibleName(label);
        editor->setPlaceholderText(QObject::tr("尚未读取运行值"));
        editor->setAccessibleDescription(QObject::tr("输入后按 Enter 或离开字段提交，等待 Core 确认"));
        auto *validator = new QDoubleValidator(minimum, maximum, 323, editor);
        validator->setLocale(QLocale::c()); validator->setNotation(QDoubleValidator::ScientificNotation);
        editor->setValidator(validator); editor->setEnabled(false); editor->setProperty("requiresCore", true);
        return editor;
    };
    auto *sensitivity = numeric(QStringLiteral("gameSensitivityEditor"), QObject::tr("游戏灵敏度"),
                               0.001, static_cast<double>((std::numeric_limits<float>::max)()));
    form->addRow(QObject::tr("游戏灵敏度"), sensitivity);
    auto *strength = numeric(QStringLiteral("trackingStrengthEditor"), QObject::tr("跟踪强度"), 0.5, 1.5);
    form->addRow(QObject::tr("跟踪强度"), strength);
    settings->addLayout(form);
    settings->addWidget(description(QObject::tr("参数提交等待 Core 确认；未确认时保留 Pending，启动后的默认状态保持暂停。"), settingsBox));
    layout->addWidget(settingsBox);
    QVBoxLayout *state;
    auto *stateBox = group(QObject::tr("状态详情"), content, state);
    auto *details = new QFormLayout;
    details->setRowWrapPolicy(QFormLayout::WrapLongRows);
    details->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    const QStringList names = {QObject::tr("连接"), QObject::tr("运行环境"), QObject::tr("性能"), QObject::tr("跟踪"),
        QObject::tr("时延"), QObject::tr("采集"), QObject::tr("GPU 优化"), QObject::tr("错误")};
    for (int index = 0; index < names.size(); ++index) {
        auto *value = description(QObject::tr("尚无 Core 遥测"), stateBox);
        value->setObjectName(QStringLiteral("statusDetail%1").arg(index));
        value->setAccessibleName(names.at(index));
        value->setTextFormat(Qt::PlainText);
        details->addRow(names.at(index), value);
    }
    state->addLayout(details);
    auto *source = description(QObject::tr("尚无 Core 遥测"), stateBox);
    source->setObjectName(QStringLiteral("statusDataSource"));
    state->addWidget(source);
    layout->addWidget(stateBox);
    layout->addStretch();
    return scroll;
}

QWidget *createPreviewPage(QWidget *parent) {
    QWidget *content;
    QVBoxLayout *layout;
    auto *scroll = page(QStringLiteral("previewPage"), parent, content, layout);
    QVBoxLayout *options;
    auto *box = group(QObject::tr("原生实时预览"), content, options);
    options->addWidget(description(QObject::tr("预览由 Core 的独立窗口显示。Core 未连接，预览选项与捕获状态尚不可用。"), box));
    auto *enabled = new QCheckBox(QObject::tr("启用实时预览"), box);
    enabled->setTristate(true);
    enabled->setCheckState(Qt::PartiallyChecked);
    enabled->setAccessibleName(enabled->text());
    enabled->setAccessibleDescription(QObject::tr("Core 未连接，预览状态未知。"));
    enabled->setProperty("requiresCore", true);
    enabled->setEnabled(false);
    options->addWidget(enabled);
    actions(options, box, {QObject::tr("打开预览窗口"), QObject::tr("关闭预览窗口")});
    layout->addWidget(box);
    layout->addStretch();
    return scroll;
}

QWidget *createTrackingPage(QWidget *parent) {
    QWidget *content;
    QVBoxLayout *layout;
    auto *scroll = page(QStringLiteral("trackingPage"), parent, content, layout);
    layout->addWidget(description(QObject::tr("11 个模块 · 129 个参数。当前运行值和草稿尚未加载。"), content));
    auto *search = new QLineEdit(content);
    search->setPlaceholderText(QObject::tr("搜索参数名称"));
    search->setAccessibleName(QObject::tr("搜索参数名称"));
    search->setEnabled(false);
    layout->addWidget(search);
    auto *table = readOnlyTable(content, {QObject::tr("名称"), QObject::tr("当前运行值"),
        QObject::tr("草稿"), QObject::tr("单位或说明"), QObject::tr("状态")});
    table->setObjectName(QStringLiteral("parameterTable"));
    table->setAccessibleName(QObject::tr("跟踪参数"));
    layout->addWidget(table, 1);
    layout->addWidget(description(QObject::tr("参数尚未载入；应用、导入和重置操作暂不可用。"), content));
    actions(layout, content, {QObject::tr("应用"), QObject::tr("取消草稿"), QObject::tr("导入"),
        QObject::tr("导出"), QObject::tr("重置参数")});
    return scroll;
}

QWidget *createBenchmarkPage(QWidget *parent) {
    QWidget *content;
    QVBoxLayout *layout;
    auto *scroll = page(QStringLiteral("benchmarkPage"), parent, content, layout);
    QVBoxLayout *config;
    auto *configBox = group(QObject::tr("Benchmark 配置"), content, config);
    config->addWidget(description(QObject::tr("连接并确认 Core 与 Profile 后，可配置测试。"), configBox));
    actions(config, configBox, {QObject::tr("开始测试"), QObject::tr("停止测试")});
    layout->addWidget(configBox);
    QVBoxLayout *session;
    auto *sessionBox = group(QObject::tr("会话与结果"), content, session);
    session->addWidget(description(QObject::tr("尚无会话。Core 实例、Profile 身份、输出目录和结果版本尚不可用。"), sessionBox));
    actions(session, sessionBox, {QObject::tr("查看报告"), QObject::tr("打开输出目录")});
    layout->addWidget(sessionBox);
    layout->addStretch();
    return scroll;
}

QWidget *createHotkeysLogPage(QWidget *parent) {
    QWidget *content;
    QVBoxLayout *layout;
    auto *scroll = page(QStringLiteral("hotkeysLogPage"), parent, content, layout);
    auto *splitter = new QSplitter(Qt::Vertical, content);
    QVBoxLayout *hotkeys;
    auto *hotkeyBox = group(QObject::tr("热键"), splitter, hotkeys);
    hotkeys->addWidget(description(QObject::tr("热键设置尚未加载；录制与应用暂不可用。"), hotkeyBox));
    actions(hotkeys, hotkeyBox, {QObject::tr("录制热键"), QObject::tr("应用热键")});
    QVBoxLayout *logs;
    auto *logBox = group(QObject::tr("日志"), splitter, logs);
    logs->addWidget(description(QObject::tr("暂无日志来源。连接、运行与保存状态分别显示，不推定 Core 已停止。"), logBox));
    auto *list = new QListView(logBox);
    list->setObjectName(QStringLiteral("logView"));
    list->setAccessibleName(QObject::tr("运行日志"));
    list->setMinimumHeight(120);
    logs->addWidget(list);
    splitter->addWidget(hotkeyBox);
    splitter->addWidget(logBox);
    splitter->setStretchFactor(1, 1);
    layout->addWidget(splitter, 1);
    return scroll;
}
}
