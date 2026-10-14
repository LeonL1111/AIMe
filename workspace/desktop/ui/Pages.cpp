/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "Pages.hpp"
#include "Theme.hpp"
#include "BenchmarkResultsView.hpp"
#include "BenchmarkPage.hpp"
#include "HotkeyEditor.hpp"
#include "../services/HotkeyCodec.hpp"
#include "../services/PreviewOptions.hpp"
#include "../models/ParameterTableModel.hpp"
#include "ParameterValueDelegate.hpp"
#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QKeySequence>
#include <QSignalBlocker>
#include <algorithm>
#include <tuple>
#include <utility>
#include <stdexcept>
#include <QSortFilterProxyModel>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDoubleValidator>
#include <QDialog>
#include <QDialogButtonBox>
#include <QItemSelectionModel>
#include <QPlainTextEdit>
#include <QScreen>
#include <QLocale>
#include <limits>
#include <QGroupBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QPushButton>
#include <QScrollArea>
#include <QSlider>
#include <QSizePolicy>
#include <QSpinBox>
#include <QTableView>
#include <QVBoxLayout>

namespace aime::desktop {
namespace {
QLabel *description(const QString &text, QWidget *parent) {
    auto *label = new QLabel(text, parent);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    label->setProperty("role", "secondary");
    label->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    return label;
}

QScrollArea *page(const QString &name, const QString &title, const QString &subtitle,
                  QWidget *parent, QWidget *&content, QVBoxLayout *&layout) {
    auto *scroll = new QScrollArea(parent);
    scroll->setObjectName(name);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    content = new QWidget(scroll);
    layout = new QVBoxLayout(content);
    layout->setContentsMargins(12, 12, 12, 12);
    layout->setSpacing(10);
    auto *heading = description(title, content);
    heading->setObjectName(name + QStringLiteral("Title"));
    heading->setProperty("role", "pageTitle");
    auto font = heading->font(); font.setPointSizeF(font.pointSizeF() * 1.25); font.setWeight(QFont::DemiBold);
    heading->setFont(font);
    layout->addWidget(heading);
    auto *caption = description(subtitle, content);
    caption->setObjectName(name + QStringLiteral("Subtitle"));
    layout->addWidget(caption);
    scroll->setWidget(content);
    return scroll;
}

QGroupBox *group(const QString &title, QWidget *parent, QVBoxLayout *&layout) {
    auto *box = new QGroupBox(title, parent);
    layout = new QVBoxLayout(box);
    layout->setSpacing(8);
    layout->setContentsMargins(12, 20, 12, 12);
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
    auto *scroll = page(QStringLiteral("runPage"), QObject::tr("运行"), QObject::tr("目标与运行控制"), parent, content, layout);
    layout->setSizeConstraint(QLayout::SetMinAndMaxSize);
    auto *runtimeSummary = description(QObject::tr("Core 未连接。运行状态与当前设置尚未确认，运行操作暂不可用。"), content);
    runtimeSummary->setObjectName(QStringLiteral("runStateSummary"));
    layout->addWidget(runtimeSummary);
    auto *issue = description({}, content);
    issue->setObjectName(QStringLiteral("runIssueSummary"));
    issue->setAccessibleName(QObject::tr("运行问题与下一步"));
    issue->hide(); layout->addWidget(issue);
    QVBoxLayout *controls;
    auto *controlBox = group(QObject::tr("运行控制"), content, controls);
    controlBox->setObjectName(QStringLiteral("runControls"));
    auto *controlRow = new QGridLayout;
    controlRow->setObjectName(QStringLiteral("runSecondaryActionsLayout"));
    controlRow->setHorizontalSpacing(8); controlRow->setVerticalSpacing(8);
    const auto addControl = [controlRow, controlBox](const QString &name, const QString &objectName) {
        auto *button = unavailableAction(name, controlBox);
        button->setObjectName(objectName);
        controlRow->addWidget(button, controlRow->count(), 0);
        return button;
    };
    addControl(QObject::tr("重启"), QStringLiteral("restartCoreButton"));
    addControl(QObject::tr("刷新"), QStringLiteral("refreshStatusButton"));
    addControl(QObject::tr("恢复基础设置默认值"), QStringLiteral("restoreDefaultsButton"));
    addControl(QObject::tr("后台继续并关闭窗口"), QStringLiteral("closeBackgroundButton"));
    auto *maintenance = description(QObject::tr("维护与退出"), controlBox);
    maintenance->setObjectName(QStringLiteral("runMaintenanceLabel"));
    controls->addWidget(maintenance);
    controls->addLayout(controlRow);
    layout->addWidget(controlBox);
    QVBoxLayout *settings;
    auto *settingsBox = group(QObject::tr("基础设置"), content, settings);
    settingsBox->setObjectName(QStringLiteral("runBasicSettings"));
    auto *form = new QFormLayout;
    form->setRowWrapPolicy(QFormLayout::WrapLongRows);
    auto *target = new QComboBox(settingsBox);
    target->setObjectName(QStringLiteral("targetEditor"));
    target->setAccessibleName(QObject::tr("目标"));
    target->addItem(QObject::tr("CT 身体"), QStringLiteral("ct"));
    target->addItem(QObject::tr("CT 头部"), QStringLiteral("ct_head"));
    target->addItem(QObject::tr("T 身体"), QStringLiteral("t"));
    target->addItem(QObject::tr("T 头部"), QStringLiteral("t_head"));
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
    auto *showDetails = new QPushButton(QObject::tr("运行环境与状态详情"), content);
    showDetails->setObjectName(QStringLiteral("runDetailsButton"));
    showDetails->setCheckable(true); showDetails->setMinimumHeight(36);
    showDetails->setAccessibleName(showDetails->text());
    showDetails->setAccessibleDescription(QObject::tr("展开或收起后端、采集、性能与错误的原始状态及来源；无需连接 Core。"));
    layout->addWidget(showDetails, 0, Qt::AlignLeft);
    QVBoxLayout *state;
    auto *stateBox = group(QObject::tr("运行环境与状态详情"), content, state);
    stateBox->setObjectName(QStringLiteral("runDetails"));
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
    stateBox->hide();
    QObject::connect(showDetails, &QPushButton::toggled, stateBox, &QWidget::setVisible);
    layout->addWidget(stateBox);
    layout->addStretch();
    return scroll;
}

QWidget *createPreviewPage(QWidget *parent) {
    QWidget *content;
    QVBoxLayout *layout;
    auto *scroll = page(QStringLiteral("previewPage"), QObject::tr("实时预览"), QObject::tr("在独立原生窗口中查看检测与跟踪"), parent, content, layout);
    QVBoxLayout *options;
    auto *box = group(QObject::tr("原生实时预览"), content, options);
    auto *state = description(QObject::tr("Core 未连接，预览状态未知。"), box);
    state->setObjectName(QStringLiteral("previewState"));
    state->setToolTip(QObject::tr("预览在 Core 的独立窗口显示。开关和选项以 Core 确认为准；直接关闭原生窗口后可重新打开。"));
    options->addWidget(state);
    auto *buttons = new QHBoxLayout;
    for (const auto &[name, text] : {std::pair{"openPreviewButton", "打开预览窗口"}, std::pair{"closePreviewButton", "关闭预览窗口"}}) {
        auto *button = new QPushButton(QObject::tr(text), box);
        button->setObjectName(QString::fromLatin1(name)); button->setAccessibleName(button->text());
        button->setAccessibleDescription(QObject::tr("作用于当前已验证实例；输入操作、配置事务或 Benchmark 保护期间不可提交。Windows 切换需要单独确认。"));
        button->setAccessibleDescription(QObject::tr("Core 未连接，等待预览开关状态。"));
        button->setProperty("requiresCore", true); button->setEnabled(false); button->setMinimumHeight(36);
        buttons->addWidget(button);
    }
    buttons->addStretch();
    options->addLayout(buttons);
    layout->addWidget(box);
    QVBoxLayout *display;
    auto *displayBox = group(QObject::tr("显示选项"), content, display);
    auto *displayGrid = new QGridLayout;
    displayGrid->setObjectName(QStringLiteral("previewOptionsLayout"));
    displayGrid->setHorizontalSpacing(12); displayGrid->setVerticalSpacing(4);
    display->addLayout(displayGrid);
    for (const auto &option : previewOptions) {
        const bool enabled = std::string_view(option.field) == "preview_enabled";
        auto *check = new QCheckBox(QObject::tr(option.label), enabled ? box : displayBox);
        check->setObjectName(QString::fromLatin1(option.field));
        check->setTristate(true); check->setCheckState(Qt::PartiallyChecked);
        check->setAccessibleName(check->text());
        check->setAccessibleDescription(QObject::tr("Core 未连接，状态未知。"));
        check->setProperty("requiresCore", true); check->setEnabled(false); check->setMinimumHeight(32);
        if (enabled) options->addWidget(check);
        else displayGrid->addWidget(check, displayGrid->count(), 0);
    }
    layout->addWidget(displayBox);
    auto *protection = description(QObject::tr("辅助输出保护等待 Core 确认。"), content);
    protection->setObjectName(QStringLiteral("previewOutputProtection"));
    layout->addWidget(protection);
    auto *showDetails = new QPushButton(QObject::tr("捕获与帧详情"), content);
    showDetails->setObjectName(QStringLiteral("previewDetailsButton"));
    showDetails->setCheckable(true); showDetails->setMinimumHeight(36);
    showDetails->setAccessibleName(showDetails->text());
    showDetails->setAccessibleDescription(QObject::tr("展开或收起捕获状态、预览帧计数和数据来源；不修改 Core。"));
    layout->addWidget(showDetails, 0, Qt::AlignLeft);
    auto *details = new QWidget(content);
    details->setObjectName(QStringLiteral("previewDetails"));
    auto *detailLayout = new QVBoxLayout(details);
    detailLayout->setContentsMargins(0, 0, 0, 0); detailLayout->setSpacing(8);
    auto *capture = description(QObject::tr("捕获状态未知。"), details);
    capture->setObjectName(QStringLiteral("previewCaptureState")); detailLayout->addWidget(capture);
    auto *counters = description(QObject::tr("帧计数未知。"), details);
    counters->setObjectName(QStringLiteral("previewCounters")); detailLayout->addWidget(counters);
    details->hide(); layout->addWidget(details);
    QObject::connect(showDetails, &QPushButton::toggled, details, &QWidget::setVisible);
    layout->addStretch();
    return scroll;
}

QWidget *createTrackingPage(QWidget *parent, ParameterEditModel *model) {
    if (!model) throw std::invalid_argument("parameter edit model is required");
    QWidget *content;
    QVBoxLayout *layout;
    auto *scroll = page(QStringLiteral("trackingPage"), QObject::tr("跟踪参数"), QObject::tr("核对当前运行值，编辑并应用参数草稿"), parent, content, layout);
    auto *fixedContent = content;
    auto *fixedLayout = layout;
    scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto *bodyScroll = new QScrollArea(fixedContent);
    bodyScroll->setObjectName(QStringLiteral("trackingContentScroll"));
    bodyScroll->setFrameShape(QFrame::NoFrame); bodyScroll->setWidgetResizable(true);
    bodyScroll->setFocusPolicy(Qt::NoFocus);
    bodyScroll->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Ignored);
    content = new QWidget(bodyScroll);
    layout = new QVBoxLayout(content);
    layout->setContentsMargins(0, 0, 0, 0); layout->setSpacing(12);
    layout->setSizeConstraint(QLayout::SetMinAndMaxSize);
    bodyScroll->setWidget(content);
    fixedLayout->addWidget(bodyScroll, 1);
    auto *runtimeStatus = description(
        QObject::tr("当前运行值尚未从 Core 参数快照读取；草稿仅保存在本窗口会话中。"), content);
    runtimeStatus->setObjectName(QStringLiteral("parameterRuntimeStatus"));
    layout->addWidget(runtimeStatus);

    auto *filters = new QHBoxLayout;
    auto *search = new QLineEdit(content);
    search->setObjectName(QStringLiteral("parameterSearch"));
    search->setPlaceholderText(QObject::tr("搜索中文名称、说明或技术 ID"));
    search->setAccessibleName(QObject::tr("搜索跟踪参数"));
    search->setClearButtonEnabled(true);
    search->setMaxLength(256);
    filters->addWidget(search, 2);

    auto *moduleFilter = new QComboBox(content);
    moduleFilter->setObjectName(QStringLiteral("parameterModuleFilter"));
    moduleFilter->setAccessibleName(QObject::tr("按模块筛选参数"));
    moduleFilter->addItem(QObject::tr("全部模块"), QString{});
    filters->addWidget(moduleFilter, 1);
    layout->addLayout(filters);

    auto *table = new QTableView(content);
    table->setObjectName(QStringLiteral("parameterTable"));
    table->setTabKeyNavigation(false);
    table->setAccessibleName(QObject::tr("跟踪参数表"));
    table->setAccessibleDescription(QObject::tr("共%1个参数。方向键浏览，F2编辑，Tab离开表格。右键菜单可复制技术 ID；只读和派生值可选择并复制，草稿列按参数类型编辑。")
        .arg(model->definitions().size()));
    table->setContextMenuPolicy(Qt::ActionsContextMenu);
    table->setSelectionBehavior(QAbstractItemView::SelectItems);
    table->setSelectionMode(QAbstractItemView::ExtendedSelection);
    table->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed |
                           QAbstractItemView::AnyKeyPressed);
    table->setWordWrap(false);
    table->setAlternatingRowColors(true);
    table->verticalHeader()->setDefaultSectionSize((std::max)(32, table->fontMetrics().height() + 12));
    table->verticalHeader()->hide();
    table->setMinimumHeight(table->verticalHeader()->defaultSectionSize() * 4 + table->horizontalHeader()->sizeHint().height() + 24);
    table->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Ignored);
    auto *sourceModel = new ParameterTableModel(*model, table);
    for (const auto &module : model->modules()) {
        const auto id = QString::fromStdString(module.id);
        moduleFilter->addItem(sourceModel->moduleLabel(id), id);
    }
    auto *proxy = new ParameterFilterProxyModel(table);
    proxy->setSourceModel(sourceModel);
    table->setModel(proxy);
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    table->horizontalHeader()->setStretchLastSection(true);
    table->setColumnWidth(ParameterTableModel::NameColumn, 360);
    table->setColumnWidth(ParameterTableModel::CurrentColumn, 180);
    table->setColumnWidth(ParameterTableModel::DraftColumn, 180);
    table->setColumnWidth(ParameterTableModel::DetailsColumn, 150);
    table->setColumnWidth(ParameterTableModel::StateColumn, 140);
    table->verticalHeader()->setMinimumSectionSize(32);
    table->verticalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    table->setSortingEnabled(true);
    table->sortByColumn(-1, Qt::AscendingOrder);
    table->setItemDelegateForColumn(ParameterTableModel::DraftColumn,
                                    new ParameterValueDelegate(*model, table));
    layout->addWidget(table, 1);

    auto *draftStatus = description({}, content);
    draftStatus->setObjectName(QStringLiteral("parameterDraftStatus"));
    layout->addWidget(draftStatus);
    auto *actionRow = new QGridLayout;
    actionRow->setObjectName(QStringLiteral("trackingPrimaryActionsLayout"));
    actionRow->setHorizontalSpacing(8); actionRow->setVerticalSpacing(8);
    auto *apply = new QPushButton(QObject::tr("应用并保存"), fixedContent);
    apply->setObjectName(QStringLiteral("applyParameterDraftButton"));
    apply->setAccessibleName(apply->text());
    apply->setProperty("requiresCore", true);
    apply->setAccessibleDescription(QObject::tr("校验完整草稿，等待 Core 确认后保存。"));
    apply->setMinimumHeight(36); apply->setEnabled(false);
    auto *retry = new QPushButton(QObject::tr("重试保存"), fixedContent);
    retry->setObjectName(QStringLiteral("retrySettingsButton"));
    retry->setProperty("requiresCore", true);
    retry->setAccessibleDescription(QObject::tr("重新核对当前运行配置，仅重试保存。"));
    retry->setAccessibleName(retry->text()); retry->setEnabled(false); retry->setMinimumHeight(36);
    auto *restore = new QPushButton(QObject::tr("恢复已保存配置"), fixedContent);
    restore->setObjectName(QStringLiteral("restoreSavedSettingsButton"));
    restore->setProperty("requiresCore", true);
    restore->setAccessibleDescription(QObject::tr("将已保存的完整配置应用到当前 Core。"));
    restore->setAccessibleName(restore->text()); restore->setEnabled(false); restore->setMinimumHeight(36);
    auto *discard = new QPushButton(QObject::tr("取消草稿"), fixedContent);
    discard->setObjectName(QStringLiteral("cancelDraftButton"));
    discard->setAccessibleName(discard->text());
    discard->setAccessibleDescription(QObject::tr("丢弃本窗口中的参数草稿并恢复当前基线。"));
    discard->setMinimumHeight(36);
    discard->setEnabled(false);
    actionRow->addWidget(apply, 0, 0);
    actionRow->addWidget(retry, 0, 1);
    actionRow->addWidget(restore, 0, 2);
    actionRow->addWidget(discard, 0, 3);
    actionRow->setColumnStretch(4, 1);
    fixedLayout->insertLayout(2, actionRow);
    auto *adoptDefaults = new QPushButton(QObject::tr("明确采用默认配置"), content);
    adoptDefaults->setObjectName(QStringLiteral("adoptDefaultConfigurationButton"));
    adoptDefaults->setAccessibleName(adoptDefaults->text());
    adoptDefaults->setAccessibleDescription(QObject::tr("仅旧发行槽继承失败时可选。校验并应用默认跟踪和基础设置，保存到当前槽，Core保持暂停；旧槽及损坏的当前设置不被覆盖。"));
    adoptDefaults->setToolTip(adoptDefaults->accessibleDescription());
    adoptDefaults->setProperty("requiresCore", true);
    adoptDefaults->setMinimumHeight(36); adoptDefaults->setEnabled(false); adoptDefaults->setVisible(false);
    layout->addWidget(adoptDefaults, 0, Qt::AlignLeft);
    auto *filesButton = new QPushButton(QObject::tr("配置文件与维护"), content);
    filesButton->setObjectName(QStringLiteral("trackingFilesButton"));
    filesButton->setAccessibleName(filesButton->text());
    filesButton->setAccessibleDescription(QObject::tr("展开导入、导出、默认恢复与运行值刷新；不应用或保存草稿。"));
    filesButton->setProperty("requiresCore", false);
    filesButton->setCheckable(true); filesButton->setMinimumHeight(36);
    filters->addWidget(filesButton);
    auto *files = new QWidget(content);
    files->setObjectName(QStringLiteral("trackingFiles"));
    auto *filesLayout = new QVBoxLayout(files);
    filesLayout->setContentsMargins(0, 0, 0, 0); filesLayout->setSpacing(8);
    layout->addWidget(files);
    QObject::connect(filesButton, &QPushButton::toggled, files, &QWidget::setVisible);
    auto *trackingActions = new QHBoxLayout;
    trackingActions->setObjectName(QStringLiteral("trackingFileActionsLayout"));
    QPushButton *cancelImport = nullptr;
    for (const auto &[name, text, help] : {
            std::tuple{"importTrackingProfileButton", QObject::tr("导入跟踪配置"),
                QObject::tr("选择完整 Profile JSON 或安全分析 ZIP；校验后仅载入跟踪草稿，核对差异后再应用。离线可预览。")},
            std::tuple{"exportSavedProfileButton", QObject::tr("导出已保存"),
                QObject::tr("导出最后成功保存的完整跟踪 Profile，不将草稿或尚未保存的运行值当作已保存配置。")},
            std::tuple{"restoreTrackingDefaultsButton", QObject::tr("恢复跟踪默认"),
                QObject::tr("将跟踪参数清单默认值载入草稿；不改变基础设置、热键或性能测试草稿，应用后才影响 Core。")},
            std::tuple{"cancelTrackingImportButton", QObject::tr("取消导入"),
                QObject::tr("取消正在校验的文件；等待读取结束，保留已有草稿和原文件。")}}) {
        auto *button = new QPushButton(text, files);
        button->setObjectName(QString::fromLatin1(name));
        button->setAccessibleName(text); button->setAccessibleDescription(help); button->setToolTip(help);
        button->setMinimumHeight(36); button->setEnabled(false);
        if (std::string_view(name) == "cancelTrackingImportButton") { button->setParent(content); button->hide(); cancelImport = button; }
        else trackingActions->addWidget(button, 0, Qt::AlignLeft);
    }
    trackingActions->addStretch();
    filesLayout->addLayout(trackingActions);
    auto *fileStatus = description({}, content);
    fileStatus->setObjectName(QStringLiteral("trackingFileStatus"));
    fileStatus->setAccessibleName(QObject::tr("跟踪配置文件操作结果"));
    fileStatus->hide();
    auto *fileFeedback = new QHBoxLayout;
    fileFeedback->addWidget(fileStatus, 1); fileFeedback->addWidget(cancelImport);
    layout->addLayout(fileFeedback);
    auto *otherActions = new QHBoxLayout;
    auto *importV1 = new QPushButton(QObject::tr("导入完整设置"), files);
    importV1->setObjectName(QStringLiteral("importV1SettingsButton"));
    importV1->setAccessibleName(importV1->text());
    importV1->setAccessibleDescription(QObject::tr("选择 settings.json 和它引用的唯一 Profile；核对完整设置，等待 Core 确认后保存到当前数据槽。仅导入跟踪配置时使用跟踪配置导入。"));
    importV1->setProperty("requiresCore", true);
    importV1->setMinimumHeight(36); importV1->setEnabled(false);
    otherActions->addWidget(importV1);
    auto *refresh = new QPushButton(QObject::tr("刷新运行值"), files);
    refresh->setObjectName(QStringLiteral("refreshParametersButton"));
    refresh->setAccessibleName(refresh->text());
    refresh->setAccessibleDescription(QObject::tr("读取 Core 参数快照，保留当前草稿。"));
    refresh->setProperty("requiresCore", true);
    refresh->setEnabled(model->runtimeConnected());
    otherActions->addWidget(refresh);
    otherActions->addStretch();
    filesLayout->addLayout(otherActions);

    QObject::connect(search, &QLineEdit::textChanged, proxy, &ParameterFilterProxyModel::setSearchText);
    QObject::connect(moduleFilter, qOverload<int>(&QComboBox::currentIndexChanged), proxy,
                     [moduleFilter, proxy](const int index) {
        proxy->setModuleId(moduleFilter->itemData(index).toString());
    });
    QObject::connect(discard, &QPushButton::clicked, model, &ParameterEditModel::discardDraft);
    QObject::connect(refresh, &QPushButton::clicked, model, &ParameterEditModel::refreshRequested);
    const auto renderSummary = [model, proxy, draftStatus, discard, runtimeStatus, refresh] {
        const auto validation = model->validateDraft();
        const bool constraintsInvalid = std::any_of(validation.errors.cbegin(), validation.errors.cend(),
            [](const auto &error) { return error.code == TrackingConfigErrorCode::ConstraintViolation; });
        const auto revision = model->currentRevision();
        const auto baseRevision = model->baseRevision();
        const auto baseText = baseRevision ? QString::number(static_cast<qulonglong>(*baseRevision)) : QObject::tr("未知");
        const auto revisionText = revision ? QString::number(static_cast<qulonglong>(*revision)) : QObject::tr("未知");
        QString status = QObject::tr("草稿 %1 项 · 显示 %2 / %3 项 · 基线版本 %4 · 当前版本 %5")
            .arg(model->dirtyCount()).arg(proxy->rowCount()).arg(model->definitions().size()).arg(baseText, revisionText);
        if (model->hasDraft() && model->dirtyCount() == 0) status += QObject::tr(" · 完整跟踪草稿待应用或取消");
        if (model->hasConflicts()) status += QObject::tr(" · Core 已更新，请先取消或核对草稿");
        if (constraintsInvalid) status += QObject::tr(" · 部分跨参数约束待调整");
        setStatusText(draftStatus, status);
        statusProperties(draftStatus, model->hasConflicts() || constraintsInvalid ? QStringLiteral("error")
            : model->hasDraft() ? QStringLiteral("warning") : QString{}, false, model->hasDraft());
        discard->setEnabled(model->hasDraft());
        refresh->setEnabled(model->runtimeConnected());
        if (model->hasRuntimeSnapshot()) {
            runtimeStatus->setText(model->runtimeConnected()
                ? QObject::tr("当前运行值已载入 · 刷新保留草稿。")
                : QObject::tr("连接已中断 · 运行值为历史快照。"));
            runtimeStatus->setToolTip(QObject::tr("Core 实例：%1").arg(model->currentInstanceId()));
        } else {
            runtimeStatus->setText(QObject::tr("当前运行值尚未从 Core 参数快照读取；草稿仅保存在本窗口会话中。"));
            runtimeStatus->setToolTip(QString{});
        }
    };
    QObject::connect(model, &ParameterEditModel::changed, content, renderSummary);
    auto *errorLabel = description({}, content);
    errorLabel->setObjectName(QStringLiteral("parameterEditError"));
    errorLabel->setTextFormat(Qt::PlainText);
    errorLabel->hide();
    layout->addWidget(errorLabel);
    QObject::connect(model, &ParameterEditModel::editRejected, errorLabel,
        [errorLabel](const QString &name, const QString &reason) {
            setStatusText(errorLabel, name.isEmpty() ? reason : name + QStringLiteral("：") + reason);
            errorLabel->show();
            statusProperties(errorLabel, QStringLiteral("error"));
        });
    QObject::connect(sourceModel, &ParameterTableModel::editRejected, errorLabel,
        [errorLabel](const QString &name, const QString &reason) {
            setStatusText(errorLabel, name + QStringLiteral("：") + reason); errorLabel->show(); statusProperties(errorLabel, QStringLiteral("error"));
        });
    QObject::connect(model, &ParameterEditModel::editAccepted, errorLabel, [errorLabel] {
        errorLabel->clear(); errorLabel->hide(); statusProperties(errorLabel, QString{});
    });
    QObject::connect(proxy, &QAbstractItemModel::rowsInserted, content, renderSummary);
    QObject::connect(proxy, &QAbstractItemModel::rowsRemoved, content, renderSummary);
    QObject::connect(proxy, &QAbstractItemModel::modelReset, content, renderSummary);
    renderSummary();

    auto *copy = new QAction(table);
    copy->setText(QObject::tr("复制精确值或选中文字"));
    copy->setObjectName(QStringLiteral("copyParameterCellsAction"));
    copy->setShortcut(QKeySequence::Copy);
    copy->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    copy->setStatusTip(copy->text());
    table->addAction(copy);
    auto *copyId = new QAction(QObject::tr("复制参数技术 ID"), table);
    copyId->setObjectName(QStringLiteral("copyParameterIdAction"));
    table->addAction(copyId);
    auto *details = new QAction(QObject::tr("查看参数详情"), table);
    details->setObjectName(QStringLiteral("parameterDetailsAction"));
    details->setShortcut(QKeySequence(Qt::Key_F1));
    details->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    details->setEnabled(false);
    table->addAction(details);
    auto *detailsButton = new QPushButton(QObject::tr("详情 F1"), content);
    detailsButton->setObjectName(QStringLiteral("parameterDetailsButton"));
    detailsButton->setAccessibleName(QObject::tr("查看选中参数详情"));
    detailsButton->setAccessibleDescription(QObject::tr("查看选中参数的精确值、单位、约束与状态；不修改草稿。"));
    detailsButton->setToolTip(detailsButton->accessibleDescription());
    detailsButton->setProperty("requiresCore", false);
    detailsButton->setEnabled(false); filters->addWidget(detailsButton, 0, Qt::AlignLeft);
    QObject::connect(detailsButton, &QPushButton::clicked, details, &QAction::trigger);
    QObject::connect(details, &QAction::changed, detailsButton, [details, detailsButton] {
        detailsButton->setEnabled(details->isEnabled());
    });
    table->setAccessibleDescription(table->accessibleDescription()
        + QObject::tr(" 选中参数后按 F1 或使用右键菜单查看精确值和完整说明。"));
    QObject::connect(table->selectionModel(), &QItemSelectionModel::currentChanged, details,
        [details](const QModelIndex &current) { details->setEnabled(current.isValid()); });
    QObject::connect(details, &QAction::triggered, table, [table, runtimeStatus] {
        const auto current = table->currentIndex();
        if (!current.isValid()) return;
        auto *dialog = table->findChild<QDialog *>(QStringLiteral("parameterDetailsDialog"));
        if (!dialog) {
            dialog = new QDialog(table);
            dialog->setObjectName(QStringLiteral("parameterDetailsDialog"));
            dialog->setWindowTitle(QObject::tr("参数详情"));
            auto *detailLayout = new QVBoxLayout(dialog);
            auto *text = new QPlainTextEdit(dialog);
            text->setObjectName(QStringLiteral("parameterDetailsText"));
            text->setReadOnly(true);
            text->setAccessibleName(QObject::tr("参数精确值与完整说明"));
            text->setAccessibleDescription(QObject::tr("只读打开时快照，可选择和复制；按 Tab 到关闭，或按 Esc 关闭。"));
            detailLayout->addWidget(text);
            auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, dialog);
            auto *close = buttons->button(QDialogButtonBox::Close);
            close->setText(QObject::tr("关闭"));
            close->setAccessibleName(close->text());
            close->setAccessibleDescription(QObject::tr("关闭参数详情，保留表格和草稿。"));
            QObject::connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
            detailLayout->addWidget(buttons);
            const auto available = table->screen()->availableGeometry().size();
            dialog->resize((std::min)(560, available.width() * 4 / 5),
                           (std::min)(420, available.height() * 4 / 5));
        }
        auto *text = dialog->findChild<QPlainTextEdit *>(QStringLiteral("parameterDetailsText"));
        text->setPlainText(QObject::tr("打开时快照；修改或刷新后请重新打开详情。\n%1\n状态：%2\n\n%3")
            .arg(runtimeStatus->text() + QLatin1Char('\n') + runtimeStatus->toolTip(),
                 current.siblingAtColumn(ParameterTableModel::StateColumn).data().toString(),
                 current.data(Qt::ToolTipRole).toString()));
        dialog->show(); dialog->raise(); dialog->activateWindow(); text->setFocus();
    });
    QObject::connect(copyId, &QAction::triggered, table, [table] {
        const auto current = table->currentIndex();
        if (current.isValid())
            QApplication::clipboard()->setText(current.data(ParameterTableModel::ParameterNameRole).toString());
    });
    QObject::connect(copy, &QAction::triggered, table, [table] {
        auto selected = table->selectionModel()->selectedIndexes();
        if (selected.isEmpty()) return;
        std::sort(selected.begin(), selected.end(), [](const QModelIndex &left, const QModelIndex &right) {
            return left.row() == right.row() ? left.column() < right.column() : left.row() < right.row();
        });
        QStringList lines;
        int row = selected.front().row();
        QStringList cells;
        const int firstColumn = std::min_element(selected.cbegin(), selected.cend(),
            [](const QModelIndex &left, const QModelIndex &right) { return left.column() < right.column(); })->column();
        int previousColumn = firstColumn - 1;
        for (const auto &index : selected) {
            if (index.row() != row) {
                lines.push_back(cells.join(QStringLiteral("\t")));
                row = index.row(); cells.clear(); previousColumn = firstColumn - 1;
            }
            while (previousColumn + 1 < index.column()) { cells.push_back(QString{}); ++previousColumn; }
            cells.push_back(index.data(ParameterTableModel::ExactTextRole).toString()); previousColumn = index.column();
        }
        lines.push_back(cells.join(QStringLiteral("\t")));
        QApplication::clipboard()->setText(lines.join(QStringLiteral("\n")));
    });
    return scroll;
}

QWidget *createBenchmarkPage(QWidget *parent) {
    QWidget *content;
    QVBoxLayout *layout;
    auto *scroll = page(QStringLiteral("benchmarkPage"), QObject::tr("性能测试"), QObject::tr("配置测试、管理会话并查看报告"), parent, content, layout);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff); scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    layout->setSizeConstraint(QLayout::SetMinAndMaxSize);
    layout->addWidget(new BenchmarkPage(content), 1);
    return scroll;
}

QWidget *createOtherFeaturesPage(QWidget *parent) {
    QWidget *content;
    QVBoxLayout *layout;
    auto *scroll = page(QStringLiteral("otherFeaturesPage"), QObject::tr("其它功能"), QObject::tr("身体瞄点与独立跟踪控制"), parent, content, layout);
    QVBoxLayout *settings;
    auto *box = group(QObject::tr("头身自适应"), content, settings);
    auto *adaptive = new QCheckBox(QObject::tr("头身自适应"), box);
    adaptive->setObjectName(QStringLiteral("headBodyAdaptiveCheck"));
    adaptive->setAccessibleName(adaptive->text());
    adaptive->setTristate(true); adaptive->setCheckState(Qt::PartiallyChecked); adaptive->setEnabled(false);
    settings->addWidget(adaptive);
    auto *heightLabel = new QLabel(QObject::tr("身体瞄点高度（自上而下）"), box);
    settings->addWidget(heightLabel);
    auto *heightRow = new QHBoxLayout;
    auto *height = new QSlider(Qt::Horizontal, box);
    height->setObjectName(QStringLiteral("bodyHeightSlider"));
    height->setRange(10, 90); height->setSingleStep(1); height->setPageStep(5); height->setValue(28);
    height->setAccessibleName(heightLabel->text());
    height->setAccessibleDescription(QObject::tr("10%至90%，默认28%；选择后点击应用并保存。仅作用于身体框。"));
    height->setEnabled(false);
    auto *percent = new QSpinBox(box);
    percent->setObjectName(QStringLiteral("bodyHeightPercent"));
    percent->setRange(10, 90); percent->setSingleStep(1); percent->setValue(28); percent->setSuffix(QStringLiteral("%"));
    percent->setAccessibleName(heightLabel->text());
    percent->setAccessibleDescription(height->accessibleDescription());
    percent->setEnabled(false); heightLabel->setBuddy(percent);
    heightRow->addWidget(height, 1); heightRow->addWidget(percent);
    settings->addLayout(heightRow);
    auto *current = description(QObject::tr("运行高度：未知"), box);
    current->setObjectName(QStringLiteral("bodyHeightCurrent")); settings->addWidget(current);
    auto *aim = description(QObject::tr("当前瞄点：未知"), box);
    aim->setObjectName(QStringLiteral("currentAimPoint")); settings->addWidget(aim);
    auto *feedback = description(QObject::tr("请先连接并确认当前运行配置。"), box);
    feedback->setObjectName(QStringLiteral("bodyHeightFeedback")); settings->addWidget(feedback);
    auto *buttons = new QHBoxLayout;
    for (const auto &[name, text] : {std::pair{"applyBodyHeightButton", "应用并保存"},
            std::pair{"discardBodyHeightButton", "恢复当前值"}, std::pair{"retryBodyHeightSaveButton", "重试保存"}}) {
        auto *button = unavailableAction(QObject::tr(text), box);
        button->setObjectName(QString::fromLatin1(name)); buttons->addWidget(button);
    }
    buttons->addStretch();
    settings->addLayout(buttons);
    for (const auto &[name, text] : {std::pair{"bodyParameterButton", "身体瞄点高度参数"},
                                    std::pair{"headBodyParameterButton", "头身自适应参数"}}) {
        auto *button = new QPushButton(QObject::tr(text), box);
        button->setObjectName(QString::fromLatin1(name));
        button->setAccessibleName(button->text());
        button->setAccessibleDescription(QObject::tr("查看跟踪参数中的当前值、草稿、范围与生效方式。"));
        button->setProperty("requiresCore", false);
        button->setMinimumHeight(36);
        settings->addWidget(button, 0, Qt::AlignLeft);
        button->hide();
    }
    layout->addWidget(box);
    QVBoxLayout *axes;
    auto *axisBox = group(QObject::tr("水平 / 垂直辅助"), content, axes);
    axes->addWidget(description(QObject::tr("比例作用于校准后的跟踪需求，范围0.5～1.5，默认1.0。两轴共用原带宽、阻尼及二维安全保护；关闭辅助轴不停止检测。"), axisBox));
    for (const auto &[axis, label] : {std::pair{"X", "水平辅助"}, std::pair{"Y", "垂直辅助"}}) {
        const auto prefix = QStringLiteral("axis") + QString::fromLatin1(axis);
        auto *enabled = new QCheckBox(QObject::tr(label), axisBox);
        enabled->setObjectName(prefix + QStringLiteral("Enabled"));
        enabled->setAccessibleName(enabled->text());
        enabled->setAccessibleDescription(QObject::tr("开关只改变本轴辅助输出；等待 Core 确认并保存，另一轴保持原值。"));
        enabled->setProperty("requiresCore", true);
        enabled->setTristate(true); enabled->setCheckState(Qt::PartiallyChecked); enabled->setEnabled(false);
        axes->addWidget(enabled, 0, Qt::AlignLeft);
        auto *currentRatio = description(QObject::tr("运行跟踪需求比例：未知"), axisBox);
        currentRatio->setObjectName(prefix + QStringLiteral("RatioCurrent"));
        axes->addWidget(currentRatio);
        auto *form = new QFormLayout;
        form->setRowWrapPolicy(QFormLayout::WrapLongRows);
        form->setFieldGrowthPolicy(QFormLayout::FieldsStayAtSizeHint);
        auto *ratio = new QLineEdit(axisBox);
        ratio->setObjectName(prefix + QStringLiteral("RatioEditor"));
        ratio->setPlaceholderText(QStringLiteral("0.5～1.5"));
        ratio->setAccessibleName(QObject::tr(label) + QObject::tr("跟踪需求比例"));
        ratio->setAccessibleDescription(QObject::tr("输入0.5至1.5的有限数值，默认1.0；仅明确应用后改变本轴需求比例，不改变校准、带宽或阻尼。"));
        ratio->setToolTip(ratio->accessibleDescription()); ratio->setMinimumHeight(36);
        auto *validator = new QDoubleValidator(0.5, 1.5, 323, ratio);
        validator->setLocale(QLocale::c()); validator->setNotation(QDoubleValidator::ScientificNotation);
        ratio->setValidator(validator); ratio->setEnabled(false); ratio->setProperty("requiresCore", true);
        form->addRow(QObject::tr("跟踪需求比例"), ratio); axes->addLayout(form);
        auto *buttons = new QHBoxLayout;
        for (const auto &[suffix, text] : {std::pair{"ApplyButton", "应用本轴比例"}, std::pair{"DiscardButton", "恢复当前比例"}}) {
            auto *button = unavailableAction(QObject::tr(text), axisBox);
            button->setObjectName(prefix + QString::fromLatin1(suffix));
            button->setAccessibleDescription(QObject::tr("明确应用本轴比例，或只取消本轴输入；另一轴与其它参数保持。"));
            button->setToolTip(button->accessibleDescription());
            buttons->addWidget(button, 0, Qt::AlignLeft);
        }
        buttons->addStretch(); axes->addLayout(buttons);
    }
    auto *axisFeedback = description(QObject::tr("请先连接并确认当前运行配置。"), axisBox);
    axisFeedback->setObjectName(QStringLiteral("axisControlFeedback")); axes->addWidget(axisFeedback);
    auto *axisRetry = unavailableAction(QObject::tr("重试保存"), axisBox);
    axisRetry->setObjectName(QStringLiteral("retryAxisSaveButton")); axisRetry->hide(); axes->addWidget(axisRetry, 0, Qt::AlignLeft);
    layout->addWidget(axisBox);
    auto *holdDivider = new QFrame(content);
    holdDivider->setObjectName(QStringLiteral("keyTrackingSectionDivider"));
    holdDivider->setFixedHeight(1); holdDivider->setStyleSheet(QStringLiteral("background-color: palette(mid);"));
    layout->addWidget(holdDivider);
    QVBoxLayout *holdOptions;
    auto *holdBox = group(QObject::tr("按键跟踪"), content, holdOptions);
    auto *hold = new QCheckBox(QObject::tr("按键跟踪"), holdBox);
    hold->setObjectName(QStringLiteral("keyTrackingCheck"));
    hold->setAccessibleName(hold->text());
    hold->setAccessibleDescription(QObject::tr("开启后仅在跟踪触发键完整按住时输出，原 X/Y 开关与比例保持。请先在热键页设置触发键。"));
    hold->setProperty("requiresCore", true); hold->setEnabled(false); holdOptions->addWidget(hold);
    auto *holdState = description(QObject::tr("默认关闭；等待 Core 确认。"), holdBox);
    holdState->setObjectName(QStringLiteral("keyTrackingState")); holdOptions->addWidget(holdState);
    layout->addWidget(holdBox);
    layout->addStretch();
    return scroll;
}

QWidget *createHotkeysPage(QWidget *parent) {
    QWidget *content;
    QVBoxLayout *layout;
    auto *scroll = page(QStringLiteral("hotkeysPage"), QObject::tr("热键"), QObject::tr("先录制草稿，再应用并保存"), parent, content, layout);
    QVBoxLayout *voiceOptions;
    auto *voiceBox = group(QObject::tr("语音提示"), content, voiceOptions);
    auto *voice = new QCheckBox(QObject::tr("语音提示"), voiceBox);
    voice->setObjectName(QStringLiteral("hotkeyVoiceCheck"));
    voice->setAccessibleName(voice->text());
    voice->setAccessibleDescription(QObject::tr("默认关闭。启用后仅为成功且改变状态的热键动作播放简短中文提示，应用并保存后生效。"));
    voice->setProperty("requiresCore", true); voice->setEnabled(false); voiceOptions->addWidget(voice);
    auto *voiceState = description(QObject::tr("默认关闭；等待 Core 确认。"), voiceBox);
    voiceState->setObjectName(QStringLiteral("hotkeyVoiceState")); voiceOptions->addWidget(voiceState);
    layout->addWidget(voiceBox);
    auto *voiceDivider = new QFrame(content);
    voiceDivider->setObjectName(QStringLiteral("voiceSectionDivider"));
    voiceDivider->setFixedHeight(1); voiceDivider->setStyleSheet(QStringLiteral("background-color: palette(mid);"));
    layout->addWidget(voiceDivider);
    QVBoxLayout *hotkeys;
    auto *hotkeyBox = group(QObject::tr("热键"), content, hotkeys);
    hotkeyBox->setToolTip(QObject::tr("支持组合键、F1–F24、Mouse3/4/5和数字小键盘；Esc取消录制。"));
    auto *draftState = description(QObject::tr("等待热键确认"), hotkeyBox);
    draftState->setObjectName(QStringLiteral("hotkeyDraftState"));
    hotkeys->addWidget(draftState);
    auto *form = new QFormLayout;
    form->setRowWrapPolicy(QFormLayout::WrapLongRows);
    for (const auto &option : hotkeyOptions) {
        const auto name = QString::fromLatin1(option.field);
        const auto title = QString::fromUtf8(option.label);
        auto *row = new QWidget(hotkeyBox);
        auto *column = new QVBoxLayout(row);
        column->setContentsMargins(0, 0, 0, 0);
        auto *controls = new QHBoxLayout;
        auto *editor = new HotkeyEditor(row, name == QStringLiteral("hotkey_tracking_trigger"));
        editor->setObjectName(name + QStringLiteral("Editor"));
        editor->setAccessibleName(title + QObject::tr("热键"));
        editor->setProperty("requiresCore", true);
        editor->setEnabled(false);
        controls->addWidget(editor, 1);
        for (const auto &[suffix, text] : {std::pair{"RecordButton", QObject::tr("录制")},
                                          std::pair{"ClearButton", QObject::tr("清除")}}) {
            auto *button = new QPushButton(text, row);
            button->setObjectName(name + QString::fromLatin1(suffix));
            button->setAccessibleName(title + text);
            button->setAccessibleDescription(QObject::tr("编辑本地热键草稿，等待应用并保存。"));
            button->setProperty("requiresCore", true);
            button->setMinimumHeight(36);
            button->setEnabled(false);
            controls->addWidget(button);
        }
        controls->addStretch();
        column->addLayout(controls);
        auto *current = description(QObject::tr("当前 Core：未知"), row);
        current->setObjectName(name + QStringLiteral("Runtime"));
        column->addWidget(current);
        auto *label = new QLabel(title, hotkeyBox);
        label->setBuddy(editor);
        form->addRow(label, row);
    }
    hotkeys->addLayout(form);
    auto *buttons = new QHBoxLayout;
    for (const auto &[name, title, needsCore] : {
            std::tuple{"applyHotkeysButton", QObject::tr("应用并保存热键"), true},
            std::tuple{"cancelHotkeysButton", QObject::tr("取消热键草稿"), false}}) {
        auto *button = new QPushButton(title, hotkeyBox);
        button->setObjectName(QString::fromLatin1(name));
        button->setAccessibleName(title);
        button->setAccessibleDescription(needsCore ? QObject::tr("确认 Core 热键后原子保存设置。") : QObject::tr("恢复最近确认的热键。"));
        button->setProperty("requiresCore", needsCore);
        button->setMinimumHeight(36);
        button->setEnabled(false);
        buttons->addWidget(button);
    }
    buttons->addStretch(); hotkeys->addLayout(buttons);
    layout->addWidget(hotkeyBox);
    layout->addStretch();
    return scroll;
}

QWidget *createDiagnosticsPage(QWidget *parent) {
    QWidget *content;
    QVBoxLayout *layout;
    auto *scroll = page(QStringLiteral("diagnosticsPage"), QObject::tr("诊断"), QObject::tr("筛选运行消息，查看详情并导出诊断"), parent, content, layout);
    layout->setSizeConstraint(QLayout::SetMinAndMaxSize);
    QVBoxLayout *input;
    auto *inputBox = group(QObject::tr("输入后端"), content, input);
    inputBox->setObjectName(QStringLiteral("inputBackendGroup"));
    auto *inputState = description(QObject::tr("输入后端：等待支持此功能的 Core 状态"), inputBox);
    inputState->setObjectName(QStringLiteral("inputBackendState"));
    inputState->setTextFormat(Qt::PlainText);
    inputState->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    inputState->setAccessibleName(QObject::tr("请求后端、实际后端与输入证据"));
    input->addWidget(inputState);
    for (const auto &[name, caption] : {std::pair{"retryLogitechButton", "重新检测 Logitech"},
            std::pair{"switchWindowsInputButton", "切换至 Windows Standard Input"},
            std::pair{"verifyCurrentInputButton", "验证当前输入"}}) {
        auto *button = new QPushButton(QObject::tr(caption), inputBox);
        button->setObjectName(QString::fromLatin1(name)); button->setAccessibleName(button->text());
        button->setAccessibleDescription(QObject::tr("需连接并确认 Core 后执行；结果会保留真实后端和输入效果证据。"));
        button->setProperty("requiresCore", true); button->setMinimumHeight(36); button->setEnabled(false);
        input->addWidget(button, 0, Qt::AlignLeft);
    }
    input->addWidget(description(QObject::tr("验证需先暂停 Core，在独立诊断窗口内观察有限位移。请释放鼠标按钮并保持鼠标静止；关闭窗口可取消。"), inputBox));
    input->addWidget(description(QObject::tr("观察到无法区分来源的鼠标活动时，结果为不确定；桌面观察不能确认游戏收到输入。"), inputBox));
    layout->addWidget(inputBox);
    QVBoxLayout *errors;
    auto *errorBox = group(QObject::tr("近期错误"), content, errors);
    errorBox->setObjectName(QStringLiteral("diagnosticErrorsGroup"));
    auto *history = new QComboBox(errorBox);
    history->setObjectName(QStringLiteral("diagnosticErrorHistory"));
    history->setAccessibleName(QObject::tr("近期错误"));
    history->setAccessibleDescription(QObject::tr("查看本窗口最近 64 个错误；默认跟随最新，选择旧错误后保持该选择。"));
    history->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    history->setMinimumContentsLength(20);
    errors->addWidget(history);
    auto *errorActions = new QHBoxLayout;
    auto *copyError = new QPushButton(QObject::tr("复制错误代码"), errorBox);
    copyError->setObjectName(QStringLiteral("copyErrorCodeButton"));
    copyError->setAccessibleName(copyError->text()); copyError->setProperty("requiresCore", false);
    copyError->setAccessibleDescription(QObject::tr("只复制当前选中的错误代码，不复制实例、请求或日志内容。"));
    copyError->setEnabled(false); errorActions->addWidget(copyError);
    auto *showDetails = new QPushButton(QObject::tr("错误详情"), errorBox);
    showDetails->setObjectName(QStringLiteral("errorDetailsButton"));
    showDetails->setAccessibleName(showDetails->text()); showDetails->setProperty("requiresCore", false);
    showDetails->setAccessibleDescription(QObject::tr("展开或收起当前所选错误的原因、处理建议和技术标识。"));
    showDetails->setCheckable(true); showDetails->setEnabled(false); errorActions->addWidget(showDetails);
    errors->addLayout(errorActions);
    auto *details = description({}, errorBox);
    details->setObjectName(QStringLiteral("diagnosticErrorDetails"));
    details->setAccessibleName(QObject::tr("错误技术详情"));
    details->setTextFormat(Qt::PlainText);
    details->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    details->setFocusPolicy(Qt::StrongFocus);
    details->hide(); errors->addWidget(details);
    errorBox->hide(); layout->addWidget(errorBox);
    QVBoxLayout *logs;
    auto *logBox = group(QObject::tr("诊断日志"), content, logs);
    auto *logSummary = description(QObject::tr("等待日志来源"), logBox);
    logSummary->setObjectName(QStringLiteral("logSummary"));
    logs->addWidget(logSummary);
    auto *diagnosticState = description(QObject::tr("诊断包含版本、依赖哈希、错误和主动选中的日志。"), logBox);
    diagnosticState->setObjectName(QStringLiteral("diagnosticState"));
    diagnosticState->setTextFormat(Qt::PlainText);
    logs->addWidget(diagnosticState);
    logs->addWidget(description(QObject::tr("显示最近 1000 条。轮转或长时间暂停后可能跳过历史；各进程独立保存磁盘日志。"), logBox));
    auto *filters = new QFormLayout;
    filters->setRowWrapPolicy(QFormLayout::WrapLongRows);
    auto *producer = new QComboBox(logBox);
    producer->setObjectName(QStringLiteral("logProducerFilter"));
    producer->setAccessibleName(QObject::tr("日志来源筛选"));
    producer->addItem(QObject::tr("全部来源"), QString{});
    producer->addItem(QStringLiteral("GUI"), QStringLiteral("desktop"));
    producer->addItem(QStringLiteral("Core"), QStringLiteral("core"));
    producer->addItem(QStringLiteral("Worker"), QStringLiteral("benchmark"));
    filters->addRow(QObject::tr("来源"), producer);
    auto *level = new QComboBox(logBox);
    level->setObjectName(QStringLiteral("logLevelFilter"));
    level->setAccessibleName(QObject::tr("日志最低级别"));
    level->addItems({QObject::tr("调试及以上"), QObject::tr("信息及以上"), QObject::tr("警告及以上"), QObject::tr("错误")});
    level->setCurrentIndex(1);
    filters->addRow(QObject::tr("最低级别"), level);
    auto *module = new QLineEdit(logBox);
    module->setObjectName(QStringLiteral("logModuleFilter")); module->setMaxLength(128);
    module->setAccessibleName(QObject::tr("日志模块筛选")); module->setPlaceholderText(QObject::tr("模块名称包含…"));
    for (auto *field : {static_cast<QWidget *>(producer), static_cast<QWidget *>(level), static_cast<QWidget *>(module)})
        field->setMinimumHeight((std::max)(36, field->fontMetrics().height() + 12));
    filters->addRow(QObject::tr("模块"), module);
    logs->addLayout(filters);
    auto *logActions = new QHBoxLayout;
    auto *follow = new QCheckBox(QObject::tr("跟随最新"), logBox);
    follow->setObjectName(QStringLiteral("logFollow")); follow->setChecked(true);
    follow->setAccessibleName(follow->text()); logActions->addWidget(follow);
    auto *pause = new QCheckBox(QObject::tr("暂停显示"), logBox);
    pause->setObjectName(QStringLiteral("logPause")); pause->setAccessibleName(pause->text());
    pause->setAccessibleDescription(QObject::tr("暂停文件读取，生产者仍持续写入磁盘。")); logActions->addWidget(pause);
    auto *copy = new QPushButton(QObject::tr("复制所选"), logBox);
    copy->setObjectName(QStringLiteral("copyLogButton")); copy->setEnabled(false); copy->setMinimumHeight(36);
    copy->setAccessibleName(copy->text()); copy->setAccessibleDescription(QObject::tr("复制当前筛选结果中选中的脱敏日志。"));
    copy->setProperty("requiresCore", false); logActions->addWidget(copy); logs->addLayout(logActions);
    auto *exportSelected = new QPushButton(QObject::tr("导出诊断与所选日志"), logBox);
    exportSelected->setObjectName(QStringLiteral("exportSelectedDiagnosticsButton"));
    exportSelected->setAccessibleName(exportSelected->text());
    exportSelected->setAccessibleDescription(QObject::tr("只导出当前主动选中的日志记录，并再次脱敏凭据和个人路径；保存到数据目录 diagnostics。"));
    exportSelected->setProperty("requiresCore", false); exportSelected->setMinimumHeight(36); exportSelected->setEnabled(false);
    logs->addWidget(exportSelected, 0, Qt::AlignLeft);
    auto *list = new QListView(logBox);
    list->setObjectName(QStringLiteral("logView"));
    list->setAccessibleName(QObject::tr("运行日志"));
    list->setMinimumHeight(120);
    list->setSelectionMode(QAbstractItemView::ExtendedSelection);
    list->setWordWrap(true);
    logs->addWidget(list);
    layout->addWidget(logBox, 1);
    auto *technicalToggle = new QPushButton(QObject::tr("技术详情"), content);
    technicalToggle->setObjectName(QStringLiteral("diagnosticTechnicalButton"));
    technicalToggle->setAccessibleName(technicalToggle->text());
    technicalToggle->setAccessibleDescription(QObject::tr("展开或收起当前实例、数据位置、版本身份与日志健康计数。"));
    technicalToggle->setProperty("requiresCore", false); technicalToggle->setCheckable(true); technicalToggle->setMinimumHeight(36);
    layout->addWidget(technicalToggle, 0, Qt::AlignLeft);
    auto *technical = new QWidget(content);
    technical->setObjectName(QStringLiteral("diagnosticTechnicalContent"));
    auto *technicalLayout = new QVBoxLayout(technical);
    technicalLayout->setContentsMargins(0, 0, 0, 0);
    for (const auto &name : {QStringLiteral("diagnosticInstance"), QStringLiteral("diagnosticDataLocation"),
            QStringLiteral("diagnosticIdentity"), QStringLiteral("logState")}) {
        auto *label = description({}, technical);
        label->setObjectName(name); label->setAccessibleName(QObject::tr("运行与日志技术详情"));
        label->setTextFormat(Qt::PlainText);
        label->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
        label->setFocusPolicy(Qt::StrongFocus); technicalLayout->addWidget(label);
    }
    technical->hide(); layout->addWidget(technical);
    QObject::connect(technicalToggle, &QPushButton::toggled, technical, &QWidget::setVisible);
    return scroll;
}
}
