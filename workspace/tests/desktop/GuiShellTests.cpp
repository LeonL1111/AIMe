/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "../../desktop/app/MainWindow.hpp"
#include "../../desktop/app/AppController.hpp"
#include "../../desktop/models/ParameterTableModel.hpp"
#include "../../desktop/ui/BenchmarkResultsView.hpp"
#include <QSortFilterProxyModel>
#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QMessageBox>
#include <QDialogButtonBox>
#include <QPlainTextEdit>
#include <QHeaderView>
#include <QGridLayout>
#include <QFontDatabase>
#include "../../desktop/ui/Theme.hpp"
#include "../../desktop/services/PathService.hpp"
#include "../../desktop/services/WindowsChildProcess.hpp"
#include "../../desktop/services/PreviewOptions.hpp"
#include "../../desktop/services/HotkeyCodec.hpp"
#include "../../desktop/ui/HotkeyEditor.hpp"
#include "../../desktop/models/LogModel.hpp"
#include "../../desktop/services/LogService.hpp"
#include "../../desktop/services/ControlClient.hpp"
#include "../../desktop/services/StoreFiles.hpp"
#include "../../desktop/services/DiagnosticService.hpp"
#include "JsonSupport.hpp"
#include <QTemporaryDir>
#include <QDirIterator>
#include <QListView>
#include <QListWidget>
#include <QSlider>
#include <QSpinBox>
#include <QItemSelectionModel>
#include <QAccessible>
#include <QApplication>
#include <QCheckBox>
#include <QStyleOptionButton>
#include <QFile>
#include <QFileInfo>
#include <QDesktopServices>
#include <QUrl>
#include <QSaveFile>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QScrollArea>
#include <QScrollBar>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QPushButton>
#include <QPixmap>
#include <QScreen>
#include <QScopeGuard>
#include <QPointer>
#include <QWindow>
#include <QGroupBox>
#include <QProgressBar>
#include <QStyle>
#include <QStatusBar>
#include <QTabBar>
#include <QTabWidget>
#include <QTableView>
#include <QtTest>
#include <memory>
#include <stdexcept>
#include <fstream>
#include <array>
#include <utility>
#include <cmath>
#include <windows.h>

namespace {
class DiagnosticDirectoryHandler final : public QObject {
    Q_OBJECT
public:
    QList<QUrl> urls;
public slots:
    void open(const QUrl &url) { urls.append(url); }
};

double contrastRatio(const QColor &first, const QColor &second) {
    const auto luminance = [](const QColor &color) {
        const auto linear = [](double value) { return value <= .04045 ? value / 12.92 : std::pow((value + .055) / 1.055, 2.4); };
        return .2126 * linear(color.redF()) + .7152 * linear(color.greenF()) + .0722 * linear(color.blueF());
    };
    const auto a = luminance(first), b = luminance(second);
    return ((std::max)(a, b) + .05) / ((std::min)(a, b) + .05);
}
}

class GuiShellTests final : public QObject {
    Q_OBJECT
private slots:
    void diagnosticConsoleHasOnlyToolbarAndStableEventActions() {
        aime::desktop::MainWindow window; window.resize(1120, 800); window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto *page = window.findChild<QScrollArea *>("diagnosticsPage");
        window.findChild<QTabWidget *>("pageTabs")->setCurrentWidget(page);
        QCOMPARE(page->findChildren<QPushButton *>().size(), 5);
        QCOMPARE(page->findChildren<QComboBox *>().size(), 1);
        QCOMPARE(page->findChildren<QListView *>(QStringLiteral("logView")).size(), 1);
        for (const auto *name : {"inputBackendGroup", "diagnosticErrorsGroup", "diagnosticErrorHistory",
                "logLevelFilter", "logModuleFilter", "logFollow", "logPause", "logSummary", "logState",
                "inputBackendState", "diagnosticTechnicalContent", "diagnosticState"})
            QVERIFY2(!page->findChild<QWidget *>(QString::fromLatin1(name)), name);
        auto *view = window.findChild<QListView *>("logView"); QVERIFY(view);
        auto *model = window.findChild<aime::desktop::LogModel *>(); QVERIFY(model);
        auto *copy = window.findChild<QPushButton *>("copyErrorCodeButton");
        auto *details = window.findChild<QPushButton *>("errorDetailsButton");
        QVERIFY(!copy->isEnabled() && !details->isEnabled());
        aime::runtime::ErrorEvent event; event.event_id = "console-input"; event.code = "INPUT_EFFECT_INCONCLUSIVE";
        event.module = aime::runtime::ErrorModule::Input; event.stage = aime::runtime::ErrorStage::Verify;
        event.result = aime::runtime::ErrorResult::Inconclusive;
        aime::desktop::LogEntry entry;
        entry.time = "2026-10-14T14:00:00Z"; entry.level = "error"; entry.module = "input";
        entry.producer = "core"; entry.instance = "console-instance"; entry.message = "INPUT_EFFECT_INCONCLUSIVE";
        entry.event = event; entry.sourceSchema = "aime.v2.log.v2";
        window.findChild<aime::desktop::LogService *>()->batchReady({entry});
        QCOMPARE(model->rowCount(), 1);
        QVERIFY(view->model()->index(0, 0).data().toString().contains(QStringLiteral("尚不能确认")));
        view->selectionModel()->select(view->model()->index(0, 0), QItemSelectionModel::ClearAndSelect);
        QTRY_VERIFY(copy->isEnabled() && details->isEnabled());
        copy->click(); QTRY_COMPARE(QApplication::clipboard()->text(), QStringLiteral("INPUT_EFFECT_INCONCLUSIVE"));
        details->click();
        auto *dialog = window.findChild<QDialog *>("diagnosticDetailsDialog");
        QTRY_VERIFY(dialog->isVisible());
        QVERIFY(window.findChild<QLabel *>("diagnosticErrorDetails")->text().contains("console-input"));
        QVERIFY(!page->isAncestorOf(window.findChild<QPushButton *>("verifyCurrentInputButton")));
        dialog->reject();
        event.occurrence_count = 2; entry.event = event;
        window.findChild<aime::desktop::LogService *>()->batchReady({entry});
        QCOMPARE(model->rowCount(), 1);
        QCOMPARE(view->selectionModel()->selectedRows().size(), 1);
        QCOMPARE(view->selectionModel()->selectedRows().first().data(aime::desktop::LogModel::EventIdRole).toString(), QStringLiteral("console-input"));
        event.event_id = "console-other"; entry.event = event;
        model->appendBatch({entry});
        view->selectionModel()->select(view->model()->index(1, 0), QItemSelectionModel::Select);
        QVERIFY(!copy->isEnabled() && !details->isEnabled());
        QTest::qWait(100);
        QVERIFY(window.grab().save(QString::fromUtf8(AIME_GUI_TEST_ARTIFACT_DIR) + "/T06-console.png"));
        model->clear(); QVERIFY(view->selectionModel()->selectedRows().isEmpty());
        QVERIFY(!copy->isEnabled() && !details->isEnabled());
    }
    void diagnosticHealthChangesBecomeConsoleRecordsWithoutPollingSpam() {
        using Json = aime::runtime::detail::Json;
        const auto fixture = aime::runtime::detail::objectFromFile(aime::runtime::pathFromUtf8(AIME_STATE_FIXTURE_FILE));
        aime::desktop::MainWindow window;
        auto *state = window.runtimeState(); state->beginConnecting("state-fixture");
        QVERIFY(state->acceptIdentity(QByteArray::fromStdString(fixture.at("identity").dump())));
        auto status = fixture.at("status");
        status["runtime_log_overrun_count"] = std::uint64_t{0}; status["runtime_log_error_count"] = std::uint64_t{0};
        status["runtime_log_last_error"] = ""; status["runtime_log_last_critical_error"] = "fixture-critical";
        status["runtime_log_critical_count"] = std::uint64_t{1};
        auto *model = window.findChild<aime::desktop::LogModel *>();
        QVERIFY(state->acceptStatus(QByteArray::fromStdString(status.dump()))); QCOMPARE(model->rowCount(), 0);
        status["runtime_log_error_count"] = std::uint64_t{2};
        QVERIFY(state->acceptStatus(QByteArray::fromStdString(status.dump()))); QCOMPARE(model->rowCount(), 1);
        QVERIFY(model->index(0, 0).data().toString().contains("LOG_SERVICE_DEGRADED"));
        QVERIFY(state->acceptStatus(QByteArray::fromStdString(status.dump()))); QCOMPARE(model->rowCount(), 1);
        status["runtime_log_error_count"] = std::uint64_t{0};
        QVERIFY(state->acceptStatus(QByteArray::fromStdString(status.dump()))); QCOMPARE(model->rowCount(), 2);
        QVERIFY(model->index(1, 0).data().toString().contains("LOG_SERVICE_RECOVERED"));
    }
    void consoleFollowsBottomAndPreservesReadingAndSelection() {
        aime::desktop::MainWindow window; window.resize(920, 650); window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        window.findChild<QTabWidget *>("pageTabs")->setCurrentWidget(window.findChild<QWidget *>("diagnosticsPage"));
        auto *model = window.findChild<aime::desktop::LogModel *>();
        auto *view = window.findChild<QListView *>("logView");
        auto *bar = view->verticalScrollBar();
        QList<aime::desktop::LogEntry> entries;
        for (int row = 0; row < 100; ++row)
            entries.append({"time", "info", "fixture", "core", "reading-instance", QStringLiteral("row %1").arg(row)});
        model->appendBatch(entries);
        QTRY_VERIFY(bar->maximum() > 0); QTRY_COMPARE(bar->value(), bar->maximum());
        bar->setValue(bar->maximum() / 3);
        const auto readingPosition = bar->value();
        const auto readingRow = view->indexAt(QPoint(4, 4)).data().toString();
        model->appendBatch({{"time", "info", "fixture", "core", "reading-instance", "while reading"}});
        QTest::qWait(50); QCOMPARE(bar->value(), readingPosition);
        QCOMPARE(view->indexAt(QPoint(4, 4)).data().toString(), readingRow);
        bar->setValue(bar->maximum());
        view->selectionModel()->select(view->model()->index(50, 0), QItemSelectionModel::ClearAndSelect);
        const auto selectedPosition = bar->value();
        model->appendBatch({{"time", "info", "fixture", "core", "reading-instance", "while selected"}});
        QTest::qWait(50); QCOMPARE(bar->value(), selectedPosition);
        QCOMPARE(view->selectionModel()->selectedRows().first().data().toString(), view->model()->index(50, 0).data().toString());
        view->selectionModel()->clearSelection();
        bar->setValue(bar->maximum());
        model->appendBatch({{"time", "info", "fixture", "core", "reading-instance", "following resumed"}});
        QTRY_COMPARE(bar->value(), bar->maximum());
        QVERIFY(view->selectionModel()->selectedRows().isEmpty());
        model->appendBatch({{"time", "info", "fixture", "core", "reading-instance", "queued follow"}});
        view->selectionModel()->select(view->model()->index(0, 0), QItemSelectionModel::ClearAndSelect);
        const auto queuedPosition = bar->value();
        QTest::qWait(50); QCOMPARE(bar->value(), queuedPosition);
        QCOMPARE(view->selectionModel()->selectedRows().first().row(), 0);
    }
    void consoleEvictionFilterAndInstanceChangeInvalidateSelectedActions() {
        aime::desktop::MainWindow window; aime::desktop::ControlClient client;
        aime::runtime::RuntimeContext context; context.instance_id = "selection-instance";
        window.bindRuntime(client, context, false, {}, {}, false);
        auto *model = window.findChild<aime::desktop::LogModel *>();
        auto *view = window.findChild<QListView *>("logView");
        auto *producer = window.findChild<QComboBox *>("logProducerFilter");
        auto *copy = window.findChild<QPushButton *>("copyErrorCodeButton");
        auto *details = window.findChild<QPushButton *>("errorDetailsButton");
        auto *exportSelected = window.findChild<QPushButton *>("exportSelectedDiagnosticsButton");
        aime::runtime::ErrorEvent event; event.event_id = "selected-eviction"; event.code = "INPUT_DEVICE_NOT_FOUND";
        event.module = aime::runtime::ErrorModule::Input; event.stage = aime::runtime::ErrorStage::Initialize;
        aime::desktop::LogEntry entry{"time", "error", "input", "core", "selection-instance", "INPUT_DEVICE_NOT_FOUND"};
        entry.event = event; entry.sourceSchema = "aime.v2.log.v2";
        model->appendBatch({entry});
        view->selectionModel()->select(view->model()->index(0, 0), QItemSelectionModel::ClearAndSelect);
        QVERIFY(copy->isEnabled() && details->isEnabled() && exportSelected->isEnabled());
        producer->setCurrentIndex(producer->findData(QStringLiteral("core")));
        QVERIFY(view->selectionModel()->selectedRows().isEmpty());
        QVERIFY(!copy->isEnabled() && !details->isEnabled() && !exportSelected->isEnabled());
        view->selectionModel()->select(view->model()->index(0, 0), QItemSelectionModel::ClearAndSelect);
        QList<aime::desktop::LogEntry> entries;
        for (int row = 0; row < aime::desktop::LogModel::maximumEntries; ++row)
            entries.append({"time", "info", "fixture", "core", "selection-instance", QString::number(row)});
        model->appendBatch(entries);
        QCOMPARE(model->rowCount(), aime::desktop::LogModel::maximumEntries);
        QVERIFY(view->selectionModel()->selectedRows().isEmpty());
        QVERIFY(!copy->isEnabled() && !details->isEnabled() && !exportSelected->isEnabled());
        model->clear(); model->appendBatch({entry});
        view->selectionModel()->select(view->model()->index(0, 0), QItemSelectionModel::ClearAndSelect);
        details->click(); QVERIFY(window.findChild<QDialog *>("diagnosticDetailsDialog")->isVisible());
        window.findChild<aime::desktop::AppController *>()->instanceChanged();
        QCOMPARE(model->rowCount(), 0); QVERIFY(view->selectionModel()->selectedRows().isEmpty());
        QVERIFY(window.findChild<QDialog *>("diagnosticDetailsDialog")->isHidden());
        QVERIFY(!copy->isEnabled() && !details->isEnabled() && !exportSelected->isEnabled());
    }
    void newPreferencesStayInTheirExistingPages() {
        aime::desktop::MainWindow window;
        window.resize(1080, 900);
        window.show();
        auto *tabs = window.findChild<QTabWidget *>(QStringLiteral("pageTabs")); QVERIFY(tabs);
        QCOMPARE(tabs->count(), 7);
        auto *voice = window.findChild<QCheckBox *>(QStringLiteral("hotkeyVoiceCheck"));
        auto *hold = window.findChild<QCheckBox *>(QStringLiteral("keyTrackingCheck"));
        auto *trigger = window.findChild<aime::desktop::HotkeyEditor *>(QStringLiteral("hotkey_tracking_triggerEditor"));
        QVERIFY(voice && hold && trigger);
        QVERIFY(!voice->isChecked() && !hold->isChecked());
        QVERIFY(!voice->isEnabled() && !hold->isEnabled() && !trigger->isEnabled());
        QCOMPARE(voice->text(), QStringLiteral("语音提示"));
        QCOMPARE(hold->text(), QStringLiteral("按键跟踪"));
        QVERIFY(!voice->accessibleDescription().isEmpty());
        QVERIFY(!hold->accessibleDescription().isEmpty());
        QVERIFY(window.findChild<QWidget *>("otherFeaturesPage")->isAncestorOf(voice));
        QVERIFY(!window.findChild<QWidget *>("hotkeysPage")->isAncestorOf(voice));
        for (const auto &[page, file] : {std::pair{"hotkeysPage", "T14-hotkeys.png"},
                                       std::pair{"otherFeaturesPage", "T14-other-features.png"}}) {
            tabs->setCurrentWidget(window.findChild<QWidget *>(QString::fromLatin1(page)));
            QCoreApplication::processEvents();
            QVERIFY(window.grab().save(QString::fromUtf8(AIME_GUI_TEST_ARTIFACT_DIR) + '/' + QString::fromLatin1(file)));
        }
        auto font = window.font(); font.setPointSizeF(font.pointSizeF() * 1.5); window.setFont(font);
        tabs->setCurrentWidget(window.findChild<QWidget *>(QStringLiteral("hotkeysPage")));
        window.resize(760, 650); QCoreApplication::processEvents();
        QVERIFY(window.grab().save(QString::fromUtf8(AIME_GUI_TEST_ARTIFACT_DIR) + QStringLiteral("/T14-hotkeys-scaled.png")));
        auto *scroll = window.findChild<QScrollArea *>(QStringLiteral("hotkeysPage")); QVERIFY(scroll);
        QVERIFY(scroll->verticalScrollBar()->maximum() > 0);
        scroll->verticalScrollBar()->setValue(scroll->verticalScrollBar()->maximum());
        QCoreApplication::processEvents();
        QVERIFY(scroll->viewport()->rect().contains(trigger->mapTo(scroll->viewport(), trigger->rect().center())));
        QVERIFY(window.grab().save(QString::fromUtf8(AIME_GUI_TEST_ARTIFACT_DIR) + QStringLiteral("/T14-hotkeys-scaled-bottom.png")));
        QVERIFY(trigger->minimumHeight() >= 32);
    }
    void settingsModulesAndBindingsReflowInReadingOrder() {
        aime::desktop::MainWindow window; window.resize(1440, 900); window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto *tabs = window.findChild<QTabWidget *>("pageTabs");
        auto *other = window.findChild<QScrollArea *>("otherFeaturesPage");
        tabs->setCurrentWidget(other);
        auto *body = window.findChild<QWidget *>("headBodyGroup");
        auto *hold = window.findChild<QWidget *>("keyTrackingGroup");
        QTRY_VERIFY(window.findChild<QGridLayout *>("otherFeatureModulesLayout")->property("columns").toInt() >= 2);
        QTRY_COMPARE(body->y(), hold->y()); QVERIFY(body->x() < hold->x());
        auto *axes = window.findChild<QWidget *>("axisControlsGroup");
        QTRY_VERIFY(axes->y() >= body->y() + body->height());
        auto *x = window.findChild<QWidget *>("axisXControls");
        auto *y = window.findChild<QWidget *>("axisYControls");
        QTRY_COMPARE(x->y(), y->y()); QVERIFY(x->x() < y->x());
        QVERIFY(window.grab().save(QString::fromUtf8(AIME_GUI_TEST_ARTIFACT_DIR) + "/T05-other-wide.png"));
        auto *hotkeys = window.findChild<QScrollArea *>("hotkeysPage");
        tabs->setCurrentWidget(hotkeys);
        auto *grid = window.findChild<QGridLayout *>("hotkeyBindingsLayout");
        QTRY_COMPARE(grid->property("columns").toInt(), 2);
        auto *firstRow = window.findChild<QWidget *>("hotkey_pauseRow");
        auto *secondRow = window.findChild<QWidget *>("hotkey_resumeRow");
        QTRY_COMPARE(firstRow->y(), secondRow->y()); QVERIFY(firstRow->x() < secondRow->x());
        int firstColumnWidth = 0;
        for (std::size_t position = 0; position < aime::desktop::hotkeyDisplayOrder.size(); position += 2) {
            const auto index = aime::desktop::hotkeyDisplayOrder[position];
            firstColumnWidth = (std::max)(firstColumnWidth, window.findChild<QWidget *>(
                QString::fromLatin1(aime::desktop::hotkeyOptions[index].field) + "Row")->sizeHint().width());
        }
        QTRY_VERIFY(secondRow->x() - firstRow->x() <= firstColumnWidth + grid->horizontalSpacing() + 2);
        QTRY_COMPARE(hotkeys->horizontalScrollBar()->maximum(), 0);
        for (std::size_t position = 0; position < aime::desktop::hotkeyDisplayOrder.size(); ++position) {
            const auto index = aime::desktop::hotkeyDisplayOrder[position];
            auto *row = window.findChild<QWidget *>(QString::fromLatin1(aime::desktop::hotkeyOptions[index].field) + "Row");
            int r, c, rs, cs; grid->getItemPosition(grid->indexOf(row), &r, &c, &rs, &cs);
            QCOMPARE(r, static_cast<int>(position / 2)); QCOMPARE(c, static_cast<int>(position % 2));
        }
        QTest::qWait(100);
        QVERIFY(window.grab().save(QString::fromUtf8(AIME_GUI_TEST_ARTIFACT_DIR) + "/T05-hotkeys-wide.png"));
        window.resize(760, 600); auto font = window.font(); font.setPointSizeF(font.pointSizeF() * 1.5); window.setFont(font);
        QTRY_COMPARE(grid->property("columns").toInt(), 1);
        for (const auto index : aime::desktop::hotkeyDisplayOrder) {
            auto *editor = window.findChild<QWidget *>(QString::fromLatin1(aime::desktop::hotkeyOptions[index].field) + "Editor");
            hotkeys->ensureWidgetVisible(editor);
            QTRY_VERIFY(hotkeys->viewport()->rect().contains(QRect(editor->mapTo(hotkeys->viewport(), QPoint{}), editor->size())));
        }
        QVERIFY(window.grab().save(QString::fromUtf8(AIME_GUI_TEST_ARTIFACT_DIR) + "/T05-hotkeys-narrow-scaled.png"));
    }
    void inputFailurePreservesNativeEvidenceAndOnlyPresentsEachEventOnce() {
        aime::desktop::MainWindow window; aime::desktop::ControlClient client;
        aime::runtime::RuntimeContext context; context.instance_id = "input-ui-instance";
        window.bindRuntime(client, context, false, {}, {}, false);
        aime::runtime::ErrorEvent event; event.event_id = "input-first-failure"; event.code = "INPUT_DEVICE_NOT_FOUND";
        event.module = aime::runtime::ErrorModule::Input; event.stage = aime::runtime::ErrorStage::Initialize;
        event.backend = aime::runtime::InputBackend::Logitech;
        event.native_domain = aime::runtime::NativeErrorDomain::IbInputSimulator; event.native_value = 6;
        using Json = aime::runtime::detail::Json;
        Json input = {{"schema", "aime.v2.input-backend.v1"}, {"revision", std::uint64_t{1}}, {"supported", true},
            {"requested_backend", "logitech"}, {"active_backend", "none"}, {"stage", "unavailable"}, {"effect", "unverified"},
            {"error_code", event.code}, {"native_domain", "IbInputSimulator"}, {"native_value", "6"},
            {"event", Json::parse(aime::runtime::serializeErrorEvent(event))}, {"operation", nullptr}};
        client.inputBackendReady(QByteArray::fromStdString(input.dump()));
        auto *view = window.findChild<QListView *>(QStringLiteral("logView")); QVERIFY(view);
        QCOMPARE(view->model()->rowCount(), 1);
        QVERIFY(view->model()->index(0, 0).data().toString().contains(QStringLiteral("未找到")));
        QVERIFY(!view->model()->index(0, 0).data().toString().contains(QStringLiteral("IbInputSimulator:6")));
        view->selectionModel()->select(view->model()->index(0, 0), QItemSelectionModel::ClearAndSelect);
        window.findChild<QPushButton *>(QStringLiteral("errorDetailsButton"))->click();
        auto *detailDialog = window.findChild<QDialog *>(QStringLiteral("diagnosticDetailsDialog")); QVERIFY(detailDialog->isVisible());
        const auto details = detailDialog->findChild<QLabel *>(QStringLiteral("diagnosticErrorDetails"))->text();
        QVERIFY(details.contains(QStringLiteral("IbInputSimulator:6"))); QVERIFY(details.contains(QStringLiteral("input-first-failure")));
        event.occurrence_count = 2; input["event"] = Json::parse(aime::runtime::serializeErrorEvent(event));
        client.inputBackendReady(QByteArray::fromStdString(input.dump())); QCOMPARE(view->model()->rowCount(), 1);
        auto *button = window.findChild<QPushButton *>(QStringLiteral("switchWindowsInputButton")); QVERIFY(button);
        QVERIFY(detailDialog->isAncestorOf(button));
        button->setEnabled(true); button->click();
        auto *dialog = window.findChild<QMessageBox *>(QStringLiteral("inputBackendConfirmation")); QVERIFY(dialog);
        QCOMPARE(dialog->defaultButton()->text(), QStringLiteral("保持当前状态"));
        QVERIFY(dialog->text().contains(QStringLiteral("暂停状态保持")));
        QVERIFY(!dialog->text().contains(QStringLiteral("IbInputSimulator:6")));
        QVERIFY(!dialog->text().contains(QStringLiteral("input-first-failure")));
        const auto snapshot = window.findChild<aime::desktop::AppController *>()->inputBackendJson();
        dialog->reject();
        QCOMPARE(window.findChild<aime::desktop::AppController *>()->inputBackendJson(), snapshot);
        QVERIFY(!window.findChild<aime::desktop::AppController *>()->inputOperationActive());
        event.event_id = "input-second-failure"; input["revision"] = std::uint64_t{2};
        input["event"] = Json::parse(aime::runtime::serializeErrorEvent(event));
        client.inputBackendReady(QByteArray::fromStdString(input.dump())); QCOMPARE(view->model()->rowCount(), 2);
        QCOMPARE(view->selectionModel()->selectedRows().first().data(aime::desktop::LogModel::EventIdRole).toString(), QStringLiteral("input-first-failure"));
    }
    void inputVerificationUsesIndependentWindowAndCanCloseWithoutStarting() {
        aime::desktop::MainWindow window; window.show();
        aime::runtime::ErrorEvent event; event.event_id = "verify-window"; event.code = "INPUT_EFFECT_INCONCLUSIVE";
        event.module = aime::runtime::ErrorModule::Input; event.stage = aime::runtime::ErrorStage::Verify;
        event.result = aime::runtime::ErrorResult::Inconclusive;
        aime::desktop::LogEntry entry{"time", "warning", "input", "core", "verify-instance", "INPUT_EFFECT_INCONCLUSIVE"};
        entry.event = event; entry.sourceSchema = "aime.v2.log.v2";
        window.findChild<aime::desktop::LogModel *>()->appendBatch({entry});
        auto *view = window.findChild<QListView *>(QStringLiteral("logView"));
        view->selectionModel()->select(view->model()->index(0, 0), QItemSelectionModel::ClearAndSelect);
        window.findChild<QPushButton *>(QStringLiteral("errorDetailsButton"))->click();
        auto *button = window.findChild<QPushButton *>(QStringLiteral("verifyCurrentInputButton")); QVERIFY(button);
        QVERIFY(window.findChild<QDialog *>(QStringLiteral("diagnosticDetailsDialog"))->isAncestorOf(button));
        QVERIFY(!button->isEnabled()); button->setEnabled(true); button->click();
        auto *diagnostic = window.findChild<QDialog *>(QStringLiteral("inputVerificationWindow")); QVERIFY(diagnostic);
        QCOMPARE(diagnostic->windowTitle(), QStringLiteral("AIMe 输入诊断")); QVERIFY(diagnostic->isWindow());
        QCoreApplication::processEvents();
        QVERIFY(diagnostic->findChild<QLabel *>(QStringLiteral("inputVerificationResult"))->text().contains(QStringLiteral("验证未开始")));
        QPointer<QDialog> guard(diagnostic); diagnostic->reject();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete); QVERIFY(guard.isNull());
        QVERIFY(!window.findChild<aime::desktop::AppController *>()->inputOperationActive());
    }
    void windowVersionMatchesBuildIdentity() {
        aime::desktop::MainWindow window;
        QCOMPARE(window.windowTitle(), QStringLiteral("AIMe v2.1.2"));
        auto *title = window.findChild<QLabel *>(QStringLiteral("windowTitleLabel"));
        QVERIFY(title);
        QCOMPARE(title->text(), window.windowTitle());
    }
    void secondaryActionsKeepIntrinsicWidthsAndTechnicalDetails() {
        aime::desktop::MainWindow window; window.resize(1120, 800); window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto *target = window.findChild<QComboBox *>(QStringLiteral("benchmark_target")); QVERIFY(target);
        QCOMPARE(target->currentText(), QStringLiteral("CT 头部"));
        QCOMPARE(target->currentData().toString(), QStringLiteral("CT Head"));
        auto *tabs = window.findChild<QTabWidget *>(QStringLiteral("pageTabs"));
        tabs->setCurrentIndex(5); QCoreApplication::processEvents();
        for (const auto &option : aime::desktop::hotkeyOptions)
            for (const auto *suffix : {"RecordButton", "ClearButton"}) {
                auto *button = window.findChild<QPushButton *>(QString::fromLatin1(option.field) + QString::fromLatin1(suffix));
                QVERIFY(button); QVERIFY(button->width() <= button->sizeHint().width() + 2);
                QVERIFY(button->height() >= button->fontMetrics().height() + 8);
            }
        tabs->setCurrentIndex(3); QCoreApplication::processEvents();
        const auto sections = tabs->widget(3)->findChildren<QGroupBox *>();
        QCOMPARE(sections.size(), 4);
        QCOMPARE(sections[0]->title(), QStringLiteral("头身自适应"));
        QCOMPARE(sections[1]->title(), QStringLiteral("水平 / 垂直辅助"));
        QCOMPARE(sections[2]->title(), QStringLiteral("按键跟踪"));
        QCOMPARE(sections[3]->title(), QStringLiteral("语音提示"));
        QVERIFY(sections[2]->isAncestorOf(window.findChild<QCheckBox *>(QStringLiteral("keyTrackingCheck"))));
        QVERIFY(sections[0]->isAncestorOf(window.findChild<QSlider *>(QStringLiteral("bodyHeightSlider"))));
        for (const auto *name : {"axisXEnabled", "axisYEnabled"})
            QVERIFY(sections[1]->isAncestorOf(window.findChild<QCheckBox *>(QString::fromLatin1(name))));
        if (!aime::desktop::systemHighContrast()) for (auto *section : sections) {
            const auto image = section->grab().toImage();
            const auto background = image.pixelColor(image.width() / 2, image.height() - 10);
            double boundaryContrast = 1.0;
            for (int offset = 1; offset <= 3; ++offset)
                boundaryContrast = (std::max)(boundaryContrast,
                    contrastRatio(image.pixelColor(image.width() / 2, image.height() - offset), background));
            QVERIFY(boundaryContrast >= 3.0);
        }
        for (const auto *name : {"bodyParameterButton", "headBodyParameterButton"}) {
            auto *button = window.findChild<QPushButton *>(QString::fromLatin1(name)); QVERIFY(button);
            QVERIFY(button->isHidden());
        }
        for (const auto *name : {"applyBodyHeightButton", "discardBodyHeightButton"}) {
            auto *button = window.findChild<QPushButton *>(QString::fromLatin1(name)); QVERIFY(button);
            QVERIFY(button->width() <= button->sizeHint().width() + 2);
        }
        for (const auto &[page, names] : {std::pair{1, QStringList{QStringLiteral("openPreviewButton"), QStringLiteral("closePreviewButton")}},
                std::pair{5, QStringList{QStringLiteral("applyHotkeysButton"), QStringLiteral("cancelHotkeysButton")}},
                std::pair{6, QStringList{QStringLiteral("exportSelectedDiagnosticsButton"), QStringLiteral("errorDetailsButton")}}}) {
            tabs->setCurrentIndex(page); QCoreApplication::processEvents();
            for (const auto &name : names) {
                auto *button = window.findChild<QPushButton *>(name); QVERIFY(button);
                QVERIFY(button->width() <= button->sizeHint().width() + 2);
            }
        }
        QVERIFY(window.findChild<QLabel *>(QStringLiteral("runMaintenanceLabel")));
        const auto fixture = aime::runtime::detail::objectFromFile(aime::runtime::pathFromUtf8(AIME_STATE_FIXTURE_FILE));
        auto *state = window.runtimeState(); state->beginConnecting(QStringLiteral("state-fixture"));
        QVERIFY(state->acceptIdentity(QByteArray::fromStdString(fixture.at("identity").dump())));
        auto status = fixture.at("status"); status["capture_effective_mode"] = "primary-center";
        QVERIFY(state->acceptStatus(QByteArray::fromStdString(status.dump())));
        QVERIFY(state->cardValue(3).contains(QStringLiteral("主屏中心")));
        QVERIFY(state->groupText(5).contains(QStringLiteral("primary-center")));
    }
    void densePagesKeepContentWithinViewport() {
        aime::desktop::MainWindow window; window.resize(760, 460); window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto *tabs = window.findChild<QTabWidget *>(QStringLiteral("pageTabs"));
        tabs->setCurrentIndex(4); QCoreApplication::processEvents();
        auto *body = window.findChild<QScrollArea *>(QStringLiteral("benchmarkTestScroll")); QVERIFY(body);
        auto *configuration = window.findChild<QGroupBox *>(QStringLiteral("benchmarkConfiguration")); QVERIFY(configuration);
        auto *session = window.findChild<QGroupBox *>(QStringLiteral("benchmarkSession")); QVERIFY(session);
        QTRY_VERIFY(configuration->y() < session->y());
        QVERIFY(session->findChild<QProgressBar *>()->isHidden());
        QVERIFY(window.findChild<QPushButton *>(QStringLiteral("benchmarkCurrentReportButton"))->isHidden());
        QLabel *hint = nullptr;
        for (auto *label : configuration->findChildren<QLabel *>())
            if (label->text().startsWith(QStringLiteral("测试前确认"))) hint = label;
        QVERIFY(hint);
        QTRY_VERIFY2(hint->mapTo(body->viewport(), QPoint{}).x() + hint->width() <= body->viewport()->width(),
            qPrintable(QStringLiteral("hint right=%1, viewport=%2, body=%3, horizontal=%4")
                .arg(hint->mapTo(body->viewport(), QPoint{}).x() + hint->width()).arg(body->viewport()->width())
                .arg(body->widget()->width()).arg(body->horizontalScrollBar()->maximum())));
        QCOMPARE(body->horizontalScrollBar()->maximum(), 0);
        body->ensureVisible(hint->mapTo(body->widget(), hint->rect().center()).x(),
            hint->mapTo(body->widget(), hint->rect().center()).y(), hint->width() / 2, hint->height() / 2);
        QTRY_VERIFY(body->viewport()->rect().contains(QRect(hint->mapTo(body->viewport(), QPoint{}), hint->size())));
        tabs->setCurrentIndex(2); QCoreApplication::processEvents();
        aimer::TrackingConfig config;
        QVERIFY(window.parameterEditModel()->updateRuntimeSnapshot(QStringLiteral("dense-ui-fixture"), 1, config.defaultValues()));
        QCoreApplication::processEvents();
        auto *table = window.findChild<QTableView *>(QStringLiteral("parameterTable")); QVERIFY(table);
        auto *scroll = window.findChild<QScrollArea *>(QStringLiteral("trackingContentScroll")); QVERIFY(scroll);
        scroll->verticalScrollBar()->setValue(0);
        QTRY_VERIFY(scroll->viewport()->rect().contains(QRect(table->mapTo(scroll->viewport(), QPoint{}), table->size())));
        for (const int column : {0, 1, 2})
            QTRY_VERIFY(table->columnViewportPosition(column) + table->columnWidth(column) <= table->viewport()->width());
        QVERIFY(table->horizontalScrollBar()->maximum() > 0);
        QCOMPARE(table->model()->columnCount(), 5);
        auto *proxy = qobject_cast<QSortFilterProxyModel *>(table->model()); QVERIFY(proxy);
        QModelIndex grid;
        for (int row = 0; row < proxy->rowCount(); ++row) {
            const auto index = proxy->index(row, aime::desktop::ParameterTableModel::DraftColumn);
            if (index.data(aime::desktop::ParameterTableModel::ParameterNameRole).toString() == QStringLiteral("gmc.grid_size")) grid = index;
        }
        QVERIFY(grid.isValid()); table->setCurrentIndex(grid); table->scrollTo(grid); table->setFocus();
        QTest::keyClick(table, Qt::Key_F2); QTRY_VERIFY(table->findChild<QLineEdit *>());
        auto *editor = table->findChild<QLineEdit *>();
        QVERIFY(table->viewport()->rect().contains(QRect(editor->mapTo(table->viewport(), QPoint{}), editor->size())));
        editor->selectAll(); QTest::keyClicks(editor, "5"); QTest::keyClick(editor, Qt::Key_Return);
        QTRY_COMPARE(std::get<std::int64_t>(*window.parameterEditModel()->draftValue("gmc.grid_size")), std::int64_t{5});
        window.resize(1120, 800); QCoreApplication::processEvents();
        QTRY_COMPARE(table->columnWidth(0), 360);
        table->setColumnWidth(0, 400); window.resize(1160, 800); QCoreApplication::processEvents();
        QTRY_COMPARE(table->columnWidth(0), 400);
    }
    void narrowParameterColumnsFollowFilterViewport() {
        aime::desktop::MainWindow window; window.resize(760, 460); window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto *tabs = window.findChild<QTabWidget *>(QStringLiteral("pageTabs"));
        QVERIFY(tabs);
        tabs->setCurrentIndex(2);
        aimer::TrackingConfig config;
        QVERIFY(window.parameterEditModel()->updateRuntimeSnapshot(QStringLiteral("filter-ui-fixture"), 1, config.defaultValues()));
        auto *table = window.findChild<QTableView *>(QStringLiteral("parameterTable"));
        auto *search = window.findChild<QLineEdit *>(QStringLiteral("parameterSearch"));
        QVERIFY(table && search);
        search->setText(QStringLiteral("模型输入宽度"));
        QTRY_COMPARE(table->model()->rowCount(), 1);
        QTRY_VERIFY(!table->verticalScrollBar()->isVisible());
        window.resize(780, 460); QCoreApplication::processEvents();
        search->clear();
        QTRY_COMPARE(table->model()->rowCount(), 133);
        QTRY_VERIFY(table->verticalScrollBar()->isVisible());
        for (const int column : {0, 1, 2})
            QTRY_VERIFY(table->columnViewportPosition(column) + table->columnWidth(column) <= table->viewport()->width());
    }
    void workingAreaKeepsFourParameterRowsAndKeyboardTools() {
        aime::desktop::MainWindow window; window.resize(760, 460); window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        const auto metricValues = window.findChildren<QLabel *>(QStringLiteral("metricValue"));
        QCOMPARE(metricValues.size(), 4);
        for (auto *value : metricValues) {
            QVERIFY(value->property("metricUnavailable").toBool());
            QCOMPARE(value->font().pointSizeF(), window.font().pointSizeF());
            QVERIFY(!value->accessibleDescription().isEmpty());
        }
        auto *tabs = window.findChild<QTabWidget *>(QStringLiteral("pageTabs")); QVERIFY(tabs);
        tabs->setCurrentIndex(2);
        aimer::TrackingConfig config;
        QVERIFY(window.parameterEditModel()->updateRuntimeSnapshot(QStringLiteral("working-area-fixture"), 1, config.defaultValues()));
        auto *runtimeStatus = window.findChild<QLabel *>(QStringLiteral("parameterRuntimeStatus")); QVERIFY(runtimeStatus);
        auto *refresh = window.findChild<QPushButton *>(QStringLiteral("refreshParametersButton")); QVERIFY(refresh);
        QVERIFY(window.parameterEditModel()->runtimeConnected());
        QVERIFY(runtimeStatus->text().contains(QStringLiteral("当前运行值已载入"))); QVERIFY(refresh->isEnabled());
        window.runtimeState()->setConnection(aime::desktop::RuntimeStateModel::Connection::ConnectionLost);
        QVERIFY(!window.parameterEditModel()->runtimeConnected());
        QVERIFY(runtimeStatus->text().contains(QStringLiteral("历史快照"))); QVERIFY(!refresh->isEnabled());
        QVERIFY(window.parameterEditModel()->hasRuntimeSnapshot());
        QVERIFY(*window.parameterEditModel()->currentValues() == config.defaultValues());
        auto *body = window.findChild<QScrollArea *>(QStringLiteral("trackingContentScroll"));
        auto *table = window.findChild<QTableView *>(QStringLiteral("parameterTable"));
        auto *tools = window.findChild<QPushButton *>(QStringLiteral("trackingFilesButton"));
        auto *files = window.findChild<QWidget *>(QStringLiteral("trackingFiles"));
        QVERIFY(body && table && tools && files);
        QTRY_VERIFY(tools->isVisible() && files->isHidden());
        QTRY_VERIFY2(table->viewport()->height() >= table->verticalHeader()->defaultSectionSize() * 4,
            qPrintable(QStringLiteral("viewport %1; row %2; table %3; header %4; body %5")
                .arg(table->viewport()->height()).arg(table->verticalHeader()->defaultSectionSize())
                .arg(table->height()).arg(table->horizontalHeader()->height()).arg(body->viewport()->height())));
        body->ensureWidgetVisible(table);
        QTRY_VERIFY2(body->viewport()->rect().contains(QRect(table->mapTo(body->viewport(), QPoint{}), table->size())),
            qPrintable(QStringLiteral("table %1,%2 %3x%4; viewport %5x%6; scroll %7")
                .arg(table->mapTo(body->viewport(), QPoint{}).x()).arg(table->mapTo(body->viewport(), QPoint{}).y())
                .arg(table->width()).arg(table->height()).arg(body->viewport()->width()).arg(body->viewport()->height())
                .arg(body->verticalScrollBar()->value())));
        tools->setFocus(); QTest::keyClick(tools, Qt::Key_Space);
        QTRY_VERIFY(files->isVisible());
        auto *importButton = window.findChild<QPushButton *>(QStringLiteral("importTrackingProfileButton")); QVERIFY(importButton);
        body->ensureWidgetVisible(importButton);
        QTRY_VERIFY(body->viewport()->rect().contains(QRect(importButton->mapTo(body->viewport(), QPoint{}), importButton->size())));
        QVERIFY(window.grab().save(QString::fromUtf8(AIME_GUI_TEST_ARTIFACT_DIR)
            + QStringLiteral("/UI-tracking-files-dpr%1.png").arg(window.devicePixelRatioF())));
        body->verticalScrollBar()->setValue(body->verticalScrollBar()->maximum());
        QCoreApplication::processEvents();
        QVERIFY(window.grab().save(QString::fromUtf8(AIME_GUI_TEST_ARTIFACT_DIR)
            + QStringLiteral("/UI-tracking-files-bottom-dpr%1.png").arg(window.devicePixelRatioF())));
        QTest::keyClick(tools, Qt::Key_Space); QTRY_VERIFY(files->isHidden());
        window.resize(1120, 800);
        QTRY_VERIFY(files->isVisible() && tools->isHidden());
    }
    void runPrimaryActionUsesOnlyFreshConfirmedState() {
        aime::desktop::MainWindow window;
        const auto fixture = aime::runtime::detail::objectFromFile(aime::runtime::pathFromUtf8(AIME_STATE_FIXTURE_FILE));
        auto *state = window.runtimeState(); state->beginConnecting(QStringLiteral("state-fixture"));
        QVERIFY(state->acceptIdentity(QByteArray::fromStdString(fixture.at("identity").dump())));
        auto status = fixture.at("status"); status["running"] = true; status["paused"] = true;
        QVERIFY(state->acceptStatus(QByteArray::fromStdString(status.dump())));
        QVERIFY(window.findChild<QPushButton *>(QStringLiteral("resumeCoreButton"))->property("primaryAction").toBool());
        status["paused"] = false;
        QVERIFY(state->acceptStatus(QByteArray::fromStdString(status.dump())));
        QVERIFY(window.findChild<QPushButton *>(QStringLiteral("pauseCoreButton"))->property("primaryAction").toBool());
        QVERIFY(!window.findChild<QPushButton *>(QStringLiteral("resumeCoreButton"))->property("primaryAction").toBool());
        state->setConnection(aime::desktop::RuntimeStateModel::Connection::Disconnected);
        QVERIFY(window.findChild<QPushButton *>(QStringLiteral("connectCoreButton"))->property("primaryAction").toBool());
        QVERIFY(!window.findChild<QPushButton *>(QStringLiteral("pauseCoreButton"))->property("primaryAction").toBool());
        QVERIFY(!window.findChild<QPushButton *>(QStringLiteral("resumeCoreButton"))->isEnabled());
    }
    void compactPagesExposeActionsAndHeaderWithoutScrolling() {
        aime::desktop::MainWindow window; window.resize(760, 460); window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto *tabs = window.findChild<QTabWidget *>(QStringLiteral("pageTabs")); QVERIFY(tabs);
        auto *summary = window.findChild<QScrollArea *>(QStringLiteral("summaryArea")); QVERIFY(summary);
        QTRY_COMPARE(summary->verticalScrollBar()->maximum(), 0);
        QCOMPARE(summary->horizontalScrollBar()->maximum(), 0);
        for (int index = 0; index < tabs->count(); ++index) {
            tabs->setCurrentIndex(index); QCoreApplication::processEvents();
            auto *page = qobject_cast<QScrollArea *>(tabs->widget(index)); QVERIFY(page);
            auto *heading = page->findChild<QLabel *>(page->objectName() + QStringLiteral("Title")); QVERIFY(heading);
            QVERIFY(!heading->isVisible());
            QVERIFY(page->viewport()->height() >= page->fontMetrics().height() * 8);
        }
        tabs->setCurrentIndex(0); QCoreApplication::processEvents();
        auto *run = window.findChild<QScrollArea *>(QStringLiteral("runPage"));
        run->verticalScrollBar()->setValue(0); QCoreApplication::processEvents();
        auto *connect = window.findChild<QPushButton *>(QStringLiteral("connectCoreButton")); QVERIFY(connect);
        QVERIFY(run->viewport()->rect().contains(QRect(connect->mapTo(run->viewport(), QPoint{}), connect->size())));
        window.resize(1120, 800); tabs->setCurrentIndex(1); QCoreApplication::processEvents();
        QCOMPARE(window.findChild<QGridLayout *>(QStringLiteral("previewOptionsLayout"))->property("columns").toInt(), 2);
    }
    void completeTrackingDraftRemainsVisibleAndKeyboardCancellable() {
        aime::desktop::MainWindow window; window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto *tabs = window.findChild<QTabWidget *>(QStringLiteral("pageTabs")); QVERIFY(tabs);
        tabs->setCurrentWidget(window.findChild<QWidget *>(QStringLiteral("trackingPage")));
        auto *model = window.parameterEditModel(); QVERIFY(model);
        aimer::TrackingConfig config;
        QVERIFY(model->loadSavedDraft(config.defaultValues(), true));
        QCOMPARE(model->dirtyCount(), 0); QVERIFY(model->hasDraft());
        auto *status = window.findChild<QLabel *>(QStringLiteral("parameterDraftStatus")); QVERIFY(status);
        auto *discard = window.findChild<QPushButton *>(QStringLiteral("cancelDraftButton")); QVERIFY(discard);
        QVERIFY(status->text().contains(QStringLiteral("完整跟踪草稿")));
        QVERIFY(discard->isEnabled());
        auto current = config.defaultValues(); current["motion.ocm_history_capacity"] = std::int64_t{14};
        QVERIFY(model->updateRuntimeSnapshot(QStringLiteral("new-core"), 1, current));
        QCOMPARE(model->draftValues(), config.defaultValues()); QVERIFY(model->hasConflicts());
        QCoreApplication::processEvents();
        QVERIFY(status->text().contains(QStringLiteral("Core 已更新")));
        QVERIFY(window.grab().save(QString::fromUtf8(AIME_GUI_TEST_ARTIFACT_DIR)
            + QStringLiteral("/S2b-complete-draft-conflict.png")));
        if (qEnvironmentVariableIsSet("AIME_UI_CAPTURE_MS"))
            QTest::qWait((std::min)(30000, (std::max)(0, qEnvironmentVariableIntValue("AIME_UI_CAPTURE_MS"))));
        discard->setFocus(); QTest::keyClick(discard, Qt::Key_Space);
        QVERIFY(!model->hasDraft()); QVERIFY(!discard->isEnabled());
        QCOMPARE(model->draftValues(), current);
    }
    void statusPresentation() {
        QWidget root; QLabel label(&root); label.setProperty("role", "secondary");
        label.setText(QStringLiteral("校验失败，请调整输入"));
        aime::desktop::statusProperties(&label, QStringLiteral("error"));
        QVERIFY(label.text().startsWith(QStringLiteral("✕ ")));
        QCOMPARE(label.font().pointSizeF(), root.font().pointSizeF());
        const auto text = label.text(); aime::desktop::statusProperties(&label, QStringLiteral("error"));
        QCOMPARE(label.text(), text);
        label.setTextInteractionFlags(Qt::TextSelectableByKeyboard); label.setSelection(2, 3);
        const auto selection = label.selectedText();
        aime::desktop::setStatusText(&label, QStringLiteral("校验失败，请调整输入"));
        aime::desktop::statusProperties(&label, QStringLiteral("error"));
        QCOMPARE(label.selectedText(), selection);
        label.setText(QStringLiteral("请求尚未确认"));
        aime::desktop::statusProperties(&label, QStringLiteral("warning"), true, true);
        QVERIFY(label.text().startsWith(QStringLiteral("⌛ ")));
        QVERIFY(label.property("pending").toBool()); QVERIFY(label.property("dirty").toBool());
        label.setText(QStringLiteral("已确认保存"));
        aime::desktop::statusProperties(&label, QStringLiteral("success"));
        QVERIFY(label.text().startsWith(QStringLiteral("✓ ")));
        QVERIFY(!label.property("pending").toBool()); QVERIFY(!label.property("dirty").toBool());
        QCOMPARE(label.accessibleDescription(), label.text());
    }
    void nativeHighContrast() {
        if (qEnvironmentVariable("AIME_TEST_SYSTEM_HIGH_CONTRAST") != QStringLiteral("1"))
            QSKIP("System contrast validation is explicitly invoked separately");
        HIGHCONTRASTW before = {sizeof(HIGHCONTRASTW)};
        QVERIFY(SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(before), &before, 0));
        const auto schemeText = before.lpszDefaultScheme ? QString::fromWCharArray(before.lpszDefaultScheme) : QString{};
        auto scheme = schemeText.toStdWString(); before.lpszDefaultScheme = scheme.data();
        QSaveFile original(QString::fromUtf8(AIME_GUI_TEST_ARTIFACT_DIR) + QStringLiteral("/A28-high-contrast-original.json"));
        QVERIFY(original.open(QIODevice::WriteOnly));
        const auto state = QJsonDocument(QJsonObject{{QStringLiteral("flags"), static_cast<int>(before.dwFlags)}, {QStringLiteral("scheme"), schemeText}}).toJson();
        QCOMPARE(original.write(state), state.size()); QVERIFY(original.commit());
        bool restored = false;
        const auto cleanup = qScopeGuard([&] {
            if (!restored && !SystemParametersInfoW(SPI_SETHIGHCONTRAST, sizeof(before), &before, SPIF_SENDCHANGE))
                qWarning() << "Restore Windows contrast failed" << GetLastError();
            aime::desktop::applyTheme(*qApp, (before.dwFlags & HCF_HIGHCONTRASTON) != 0);
        });
        aime::desktop::MainWindow window; window.resize(920, 760); window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto enabled = before; enabled.dwFlags |= HCF_HIGHCONTRASTON;
        QVERIFY(SystemParametersInfoW(SPI_SETHIGHCONTRAST, sizeof(enabled), &enabled, SPIF_SENDCHANGE));
        QTRY_VERIFY(aime::desktop::systemHighContrast());
        QTRY_VERIFY(qApp->styleSheet().isEmpty());
        QVERIFY(!qApp->property("aimeDarkTheme").toBool());
        const auto nativeColor = GetSysColor(COLOR_BTNFACE);
        QCOMPARE(qApp->palette().color(QPalette::Window), QColor(GetRValue(nativeColor), GetGValue(nativeColor), GetBValue(nativeColor)));
        auto *table = window.findChild<QTableView *>(QStringLiteral("parameterTable"));
        const auto nativeBase = GetSysColor(COLOR_WINDOW);
        QCOMPARE(table->palette().color(QPalette::Base), QColor(GetRValue(nativeBase), GetGValue(nativeBase), GetBValue(nativeBase)));
        auto *tabs = window.findChild<QTabWidget *>(QStringLiteral("pageTabs"));
        for (int page = 0; page < tabs->count(); ++page) {
            tabs->setCurrentIndex(page); QCoreApplication::processEvents();
            auto *scroll = qobject_cast<QScrollArea *>(tabs->widget(page)); QVERIFY(scroll);
            scroll->setFocus(Qt::TabFocusReason); QTest::keyClick(scroll, Qt::Key_Tab);
            QVERIFY(window.focusWidget()); QVERIFY(QAccessible::queryAccessibleInterface(window.focusWidget()));
            QVERIFY(window.grab().save(QString::fromUtf8(AIME_GUI_TEST_ARTIFACT_DIR) + QStringLiteral("/A28-HighContrast-page%1.png").arg(page)));
        }
        QVERIFY(SystemParametersInfoW(SPI_SETHIGHCONTRAST, sizeof(before), &before, SPIF_SENDCHANGE));
        restored = true;
        QTRY_COMPARE(aime::desktop::systemHighContrast(), (before.dwFlags & HCF_HIGHCONTRASTON) != 0);
        qInfo() << "A28 native contrast enabled and original flag restored";
    }
    void tokenContrast() {
        for (const auto *background : {"#101214", "#181B1F", "#20242A", "#252B33"}) {
            for (const auto *text : {"#F2F4F7", "#ABB3BF", "#69D39B", "#F5C16C", "#FF9B92"})
                QVERIFY(contrastRatio(QColor(QString::fromLatin1(text)), QColor(QString::fromLatin1(background))) >= 4.5);
            for (const auto *boundary : {"#697789", "#91B5FF"})
                QVERIFY(contrastRatio(QColor(QString::fromLatin1(boundary)), QColor(QString::fromLatin1(background))) >= 3.0);
        }
        QCOMPARE(qApp->palette().color(QPalette::Window), QColor(QStringLiteral("#101214")));
        QCOMPARE(qApp->palette().color(QPalette::Highlight), QColor(QStringLiteral("#91B5FF")));
        for (const auto *state : {"#69D39B", "#F5C16C", "#FF9B92", "#697789", "#91B5FF"})
            QVERIFY(qApp->styleSheet().contains(QString::fromLatin1(state)));
    }
    void checkBoxBoundaryAndKeyboard() {
        QMainWindow window;
        window.setObjectName(QStringLiteral("mainWindow"));
        auto *check = new QCheckBox(QStringLiteral("跟随最新"), &window);
        check->setAccessibleName(check->text());
        window.setCentralWidget(check);
        window.resize(240, 80); window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QStyleOptionButton option; option.initFrom(check);
        const auto indicator = check->style()->subElementRect(QStyle::SE_CheckBoxIndicator, &option, check);
        QVERIFY(indicator.isValid());
        const auto image = check->grab().toImage();
        const auto dpr = image.devicePixelRatio();
        qInfo() << "checkbox indicator" << indicator << "DPR" << dpr;
        QVERIFY(image.save(QString::fromUtf8(AIME_GUI_TEST_ARTIFACT_DIR) +
                           QStringLiteral("/checkbox-enabled-dpr%1.png").arg(dpr)));
        const auto background = check->palette().color(QPalette::Button);
        int boundaryPixels = 0;
        for (int y = static_cast<int>(std::floor(indicator.top() * dpr)); y < static_cast<int>(std::ceil((indicator.top() + 2) * dpr)); ++y)
            for (int x = static_cast<int>(std::floor(indicator.left() * dpr)); x < static_cast<int>(std::ceil((indicator.right() + 1) * dpr)); ++x)
                if (contrastRatio(image.pixelColor(x, y), background) >= 3.0) ++boundaryPixels;
        QVERIFY(boundaryPixels >= indicator.width() / 2);
        QSignalSpy clicked(check, &QCheckBox::clicked);
        check->setFocus(Qt::TabFocusReason);
        QTest::keyClick(check, Qt::Key_Space);
        QVERIFY(check->isChecked()); QCOMPARE(clicked.size(), 1);
        const QRect physicalIndicator(qRound(indicator.x() * dpr), qRound(indicator.y() * dpr),
                                      qRound(indicator.width() * dpr), qRound(indicator.height() * dpr));
        QVERIFY(check->grab().toImage().copy(physicalIndicator) != image.copy(physicalIndicator));
        auto *accessible = QAccessible::queryAccessibleInterface(check);
        QVERIFY(accessible); QVERIFY(accessible->state().checked);
        QTest::keyClick(check, Qt::Key_Space);
        QVERIFY(!check->isChecked()); QCOMPARE(clicked.size(), 2);
        check->setEnabled(false);
        QTest::keyClick(check, Qt::Key_Space);
        QVERIFY(!check->isChecked()); QCOMPARE(clicked.size(), 2);
        QVERIFY(accessible->state().disabled);
        QVERIFY(check->grab().toImage() != image);
        QVERIFY(window.grab().save(QString::fromUtf8(AIME_GUI_TEST_ARTIFACT_DIR) +
                                  QStringLiteral("/checkbox-boundary-dpr%1.png").arg(dpr)));
    }
    void themeRestoreAndIdempotence() {
        const auto darkFont = qApp->font();
        const auto nativeStyle = qApp->property("aimeNativeStyle").toString();
        const auto nativePalette = qApp->property("aimeNativePalette").value<QPalette>();
        aime::desktop::applyTheme(*qApp, true);
        QVERIFY(qApp->styleSheet().isEmpty());
        QCOMPARE(qApp->style()->objectName(), nativeStyle);
        if (!aime::desktop::systemHighContrast()) QCOMPARE(qApp->palette(), nativePalette);
        aime::desktop::applyTheme(*qApp, false);
        QCOMPARE(qApp->font(), darkFont);
        aime::desktop::applyTheme(*qApp, false);
        QCOMPARE(qApp->font(), darkFont);
    }
    void uiAcceptanceMatrix_data() {
        QTest::addColumn<QSize>("physicalWorkArea");
        QTest::addColumn<double>("fontScale");
        QTest::addColumn<bool>("nativeTheme");
        for (const auto &size : {QSize(1920, 1080), QSize(1366, 768), QSize(1280, 720)})
            for (const auto scale : {1.0, 1.5})
                for (const auto native : {false, true}) {
                    const auto name = QStringLiteral("%1x%2-font%3-%4").arg(size.width()).arg(size.height()).arg(scale).arg(native ? QStringLiteral("native") : QStringLiteral("dark")).toLatin1();
                    QTest::newRow(name.constData()) << size << scale << native;
                }
    }
    void uiAcceptanceMatrix() {
        QFETCH(QSize, physicalWorkArea); QFETCH(double, fontScale); QFETCH(bool, nativeTheme);
        aime::desktop::applyTheme(*qApp, nativeTheme);
        const auto font = qApp->font(); auto enlarged = font; enlarged.setPointSizeF(font.pointSizeF() * fontScale);
        qApp->setFont(enlarged);
        const auto restore = qScopeGuard([font] { qApp->setFont(font); aime::desktop::applyTheme(*qApp, false); });
        aime::desktop::MainWindow window; window.show(); QVERIFY(QTest::qWaitForWindowExposed(&window));
        const auto dpr = window.devicePixelRatioF();
        const auto expected = qEnvironmentVariable("AIME_EXPECT_DPR");
        if (!expected.isEmpty()) QCOMPARE(dpr, expected.toDouble());
        const QSize workArea(static_cast<int>(physicalWorkArea.width() / dpr), static_cast<int>((physicalWorkArea.height() - 48) / dpr));
        const auto available = window.screen()->availableGeometry().size();
        const auto clientLimit = workArea.boundedTo(available) -
            (window.frameGeometry().size() - window.size());
        qInfo() << "UI matrix requested work area" << workArea
                << "actual work area" << available << "client limit" << clientLimit;
        window.resize(QSize(1120, 860).boundedTo(clientLimit)); QCoreApplication::processEvents();
        QCOMPARE(window.size(), QSize(1120, 860).boundedTo(clientLimit));
        auto *tabs = window.findChild<QTabWidget *>(QStringLiteral("pageTabs")); QVERIFY(tabs);
        QVERIFY2(tabs->height() > 40, qPrintable(QString::number(tabs->height())));
        for (const auto *name : {"connectCoreButton", "startCoreButton", "stopCoreButton", "pauseCoreButton", "resumeCoreButton"}) {
            auto *button = window.findChild<QPushButton *>(QString::fromLatin1(name)); QVERIFY(button);
            window.findChild<QScrollArea *>(QStringLiteral("runPage"))->ensureWidgetVisible(button);
            QCoreApplication::processEvents();
            const auto rect = QRect(button->mapTo(&window, QPoint{}), button->size());
            QVERIFY2(window.rect().contains(rect), name);
            QVERIFY(button->height() >= button->fontMetrics().height() + 8);
            QVERIFY(button->height() >= 36);
            auto *accessible = QAccessible::queryAccessibleInterface(button); QVERIFY(accessible);
            QVERIFY(!accessible->text(QAccessible::Name).isEmpty());
        }
        for (int page = 0; page < tabs->count(); ++page) {
            tabs->setCurrentIndex(page); QCoreApplication::processEvents();
            auto *benchmarkViews = page == 4 ? window.findChild<QTabWidget *>(QStringLiteral("benchmarkViews")) : nullptr;
            const int viewCount = benchmarkViews ? benchmarkViews->count() : 1;
            for (int viewIndex = 0; viewIndex < viewCount; ++viewIndex) {
                if (benchmarkViews) { benchmarkViews->setCurrentIndex(viewIndex); QCoreApplication::processEvents(); }
                auto *scroll = qobject_cast<QScrollArea *>(tabs->widget(page)); QVERIFY(scroll);
                auto *heading = scroll->findChild<QLabel *>(scroll->objectName() + QStringLiteral("Title")); QVERIFY(heading);
                QCOMPARE(heading->text(), tabs->tabText(page));
                if (scroll->objectName() == QStringLiteral("trackingPage")) {
                    auto *bodyScroll = scroll->findChild<QScrollArea *>(QStringLiteral("trackingContentScroll")); QVERIFY(bodyScroll);
                    auto *filesButton = scroll->findChild<QPushButton *>(QStringLiteral("trackingFilesButton")); QVERIFY(filesButton);
                    if (filesButton->isVisible()) filesButton->setChecked(true);
                    for (const auto *name : {"importTrackingProfileButton", "exportSavedProfileButton",
                            "restoreTrackingDefaultsButton", "importV1SettingsButton"}) {
                        auto *button = scroll->findChild<QPushButton *>(QString::fromLatin1(name)); QVERIFY(button);
                        QTRY_VERIFY2_WITH_TIMEOUT((bodyScroll->ensureWidgetVisible(button),
                            bodyScroll->viewport()->rect().contains(QRect(button->mapTo(bodyScroll->viewport(), QPoint{}), button->size()))),
                            qPrintable(QStringLiteral("%1: button %2x%3 at %4,%5; inner viewport %6x%7")
                                .arg(QString::fromLatin1(name)).arg(button->width()).arg(button->height())
                                .arg(button->mapTo(bodyScroll->viewport(), QPoint{}).x()).arg(button->mapTo(bodyScroll->viewport(), QPoint{}).y())
                                .arg(bodyScroll->viewport()->width()).arg(bodyScroll->viewport()->height())), 3000);
                        const QRect rect(button->mapTo(bodyScroll->viewport(), QPoint{}), button->size());
                        QVERIFY2(bodyScroll->viewport()->rect().contains(rect),
                            qPrintable(QStringLiteral("%1: button [%2,%3 %4x%5], viewport %6x%7")
                                .arg(QString::fromLatin1(name)).arg(rect.x()).arg(rect.y())
                                .arg(rect.width()).arg(rect.height()).arg(bodyScroll->viewport()->width())
                                .arg(bodyScroll->viewport()->height())));
                        QVERIFY(button->height() >= button->fontMetrics().height() + 8);
                        QVERIFY(!button->accessibleName().isEmpty()); QVERIFY(!button->accessibleDescription().isEmpty());
                    }
                    if (filesButton->isVisible()) filesButton->setChecked(false);
                }
                if (scroll->objectName() == QStringLiteral("otherFeaturesPage")) {
                    for (const auto *name : {"axisXEnabled", "axisYEnabled"}) {
                        auto *check = scroll->findChild<QCheckBox *>(QString::fromLatin1(name)); QVERIFY(check);
                        scroll->ensureWidgetVisible(check); QCoreApplication::processEvents();
                        QVERIFY(scroll->viewport()->rect().contains(QRect(check->mapTo(scroll->viewport(), QPoint{}), check->size())));
                        QVERIFY(!check->accessibleName().isEmpty()); QVERIFY(!check->accessibleDescription().isEmpty());
                    }
                    for (const auto *axis : {"X", "Y"}) {
                        const auto prefix = QStringLiteral("axis") + QString::fromLatin1(axis);
                        for (const auto *suffix : {"RatioEditor", "ApplyButton", "DiscardButton"}) {
                            auto *control = scroll->findChild<QWidget *>(prefix + QString::fromLatin1(suffix)); QVERIFY(control);
                            // QLineEdit exposes a cursor rectangle; acceptance checks the entire control.
                            const auto center = control->mapTo(scroll->widget(), control->rect().center());
                            scroll->ensureVisible(center.x(), center.y(), (control->width() + 1) / 2 + 4, (control->height() + 1) / 2 + 4);
                            QCoreApplication::processEvents();
                            const QRect rect(control->mapTo(scroll->viewport(), QPoint{}), control->size());
                            QVERIFY2(scroll->viewport()->rect().contains(rect),
                                qPrintable(QStringLiteral("%1: [%2,%3 %4x%5], viewport %6x%7")
                                    .arg(control->objectName()).arg(rect.x()).arg(rect.y()).arg(rect.width()).arg(rect.height())
                                    .arg(scroll->viewport()->width()).arg(scroll->viewport()->height())));
                            QVERIFY(!control->accessibleName().isEmpty()); QVERIFY(!control->accessibleDescription().isEmpty());
                        }
                    }
                }
                QVERIFY(heading->font().pointSizeF() > scroll->font().pointSizeF());
                QVERIFY2(scroll->viewport()->height() >= scroll->fontMetrics().height() * 2,
                    qPrintable(QStringLiteral("page%1 viewport%2 line%3").arg(page).arg(scroll->viewport()->height()).arg(scroll->fontMetrics().height())));
                QList<QWidget *> visited;
                for (auto *widget : scroll->widget()->findChildren<QWidget *>()) {
                    if (!widget->isVisibleTo(scroll->widget()) || !widget->isEnabled() || !(widget->focusPolicy() & Qt::TabFocus)) continue;
                    if (qobject_cast<QLabel *>(widget) || qobject_cast<QAbstractScrollArea *>(widget->parentWidget())) continue;
                    auto *target = scroll;
                    for (auto *parent = widget->parentWidget(); parent && parent != scroll; parent = parent->parentWidget()) {
                        if (auto *inner = qobject_cast<QScrollArea *>(parent)) { target = inner; break; }
                    }
                    target->ensureWidgetVisible(widget); QCoreApplication::processEvents();
                    const QRect rect(widget->mapTo(target->viewport(), QPoint{}), widget->size());
                    QVERIFY2(target->viewport()->rect().intersects(rect), qPrintable(widget->objectName()));
                    auto *accessible = QAccessible::queryAccessibleInterface(widget); QVERIFY(accessible);
                    visited.append(widget);
                }
                auto *first = visited.isEmpty() ? static_cast<QWidget *>(scroll) : visited.first();
                first->setFocus(Qt::TabFocusReason);
                QSet<QWidget *> chain;
                auto *current = first;
                for (int step = 0; step < 512; ++step) {
                    QTest::keyClick(current, Qt::Key_Tab); QCoreApplication::processEvents();
                    current = window.focusWidget(); QVERIFY(current); QVERIFY(current->isEnabled());
                    if (chain.contains(current)) break;
                    chain.insert(current);
                }
                QVERIFY(chain.size() > 1);
                for (auto *widget : visited) {
                    if (widget->focusProxy()) widget = widget->focusProxy();
                    QVERIFY2(chain.contains(widget), qPrintable(widget->objectName()));
                }
                QCOMPARE(tabs->currentIndex(), page);
                scroll->verticalScrollBar()->setValue(0); scroll->horizontalScrollBar()->setValue(0);
                QCoreApplication::processEvents();
                const auto label = qEnvironmentVariable("AIME_UI_MATRIX_LABEL", QStringLiteral("native-dpi"));
                const auto file = QString::fromUtf8(AIME_GUI_TEST_ARTIFACT_DIR)
                    + QStringLiteral("/A28-%1-%2-page%3%4.png").arg(label, QString::fromLatin1(QTest::currentDataTag())).arg(page)
                        .arg(benchmarkViews && viewIndex == 1 ? QStringLiteral("-report") : QString{});
                QVERIFY(window.grab().save(file));
            }
        }
        qInfo() << "A28 matrix" << QTest::currentDataTag() << "DPR" << dpr << "logical client" << window.size()
            << "body_pt" << enlarged.pointSizeF();
    }
    void mixedScreens() {
        const auto screens = QGuiApplication::screens();
        if (screens.size() < 2) QSKIP("Only one display is available");
        aime::desktop::MainWindow window; window.show(); QVERIFY(QTest::qWaitForWindowExposed(&window));
        for (auto *screen : screens) {
            window.windowHandle()->setScreen(screen);
            const auto available = screen->availableGeometry();
            window.resize(QSize(760, 460).boundedTo(available.size() - (window.frameGeometry().size() - window.size())));
            window.move(available.topLeft() + QPoint(30, 30));
            QTRY_COMPARE(window.screen(), screen);
            QTRY_COMPARE(window.devicePixelRatioF(), screen->devicePixelRatio());
            QVERIFY(window.findChild<QTabWidget *>(QStringLiteral("pageTabs"))->height() > 40);
            qInfo() << "A28 display" << screen->name() << "DPR" << window.devicePixelRatioF() << "client" << window.size();
        }
    }
    void connectionAndErrorStates() {
        aime::desktop::MainWindow window; window.resize(760, 460); window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        window.activateWindow(); QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *busy = window.findChild<QProgressBar *>(QStringLiteral("connectingProgress")); QVERIFY(busy);
        window.runtimeState()->beginConnecting(QStringLiteral("self-test"));
        QVERIFY(busy->isVisible()); QCOMPARE(busy->maximum(), 0);
        QVERIFY(window.findChild<QLabel *>(QStringLiteral("connectionState"))->property("pending").toBool());
        window.findChild<aime::desktop::AppController *>()->errorOccurred(QStringLiteral("CONTROL_AUTHENTICATION"), QStringLiteral("control-request"));
        auto *banner = window.findChild<QLabel *>(QStringLiteral("instanceErrorBanner")); QVERIFY(banner->isVisible());
        QVERIFY(banner->text().contains(QStringLiteral("下一步"))); QCOMPARE(banner->textFormat(), Qt::PlainText);
        QVERIFY(banner->text().contains(QStringLiteral("身份验证未通过")));
        QVERIFY(banner->text().contains(QStringLiteral("诊断（Ctrl+7）")));
        QCOMPARE(banner->text().count(QLatin1Char('\n')), 1);
        QTest::keyClick(&window, Qt::Key_7, Qt::ControlModifier);
        QTRY_COMPARE(window.findChild<QTabWidget *>(QStringLiteral("pageTabs"))->currentWidget()->objectName(), QStringLiteral("diagnosticsPage"));
        auto *view = window.findChild<QListView *>(QStringLiteral("logView")); QVERIFY(view);
        view->selectionModel()->select(view->model()->index(0, 0), QItemSelectionModel::ClearAndSelect);
        window.findChild<QPushButton *>(QStringLiteral("errorDetailsButton"))->click();
        auto *details = window.findChild<QLabel *>(QStringLiteral("diagnosticErrorDetails"));
        auto *action = window.findChild<QLabel *>(QStringLiteral("diagnosticErrorAction")); QVERIFY(action);
        QVERIFY(action->text().contains(QStringLiteral("不要复制或手动编辑凭据")));
        QCOMPARE(banner->property("severity").toString(), QStringLiteral("error"));
        QCOMPARE(action->font().pointSizeF(), window.font().pointSizeF());
        QVERIFY(details->font().pointSizeF() < action->font().pointSizeF());
        window.findChild<QDialog *>(QStringLiteral("diagnosticDetailsDialog"))->reject();
        window.runtimeState()->setConnection(aime::desktop::RuntimeStateModel::Connection::ConnectionLost);
        QVERIFY(!busy->isVisible()); QVERIFY(window.findChild<QLabel *>(QStringLiteral("coreState"))->text().contains(QStringLiteral("未知")));
        QCOMPARE(window.findChild<QLabel *>(QStringLiteral("connectionState"))->property("severity").toString(), QStringLiteral("warning"));
        QCoreApplication::processEvents();
        QVERIFY(banner->height() >= banner->fontMetrics().height() + 16);
        QVERIFY(window.grab().save(QString::fromUtf8(AIME_GUI_TEST_ARTIFACT_DIR) + QStringLiteral("/A28-instance-error.png")));
        window.runtimeState()->setConnection(aime::desktop::RuntimeStateModel::Connection::Disconnected);
        QVERIFY(window.findChild<QLabel *>(QStringLiteral("connectionState"))->property("severity").toString().isEmpty());
        QVERIFY(window.findChild<QLabel *>(QStringLiteral("coreState"))->property("severity").toString().isEmpty());
    }
    void selectedDiagnosticExport() {
        QTemporaryDir dir(QApplication::applicationDirPath() + QStringLiteral("/a27-XXXXXX")); QVERIFY(dir.isValid());
        aime::runtime::RuntimeContext context;
        context.data_root = aime::runtime::fs::path(dir.path().toStdWString()) / "data";
        context.package_root = aime::runtime::fs::path(dir.path().toStdWString()) / "payload";
        context.mode = "test"; context.app_version = "v2.1"; context.runtime_id = "r2";
        context.instance_id = "10000000-0000-4000-8000-000000000001";
        aime::desktop::MainWindow window;
        aime::desktop::ControlClient client(&window);
        window.bindRuntime(client, context, false, {}, {}, false);
        auto *model = window.findChild<aime::desktop::LogModel *>(); QVERIFY(model);
        aime::runtime::ErrorEvent event; event.event_id = "selected-source-event"; event.code = "VOICE_PLAYBACK_FAILED";
        event.module = aime::runtime::ErrorModule::Voice; event.stage = aime::runtime::ErrorStage::Playback;
        event.native_domain = aime::runtime::NativeErrorDomain::HRESULT; event.native_value = -2147467259LL;
        event.request_id = "source-request"; event.parent_event_id = "source-first-cause";
        aime::desktop::LogEntry selected{{}, QStringLiteral("error"), QStringLiteral("voice"), QStringLiteral("core"), {},
            QStringLiteral("selected message password=private-secret"), true, true};
        selected.event = event; selected.sourceSchema = "aime.v2.log.v2";
        auto sameCode = selected; sameCode.event->event_id = "unselected-same-code";
        sameCode.message = QStringLiteral("unselected same code text");
        model->appendBatch({selected, sameCode,
            {{}, QStringLiteral("error"), QStringLiteral("unselected"), QStringLiteral("desktop"), {}, QStringLiteral("unselected private text")}});
        auto *producer = window.findChild<QComboBox *>(QStringLiteral("logProducerFilter")); QVERIFY(producer);
        producer->setCurrentIndex(producer->findData(QStringLiteral("core")));
        auto *view = window.findChild<QListView *>(QStringLiteral("logView"));
        view->selectionModel()->select(view->model()->index(0, 0), QItemSelectionModel::Select);
        window.findChild<aime::desktop::AppController *>()->errorOccurred(QStringLiteral("STORE_WRITE:4"), QStringLiteral("settings-save"));
        window.findChild<QPushButton *>(QStringLiteral("exportSelectedDiagnosticsButton"))->click();
        QTRY_VERIFY_WITH_TIMEOUT(window.findChild<QDialog *>(QStringLiteral("diagnosticExportResult")), 5000);
        auto *resultDialog = window.findChild<QDialog *>(QStringLiteral("diagnosticExportResult"));
        QCOMPARE(resultDialog->findChild<QLabel *>(QStringLiteral("diagnosticExportSummary"))->text(),
            QStringLiteral("所选记录：1 条 · 关联事件：1 个"));
        QDirIterator files(aime::desktop::storage::name(context.data_root / "diagnostics"), {"diagnostic.json"}, QDir::Files, QDirIterator::Subdirectories);
        QVERIFY(files.hasNext()); const auto file = files.next();
        auto *path = resultDialog->findChild<QLabel *>(QStringLiteral("diagnosticExportPath")); QVERIFY(path);
        QCOMPARE(path->textFormat(), Qt::PlainText);
        QCOMPARE(path->text(), QDir::toNativeSeparators(QDir::cleanPath(QFileInfo(file).absoluteFilePath())));
        resultDialog->accept();
        const auto bytes = aime::desktop::storage::read(context, aime::runtime::fs::path(file.toStdWString()),
            aime::desktop::DiagnosticService::maximumOutputBytes);
        const auto result = aime::runtime::detail::Json::parse(bytes.toStdString());
        QCOMPARE(result.at("schema").get<std::string>(), std::string("aime.v2.diagnostic.v3"));
        QCOMPARE(result.at("logs").size(), std::size_t{1}); QCOMPARE(result.at("errors").size(), std::size_t{1});
        QCOMPARE(result.at("logs").at(0).at("producer").get<std::string>(), std::string("core"));
        const auto &exported = result.at("logs").at(0);
        QCOMPARE(result.at("errors").at(0).at("event").at("event_id").get<std::string>(), event.event_id);
        QCOMPARE(result.at("scope").at("kind").get<std::string>(), std::string("selected"));
        QCOMPARE(result.at("scope").at("loaded_count").get<int>(), 4);
        QCOMPARE(result.at("scope").at("exported_count").get<int>(), 1);
        QCOMPARE(result.at("scope").at("evicted_count").get<int>(), 0);
        QCOMPARE(result.at("scope").at("truncated_count").get<int>(), 1);
        QCOMPARE(result.at("scope").at("encoding_replaced_count").get<int>(), 1);
        QVERIFY(result.at("scope").at("disk_history_complete") == false);
        const auto summary = QString::fromStdString(event.code) + QStringLiteral(" · ")
            + aime::desktop::ErrorPresenter::describe(event).reason;
        QCOMPARE(exported.at("summary").get<std::string>(), summary.toUtf8().toStdString());
        QCOMPARE(exported.at("event").at("event_id").get<std::string>(), event.event_id);
        QCOMPARE(exported.at("event").at("native_domain").get<std::string>(), std::string("HRESULT"));
        QCOMPARE(exported.at("event").at("native_value").get<std::string>(), std::string("-2147467259"));
        QVERIFY(exported.at("truncated") == true && exported.at("encoding_replaced") == true);
        QCOMPARE(exported.at("event").at("request_id").get<std::string>(), event.request_id);
        QCOMPARE(exported.at("event").at("parent_event_id").get<std::string>(), event.parent_event_id);
        QVERIFY(!bytes.contains("private-secret")); QVERIFY(!bytes.contains("unselected private text"));
        QVERIFY(!bytes.contains("unselected-same-code")); QVERIFY(!bytes.contains("STORE_WRITE"));
        QVERIFY(bytes.contains("selected message"));
        QVERIFY(!files.hasNext());
        window.findChild<QTabWidget *>(QStringLiteral("pageTabs"))->setCurrentWidget(window.findChild<QWidget *>("diagnosticsPage"));
        window.resize(920, 760); window.show(); QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto *page = window.findChild<QScrollArea *>(QStringLiteral("diagnosticsPage"));
        QVERIFY(page); page->ensureWidgetVisible(window.findChild<QPushButton *>(QStringLiteral("exportSelectedDiagnosticsButton")));
        QCoreApplication::processEvents();
        QVERIFY(window.grab().save(QString::fromUtf8(AIME_GUI_TEST_ARTIFACT_DIR) + QStringLiteral("/A27-diagnostics.png")));
        if (qEnvironmentVariableIsSet("AIME_UI_CAPTURE_MS")) {
            window.setWindowTitle(QStringLiteral("AIMe v2.1 A27 UI 验证"));
            QTest::qWait((std::min)(30000, (std::max)(0, qEnvironmentVariableIntValue("AIME_UI_CAPTURE_MS"))));
        }
    }
    void diagnosticPresentationAndActions() {
        aime::desktop::MainWindow window;
        auto *controller = window.findChild<aime::desktop::AppController *>(); QVERIFY(controller);
        controller->errorOccurred(QStringLiteral("CORE_CUDA_DEVICE"), QStringLiteral("core-startup"));
        auto *view = window.findChild<QListView *>(QStringLiteral("logView")); QVERIFY(view);
        QCOMPARE(view->model()->rowCount(), 1);
        QVERIFY(view->model()->index(0, 0).data().toString().contains(QStringLiteral("CORE_CUDA_DEVICE")));
        QVERIFY(!window.findChild<QPushButton *>(QStringLiteral("errorDetailsButton"))->isEnabled());
        view->selectionModel()->select(view->model()->index(0, 0), QItemSelectionModel::ClearAndSelect);
        window.findChild<QPushButton *>(QStringLiteral("errorDetailsButton"))->click();
        auto *label = window.findChild<QLabel *>(QStringLiteral("diagnosticErrorDetails")); QVERIFY(label);
        QVERIFY(label->text().contains(QStringLiteral("launch")));
        auto *reason = window.findChild<QLabel *>(QStringLiteral("diagnosticErrorReason")); QVERIFY(reason);
        auto *action = window.findChild<QLabel *>(QStringLiteral("diagnosticErrorAction")); QVERIFY(action);
        QVERIFY(reason->text().contains(QStringLiteral("GPU")));
        QVERIFY(action->text().contains(QStringLiteral("下一步")));
        QVERIFY(reason->font().pointSizeF() > label->font().pointSizeF());
        QVERIFY(label->alignment().testFlag(Qt::AlignTop));
        QCOMPARE(label->textFormat(), Qt::PlainText);
        QCOMPARE(label->accessibleDescription(), label->text());
        for (const auto *name : {"exportDiagnosticsButton", "exportSelectedDiagnosticsButton"}) {
            auto *button = window.findChild<QPushButton *>(QString::fromLatin1(name)); QVERIFY(button);
            QVERIFY(!button->accessibleName().isEmpty()); QVERIFY(!button->accessibleDescription().isEmpty());
            QVERIFY(!button->property("requiresCore").toBool()); QVERIFY(!button->isEnabled());
        }
    }
    void desktopErrorKeepsItsProducerInstanceAfterCoreChanges() {
        QTemporaryDir dir(QApplication::applicationDirPath() + QStringLiteral("/diagnostic-owner-XXXXXX")); QVERIFY(dir.isValid());
        aime::runtime::RuntimeContext desktop;
        desktop.data_root = aime::runtime::fs::path(dir.path().toStdWString()) / "data";
        desktop.temp_root = desktop.data_root / "temp";
        desktop.state_root = desktop.data_root / "state";
        desktop.mode = "test"; desktop.app_version = "v2.1.2"; desktop.runtime_id = "r2";
        desktop.instance_id = "10000000-0000-4000-8000-000000000001";
        aime::desktop::MainWindow window;
        aime::desktop::ControlClient client(&window);
        window.bindRuntime(client, desktop, false, {}, {}, false);
        auto *controller = window.findChild<aime::desktop::AppController *>(); QVERIFY(controller);
        // Model the supervised Core's new identity without rebinding the single-use controller.
        const_cast<aime::runtime::RuntimeContext &>(controller->context()).instance_id = "20000000-0000-4000-8000-000000000002";
        controller->instanceChanged();
        controller->errorOccurred(QStringLiteral("IMPORT_JSON_INVALID"), QStringLiteral("apply"));
        auto *model = window.findChild<aime::desktop::LogModel *>(); QVERIFY(model);
        QCOMPARE(model->rowCount(), 1);
        const auto entry = model->index(0).data(aime::desktop::LogModel::EntryRole).value<aime::desktop::LogEntry>();
        QCOMPARE(entry.producer, QStringLiteral("desktop"));
        QCOMPARE(entry.instance, QString::fromStdString(desktop.instance_id));
        QVERIFY(entry.event.has_value());
        QCOMPARE(entry.event->code, std::string("IMPORT_JSON_INVALID"));
    }
    void diagnosticAllExportsLoadedSourceBeyondFiltersAndRecentErrors() {
        QTemporaryDir dir(QApplication::applicationDirPath() + QStringLiteral("/diagnostic-all-XXXXXX")); QVERIFY(dir.isValid());
        aime::runtime::RuntimeContext context;
        context.data_root = aime::runtime::fs::path(dir.path().toStdWString()) / "data";
        context.package_root = aime::runtime::fs::path(dir.path().toStdWString()) / "payload";
        context.instance_id = "10000000-0000-4000-8000-000000000001"; context.mode = "test";
        aime::desktop::MainWindow window;
        aime::desktop::ControlClient client(&window); window.bindRuntime(client, context, false, {}, {}, false);
        auto *model = window.findChild<aime::desktop::LogModel *>(); QVERIFY(model);
        QList<aime::desktop::LogEntry> entries;
        for (int row = 0; row < aime::desktop::LogModel::maximumEntries + 7; ++row) {
            aime::runtime::ErrorEvent event;
            event.event_id = QStringLiteral("loaded-event-%1").arg(row).toStdString(); event.code = "VOICE_PLAYBACK_FAILED";
            event.module = aime::runtime::ErrorModule::Voice; event.stage = aime::runtime::ErrorStage::Playback;
            aime::desktop::LogEntry entry{QString::number(row), row % 3 == 0 ? QStringLiteral("debug") : QStringLiteral("error"),
                QStringLiteral("voice"), row % 2 == 0 ? QStringLiteral("core") : QStringLiteral("desktop"),
                QString::fromStdString(context.instance_id), QString(4096, QLatin1Char('x')), false, row == 7};
            entry.event = event; entry.sourceSchema = QStringLiteral("aime.v2.log.v2"); entries.append(entry);
        }
        model->appendBatch(entries);
        QCOMPARE(model->rowCount(), aime::desktop::LogModel::maximumEntries); QCOMPARE(model->evictedCount(), quint64{7});
        auto *producer = window.findChild<QComboBox *>(QStringLiteral("logProducerFilter")); QVERIFY(producer);
        producer->setCurrentIndex(producer->findData(QStringLiteral("core")));
        auto *view = window.findChild<QListView *>(QStringLiteral("logView")); QVERIFY(view);
        QVERIFY(view->model()->rowCount() < model->rowCount());
        view->selectionModel()->select(view->model()->index(0, 0), QItemSelectionModel::ClearAndSelect);
        auto *service = window.findChild<aime::desktop::DiagnosticService *>(); QVERIFY(service);
        bool changedDuringExport = false;
        connect(service, &aime::desktop::DiagnosticService::changed, &window, [&] {
            if (!service->busy() || changedDuringExport) return;
            changedDuringExport = true;
            window.findChild<aime::desktop::LogService *>()->batchReady({{"late", "info", "fixture", "desktop",
                QString::fromStdString(context.instance_id), "late all export message"}});
            producer->setCurrentIndex(producer->findData(QStringLiteral("desktop")));
        });
        window.findChild<QPushButton *>(QStringLiteral("exportDiagnosticsButton"))->click();
        QVERIFY(changedDuringExport); QCOMPARE(model->evictedCount(), quint64{8});
        QTRY_VERIFY_WITH_TIMEOUT(window.findChild<QDialog *>(QStringLiteral("diagnosticExportResult")), 5000);
        auto *dialog = window.findChild<QDialog *>(QStringLiteral("diagnosticExportResult"));
        QCOMPARE(dialog->findChild<QLabel *>(QStringLiteral("diagnosticExportSummary"))->text(),
            QStringLiteral("全部已加载记录：1000 条 · 关联事件：1000 个"));
        const auto file = dialog->findChild<QLabel *>(QStringLiteral("diagnosticExportPath"))->text();
        const auto bytes = aime::desktop::storage::read(context, aime::runtime::fs::path(file.toStdWString()),
            aime::desktop::DiagnosticService::maximumOutputBytes);
        QVERIFY(bytes.size() > 1024 * 1024);
        const auto result = aime::runtime::detail::Json::parse(bytes.toStdString());
        QCOMPARE(result.at("logs").size(), std::size_t{1000}); QCOMPARE(result.at("errors").size(), std::size_t{1000});
        QCOMPARE(result.at("scope").at("kind").get<std::string>(), std::string("loaded_all"));
        QCOMPARE(result.at("scope").at("loaded_count").get<int>(), 1000);
        QCOMPARE(result.at("scope").at("exported_count").get<int>(), 1000);
        QCOMPARE(result.at("scope").at("evicted_count").get<int>(), 7);
        QCOMPARE(result.at("scope").at("truncated_count").get<int>(), 1000);
        QCOMPARE(result.at("scope").at("encoding_replaced_count").get<int>(), 1);
        QVERIFY(result.at("scope").at("disk_history_complete") == false);
        for (int row = 0; row < 1000; ++row) {
            const auto id = QStringLiteral("loaded-event-%1").arg(row + 7).toStdString();
            QCOMPARE(result.at("logs").at(row).at("event").at("event_id").get<std::string>(), id);
            QCOMPARE(result.at("errors").at(row).at("event").at("event_id").get<std::string>(), id);
        }
        QCOMPARE(result.at("logs").at(2).at("level").get<std::string>(), std::string("debug"));
        QVERIFY(!bytes.contains("late all export message")); dialog->accept();
    }
    void diagnosticSelectedFreezesVisibleSortedRowsAndTheirEvents() {
        QTemporaryDir dir(QApplication::applicationDirPath() + QStringLiteral("/diagnostic-selection-XXXXXX")); QVERIFY(dir.isValid());
        aime::runtime::RuntimeContext context;
        context.data_root = aime::runtime::fs::path(dir.path().toStdWString()) / "data";
        context.package_root = aime::runtime::fs::path(dir.path().toStdWString()) / "payload";
        context.instance_id = "10000000-0000-4000-8000-000000000001"; context.mode = "test";
        aime::desktop::MainWindow window;
        aime::desktop::ControlClient client(&window); window.bindRuntime(client, context, false, {}, {}, false);
        QList<aime::desktop::LogEntry> entries;
        for (int row = 0; row < 3; ++row) {
            aime::runtime::ErrorEvent event; event.event_id = QStringLiteral("sorted-event-%1").arg(row).toStdString();
            event.code = "VOICE_PLAYBACK_FAILED"; event.module = aime::runtime::ErrorModule::Voice;
            event.stage = aime::runtime::ErrorStage::Playback;
            aime::desktop::LogEntry entry{QStringLiteral("%1").arg(row, 4, 10, QLatin1Char('0')), "error", "voice",
                row == 2 ? "desktop" : "core", QString::fromStdString(context.instance_id), "typed message"};
            entry.event = event; entry.sourceSchema = "aime.v2.log.v2"; entries.append(entry);
        }
        entries.append({"0003", "info", "fixture", "core", QString::fromStdString(context.instance_id), "ordinary selected message"});
        auto *model = window.findChild<aime::desktop::LogModel *>(); QVERIFY(model); model->appendBatch(entries);
        auto *producer = window.findChild<QComboBox *>(QStringLiteral("logProducerFilter"));
        producer->setCurrentIndex(producer->findData(QStringLiteral("core")));
        auto *view = window.findChild<QListView *>(QStringLiteral("logView"));
        auto *proxy = qobject_cast<QSortFilterProxyModel *>(view->model()); QVERIFY(proxy);
        proxy->setSortRole(aime::desktop::LogModel::TimeRole); proxy->sort(0, Qt::DescendingOrder);
        QCOMPARE(proxy->rowCount(), 3);
        for (const auto row : {2, 0, 1}) view->selectionModel()->select(proxy->index(row, 0), QItemSelectionModel::Select);
        auto *service = window.findChild<aime::desktop::DiagnosticService *>(); QVERIFY(service);
        bool changedDuringExport = false;
        connect(service, &aime::desktop::DiagnosticService::changed, &window, [&] {
            if (!service->busy() || changedDuringExport) return;
            changedDuringExport = true;
            auto late = entries.first(); late.event->event_id = "late-selected-event"; late.message = "late selected export message";
            window.findChild<aime::desktop::LogService *>()->batchReady({late});
            producer->setCurrentIndex(producer->findData(QStringLiteral("desktop")));
            view->selectionModel()->select(proxy->index(0, 0), QItemSelectionModel::ClearAndSelect);
            window.findChild<aime::desktop::AppController *>()->instanceChanged();
            window.findChild<aime::desktop::LogService *>()->batchReady({{"late", "info", "fixture", "desktop", "next-instance", "next instance message"}});
        });
        auto *button = window.findChild<QPushButton *>(QStringLiteral("exportSelectedDiagnosticsButton")); QVERIFY(button->isEnabled());
        button->click(); QVERIFY(changedDuringExport); QCOMPARE(model->rowCount(), 1);
        QVERIFY(view->selectionModel()->selectedRows().isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(window.findChild<QDialog *>(QStringLiteral("diagnosticExportResult")), 5000);
        auto *dialog = window.findChild<QDialog *>(QStringLiteral("diagnosticExportResult"));
        const auto file = dialog->findChild<QLabel *>(QStringLiteral("diagnosticExportPath"))->text();
        const auto bytes = aime::desktop::storage::read(context, aime::runtime::fs::path(file.toStdWString()),
            aime::desktop::DiagnosticService::maximumOutputBytes);
        const auto result = aime::runtime::detail::Json::parse(bytes.toStdString());
        QCOMPARE(result.at("identity").at("instance_id").get<std::string>(), context.instance_id);
        QCOMPARE(result.at("scope").at("kind").get<std::string>(), std::string("selected"));
        QCOMPARE(result.at("scope").at("loaded_count").get<int>(), 4);
        QCOMPARE(result.at("scope").at("exported_count").get<int>(), 3);
        QCOMPARE(result.at("logs").size(), std::size_t{3}); QCOMPARE(result.at("errors").size(), std::size_t{2});
        QCOMPARE(result.at("logs").at(0).at("summary").get<std::string>(), std::string("ordinary selected message"));
        for (int row = 0; row < 2; ++row) {
            const auto id = QStringLiteral("sorted-event-%1").arg(1 - row).toStdString();
            QCOMPARE(result.at("logs").at(row + 1).at("event").at("event_id").get<std::string>(), id);
            QCOMPARE(result.at("errors").at(row).at("event").at("event_id").get<std::string>(), id);
        }
        QVERIFY(!bytes.contains("sorted-event-2")); QVERIFY(!bytes.contains("late-selected-event"));
        QVERIFY(!bytes.contains("next instance message")); dialog->accept();
    }
    void diagnosticEmptyExportAndPathActions() {
        QTemporaryDir dir(QApplication::applicationDirPath() + QStringLiteral("/诊断 路径-XXXXXX")); QVERIFY(dir.isValid());
        aime::runtime::RuntimeContext context;
        context.data_root = aime::runtime::fs::path(dir.path().toStdWString()) / "data";
        context.package_root = aime::runtime::fs::path(dir.path().toStdWString()) / "payload";
        context.instance_id = "10000000-0000-4000-8000-000000000001"; context.mode = "test";
        aime::desktop::MainWindow window;
        aime::desktop::ControlClient client(&window); window.bindRuntime(client, context, false, {}, {}, false);
        DiagnosticDirectoryHandler handler;
        QDesktopServices::setUrlHandler(QStringLiteral("file"), &handler, "open");
        const auto cleanup = qScopeGuard([] { QDesktopServices::unsetUrlHandler(QStringLiteral("file")); });
        auto *selected = window.findChild<QPushButton *>(QStringLiteral("exportSelectedDiagnosticsButton"));
        QVERIFY(selected && !selected->isEnabled()); selected->click();
        QVERIFY(!QFileInfo::exists(aime::desktop::storage::name(context.data_root / "diagnostics")));
        QVERIFY(!window.findChild<QDialog *>(QStringLiteral("diagnosticExportResult")));
        window.findChild<QPushButton *>(QStringLiteral("exportDiagnosticsButton"))->click();
        QTRY_VERIFY_WITH_TIMEOUT(window.findChild<QDialog *>(QStringLiteral("diagnosticExportResult")), 5000);
        auto *dialog = window.findChild<QDialog *>(QStringLiteral("diagnosticExportResult"));
        QTRY_VERIFY(dialog->isVisible()); QPointer<QDialog> guard(dialog);
        auto *path = dialog->findChild<QLabel *>(QStringLiteral("diagnosticExportPath")); QVERIFY(path);
        QCOMPARE(path->textFormat(), Qt::PlainText);
        const auto file = path->text();
        QCOMPARE(file, QDir::toNativeSeparators(QDir::cleanPath(QFileInfo(file).absoluteFilePath())));
        QVERIFY(QFileInfo(file).isFile()); QVERIFY(handler.urls.isEmpty());
        const auto bytes = aime::desktop::storage::read(context, aime::runtime::fs::path(file.toStdWString()),
            aime::desktop::DiagnosticService::maximumOutputBytes);
        const auto result = aime::runtime::detail::Json::parse(bytes.toStdString());
        QVERIFY(result.at("logs").empty() && result.at("errors").empty());
        QCOMPARE(result.at("scope").at("kind").get<std::string>(), std::string("loaded_all"));
        for (const auto *field : {"loaded_count", "exported_count", "evicted_count", "truncated_count", "encoding_replaced_count"})
            QCOMPARE(result.at("scope").at(field).get<int>(), 0);
        QVERIFY(result.at("scope").at("disk_history_complete") == false);
        auto *copy = dialog->findChild<QPushButton *>(QStringLiteral("copyDiagnosticPathButton"));
        auto *open = dialog->findChild<QPushButton *>(QStringLiteral("openDiagnosticDirectoryButton"));
        auto *close = dialog->findChild<QPushButton *>(QStringLiteral("closeDiagnosticExportButton"));
        auto *feedback = dialog->findChild<QLabel *>(QStringLiteral("diagnosticExportFeedback"));
        QVERIFY(copy && open && close && feedback); QVERIFY(feedback->isHidden());
        QApplication::clipboard()->setText(QStringLiteral("before path copy"));
        copy->click(); QTRY_COMPARE(QApplication::clipboard()->text(), file);
        QVERIFY(dialog->isVisible()); QVERIFY(handler.urls.isEmpty());
        open->click(); QCOMPARE(handler.urls.size(), 1);
        const auto folder = QFileInfo(file).absolutePath();
        QCOMPARE(handler.urls.first(), QUrl::fromLocalFile(folder)); QVERIFY(handler.urls.first().isLocalFile());
        QVERIFY(QFileInfo(handler.urls.first().toLocalFile()).isAbsolute()); QVERIFY(dialog->isVisible());
        QVERIFY(feedback->isHidden());
        QVERIFY(QDir::cleanPath(folder).startsWith(QDir::cleanPath(dir.path()) + QLatin1Char('/')));
        QVERIFY(QFile::remove(file)); QVERIFY(QDir().rmdir(folder));
        open->click(); QCOMPARE(handler.urls.size(), 1); QVERIFY(dialog->isVisible());
        QTRY_VERIFY(feedback->isVisible()); QVERIFY(!feedback->text().isEmpty());
        auto *model = window.findChild<aime::desktop::LogModel *>(); QVERIFY(model);
        QCOMPARE(model->rowCount(), 1);
        QCOMPARE(model->index(0, 0).data(aime::desktop::LogModel::ErrorCodeRole).toString(), QStringLiteral("DIAGNOSTIC_OPEN_DIRECTORY_FAILED"));
        close->click(); QTRY_VERIFY(!guard || !guard->isVisible());
    }
    void recentDiagnosticErrorsKeepSelectionCopyAndDetails() {
        QTemporaryDir dir(QApplication::applicationDirPath() + QStringLiteral("/console-errors-XXXXXX")); QVERIFY(dir.isValid());
        aime::runtime::RuntimeContext context;
        context.data_root = aime::runtime::fs::path(dir.path().toStdWString()) / "data";
        context.package_root = aime::runtime::fs::path(dir.path().toStdWString()) / "payload";
        context.instance_id = "10000000-0000-4000-8000-000000000001"; context.mode = "test";
        aime::desktop::MainWindow window;
        aime::desktop::ControlClient client(&window); window.bindRuntime(client, context, false, {}, {}, false);
        auto *controller = window.findChild<aime::desktop::AppController *>(); QVERIFY(controller);
        auto *view = window.findChild<QListView *>(QStringLiteral("logView")); QVERIFY(view);
        QCOMPARE(view->model()->rowCount(), 0);
        auto *copy = window.findChild<QPushButton *>(QStringLiteral("copyErrorCodeButton")); QVERIFY(!copy->isEnabled());
        auto *expand = window.findChild<QPushButton *>(QStringLiteral("errorDetailsButton")); QVERIFY(!expand->isEnabled());
        QVERIFY(!copy->property("requiresCore").toBool()); QVERIFY(!expand->property("requiresCore").toBool());
        auto *dialog = window.findChild<QDialog *>(QStringLiteral("diagnosticDetailsDialog")); QVERIFY(dialog->isHidden());
        auto *details = dialog->findChild<QLabel *>(QStringLiteral("diagnosticErrorDetails")); QVERIFY(details);
        controller->errorOccurred(QStringLiteral("CORE_CUDA_DEVICE"), QStringLiteral("core-startup"));
        QCOMPARE(view->model()->rowCount(), 1); QVERIFY(!copy->isEnabled()); QVERIFY(!expand->isEnabled());
        view->selectionModel()->select(view->model()->index(0, 0), QItemSelectionModel::ClearAndSelect);
        QVERIFY(copy->isEnabled()); QVERIFY(expand->isEnabled());
        expand->click(); const auto firstDetails = details->text(); dialog->reject();
        QVERIFY(firstDetails.contains(QStringLiteral("事件：")));
        QTRY_VERIFY_WITH_TIMEOUT((copy->click(), QApplication::clipboard()->text() == QStringLiteral("CORE_CUDA_DEVICE")), 3000);
        controller->errorOccurred(QStringLiteral("STORE_WRITE"), QStringLiteral("settings-save"));
        QCOMPARE(view->model()->rowCount(), 2);
        controller->errorOccurred(QStringLiteral("CONTROL_TIMEOUT"), QStringLiteral("control-test"));
        QCOMPARE(view->selectionModel()->selectedRows().size(), 1);
        QCOMPARE(view->selectionModel()->selectedRows().first().data(aime::desktop::LogModel::ErrorCodeRole).toString(), QStringLiteral("CORE_CUDA_DEVICE"));
        QVERIFY(view->model()->index(2, 0).data().toString().contains(QStringLiteral("CONTROL_TIMEOUT")));
        window.resize(760, 460); window.show(); QVERIFY(QTest::qWaitForWindowExposed(&window));
        window.findChild<QTabWidget *>(QStringLiteral("pageTabs"))->setCurrentWidget(
            window.findChild<QWidget *>(QStringLiteral("diagnosticsPage")));
        auto *page = window.findChild<QScrollArea *>(QStringLiteral("diagnosticsPage")); QVERIFY(page);
        page->ensureWidgetVisible(expand); QCoreApplication::processEvents();
        const QRect visible(expand->mapTo(page->viewport(), QPoint{}), expand->size());
        QVERIFY(page->viewport()->rect().contains(visible));
        expand->setFocus(); QTest::keyClick(expand, Qt::Key_Space);
        QTRY_VERIFY(dialog->isVisible());
        QVERIFY(details->text().contains(QStringLiteral("launch")));
        QCOMPARE(details->textFormat(), Qt::PlainText);
        QCOMPARE(details->accessibleDescription(), details->text());
        QCOMPARE(details->text(), firstDetails);
        QVERIFY(QAccessible::queryAccessibleInterface(view)); QVERIFY(QAccessible::queryAccessibleInterface(details));
        dialog->reject(); view->setFocus();
        view->selectionModel()->setCurrentIndex(view->model()->index(0, 0), QItemSelectionModel::ClearAndSelect);
        QTest::keyClick(view, Qt::Key_End);
        QTRY_VERIFY_WITH_TIMEOUT((copy->click(), QApplication::clipboard()->text() == QStringLiteral("CONTROL_TIMEOUT")), 3000);
        expand->click(); QVERIFY(details->text() != firstDetails); QVERIFY(details->text().contains(QStringLiteral("事件：")));
        QCoreApplication::processEvents();
        QVERIFY(window.grab().save(QString::fromUtf8(AIME_GUI_TEST_ARTIFACT_DIR)
            + QStringLiteral("/U8c-errors-dpr%1.png").arg(window.devicePixelRatioF())));
        if (qEnvironmentVariableIsSet("AIME_UI_CAPTURE_MS")) {
            window.setWindowTitle(QStringLiteral("AIMe v2.1 U8c UI 验证"));
            QTest::qWait((std::min)(30000, (std::max)(0, qEnvironmentVariableIntValue("AIME_UI_CAPTURE_MS"))));
        }
        dialog->reject(); QVERIFY(dialog->isHidden());
        for (int i = 0; i < 65; ++i)
            controller->errorOccurred(QStringLiteral("TEST_%1").arg(i), QStringLiteral("fixture"));
        QCOMPARE(view->model()->rowCount(), 68);
        QCOMPARE(view->model()->index(3, 0).data(aime::desktop::LogModel::ErrorCodeRole).toString(), QStringLiteral("TEST_0"));
        view->selectionModel()->select(view->model()->index(0, 0), QItemSelectionModel::ClearAndSelect);
        QTRY_VERIFY_WITH_TIMEOUT((copy->click(), QApplication::clipboard()->text() == QStringLiteral("CORE_CUDA_DEVICE")), 3000);
        window.findChild<QPushButton *>(QStringLiteral("exportDiagnosticsButton"))->click();
        QTRY_VERIFY_WITH_TIMEOUT(window.findChild<QDialog *>(QStringLiteral("diagnosticExportResult")), 5000);
        auto *resultDialog = window.findChild<QDialog *>(QStringLiteral("diagnosticExportResult"));
        QDirIterator files(aime::desktop::storage::name(context.data_root / "diagnostics"), {"diagnostic.json"}, QDir::Files, QDirIterator::Subdirectories);
        QVERIFY(files.hasNext()); const auto file = files.next();
        QCOMPARE(QDir::fromNativeSeparators(resultDialog->findChild<QLabel *>(QStringLiteral("diagnosticExportPath"))->text()),
            QDir::cleanPath(QFileInfo(file).absoluteFilePath())); resultDialog->accept();
        const auto errors = aime::runtime::detail::Json::parse(aime::desktop::storage::read(context,
            aime::runtime::fs::path(file.toStdWString()), aime::desktop::DiagnosticService::maximumOutputBytes).toStdString()).at("errors");
        QCOMPARE(errors.size(), std::size_t{68});
        QCOMPARE(errors.at(0).at("code").get<std::string>(), std::string("CORE_CUDA_DEVICE"));
    }
    void diagnosticDetailsAssociateRequestsAndStatusReentry() {
        aime::runtime::RuntimeContext context;
        context.instance_id = "10000000-0000-4000-8000-000000000001";
        auto owner = std::make_unique<aime::desktop::MainWindow>();
        auto *window = owner.get();
        QPointer<aime::desktop::MainWindow> guard(window);
        aime::desktop::ControlClient client;
        window->bindRuntime(client, context, false, {}, {}, false);
        client.requestFailed(QStringLiteral("CONTROL_TIMEOUT"), QStringLiteral("request-one"), QStringLiteral("operation-one"));
        auto *view = window->findChild<QListView *>(QStringLiteral("logView")); QVERIFY(view);
        QTRY_COMPARE(view->model()->rowCount(), 1);
        view->selectionModel()->select(view->model()->index(0, 0), QItemSelectionModel::ClearAndSelect);
        auto *expand = window->findChild<QPushButton *>(QStringLiteral("errorDetailsButton")); expand->click();
        auto *details = window->findChild<QLabel *>(QStringLiteral("diagnosticErrorDetails"));
        const auto first = details->text();
        QVERIFY(first.contains(QString::fromStdString(context.instance_id)));
        QVERIFY(first.contains(QStringLiteral("请求：request-one"))); QVERIFY(first.contains(QStringLiteral("操作：operation-one")));
        client.requestFailed(QStringLiteral("CONTROL_TIMEOUT"), QStringLiteral("request-two"), QStringLiteral("operation-two"));
        QTRY_COMPARE(view->model()->rowCount(), 2);
        view->selectionModel()->select(view->model()->index(1, 0), QItemSelectionModel::ClearAndSelect); expand->click();
        const auto second = details->text();
        QVERIFY(second.contains(QStringLiteral("请求：request-two"))); QVERIFY(!second.contains(QStringLiteral("request-one")));
        view->selectionModel()->select(view->model()->index(0, 0), QItemSelectionModel::ClearAndSelect); expand->click();
        QCOMPARE(details->text(), first);
        window->findChild<QDialog *>(QStringLiteral("diagnosticDetailsDialog"))->reject();
        const auto status = QByteArrayLiteral("{\"last_error\":\"CORE_CUDA_DEVICE\"}");
        bool reentered = false;
        connect(view->model(), &QAbstractItemModel::rowsInserted, &client, [&] {
            if (reentered) return;
            reentered = true;
            client.statusReady(status);
            owner.release()->deleteLater();
        });
        client.statusReady(status);
        QVERIFY(reentered); QVERIFY(!guard.isNull()); QCOMPARE(view->model()->rowCount(), 3);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QVERIFY(guard.isNull());
    }
    void runtimeFailureSourceSurvivesExitAndTimeoutExport() {
        namespace rt = aime::runtime;
        QTemporaryDir dir(QApplication::applicationDirPath() + QStringLiteral("/runtime-error-XXXXXX")); QVERIFY(dir.isValid());
        rt::RuntimeContext context;
        context.data_root = rt::fs::path(dir.path().toStdWString()) / "data";
        context.package_root = rt::fs::path(dir.path().toStdWString()) / "payload";
        context.mode = "test"; context.app_version = "v2.1.1"; context.runtime_id = "r2";
        context.instance_id = "10000000-0000-4000-8000-000000000001";
        aime::desktop::MainWindow window;
        aime::desktop::ControlClient client(&window);
        window.bindRuntime(client, context, false, {}, {}, false);
        context.instance_id = "20000000-0000-4000-8000-000000000002";
        auto *controller = window.findChild<aime::desktop::AppController *>(); QVERIFY(controller);
        const_cast<rt::RuntimeContext &>(controller->context()).instance_id = context.instance_id;
        controller->instanceChanged();
        rt::ErrorEvent source;
        source.event_id = "capture-first-source"; source.module = rt::ErrorModule::Capture; source.stage = rt::ErrorStage::Capture;
        source.code = "CAPTURE_API_FAILED"; source.native_domain = rt::NativeErrorDomain::HRESULT; source.native_value = -2147024891LL;
        const auto status = rt::detail::Json{{"last_error", source.code},
            {"runtime_failure_event", rt::detail::Json::parse(rt::serializeErrorEvent(source))}}.dump();
        client.statusReady(QByteArray::fromStdString(status));
        auto *view = window.findChild<QListView *>(QStringLiteral("logView")); QVERIFY(view);
        QCOMPARE(view->model()->rowCount(), 1);
        view->selectionModel()->select(view->model()->index(0, 0), QItemSelectionModel::ClearAndSelect);
        window.findChild<QPushButton *>(QStringLiteral("errorDetailsButton"))->click();
        auto *details = window.findChild<QLabel *>(QStringLiteral("diagnosticErrorDetails"));
        QVERIFY(details->text().contains(QStringLiteral("capture-first-source")));
        QVERIFY(details->text().contains(QStringLiteral("HRESULT:-2147024891")));
        window.findChild<QDialog *>(QStringLiteral("diagnosticDetailsDialog"))->reject();
        aime::desktop::LogEntry record{QStringLiteral("2026-10-14T14:20:00Z"), QStringLiteral("warning"), QStringLiteral("capture"), QStringLiteral("core"),
            QString::fromStdString(context.instance_id), QStringLiteral("CAPTURE_API_FAILED"), false, false};
        record.event = source; record.sourceSchema = "aime.v2.log.v2";
        window.findChild<aime::desktop::LogService *>()->batchReady({record});
        QCOMPARE(view->model()->rowCount(), 1);
        QCOMPARE(view->model()->index(0, 0).data(aime::desktop::LogModel::TimeRole).toString(), record.time);
        QCOMPARE(view->model()->index(0, 0).data(aime::desktop::LogModel::LevelRole).toString(), record.level);
        window.findChild<aime::desktop::AppController *>()->errorOccurred(QStringLiteral("CAPTURE_API_FAILED"), QStringLiteral("core-exit"));
        client.requestFailed(QStringLiteral("CONTROL_TIMEOUT"), QStringLiteral("later-timeout"), QStringLiteral("get_status"));
        QTRY_COMPARE(view->model()->rowCount(), 2);
        QTest::qWait(550);
        QCOMPARE(view->model()->rowCount(), 2);
        view->selectionModel()->select(view->model()->index(1, 0), QItemSelectionModel::ClearAndSelect);
        window.findChild<QPushButton *>(QStringLiteral("errorDetailsButton"))->click();
        QVERIFY(details->text().contains(QStringLiteral("capture-first-source")));
        QVERIFY(details->text().contains(QStringLiteral("请求：later-timeout")));
        window.findChild<QDialog *>(QStringLiteral("diagnosticDetailsDialog"))->reject();
        rt::ErrorEvent rejected;
        rejected.event_id = "configuration-source"; rejected.code = "HOTKEY_TRIGGER_REQUIRED";
        rejected.module = rt::ErrorModule::Control; rejected.stage = rt::ErrorStage::Apply;
        rejected.state = rt::ErrorState::Rejected; rejected.result = rt::ErrorResult::Rejected;
        rejected.request_id = "configuration-request";
        client.requestFailed(QStringLiteral("HOTKEY_TRIGGER_REQUIRED"), QStringLiteral("configuration-request"), QStringLiteral("configure_key_tracking"));
        client.commandAck(QStringLiteral("configure_key_tracking"), QByteArray::fromStdString(rt::detail::Json{
            {"ok", false}, {"control_event", rt::detail::Json::parse(rt::serializeErrorEvent(rejected))}}.dump()), false);
        QCoreApplication::processEvents();
        QCOMPARE(view->model()->rowCount(), 3);
        window.findChild<QPushButton *>(QStringLiteral("exportDiagnosticsButton"))->click();
        QTRY_VERIFY_WITH_TIMEOUT(window.findChild<QDialog *>(QStringLiteral("diagnosticExportResult")), 5000);
        auto *resultDialog = window.findChild<QDialog *>(QStringLiteral("diagnosticExportResult"));
        QDirIterator files(aime::desktop::storage::name(context.data_root / "diagnostics"),
            {"diagnostic.json"}, QDir::Files, QDirIterator::Subdirectories);
        QVERIFY(files.hasNext());
        const auto file = files.next();
        QCOMPARE(QDir::fromNativeSeparators(resultDialog->findChild<QLabel *>(QStringLiteral("diagnosticExportPath"))->text()),
            QDir::cleanPath(QFileInfo(file).absoluteFilePath())); resultDialog->accept();
        const auto bytes = aime::desktop::storage::read(context, rt::fs::path(file.toStdWString()),
            aime::desktop::DiagnosticService::maximumOutputBytes);
        const auto exported = rt::detail::Json::parse(bytes.toStdString()).at("errors");
        QCOMPARE(exported.size(), std::size_t{3});
        QCOMPARE(exported.at(0).at("event"), rt::detail::Json::parse(rt::serializeErrorEvent(source)));
        QCOMPARE(exported.at(1).at("event").at("parent_event_id").get<std::string>(), source.event_id);
        QCOMPARE(exported.at(1).at("event").at("request_id").get<std::string>(), std::string("later-timeout"));
        QCOMPARE(exported.at(2).at("event"), rt::detail::Json::parse(rt::serializeErrorEvent(rejected)));
    }
    void diagnosticDetailsKeepEventIdentityLocalAndConsoleResponsive() {
        aime::desktop::MainWindow window;
        aime::desktop::ControlClient client;
        aime::runtime::RuntimeContext context;
        context.instance_id = "10000000-0000-4000-8000-000000000001";
        context.app_version = "v2.1"; context.runtime_id = "r2";
        context.release_id = "fixture-release"; context.build_id = "fixture-build";
        context.namespace_id = "test:details";
        window.bindRuntime(client, context, false, {}, {}, false);
        const auto path = QStringLiteral("D:/fixture-data/用户配置");
        window.setDataLocation(path);
        auto *controller = window.findChild<aime::desktop::AppController *>();
        controller->errorOccurred(QStringLiteral("CORE_CUDA_DEVICE"), QStringLiteral("core-startup"));
        auto *view = window.findChild<QListView *>(QStringLiteral("logView")); QVERIFY(view);
        auto *expand = window.findChild<QPushButton *>(QStringLiteral("errorDetailsButton"));
        auto *dialog = window.findChild<QDialog *>(QStringLiteral("diagnosticDetailsDialog"));
        auto *details = dialog->findChild<QLabel *>(QStringLiteral("diagnosticErrorDetails"));
        QVERIFY(dialog->isHidden());
        QVERIFY(!view->model()->index(0, 0).data().toString().contains(QString::fromStdString(context.instance_id)));
        for (const auto *label : window.statusBar()->findChildren<QLabel *>()) {
            QVERIFY(!label->text().contains(path));
            QVERIFY(!label->text().contains(QString::fromStdString(context.instance_id)));
        }
        QVERIFY(!window.findChild<QLabel *>(QStringLiteral("statusDetail0"))->text().contains(QString::fromStdString(context.instance_id)));
        window.resize(760, 460); window.show(); QVERIFY(QTest::qWaitForWindowExposed(&window));
        window.findChild<QTabWidget *>(QStringLiteral("pageTabs"))->setCurrentWidget(window.findChild<QWidget *>(QStringLiteral("diagnosticsPage")));
        auto *scroll = window.findChild<QScrollArea *>(QStringLiteral("diagnosticsPage")); QVERIFY(scroll);
        view->selectionModel()->select(view->model()->index(0, 0), QItemSelectionModel::ClearAndSelect);
        expand->setFocus(); QTest::keyClick(expand, Qt::Key_Space); QTRY_VERIFY(dialog->isVisible());
        QVERIFY(details->text().contains(QString::fromStdString(context.instance_id)));
        QCOMPARE(details->textFormat(), Qt::PlainText);
        QVERIFY(details->textInteractionFlags().testFlag(Qt::TextSelectableByKeyboard));
        QCOMPARE(details->accessibleDescription(), details->text());
        QVERIFY(QAccessible::queryAccessibleInterface(details));
        QVERIFY(dialog->grab().save(QString::fromUtf8(AIME_GUI_TEST_ARTIFACT_DIR)
            + QStringLiteral("/U8d-details-dpr%1.png").arg(window.devicePixelRatioF())));
        dialog->findChild<QPushButton *>(QStringLiteral("closeDiagnosticDetailsButton"))->click(); QVERIFY(dialog->isHidden());
        QCoreApplication::processEvents();
        QVERIFY(window.grab().save(QString::fromUtf8(AIME_GUI_TEST_ARTIFACT_DIR)
            + QStringLiteral("/U8d-summary-dpr%1.png").arg(window.devicePixelRatioF())));
        auto font = window.font(); font.setPointSizeF(font.pointSizeF() * 1.5); window.setFont(font);
        QCOMPARE(view->font().pointSizeF(), window.font().pointSizeF());
        QCOMPARE(view->font().family(), QFontDatabase::systemFont(QFontDatabase::FixedFont).family());
        for (const auto size : {QSize(760, 460), QSize(1120, 800)}) {
            window.resize(size); QCoreApplication::processEvents();
            for (const auto *field : scroll->findChildren<QPushButton *>()) {
                QVERIFY(!field->accessibleName().isEmpty()); QVERIFY(!field->accessibleDescription().isEmpty());
                QTRY_VERIFY(scroll->viewport()->rect().contains(QRect(field->mapTo(scroll->viewport(), QPoint{}), field->size())));
            }
            auto *producer = scroll->findChild<QComboBox *>(QStringLiteral("logProducerFilter"));
            QVERIFY(producer->height() >= (std::max)(36, producer->fontMetrics().height() + 12));
            QTRY_VERIFY(scroll->viewport()->rect().contains(QRect(producer->mapTo(scroll->viewport(), QPoint{}), producer->size())));
            QTRY_VERIFY(scroll->viewport()->rect().contains(QRect(view->mapTo(scroll->viewport(), QPoint{}), view->size())));
            QVERIFY(view->height() >= 120); QCOMPARE(scroll->horizontalScrollBar()->maximum(), 0);
        }
        QVERIFY(window.grab().save(QString::fromUtf8(AIME_GUI_TEST_ARTIFACT_DIR)
            + QStringLiteral("/U8d-wide-dpr%1.png").arg(window.devicePixelRatioF())));
        if (qEnvironmentVariableIsSet("AIME_UI_CAPTURE_MS")) {
            window.setWindowTitle(QStringLiteral("AIMe v2.1 U8d UI 验证"));
            QTest::qWait((std::min)(30000, (std::max)(0, qEnvironmentVariableIntValue("AIME_UI_CAPTURE_MS"))));
        }
    }
    void diagnosticConsoleKeepsFreshCoreHealthEvidence() {
        using Json = aime::runtime::detail::Json;
        const auto fixture = aime::runtime::detail::objectFromFile(aime::runtime::pathFromUtf8(AIME_STATE_FIXTURE_FILE));
        const auto encode = [](const Json &value) { return QByteArray::fromStdString(value.dump()); };
        aime::desktop::MainWindow window;
        auto *state = window.runtimeState(); state->beginConnecting(QStringLiteral("state-fixture"));
        QVERIFY(state->acceptIdentity(encode(fixture.at("identity"))));
        auto status = fixture.at("status");
        status["runtime_log_overrun_count"] = std::uint64_t{0}; status["runtime_log_error_count"] = std::uint64_t{0};
        status["runtime_log_last_error"] = ""; status["runtime_log_last_critical_error"] = "";
        QVERIFY(state->acceptStatus(encode(status)));
        auto *model = window.findChild<aime::desktop::LogModel *>(); QVERIFY(model);
        QCOMPARE(model->rowCount(), 0);
        status["runtime_log_error_count"] = std::uint64_t{2}; QVERIFY(state->acceptStatus(encode(status)));
        QCOMPARE(model->rowCount(), 1);
        QCOMPARE(model->index(0, 0).data(aime::desktop::LogModel::LevelRole).toString(), QStringLiteral("warning"));
        QVERIFY(model->index(0, 0).data().toString().contains(QStringLiteral("Core日志写入异常")));
        status["runtime_log_error_count"] = std::uint64_t{0}; status["runtime_log_last_critical_error"] = "fixture-critical";
        QVERIFY(state->acceptStatus(encode(status))); QCOMPARE(model->rowCount(), 2);
        QVERIFY(model->index(1, 0).data().toString().contains(QStringLiteral("LOG_SERVICE_RECOVERED")));
        QVERIFY(!model->index(1, 0).data().toString().contains(QStringLiteral("fixture-critical")));
        state->setConnection(aime::desktop::RuntimeStateModel::Connection::ConnectionLost, QStringLiteral("CONTROL_TIMEOUT"));
        QCOMPARE(model->rowCount(), 2);
        QVERIFY(model->index(0, 0).data().toString().contains(QStringLiteral("Core日志写入异常")));
    }
    void startupValidationKeepsActualStage() {
        QTemporaryDir directory(QApplication::applicationDirPath() + QStringLiteral("/a27-start-XXXXXX"));
        QVERIFY(directory.isValid());
        aime::runtime::RuntimeContext context;
        context.data_root = aime::runtime::fs::path(directory.path().toStdWString()) / "data";
        context.package_root = aime::runtime::fs::path(directory.path().toStdWString()) / "payload";
        aime::desktop::ControlClient client;
        aime::desktop::AppController controller;
        controller.bind(client, context, directory.path() + QStringLiteral("/missing-context.json"));
        QSignalSpy failed(&controller, &aime::desktop::AppController::errorOccurred);
        QVERIFY(!controller.start()); QCOMPARE(failed.size(), 1);
        QCOMPARE(failed.first().at(1).toString(), QStringLiteral("core-startup"));
        QVERIFY(!controller.ownsCore()); QVERIFY(!controller.isBusy());
    }
    void benchmarkActionsRemainVisibleInSmallWindow() {
        aime::desktop::MainWindow window;
        window.resize(760, 460); window.show();
        window.findChild<QTabWidget *>(QStringLiteral("pageTabs"))->setCurrentWidget(window.findChild<QWidget *>("benchmarkPage"));
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto *scroll = window.findChild<QScrollArea *>(QStringLiteral("benchmarkPage"));
        QVERIFY(scroll); scroll->verticalScrollBar()->setValue(0);
        QCoreApplication::processEvents();
        for (const auto *name : {"startBenchmarkButton", "stopBenchmarkButton", "saveBenchmarkDraftButton"}) {
            auto *button = window.findChild<QPushButton *>(QString::fromLatin1(name));
            QVERIFY(button); QVERIFY(QAccessible::queryAccessibleInterface(button));
            const QRect visible(button->mapTo(scroll->viewport(), QPoint{}), button->size());
            QVERIFY2(scroll->viewport()->rect().contains(visible), name);
        }
        QVERIFY(window.grab().save(QString::fromUtf8(AIME_GUI_TEST_ARTIFACT_DIR)
            + QStringLiteral("/A26-BenchmarkSmallWindow.png")));
        if (qEnvironmentVariableIsSet("AIME_UI_CAPTURE_MS")) QTest::qWait(qEnvironmentVariableIntValue("AIME_UI_CAPTURE_MS"));
    }
    void benchmarkSubViewsKeepActionsAndDraftWhileBrowsing() {
        aime::desktop::MainWindow window; window.resize(760, 460); window.show(); window.activateWindow();
        window.findChild<QTabWidget *>(QStringLiteral("pageTabs"))->setCurrentIndex(4);
        QVERIFY(QTest::qWaitForWindowExposed(&window)); QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *views = window.findChild<QTabWidget *>(QStringLiteral("benchmarkViews")); QVERIFY(views);
        QCOMPARE(views->count(), 2); QCOMPARE(views->tabText(0), QStringLiteral("测试")); QCOMPARE(views->tabText(1), QStringLiteral("报告"));
        auto *body = window.findChild<QScrollArea *>(QStringLiteral("benchmarkTestScroll")); QVERIFY(body);
        auto *scenario = window.findChild<QLineEdit *>(QStringLiteral("benchmark_scenario")); QVERIFY(scenario);
        body->ensureWidgetVisible(scenario); scenario->setFocus(); QTest::keyClick(scenario, Qt::Key_A, Qt::ControlModifier);
        QTest::keyClicks(scenario, "offline-synthetic"); const auto draft = scenario->text();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest); QCoreApplication::processEvents(); QTest::qWait(30);
        const auto buttons = {"startBenchmarkButton", "stopBenchmarkButton", "saveBenchmarkDraftButton"};
        QList<QRect> positions;
        for (const auto *name : buttons) {
            auto *button = window.findChild<QPushButton *>(QString::fromLatin1(name)); QVERIFY(button);
            QTRY_VERIFY(views->widget(0)->rect().contains(QRect(button->mapTo(views->widget(0), QPoint{}), button->size())));
            positions.append(QRect(button->mapTo(views->widget(0), QPoint{}), button->size()));
            QVERIFY(!button->isEnabled()); QVERIFY(button->height() >= button->fontMetrics().height() + 8);
        }
        body->verticalScrollBar()->setValue(body->verticalScrollBar()->maximum()); QCoreApplication::processEvents();
        int position = 0;
        for (const auto *name : buttons) {
            auto *button = window.findChild<QPushButton *>(QString::fromLatin1(name));
            QCOMPARE(QRect(button->mapTo(views->widget(0), QPoint{}), button->size()), positions.at(position++));
        }
        const auto artifacts = QString::fromUtf8(AIME_GUI_TEST_ARTIFACT_DIR);
        QVERIFY(window.grab().save(artifacts + QStringLiteral("/U9b-test-dpr%1.png").arg(window.devicePixelRatioF())));
        views->tabBar()->setFocus(); QTest::keyClick(views->tabBar(), Qt::Key_Right); QTRY_COMPARE(views->currentIndex(), 1);
        auto *report = window.findChild<aime::desktop::BenchmarkResultsView *>(); QVERIFY(report && report->isVisibleTo(&window));
        QVERIFY(report->findChild<QWidget *>(QStringLiteral("benchmarkReportContent"))->isHidden());
        auto *reportState = report->findChild<QLabel *>(QStringLiteral("benchmarkResultState")); QVERIFY(reportState);
        QVERIFY(reportState->text().contains(QStringLiteral("无需连接 Core")));
        auto *openReport = report->findChild<QPushButton *>(QStringLiteral("benchmarkOpenReportButton")); QVERIFY(openReport);
        QVERIFY(openReport->isEnabled());
        QCoreApplication::processEvents();
        QVERIFY(reportState->mapTo(report, QPoint{}).y() <= openReport->mapTo(report, QPoint{}).y()
            + openReport->height() + reportState->fontMetrics().height() * 2);
        auto *reportScroll = window.findChild<QScrollArea *>(QStringLiteral("benchmarkReportScroll")); QVERIFY(reportScroll);
        QCOMPARE(reportScroll->horizontalScrollBar()->maximum(), 0);
        QVERIFY(window.grab().save(artifacts + QStringLiteral("/U9b-report-dpr%1.png").arg(window.devicePixelRatioF())));
        QTest::keyClick(views->tabBar(), Qt::Key_Left); QTRY_COMPARE(views->currentIndex(), 0); QCOMPARE(scenario->text(), draft);
        auto font = window.font(); font.setPointSizeF(font.pointSizeF() * 1.5); window.setFont(font);
        for (const auto *name : buttons) {
            auto *button = window.findChild<QPushButton *>(QString::fromLatin1(name));
            QTRY_VERIFY(views->widget(0)->rect().contains(QRect(button->mapTo(views->widget(0), QPoint{}), button->size())));
            QTRY_VERIFY(button->height() >= button->fontMetrics().height() + 8);
        }
        body->ensureWidgetVisible(scenario); QCoreApplication::processEvents();
        QVERIFY(scenario->width() <= scenario->maximumWidth()); QCOMPARE(scenario->text(), draft);
        for (const auto *name : {"benchmarkConfiguration", "benchmarkSession"}) {
            auto *box = window.findChild<QGroupBox *>(QString::fromLatin1(name)); QVERIFY(box);
            auto *firstLabel = box->findChild<QLabel *>(); QVERIFY(firstLabel);
            QTRY_VERIFY(firstLabel->mapTo(box, QPoint{}).y() >= box->fontMetrics().height() + 8);
        }
        QVERIFY(window.grab().save(artifacts + QStringLiteral("/U9b-font-dpr%1.png").arg(window.devicePixelRatioF())));
        views->setCurrentIndex(1); QCoreApplication::processEvents();
        QCOMPARE(reportScroll->horizontalScrollBar()->maximum(), 0);
        QVERIFY(reportState->mapTo(report, QPoint{}).y() <= openReport->mapTo(report, QPoint{}).y()
            + openReport->height() + reportState->fontMetrics().height() * 2);
        openReport->setFocus(); QTRY_VERIFY(openReport->hasFocus());
        QVERIFY(reportScroll->viewport()->rect().contains(QRect(openReport->mapTo(reportScroll->viewport(), QPoint{}), openReport->size())));
        QVERIFY(window.grab().save(artifacts + QStringLiteral("/U10a-empty-font-dpr%1.png").arg(window.devicePixelRatioF())));
    }
    void benchmarkResultsPageLayout() {
        aime::desktop::MainWindow window;
        window.resize(1120, 860); window.show();
        auto *tabs = window.findChild<QTabWidget *>(QStringLiteral("pageTabs"));
        QVERIFY(tabs); tabs->setCurrentWidget(window.findChild<QWidget *>("benchmarkPage"));
        auto *views = window.findChild<QTabWidget *>(QStringLiteral("benchmarkViews")); QVERIFY(views); views->setCurrentIndex(1);
        auto *view = window.findChild<aime::desktop::BenchmarkResultsView *>();
        QVERIFY(view); QVERIFY(view->isVisibleTo(&window));
        aime::desktop::BenchmarkResult result;
        result.metrics = {{"future_metric", 22.5, "available", "ms", std::uint64_t{10}, "Imported definition"}};
        view->displayResult(result, QStringLiteral("历史报告.zip"));
        auto *details = view->findChild<QTabWidget *>(QStringLiteral("benchmarkReportDetails")); QVERIFY(details);
        QCOMPARE(details->currentIndex(), 0);
        auto *summary = view->findChild<QLabel *>(QStringLiteral("benchmarkResultSummary")); QVERIFY(summary);
        QVERIFY(summary->text().contains(QStringLiteral("不推断轴配置")));
        QVERIFY(window.grab().save(QString::fromUtf8(AIME_GUI_TEST_ARTIFACT_DIR)
            + QStringLiteral("/U10b-overview-dpr%1.png").arg(window.devicePixelRatioF())));
        details->tabBar()->setFocus(); QTest::keyClick(details->tabBar(), Qt::Key_Right);
        QTRY_COMPARE(details->currentIndex(), 1);
        auto *open = view->findChild<QPushButton *>(QStringLiteral("benchmarkOpenReportButton"));
        auto *table = view->findChild<QTableView *>(QStringLiteral("benchmarkMetricTable"));
        QVERIFY(open->isEnabled()); QVERIFY(QAccessible::queryAccessibleInterface(table));
        auto *scroll = window.findChild<QScrollArea *>(QStringLiteral("benchmarkReportScroll"));
        QVERIFY(scroll); scroll->ensureWidgetVisible(table);
        QCoreApplication::processEvents();
        QVERIFY(window.grab().save(QString::fromUtf8(AIME_GUI_TEST_ARTIFACT_DIR) + QStringLiteral("/B03-BenchmarkPage.png")));
        window.resize(760, 460); QCoreApplication::processEvents();
        auto *filter = view->findChild<QLineEdit *>(QStringLiteral("benchmarkMetricFilter"));
        filter->setFocus(); QTest::keyClicks(filter, "future_metric");
        QCOMPARE(table->model()->rowCount(), 1);
        QCOMPARE(table->model()->data(table->model()->index(0, 0)).toString(), QStringLiteral("future_metric"));
    }
    void benchmarkHistoricalOverviewLayoutAndKeyboard() {
        aime::desktop::MainWindow window; window.resize(1120, 860); window.show();
        auto *pages = window.findChild<QTabWidget *>(QStringLiteral("pageTabs")); QVERIFY(pages);
        pages->setCurrentWidget(window.findChild<QWidget *>(QStringLiteral("benchmarkPage")));
        auto *views = window.findChild<QTabWidget *>(QStringLiteral("benchmarkViews")); QVERIFY(views); views->setCurrentIndex(1);
        auto *report = window.findChild<aime::desktop::BenchmarkResultsView *>(); QVERIFY(report);
        QSignalSpy loaded(report, &aime::desktop::BenchmarkResultsView::reportLoaded);
        report->loadPath(QString::fromUtf8(AIME_ARCHIVE_FIXTURES) + QStringLiteral("/b03-legacy-129.zip"));
        QTRY_COMPARE_WITH_TIMEOUT(loaded.size(), 1, 10000);
        auto *details = report->findChild<QTabWidget *>(QStringLiteral("benchmarkReportDetails")); QVERIFY(details);
        auto *summary = report->findChild<QLabel *>(QStringLiteral("benchmarkResultSummary")); QVERIFY(summary);
        auto *path = report->findChild<QLabel *>(QStringLiteral("benchmarkResultPath")); QVERIFY(path);
        auto *versions = report->findChild<QLabel *>(QStringLiteral("benchmarkResultVersions")); QVERIFY(versions);
        auto *source = report->findChild<QPlainTextEdit *>(QStringLiteral("benchmarkResultSource")); QVERIFY(source);
        auto *open = report->findChild<QPushButton *>(QStringLiteral("benchmarkOpenReportButton")); QVERIFY(open);
        auto *scroll = window.findChild<QScrollArea *>(QStringLiteral("benchmarkReportScroll")); QVERIFY(scroll);
        QCOMPARE(details->currentIndex(), 0); QVERIFY(summary->text().contains(QStringLiteral("129 项")));
        const auto artifacts = QString::fromUtf8(AIME_GUI_TEST_ARTIFACT_DIR);
        for (const auto *size : {"wide", "narrow", "font"}) {
            if (QString::fromLatin1(size) == QStringLiteral("narrow")) window.resize(760, 460);
            if (QString::fromLatin1(size) == QStringLiteral("font")) {
                auto font = window.font(); font.setPointSizeF(font.pointSizeF() * 1.5); window.setFont(font);
            }
            scroll->verticalScrollBar()->setValue(0); QCoreApplication::processEvents();
            QCOMPARE(scroll->horizontalScrollBar()->maximum(), 0);
            QVERIFY(scroll->viewport()->rect().contains(QRect(open->mapTo(scroll->viewport(), QPoint{}), open->size())));
            QVERIFY(summary->isVisibleTo(&window));
            for (const auto *label : {path, summary}) {
                QVERIFY(label->heightForWidth(label->width()) >= 0);
                QVERIFY(label->height() >= label->heightForWidth(label->width()));
            }
            QVERIFY(window.grab().save(artifacts + QStringLiteral("/U10b-legacy-%1-dpr%2.png")
                .arg(QString::fromLatin1(size)).arg(window.devicePixelRatioF())));
            details->setCurrentIndex(2); QCoreApplication::processEvents();
            QVERIFY(versions->height() >= versions->heightForWidth(versions->width()));
            QVERIFY(source->viewport()->height() >= source->fontMetrics().height());
            QCOMPARE(scroll->horizontalScrollBar()->maximum(), 0);
            QVERIFY(window.grab().save(artifacts + QStringLiteral("/U10b-source-%1-dpr%2.png")
                .arg(QString::fromLatin1(size)).arg(window.devicePixelRatioF())));
            details->setCurrentIndex(0); QCoreApplication::processEvents();
        }
        scroll->ensureWidgetVisible(details->tabBar()); details->tabBar()->setFocus();
        QTest::keyClick(details->tabBar(), Qt::Key_Right); QTRY_COMPARE(details->currentIndex(), 1);
        QTest::keyClick(details->tabBar(), Qt::Key_Right); QTRY_COMPARE(details->currentIndex(), 2);
        source->setFocus(); QTRY_VERIFY(source->hasFocus());
        QVERIFY(source->toPlainText().contains(QStringLiteral("包内身份已校验")));
        if (qEnvironmentVariableIsSet("AIME_UI_CAPTURE_MS"))
            QTest::qWait((std::min)(30000, (std::max)(0, qEnvironmentVariableIntValue("AIME_UI_CAPTURE_MS"))));
    }
    void logSelectionCopyAndLayout() {
        aime::desktop::MainWindow window; window.resize(1120, 860); window.show();
        auto *tabs = window.findChild<QTabWidget *>(QStringLiteral("pageTabs")); tabs->setCurrentWidget(window.findChild<QWidget *>("diagnosticsPage"));
        auto *model = window.findChild<aime::desktop::LogModel *>(); QVERIFY(model);
        model->appendBatch({{"time", "info", "core.stdout", "core", "one", "information row", false, false},
            {"time", "error", "core.stderr", "core", "one", "failure row", false, false}});
        auto *view = window.findChild<QListView *>(QStringLiteral("logView")); QVERIFY(view);
        QCOMPARE(view->model()->rowCount(), 2);
        view->selectionModel()->select(view->model()->index(1, 0), QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
        auto *copy = window.findChild<QPushButton *>(QStringLiteral("copyLogButton")); QVERIFY(copy->isEnabled());
        copy->click(); const auto text = QApplication::clipboard()->text();
        QVERIFY(text.contains(QStringLiteral("failure row"))); QVERIFY(!text.contains(QStringLiteral("information row")));
        QVERIFY(!window.findChild<QPushButton *>(QStringLiteral("copyErrorCodeButton"))->isEnabled());
        QVERIFY(!window.findChild<QPushButton *>(QStringLiteral("errorDetailsButton"))->isEnabled());
        view->selectionModel()->select(view->model()->index(0, 0), QItemSelectionModel::Select);
        copy->click();
        QCOMPARE(QApplication::clipboard()->text(), view->model()->index(0, 0).data().toString()
            + QLatin1Char('\n') + view->model()->index(1, 0).data().toString());
        auto *scroll = window.findChild<QScrollArea *>(QStringLiteral("diagnosticsPage")); QVERIFY(scroll);
        scroll->ensureWidgetVisible(copy); QCoreApplication::processEvents();
        QVERIFY(copy->isVisibleTo(&window)); QVERIFY(view->height() >= 120);
        QVERIFY(window.grab().save(QString::fromUtf8(AIME_GUI_TEST_ARTIFACT_DIR)
            + QStringLiteral("/GuiLogPage-%1.png").arg(window.screen()->devicePixelRatio())));
    }
    void logDefaultLevelAndProducerFilter() {
        aime::desktop::MainWindow window; window.resize(760, 460); window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        window.findChild<QTabWidget *>(QStringLiteral("pageTabs"))->setCurrentWidget(window.findChild<QWidget *>(QStringLiteral("diagnosticsPage")));
        auto *model = window.findChild<aime::desktop::LogModel *>(); QVERIFY(model);
        model->appendBatch({{"time", "debug", "shared", "desktop", "one", "debug GUI"},
            {"time", "info", "shared", "desktop", "one", "info GUI"},
            {"time", "info", "shared", "core", "two", "info Core"},
            {"time", "warning", "shared", "benchmark", "three", "warning worker"}});
        auto *view = window.findChild<QListView *>(QStringLiteral("logView")); QVERIFY(view);
        auto *producer = window.findChild<QComboBox *>(QStringLiteral("logProducerFilter")); QVERIFY(producer);
        QCOMPARE(view->model()->rowCount(), 3);
        producer->setCurrentIndex(producer->findData(QStringLiteral("core"))); QCOMPARE(view->model()->rowCount(), 1);
        view->selectionModel()->select(view->model()->index(0, 0), QItemSelectionModel::Select | QItemSelectionModel::Rows);
        auto *copy = window.findChild<QPushButton *>(QStringLiteral("copyLogButton")); QVERIFY(copy->isEnabled());
        copy->click(); QVERIFY(QApplication::clipboard()->text().contains(QStringLiteral("info Core")));
        QVERIFY(!QApplication::clipboard()->text().contains(QStringLiteral("info GUI")));
        producer->setCurrentIndex(producer->findData(QStringLiteral("desktop")));
        QCOMPARE(view->model()->rowCount(), 1); QVERIFY(!copy->isEnabled());
        QVERIFY(view->selectionModel()->selectedRows().isEmpty());
        auto *page = window.findChild<QScrollArea *>(QStringLiteral("diagnosticsPage")); QVERIFY(page);
        page->ensureWidgetVisible(producer); QCoreApplication::processEvents();
        QVERIFY(page->viewport()->rect().contains(QRect(producer->mapTo(page->viewport(), QPoint{}), producer->size())));
        producer->setFocus(); QTest::keyClick(producer, Qt::Key_End);
        QCOMPARE(producer->currentData().toString(), QStringLiteral("benchmark")); QCOMPARE(view->model()->rowCount(), 1);
        QVERIFY(window.grab().save(QString::fromUtf8(AIME_GUI_TEST_ARTIFACT_DIR)
            + QStringLiteral("/U8a-filters-dpr%1.png").arg(window.devicePixelRatioF())));
    }
    void runtimeRenderingAndDraftPreservation() {
        using Json = aime::runtime::detail::Json;
        const auto fixture = aime::runtime::detail::objectFromFile(aime::runtime::pathFromUtf8(AIME_STATE_FIXTURE_FILE));
        const auto encode = [](const Json &value) { return QByteArray::fromStdString(value.dump()); };
        aime::desktop::MainWindow window;
        window.show(); QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto *draft = window.findChild<QLineEdit *>(); QVERIFY(draft);
        draft->setEnabled(true); draft->setText(QStringLiteral("本地未保存草稿")); draft->setSelection(1, 3);
        const auto selected = draft->selectedText(); const auto saved = window.findChild<QLabel *>(QStringLiteral("saveState"))->text();
        auto *model = window.runtimeState(); model->beginConnecting(QStringLiteral("state-fixture"));
        QVERIFY(model->acceptIdentity(encode(fixture.at("identity"))));
        QVERIFY(model->acceptStatus(encode(fixture.at("status"))));
        QCOMPARE(window.findChild<QLabel *>(QStringLiteral("coreState"))->text(), QStringLiteral("Core 已暂停"));
        QVERIFY(window.findChild<QLabel *>(QStringLiteral("coreState"))->property("severity").toString().isEmpty());
        auto *connectionLabel = window.findChild<QLabel *>(QStringLiteral("connectionState"));
        connectionLabel->setSelection(2, 3); const auto connectionSelection = connectionLabel->selectedText();
        auto active = fixture.at("status"); active["paused"] = false;
        QVERIFY(model->acceptStatus(encode(active)));
        QCOMPARE(connectionLabel->selectedText(), connectionSelection);
        QCOMPARE(window.findChild<QLabel *>(QStringLiteral("coreState"))->property("severity").toString(), QStringLiteral("success"));
        QVERIFY(window.findChild<QLabel *>(QStringLiteral("coreState"))->text().contains(QStringLiteral("Core 运行中")));
        QVERIFY(window.findChild<QLabel *>(QStringLiteral("connectionState"))->accessibleName().contains(QStringLiteral("已连接")));
        for (int i = 0; i < 8; ++i) QVERIFY(window.findChild<QLabel *>(QStringLiteral("statusDetail%1").arg(i)));
        QCOMPARE(draft->text(), QStringLiteral("本地未保存草稿")); QCOMPARE(draft->selectedText(), selected);
        QCOMPARE(window.findChild<QLabel *>(QStringLiteral("saveState"))->text(), saved);
        window.resize(760, 460); QCoreApplication::processEvents();
        auto *compact = window.findChild<QLabel *>(QStringLiteral("compactSummary"));
        QVERIFY(compact->isVisible()); QVERIFY(!compact->text().contains(QStringLiteral("Core get_status")));
        QVERIFY(window.findChild<QLabel *>(QStringLiteral("statusDataSource"))->text().contains(QStringLiteral("Core get_status")));
        for (const auto *button : window.findChildren<QPushButton *>())
            if (button->text() == QStringLiteral("停止") || button->text() == QStringLiteral("暂停")) QVERIFY(button->isVisibleTo(&window));
        model->setConnection(aime::desktop::RuntimeStateModel::Connection::ConnectionLost, QStringLiteral("CONTROL_TIMEOUT"));
        QCOMPARE(window.findChild<QLabel *>(QStringLiteral("coreState"))->text(), QStringLiteral("Core 状态未知"));
        QVERIFY(window.findChild<QLabel *>(QStringLiteral("coreState"))->property("severity").toString().isEmpty());
        QVERIFY(window.findChild<QLabel *>(QStringLiteral("statusDataSource"))->text().contains(QStringLiteral("已过期")));
        QCOMPARE(draft->text(), QStringLiteral("本地未保存草稿"));
    }
    void commonStatusKeepsPageSpaceAndClearsPreviousOperation() {
        aime::desktop::MainWindow window; window.resize(760, 460); window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto *tabs = window.findChild<QTabWidget *>(QStringLiteral("pageTabs")); QVERIFY(tabs);
        auto *run = window.findChild<QScrollArea *>(QStringLiteral("runPage")); QVERIFY(run);
        auto *start = window.findChild<QPushButton *>(QStringLiteral("startCoreButton")); QVERIFY(run->isAncestorOf(start));
        auto *summary = window.findChild<QScrollArea *>(QStringLiteral("summaryArea")); QVERIFY(summary);
        QVERIFY(!summary->isAncestorOf(window.findChild<QWidget *>(QStringLiteral("summaryCards"))));
        QVERIFY(run->isAncestorOf(window.findChild<QLabel *>(QStringLiteral("coreState"))));
        QVERIFY(run->isAncestorOf(window.findChild<QLabel *>(QStringLiteral("saveState"))));
        for (int index = 0; index < tabs->count(); ++index)
            QVERIFY(!window.findChild<QLabel *>(tabs->widget(index)->objectName() + QStringLiteral("Subtitle")));
        tabs->setCurrentWidget(window.findChild<QWidget *>(QStringLiteral("trackingPage")));
        QVERIFY(!start->isVisibleTo(&window));
        QVERIFY(summary->height() < window.height() / 3);
        QVERIFY(tabs->height() > window.height() / 2);
        auto *operation = window.findChild<QLabel *>(QStringLiteral("operationState"));
        QVERIFY(operation->isHidden());
        operation->setText(QStringLiteral("无法暂停：尚未确认的旧操作"));
        window.runtimeState()->setConnection(aime::desktop::RuntimeStateModel::Connection::ConnectionLost, QStringLiteral("CONTROL_TIMEOUT"));
        QVERIFY(!operation->text().contains(QStringLiteral("无法暂停")));
        QVERIFY(operation->text().isEmpty()); QVERIFY(operation->isHidden());
        QVERIFY(!window.findChild<QPushButton *>(QStringLiteral("pauseCoreButton"))->isEnabled());
    }
    void runIssuesAndEnvironmentDetailsFollowFreshTelemetry() {
        using Json = aime::runtime::detail::Json;
        const auto fixture = aime::runtime::detail::objectFromFile(aime::runtime::pathFromUtf8(AIME_STATE_FIXTURE_FILE));
        const auto encode = [](const Json &value) { return QByteArray::fromStdString(value.dump()); };
        aime::desktop::MainWindow window; window.resize(1120, 800); window.show(); window.activateWindow();
        QVERIFY(QTest::qWaitForWindowExposed(&window)); QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *details = window.findChild<QWidget *>(QStringLiteral("runDetails")); QVERIFY(details && details->isHidden());
        auto *button = window.findChild<QPushButton *>(QStringLiteral("runDetailsButton")); QVERIFY(button);
        QVERIFY(button->isEnabled()); QVERIFY(!button->property("requiresCore").toBool());
        QVERIFY(!button->accessibleName().isEmpty()); QVERIFY(!button->accessibleDescription().isEmpty());
        auto *issue = window.findChild<QLabel *>(QStringLiteral("runIssueSummary")); QVERIFY(issue && issue->isHidden());
        auto *state = window.runtimeState(); state->beginConnecting(QStringLiteral("state-fixture"));
        QVERIFY(state->acceptIdentity(encode(fixture.at("identity"))));
        auto status = fixture.at("status"); QVERIFY(state->acceptStatus(encode(status)));
        QVERIFY(issue->isVisible()); QCOMPARE(issue->textFormat(), Qt::PlainText);
        QVERIFY(issue->text().contains(QStringLiteral("捕获配置无效")));
        QVERIFY(issue->text().contains(QStringLiteral("捕获已回退")));
        QCOMPARE(issue->property("severity").toString(), QStringLiteral("warning"));
        QVERIFY(details->isHidden());
        const auto artifact = QString::fromUtf8(AIME_GUI_TEST_ARTIFACT_DIR);
        QVERIFY(window.grab().save(artifact + QStringLiteral("/U1a-run-warning-dpr%1.png").arg(window.devicePixelRatioF())));
        auto *page = window.findChild<QScrollArea *>(QStringLiteral("runPage")); QVERIFY(page);
        page->ensureWidgetVisible(button); button->setFocus(); QTest::keyClick(button, Qt::Key_Space);
        QTRY_VERIFY(details->isVisible());
        auto *capture = window.findChild<QLabel *>(QStringLiteral("statusDetail5")); QVERIFY(capture);
        QVERIFY(capture->text().contains(QStringLiteral("cs2_window_not_found_or_invalid")));
        QCOMPARE(window.findChild<QLabel *>(QStringLiteral("statusDataSource"))->text(), state->sourceText());
        window.resize(760, 460); page->ensureWidgetVisible(button);
        QTRY_VERIFY(page->viewport()->rect().contains(QRect(button->mapTo(page->viewport(), QPoint{}), button->size())));
        QVERIFY(window.grab().save(artifact + QStringLiteral("/U1a-run-details-dpr%1.png").arg(window.devicePixelRatioF())));
        QTest::keyClick(button, Qt::Key_Space); QTRY_VERIFY(details->isHidden());
        status["capture_config_valid"] = true; status["capture_effective_mode"] = status["capture_requested_mode"];
        status["capture_fallback_reason"] = "none"; QVERIFY(state->acceptStatus(encode(status)));
        QVERIFY(issue->isHidden()); QVERIFY(issue->text().isEmpty());
        status["capture_fallback_reason"] = ""; QVERIFY(state->acceptStatus(encode(status))); QVERIFY(issue->isHidden());
        status["capture_fallback_reason"] = "none"; status["capture_effective_mode"] = "primary-center";
        QVERIFY(state->acceptStatus(encode(status))); QVERIFY(issue->text().contains(QStringLiteral("捕获已回退")));
        status["capture_effective_mode"] = status["capture_requested_mode"];
        status["last_error"] = "<b>test-error</b>"; QVERIFY(state->acceptStatus(encode(status)));
        QVERIFY(issue->text().contains(QStringLiteral("<b>test-error</b>")));
        QCOMPARE(issue->property("severity").toString(), QStringLiteral("error"));
        QTest::qWait(3100); state->refreshFreshness();
        QVERIFY(issue->isHidden()); QVERIFY(issue->text().isEmpty());
        QVERIFY(window.findChild<QLabel *>(QStringLiteral("coreState"))->text().contains(QStringLiteral("未知")));
        status["last_error"] = ""; status["capture_config_valid"] = "invalid-bool";
        status["capture_requested_mode"] = 7; status["capture_effective_mode"] = false;
        status["capture_fallback_reason"] = false;
        QVERIFY(state->acceptStatus(encode(status)));
        QVERIFY(issue->text().contains(QStringLiteral("捕获状态尚未确认")));
        QVERIFY(!issue->text().contains(QStringLiteral("已回退")));
        status.erase("capture_config_valid"); status["last_error"] = nullptr;
        QVERIFY(state->acceptStatus(encode(status)));
        QVERIFY(issue->text().contains(QStringLiteral("捕获状态尚未确认")));
        state->setConnection(aime::desktop::RuntimeStateModel::Connection::Disconnected);
        QVERIFY(issue->isHidden()); QVERIFY(issue->text().isEmpty());
        button->setFocus(); QTest::keyClick(button, Qt::Key_Space); QTRY_VERIFY(details->isVisible());
        QCOMPARE(window.findChild<QLabel *>(QStringLiteral("statusDataSource"))->text(), state->sourceText());
        QVERIFY(state->sourceText().contains(QStringLiteral("已过期")));
    }
    void runActionsReflowAndBasicFieldsStayCompact() {
        aime::desktop::MainWindow window; window.show(); QVERIFY(QTest::qWaitForWindowExposed(&window));
        const auto fixture = aime::runtime::detail::objectFromFile(aime::runtime::pathFromUtf8(AIME_STATE_FIXTURE_FILE));
        auto *state = window.runtimeState(); state->beginConnecting(QStringLiteral("state-fixture"));
        QVERIFY(state->acceptIdentity(QByteArray::fromStdString(fixture.at("identity").dump())));
        QVERIFY(state->acceptStatus(QByteArray::fromStdString(fixture.at("status").dump())));
        auto *page = window.findChild<QScrollArea *>(QStringLiteral("runPage")); QVERIFY(page);
        const auto artifacts = QString::fromUtf8(AIME_GUI_TEST_ARTIFACT_DIR);
        const auto normal = window.font();
        for (const auto &[size, enlarged, name] : {
                std::tuple{QSize(1120, 800), false, QStringLiteral("wide")},
                std::tuple{QSize(760, 460), false, QStringLiteral("small")},
                std::tuple{QSize(760, 460), true, QStringLiteral("font")}}) {
            auto font = normal; if (enlarged) font.setPointSizeF(font.pointSizeF() * 1.5);
            window.setFont(font);
            window.resize(size.boundedTo(window.screen()->availableGeometry().size()
                - (window.frameGeometry().size() - window.size())));
            QCoreApplication::processEvents();
            auto *details = window.findChild<QPushButton *>(QStringLiteral("runDetailsButton")); QVERIFY(details);
            details->setChecked(true);
            QTRY_COMPARE(page->horizontalScrollBar()->maximum(), 0);
            for (const auto *id : {"connectCoreButton", "startCoreButton", "stopCoreButton", "pauseCoreButton", "resumeCoreButton",
                    "restartCoreButton", "refreshStatusButton", "restoreDefaultsButton", "closeBackgroundButton"}) {
                auto *button = window.findChild<QPushButton *>(QString::fromLatin1(id)); QVERIFY(button);
                QVERIFY(button->height() >= button->fontMetrics().height() + 8);
                page->ensureWidgetVisible(button);
                QTRY_VERIFY(page->viewport()->rect().contains(QRect(button->mapTo(page->viewport(), QPoint{}), button->size())));
                QVERIFY(!button->isEnabled());
            }
            for (const auto *id : {"targetEditor", "gameSensitivityEditor", "trackingStrengthEditor"}) {
                auto *editor = window.findChild<QWidget *>(QString::fromLatin1(id)); QVERIFY(editor);
                const auto maximum = editor->fontMetrics().horizontalAdvance(QStringLiteral("-1.2345678901234567e+308")) + 32;
                QCOMPARE(editor->maximumWidth(), maximum); QVERIFY(editor->width() <= maximum);
                // QLineEdit's input-method cursor rectangle is smaller than the field being checked.
                const auto center = editor->mapTo(page->widget(), editor->rect().center());
                page->ensureVisible(center.x(), center.y(), editor->width() / 2 + 8, editor->height() / 2 + 8);
                QTRY_VERIFY2(page->viewport()->rect().contains(QRect(editor->mapTo(page->viewport(), QPoint{}), editor->size())),
                    qPrintable(QStringLiteral("%1 %2: field [%3,%4 %5x%6], viewport %7x%8, scroll %9/%10")
                        .arg(name, QString::fromLatin1(id)).arg(editor->mapTo(page->viewport(), QPoint{}).x())
                        .arg(editor->mapTo(page->viewport(), QPoint{}).y()).arg(editor->width()).arg(editor->height())
                        .arg(page->viewport()->width()).arg(page->viewport()->height())
                        .arg(page->verticalScrollBar()->value()).arg(page->verticalScrollBar()->maximum())));
            }
            auto *primary = window.findChild<QGridLayout *>(QStringLiteral("runPrimaryActionsLayout")); QVERIFY(primary);
            auto *secondary = window.findChild<QGridLayout *>(QStringLiteral("runSecondaryActionsLayout")); QVERIFY(secondary);
            QCOMPARE(primary->count(), 5); QCOMPARE(secondary->count(), 4);
            page->verticalScrollBar()->setValue(0); QTest::qWait(30);
            QVERIFY(window.grab().save(artifacts + QStringLiteral("/U1b-run-%1-dpr%2.png").arg(name).arg(window.devicePixelRatioF())));
            details->setChecked(false);
        }
    }
    void runActionsFollowViewportOnlyResize() {
        aime::desktop::MainWindow window; window.show(); QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto *page = window.findChild<QScrollArea *>(QStringLiteral("runPage")); QVERIFY(page);
        auto *controls = window.findChild<QWidget *>(QStringLiteral("runControls")); QVERIFY(controls);
        auto *grid = window.findChild<QGridLayout *>(QStringLiteral("runPrimaryActionsLayout")); QVERIFY(grid);
        page->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff); QCoreApplication::processEvents();
        int required = grid->horizontalSpacing() * 4;
        for (const auto *name : {"connectCoreButton", "startCoreButton", "stopCoreButton", "pauseCoreButton", "resumeCoreButton"})
            required += window.findChild<QPushButton *>(QString::fromLatin1(name))->sizeHint().width();
        const auto outer = page->widget()->layout()->contentsMargins();
        const auto inner = controls->layout()->contentsMargins();
        const auto frame = controls->contentsMargins();
        window.resize(window.width() - page->viewport()->width() + required + outer.left() + outer.right()
            + inner.left() + inner.right() + frame.left() + frame.right() + 6, window.height());
        auto *stop = window.findChild<QPushButton *>(QStringLiteral("stopCoreButton")); QVERIFY(stop);
        const auto stopRow = [grid, stop] {
            int row = -1, column = -1, rowSpan = -1, columnSpan = -1;
            grid->getItemPosition(grid->indexOf(stop), &row, &column, &rowSpan, &columnSpan);
            return row;
        };
        QTRY_COMPARE(stopRow(), 0); const auto mainSize = window.size();
        page->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
        QTRY_COMPARE(stopRow(), 1); QCOMPARE(window.size(), mainSize);
        QTRY_COMPARE(page->horizontalScrollBar()->maximum(), 0);
        page->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        QTRY_COMPARE(stopRow(), 0); QCOMPARE(window.size(), mainSize);
        page->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    }
    void previewOptionsFollowViewportOnlyResize() {
        aime::desktop::MainWindow window; window.show(); QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto *page = window.findChild<QScrollArea *>(QStringLiteral("previewPage")); QVERIFY(page);
        window.findChild<QTabWidget *>(QStringLiteral("pageTabs"))->setCurrentWidget(page);
        page->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff); QCoreApplication::processEvents();
        auto *grid = window.findChild<QGridLayout *>(QStringLiteral("previewOptionsLayout")); QVERIFY(grid);
        int optionWidth = 0;
        for (const auto &option : aime::desktop::previewOptions)
            if (std::string_view(option.field) != "preview_enabled")
                optionWidth = (std::max)(optionWidth, window.findChild<QCheckBox *>(QString::fromLatin1(option.field))->sizeHint().width());
        window.resize(window.width() - page->viewport()->width() + optionWidth * 2 + grid->horizontalSpacing() + 48 + 6,
            window.height());
        QTRY_COMPARE(grid->property("columns").toInt(), 2); const auto mainSize = window.size();
        page->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
        QTRY_COMPARE(grid->property("columns").toInt(), 1); QCOMPARE(window.size(), mainSize);
        QTRY_COMPARE(page->horizontalScrollBar()->maximum(), 0);
        page->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        QTRY_COMPARE(grid->property("columns").toInt(), 2); QCOMPARE(window.size(), mainSize);
    }
    void pollingBudgetsAndRenderingFeedback() {
        using Json = aime::runtime::detail::Json;
        const auto fixture = aime::runtime::detail::objectFromFile(aime::runtime::pathFromUtf8(AIME_STATE_FIXTURE_FILE));
        const auto encode = [](const Json &value) { return QByteArray::fromStdString(value.dump()); };
        aime::desktop::MainWindow window; window.show(); QVERIFY(QTest::qWaitForWindowExposed(&window));
        QCOMPARE(window.pollingInterval(), std::chrono::milliseconds(1000));
        window.showMinimized(); QCoreApplication::processEvents();
        QCOMPARE(window.pollingInterval(), std::chrono::milliseconds(5000));
        window.showNormal(); QCoreApplication::processEvents();
        auto *model = window.runtimeState(); model->beginConnecting(QStringLiteral("state-fixture"));
        QVERIFY(model->acceptIdentity(encode(fixture.at("identity"))));
        auto status = fixture.at("status"); status["tracking_trace_recording"] = true;
        QVERIFY(model->acceptStatus(encode(status)));
        QCOMPARE(window.pollingInterval(), std::chrono::milliseconds(10000));
        QCOMPARE(window.parameterPollingInterval(), std::chrono::milliseconds(10000));
        status["tracking_trace_recording"] = false; QVERIFY(model->acceptStatus(encode(status)));
        QCOMPARE(window.pollingInterval(), std::chrono::milliseconds(1000));
        QCOMPARE(window.parameterPollingInterval(), std::chrono::milliseconds(2000));
        QElapsedTimer total; total.start(); qint64 maximum = 0;
        for (int i = 0; i < 100; ++i) {
            status["infer_fps"] = 55.5 + i; QElapsedTimer update; update.start();
            QVERIFY(model->acceptStatus(encode(status))); maximum = (std::max)(maximum, update.nsecsElapsed());
        }
        qInfo() << "A13 100 snapshot renders wall_ms" << total.elapsed() << "maximum_ns" << maximum;
        QVERIFY(maximum < 100000000);
    }
    void contextPathAdapter() {
        QFile file(QString::fromUtf8(AIME_CONTEXT_FIXTURE_ROOT) + QStringLiteral("/cases.json"));
        const bool opened = file.open(QIODevice::ReadOnly);
        QVERIFY(opened);
        QJsonParseError error;
        const auto document = QJsonDocument::fromJson(file.readAll(), &error);
        QCOMPARE(error.error, QJsonParseError::NoError);
        QVERIFY(document.isArray());
        QCOMPARE(document.array().size(), 4);
        for (const auto &entry : document.array()) {
            const auto row = entry.toObject();
            aime::runtime::LoadOptions options;
            options.consumer_file = std::filesystem::path(row.value(QStringLiteral("consumer_file")).toString().toStdWString());
            options.developer_root = std::filesystem::path(row.value(QStringLiteral("developer_root")).toString().toStdWString());
            options.local_app_data_override = std::filesystem::path(row.value(QStringLiteral("local_app_data_override")).toString().toStdWString());
            const auto service = aime::desktop::PathService::load(row.value(QStringLiteral("file")).toString(), options);
            QCOMPARE(service.dataRoot(), row.value(QStringLiteral("expected_data_root")).toString());
            QCOMPARE(service.stateRoot(), row.value(QStringLiteral("expected_state_root")).toString());
            QVERIFY_EXCEPTION_THROWN(service.checkedWritePath(QStringLiteral("D:/AIMe/forbidden.json")), std::runtime_error);
            QVERIFY_EXCEPTION_THROWN(service.checkedWritePath(service.dataRoot() + QStringLiteral("/COM¹.txt")), std::runtime_error);
        }
    }
    void releaseReconnectIdentityBoundaries() {
        try {
        namespace rt = aime::runtime;
        namespace dt = aime::desktop;
        using Json = rt::detail::Json;
        QTemporaryDir temporary(QString::fromUtf8(AIME_GUI_TEST_ARTIFACT_DIR) + QStringLiteral("/DD04-release-XXXXXX"));
        QVERIFY(temporary.isValid());
        const auto root = rt::fs::path(temporary.path().toStdWString());
        QFile casesFile(QString::fromUtf8(AIME_CONTEXT_FIXTURE_ROOT) + QStringLiteral("/cases.json"));
        const bool opened = casesFile.open(QIODevice::ReadOnly);
        QVERIFY(opened);
        QVERIFY(casesFile.size() <= 1024 * 1024);
        const auto rows = Json::parse(casesFile.readAll().toStdString());
        QVERIFY(rows.is_array());
        Json releaseRow;
        for (const auto &row : rows) {
            const auto document = rt::detail::objectFromFile(rt::pathFromUtf8(row.at("file").get<std::string>()));
            if (document.at("mode") == "release") releaseRow = row;
        }
        QVERIFY(!releaseRow.is_null());
        const auto source = rt::detail::objectFromFile(rt::pathFromUtf8(releaseRow.at("file").get<std::string>()));
        const auto package = root / L"中文 发布包";
        rt::fs::copy(rt::pathFromUtf8(source.at("package_root").get<std::string>()), package, rt::fs::copy_options::recursive);
        const auto executable = package / "core/AIMeCore.exe";
        rt::fs::copy_file(rt::pathFromUtf8(AIME_PROCESS_TEST_CHILD), executable, rt::fs::copy_options::overwrite_existing);
        // Context fixtures provide empty contract directories; peer checks use their pinned fixture bytes.
        for (const auto &[name, bytes] : std::array<std::pair<const char *, const char *>, 2>{{
                {"MODEL_CONTRACT.json", "model contract"}, {"TRACKING_PARAMETERS.json", "parameter contract"}}}) {
            std::ofstream output(package / "contracts" / name, std::ios::binary); output << bytes; QVERIFY(output.good());
        }
        auto manifest = rt::detail::objectFromFile(package / "release.json");
        manifest["components"]["core"]["artifact_sha256"] = rt::sha256File(executable);
        { std::ofstream output(package / "release.json", std::ios::binary); output << manifest.dump(); QVERIFY(output.good()); }
        rt::LoadOptions options; options.consumer_file = package / "AIMe.exe"; options.local_app_data_override = root / L"模拟 用户";
        const auto old = rt::createReleaseRuntimeContext(options, "10000000-0000-4000-8000-000000000001");
        const auto fresh = rt::createReleaseRuntimeContext(options, "10000000-0000-4000-8000-000000000002");
        const auto freshFile = QString::fromStdWString((fresh.state_root / "context.json").native());
        // Historical GUI contexts are streamed without imposing a lifetime launch limit.
        for (int i = 0; i < 1030; ++i)
            rt::fs::create_directory(fresh.state_root.parent_path() / ("historical-" + std::to_string(i)));
        QCOMPARE(dt::PathService::selectReleaseContext(fresh, options), freshFile);
        const auto launch = old.state_root / "launch-context.json";
        rt::writeRuntimeJson(old, launch, rt::detail::objectFromFile(old.state_root / "context.json").dump());
        rt::fs::create_directories(old.logs_root);
        dt::ChildProcessLaunch process;
        process.context = old; process.executable = executable; process.working_directory = package;
        process.arguments = {L"--sleep", L"10000"};
        process.environment[L"SystemRoot"] = qEnvironmentVariable("SystemRoot").toStdWString();
        process.environment[L"PATH"] = (qEnvironmentVariable("SystemRoot") + QStringLiteral("/System32")).toStdWString();
        auto child = dt::WindowsChildProcess::launch(process);
        const auto cleanup = qScopeGuard([&] {
            try {
                if (!child.exitCode()) child.terminateOwned(0);
                for (int i = 0; i < 200 && !child.exitCode(); ++i) QTest::qWait(5);
                if (!child.exitCode()) QTest::qFail("Release reconnect fixture child cleanup deadline", __FILE__, __LINE__);
            } catch (const std::exception &error) { QTest::qFail(error.what(), __FILE__, __LINE__); }
        });
        Json components = Json::object();
        for (const auto &[role, component] : old.components) components[role] = component.component_id;
        Json identity = {{"schema", "aime.v2.instance.v1"}, {"protocol_schema", "aime.v2.control.v1"},
            {"ready", true}, {"stage", "ready"}, {"control_host", "127.0.0.1"}, {"control_port", 49001U},
            {"application_id", old.application_id}, {"app_version", old.app_version}, {"runtime_id", old.runtime_id},
            {"mode", old.mode}, {"artifact_origin", old.artifact_origin}, {"workspace_id", old.workspace_id},
            {"dev_channel", old.dev_channel}, {"release_id", old.release_id}, {"test_run_id", old.test_run_id},
            {"namespace_id", old.namespace_id}, {"instance_id", old.instance_id}, {"settings_schema", old.settings_schema},
            {"build_id", old.build_id}, {"component_ids", components},
            {"core_artifact_sha256", old.components.at("core").artifact_sha256},
            {"model_sha256", rt::sha256File(old.model_file)},
            {"model_contract_sha256", rt::sha256File(old.contracts_dir / "MODEL_CONTRACT.json")},
            {"parameter_manifest_sha256", rt::sha256File(old.contracts_dir / "TRACKING_PARAMETERS.json")},
            {"core_exe", rt::pathToUtf8(old.core_exe)}, {"package_root", rt::pathToUtf8(old.package_root)},
            {"core_pid", child.identity().pid}, {"process_creation_filetime", std::to_string(child.identity().creation_filetime)}};
        const auto identityFile = old.state_root / "instance.json";
        rt::writeRuntimeJson(old, identityFile, identity.dump());
        QCOMPARE(dt::PathService::selectReleaseContext(fresh, options), QString::fromStdWString(launch.native()));
        // Detaching a verified peer releases observation without terminating its process.
        for (const bool lostConnection : {false, true}) {
            dt::ControlClient client;
            dt::AppController controller;
            controller.bind(client, old, QString::fromStdWString(launch.native()), options);
            QVERIFY(!controller.detachCoreForBackground());
            client.identityReady(QByteArray::fromStdString(identity.dump()));
            QVERIFY(!client.canWrite());
            if (lostConnection) client.operationFailed(QStringLiteral("CTRL_CONNECTION_FAILED"));
            else client.commandUncertain(QStringLiteral("pause"));
            QVERIFY(controller.detachCoreForBackground());
            QVERIFY(!child.exitCode());
            QVERIFY(!controller.detachCoreForBackground());
        }
        auto invalid = identity; invalid["process_creation_filetime"] = std::to_string(child.identity().creation_filetime + 1);
        rt::writeRuntimeJson(old, identityFile, invalid.dump());
        QCOMPARE(dt::PathService::selectReleaseContext(fresh, options), freshFile);
        invalid = identity; invalid["namespace_id"] = "other";
        rt::writeRuntimeJson(old, identityFile, invalid.dump());
        QVERIFY_EXCEPTION_THROWN(dt::PathService::selectReleaseContext(fresh, options), std::runtime_error);
        invalid = identity; invalid["stage"] = "initializing"; invalid["ready"] = false;
        rt::writeRuntimeJson(old, identityFile, invalid.dump());
        QVERIFY_EXCEPTION_THROWN(dt::PathService::selectReleaseContext(fresh, options), std::runtime_error);
        rt::writeRuntimeJson(old, identityFile, identity.dump());
        const auto second = rt::createReleaseRuntimeContext(options, "10000000-0000-4000-8000-000000000003");
        rt::writeRuntimeJson(second, second.state_root / "launch-context.json", rt::detail::objectFromFile(second.state_root / "context.json").dump());
        invalid = identity; invalid["instance_id"] = second.instance_id;
        rt::writeRuntimeJson(second, second.state_root / "instance.json", invalid.dump());
        QVERIFY_EXCEPTION_THROWN(dt::PathService::selectReleaseContext(fresh, options), std::runtime_error);
        child.terminateOwned(0);
        QTRY_VERIFY_WITH_TIMEOUT(child.exitCode().has_value(), 2000);
        // A dead record is screened before opening its obsolete context or hashing its package.
        QVERIFY(rt::fs::remove(launch));
        QVERIFY(rt::fs::remove(second.state_root / "launch-context.json"));
        QCOMPARE(dt::PathService::selectReleaseContext(fresh, options), freshFile);
        auto dev = fresh; dev.mode = "dev";
        QVERIFY_EXCEPTION_THROWN(dt::PathService::selectReleaseContext(dev, options), std::runtime_error);
        } catch (const std::exception &error) { QFAIL(error.what()); }
    }
    void initTestCase() {
        auto *nativeStyle = qApp->style();
        const auto nativePalette = qApp->palette();
        const auto nativeFont = qApp->font();
        const auto nativeSheet = qApp->styleSheet();
        aime::desktop::applyTheme(*qApp, true);
        QCOMPARE(qApp->style(), nativeStyle);
        QCOMPARE(qApp->palette(), nativePalette);
        QCOMPARE(qApp->font(), nativeFont);
        QCOMPARE(qApp->styleSheet(), nativeSheet);
        aime::desktop::applyTheme(*qApp, false);
        QVERIFY(QFile::exists(QStringLiteral(":/aime/resources/theme.qss")));
        qInfo() << "screen_dpr" << qApp->primaryScreen()->devicePixelRatio();
    }
    void disconnectedAndSevenPages() {
        aime::desktop::MainWindow window;
        auto *tabs = window.findChild<QTabWidget *>(QStringLiteral("pageTabs"));
        QVERIFY(tabs);
        const QStringList names{QStringLiteral("运行"), QStringLiteral("实时预览"), QStringLiteral("跟踪参数"),
            QStringLiteral("其它功能"), QStringLiteral("性能测试"), QStringLiteral("热键"), QStringLiteral("诊断")};
        QCOMPARE(tabs->count(), names.size());
        for (int index = 0; index < tabs->count(); ++index) {
            QCOMPARE(tabs->tabText(index), names[index]);
            tabs->setCurrentIndex(index);
            QVERIFY(tabs->currentWidget());
        }
        QCOMPARE(window.findChild<QLabel *>(QStringLiteral("connectionState"))->text(),
                 QStringLiteral("未连接"));
        QCOMPARE(window.findChild<QLabel *>(QStringLiteral("coreState"))->text(), QStringLiteral("Core 状态未知"));
        QCOMPARE(window.findChild<QLabel *>(QStringLiteral("saveState"))->text(), QStringLiteral("尚未加载设置"));
        const auto buttons = window.findChildren<QPushButton *>();
        QVERIFY(buttons.size() >= 20);
        for (const auto *button : buttons) {
            if (button->objectName() == QStringLiteral("parameterDetailsButton")) {
                QVERIFY(!button->property("requiresCore").toBool());
                QVERIFY(!button->isEnabled());
                QVERIFY(!button->accessibleName().isEmpty()); QVERIFY(!button->accessibleDescription().isEmpty());
                continue;
            }
            if (button->objectName() == QStringLiteral("bodyParameterButton")
                    || button->objectName() == QStringLiteral("headBodyParameterButton")
                    || button->objectName() == QStringLiteral("previewDetailsButton")
                    || button->objectName() == QStringLiteral("runDetailsButton")
                    || button->objectName() == QStringLiteral("closeDiagnosticDetailsButton")
                    || button->objectName() == QStringLiteral("trackingFilesButton")) {
                QVERIFY(button->isEnabled()); QVERIFY(!button->property("requiresCore").toBool());
                QVERIFY(!button->accessibleName().isEmpty()); QVERIFY(!button->accessibleDescription().isEmpty());
                continue;
            }
            if (button->objectName() == QStringLiteral("startBenchmarkButton")
                    || button->objectName() == QStringLiteral("stopBenchmarkButton")
                    || button->objectName() == QStringLiteral("saveBenchmarkDraftButton")
                    || button->objectName() == QStringLiteral("benchmarkCurrentReportButton")
                    || button->objectName() == QStringLiteral("benchmarkOutputDirectoryButton")) {
                QVERIFY(!button->isEnabled());
                QVERIFY(!button->accessibleName().isEmpty()); QVERIFY(!button->accessibleDescription().isEmpty());
                QCOMPARE(button->property("requiresCore").toBool(), button->objectName() == QStringLiteral("startBenchmarkButton")
                    || button->objectName() == QStringLiteral("stopBenchmarkButton"));
                continue;
            }
            if (button->objectName() == QStringLiteral("benchmarkOpenReportButton")
                    || button->objectName() == QStringLiteral("benchmarkCancelReadButton")) {
                QCOMPARE(button->isEnabled(), button->objectName() == QStringLiteral("benchmarkOpenReportButton"));
                QVERIFY(!button->accessibleName().isEmpty());
                QVERIFY(!button->accessibleDescription().isEmpty());
                QVERIFY(!button->property("requiresCore").toBool());
                continue;
            }
            if (button->objectName() == QStringLiteral("importTrackingProfileButton")
                    || button->objectName() == QStringLiteral("exportSavedProfileButton")
                    || button->objectName() == QStringLiteral("restoreTrackingDefaultsButton")
                    || button->objectName() == QStringLiteral("cancelTrackingImportButton")) {
                QVERIFY(!button->isEnabled()); QVERIFY(!button->property("requiresCore").toBool());
                QVERIFY(!button->accessibleName().isEmpty()); QVERIFY(!button->accessibleDescription().isEmpty());
                continue;
            }
            QVERIFY(!button->isEnabled());
            QVERIFY(!button->accessibleName().isEmpty());
            QVERIFY2(!button->accessibleDescription().isEmpty(), qPrintable(button->objectName()));
            if (button->objectName() != QStringLiteral("cancelDraftButton")
                    && button->objectName() != QStringLiteral("cancelHotkeysButton")
                    && button->objectName() != QStringLiteral("copyLogButton")
                    && button->objectName() != QStringLiteral("copyErrorCodeButton")
                    && button->objectName() != QStringLiteral("errorDetailsButton")
                    && button->objectName() != QStringLiteral("retryLogitechButton")
                    && button->objectName() != QStringLiteral("switchWindowsInputButton")
                    && button->objectName() != QStringLiteral("verifyCurrentInputButton")
                    && button->objectName() != QStringLiteral("exportDiagnosticsButton")
                    && button->objectName() != QStringLiteral("exportSelectedDiagnosticsButton"))
                QVERIFY(button->property("requiresCore").toBool());
        }
        for (const auto *box : window.findChildren<QCheckBox *>()) {
            QVERIFY(!box->isEnabled());
            QCOMPARE(box->checkState(), box->objectName() == QStringLiteral("hotkeyVoiceCheck")
                || box->objectName() == QStringLiteral("keyTrackingCheck") ? Qt::Unchecked : Qt::PartiallyChecked);
        }
        auto *table = window.findChild<QTableView *>(QStringLiteral("parameterTable"));
        QVERIFY(table);
        QCOMPARE(table->model()->rowCount(), 133);
        QCOMPARE(table->model()->columnCount(), 5);
        QVERIFY(window.findChild<QLineEdit *>(QStringLiteral("parameterSearch"))->isEnabled());
        QCOMPARE(window.findChild<QComboBox *>(QStringLiteral("parameterModuleFilter"))->count(), 12);
        auto *accessible = QAccessible::queryAccessibleInterface(tabs);
        QVERIFY(accessible);
        QCOMPARE(accessible->text(QAccessible::Name), QStringLiteral("控制面板页面"));
    }
    void sidebarUsesStablePageIdsAndKeepsParameterPaths() {
        aime::desktop::MainWindow window;
        auto *navigation = window.findChild<QListWidget *>(QStringLiteral("pageNavigation")); QVERIFY(navigation);
        auto *tabs = window.findChild<QTabWidget *>(QStringLiteral("pageTabs")); QVERIFY(tabs);
        QCOMPARE(navigation->count(), 7);
        for (int row = 0; row < navigation->count(); ++row) {
            navigation->selectionModel()->select(navigation->model()->index(row, 0),
                QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
            QCOMPARE(tabs->currentWidget()->objectName(), navigation->item(row)->data(Qt::UserRole).toString());
            QCOMPARE(navigation->currentRow(), row);
        }
        QTest::keyClick(navigation, Qt::Key_Up);
        QCOMPARE(navigation->currentRow(), 5);
        QCOMPARE(tabs->currentWidget()->objectName(), QStringLiteral("hotkeysPage"));
        QTest::keyClick(navigation, Qt::Key_Down);
        QCOMPARE(navigation->currentRow(), 6);
        navigation->clearSelection();
        QCOMPARE(tabs->currentWidget()->objectName(), QStringLiteral("diagnosticsPage"));
        navigation->setCurrentRow(3);
        QCOMPARE(tabs->currentWidget()->objectName(), QStringLiteral("otherFeaturesPage"));
        window.findChild<QPushButton *>(QStringLiteral("bodyParameterButton"))->click();
        QCOMPARE(tabs->currentWidget()->objectName(), QStringLiteral("trackingPage"));
        QCOMPARE(navigation->currentRow(), 2);
        QCOMPARE(window.findChild<QLineEdit *>(QStringLiteral("parameterSearch"))->text(), QStringLiteral("control.body_anchor_offset_ratio"));
        QCOMPARE(window.findChild<QTableView *>(QStringLiteral("parameterTable"))->model()->rowCount(), 1);
        navigation->setCurrentRow(3);
        window.findChild<QPushButton *>(QStringLiteral("headBodyParameterButton"))->click();
        QCOMPARE(window.findChild<QTableView *>(QStringLiteral("parameterTable"))->model()->rowCount(), 1);
        QCOMPARE(window.findChild<QLineEdit *>(QStringLiteral("parameterSearch"))->text(), QStringLiteral("selection.body_first_head_fallback_enabled"));
        tabs->setCurrentWidget(window.findChild<QWidget *>(QStringLiteral("diagnosticsPage")));
        QCOMPARE(navigation->currentRow(), 6);
        QVERIFY(tabs->currentWidget()->isAncestorOf(window.findChild<QListView *>(QStringLiteral("logView"))));
        tabs->setCurrentWidget(window.findChild<QWidget *>(QStringLiteral("hotkeysPage")));
        QCOMPARE(navigation->currentRow(), 5);
        QVERIFY(tabs->currentWidget()->isAncestorOf(window.findChild<QPushButton *>(QStringLiteral("applyHotkeysButton"))));
    }
    void bodyHeightDefaultAndOfflineControls() {
        aime::desktop::MainWindow window;
        auto *adaptive = window.findChild<QCheckBox *>(QStringLiteral("headBodyAdaptiveCheck")); QVERIFY(adaptive);
        QVERIFY(!adaptive->isEnabled()); QCOMPARE(adaptive->checkState(), Qt::PartiallyChecked);
        auto *height = window.findChild<QSlider *>(QStringLiteral("bodyHeightSlider")); QVERIFY(height);
        auto *percent = window.findChild<QSpinBox *>(QStringLiteral("bodyHeightPercent")); QVERIFY(percent);
        QCOMPARE(height->minimum(), 10); QCOMPARE(height->maximum(), 90); QCOMPARE(height->value(), 28);
        QCOMPARE(percent->minimum(), 10); QCOMPARE(percent->maximum(), 90); QCOMPARE(percent->value(), 28);
        QCOMPARE(percent->singleStep(), 1); QVERIFY(!percent->isEnabled()); QVERIFY(!height->isEnabled());
        QVERIFY(!window.findChild<QLabel *>(QStringLiteral("currentAimPoint")));
        auto *page = window.findChild<QWidget *>(QStringLiteral("otherFeaturesPage"));
        QVERIFY(page->isAncestorOf(percent)); QVERIFY(!percent->accessibleName().isEmpty());
        QCOMPARE(adaptive->parentWidget(), percent->parentWidget());
        QVERIFY(QAccessible::queryAccessibleInterface(percent));
        QVERIFY(!window.findChild<QPushButton *>(QStringLiteral("applyBodyHeightButton"))->isEnabled());
    }

    void parameterDraftEditingAndCopyRemainLocal() {
        aime::desktop::MainWindow window;
        auto *edits = window.parameterEditModel();
        QVERIFY(edits);
        auto *table = window.findChild<QTableView *>(QStringLiteral("parameterTable"));
        QVERIFY(table);
        auto *source = qobject_cast<aime::desktop::ParameterTableModel *>(
            qobject_cast<QSortFilterProxyModel *>(table->model())->sourceModel());
        QVERIFY(source);
        const auto findRow = [source](const QString &name) {
            for (int row = 0; row < source->rowCount(); ++row) {
                if (source->index(row, 0).data(aime::desktop::ParameterTableModel::ParameterNameRole).toString() == name)
                    return row;
            }
            return -1;
        };
        const auto gridRow = findRow(QStringLiteral("gmc.grid_size"));
        QVERIFY(gridRow >= 0);
        QVERIFY(source->setData(source->index(gridRow, aime::desktop::ParameterTableModel::DraftColumn),
                                QVariant::fromValue<qlonglong>(5), Qt::EditRole));
        QCOMPARE(edits->dirtyCount(), 2);
        QCOMPARE(std::get<std::int64_t>(*edits->draftValue("gmc.max_features")), std::int64_t{250});
        QVERIFY(window.findChild<QPushButton *>(QStringLiteral("cancelDraftButton"))->isEnabled());

        const auto derivedRow = findRow(QStringLiteral("gmc.max_features"));
        const auto derivedIndex = source->index(derivedRow, aime::desktop::ParameterTableModel::DraftColumn);
        QVERIFY(!(source->flags(derivedIndex) & Qt::ItemIsEditable));
        table->setCurrentIndex(qobject_cast<QSortFilterProxyModel *>(table->model())->mapFromSource(derivedIndex));
        table->setFocus();
        QAction *copyAction = nullptr;
        for (auto *action : table->actions())
            if (action->shortcut() == QKeySequence::Copy) copyAction = action;
        QVERIFY(copyAction);
        QTRY_VERIFY_WITH_TIMEOUT((copyAction->trigger(), QApplication::clipboard()->text() == QStringLiteral("250")), 3000);
        auto *copyId = table->findChild<QAction *>(QStringLiteral("copyParameterIdAction"));
        QVERIFY(copyId);
        QTRY_VERIFY_WITH_TIMEOUT((copyId->trigger(), QApplication::clipboard()->text() == QStringLiteral("gmc.max_features")), 3000);

        window.findChild<QPushButton *>(QStringLiteral("cancelDraftButton"))->click();
        QCOMPARE(edits->dirtyCount(), 0);
        QCOMPARE(std::get<std::int64_t>(*edits->draftValue("gmc.max_features")), std::int64_t{160});
    }

    void trackingPrimaryActionsStayFixedWhileBrowsing() {
        aime::desktop::MainWindow window; window.resize(760, 460); window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        window.findChild<QTabWidget *>(QStringLiteral("pageTabs"))->setCurrentWidget(window.findChild<QWidget *>(QStringLiteral("trackingPage")));
        auto *page = window.findChild<QScrollArea *>(QStringLiteral("trackingPage")); QVERIFY(page);
        auto *body = window.findChild<QScrollArea *>(QStringLiteral("trackingContentScroll")); QVERIFY(body);
        auto *table = window.findChild<QTableView *>(QStringLiteral("parameterTable")); QVERIFY(table);
        aimer::TrackingConfig config;
        auto *edits = window.parameterEditModel(); QVERIFY(edits->loadSavedDraft(config.defaultValues(), true));
        QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest); QCoreApplication::processEvents();
        QList<QRect> before;
        for (const auto *name : {"applyParameterDraftButton", "retrySettingsButton", "restoreSavedSettingsButton", "cancelDraftButton"}) {
            auto *button = window.findChild<QPushButton *>(QString::fromLatin1(name)); QVERIFY(button);
            QTRY_VERIFY(page->viewport()->rect().contains(QRect(button->mapTo(page->viewport(), QPoint{}), button->size())));
            before.append(QRect(button->mapTo(page->viewport(), QPoint{}), button->size()));
            QVERIFY(QAccessible::queryAccessibleInterface(button));
        }
        table->scrollToBottom(); QVERIFY(table->verticalScrollBar()->value() > 0);
        body->verticalScrollBar()->setValue(body->verticalScrollBar()->maximum()); QCoreApplication::processEvents();
        int index = 0;
        for (const auto *name : {"applyParameterDraftButton", "retrySettingsButton", "restoreSavedSettingsButton", "cancelDraftButton"}) {
            auto *button = window.findChild<QPushButton *>(QString::fromLatin1(name));
            QCOMPARE(QRect(button->mapTo(page->viewport(), QPoint{}), button->size()), before.at(index++));
        }
        auto *cancel = window.findChild<QPushButton *>(QStringLiteral("cancelDraftButton")); QVERIFY(cancel->isEnabled());
        cancel->setFocus(); QTest::keyClick(cancel, Qt::Key_Space); QVERIFY(!edits->hasDraft());
        QVERIFY(window.grab().save(QString::fromUtf8(AIME_GUI_TEST_ARTIFACT_DIR)
            + QStringLiteral("/U4c-fixed-small-dpr%1.png").arg(window.devicePixelRatioF())));
        window.resize(1120, 800); body->verticalScrollBar()->setValue(0); QCoreApplication::processEvents();
        QVERIFY(window.grab().save(QString::fromUtf8(AIME_GUI_TEST_ARTIFACT_DIR)
            + QStringLiteral("/U4c-fixed-wide-dpr%1.png").arg(window.devicePixelRatioF())));
        window.resize(760, 460);
        auto larger = window.font(); larger.setPointSizeF(larger.pointSizeF() * 1.5); window.setFont(larger);
        for (const auto *name : {"applyParameterDraftButton", "retrySettingsButton", "restoreSavedSettingsButton", "cancelDraftButton"}) {
            auto *button = window.findChild<QPushButton *>(QString::fromLatin1(name));
            QTRY_VERIFY(page->viewport()->rect().contains(QRect(button->mapTo(page->viewport(), QPoint{}), button->size())));
            QVERIFY(button->height() >= button->fontMetrics().height() + 8);
        }
        if (window.findChild<QLabel *>(QStringLiteral("trackingPageTitle"))->isHidden())
            QTRY_VERIFY(window.findChild<QPushButton *>(QStringLiteral("applyParameterDraftButton"))->mapTo(page->viewport(), QPoint{}).y()
                <= page->widget()->layout()->contentsMargins().top() + page->fontMetrics().height());
        QVERIFY(window.grab().save(QString::fromUtf8(AIME_GUI_TEST_ARTIFACT_DIR)
            + QStringLiteral("/U4c-fixed-font-dpr%1.png").arg(window.devicePixelRatioF())));
    }
    void parameterDetailsButtonFollowsSelectionAndKeepsDraft() {
        aime::desktop::MainWindow window; window.resize(760, 460); window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        window.findChild<QTabWidget *>(QStringLiteral("pageTabs"))->setCurrentIndex(2);
        auto *button = window.findChild<QPushButton *>(QStringLiteral("parameterDetailsButton")); QVERIFY(button);
        auto *table = window.findChild<QTableView *>(QStringLiteral("parameterTable")); QVERIFY(table);
        auto *search = window.findChild<QLineEdit *>(QStringLiteral("parameterSearch")); QVERIFY(search);
        table->selectionModel()->clearCurrentIndex(); QVERIFY(!button->isEnabled());
        search->setText(QStringLiteral("association.low_max_cost"));
        QCOMPARE(table->model()->rowCount(), 1);
        table->setCurrentIndex(table->model()->index(0, 0));
        QVERIFY(button->isEnabled()); QVERIFY(button->isVisible());
        QVERIFY(button->width() <= button->sizeHint().width() + 2);
        aimer::TrackingConfig config; auto *edits = window.parameterEditModel();
        QVERIFY(edits->updateRuntimeSnapshot("details-button", 1, config.defaultValues()));
        const auto exact = std::nextafter(0.55, 1.0);
        QVERIFY(edits->setDraftValue("association.low_max_cost", exact));
        const auto before = config.profileSha256(edits->draftValues());
        button->setFocus(Qt::TabFocusReason); QTest::keyClick(button, Qt::Key_Space);
        auto *dialog = table->findChild<QDialog *>(QStringLiteral("parameterDetailsDialog")); QVERIFY(dialog);
        QTRY_VERIFY(dialog->isVisible());
        auto *text = dialog->findChild<QPlainTextEdit *>(QStringLiteral("parameterDetailsText")); QVERIFY(text);
        QVERIFY(text->isReadOnly());
        QVERIFY(text->toPlainText().contains(edits->valueText("association.low_max_cost", exact)));
        QCOMPARE(config.profileSha256(edits->draftValues()), before);
        dialog->reject(); search->setText(QStringLiteral("no-matching-parameter"));
        QCOMPARE(table->model()->rowCount(), 0); QVERIFY(!button->isEnabled());
        QCOMPARE(config.profileSha256(edits->draftValues()), before);
    }
    void selectedParameterDetailsAreExactReadOnlyAndBounded() {
        using Table = aime::desktop::ParameterTableModel;
        aimer::TrackingConfig config;
        auto window = std::make_unique<aime::desktop::MainWindow>();
        window->resize(760, 460); window->show(); window->activateWindow();
        QVERIFY(QTest::qWaitForWindowExposed(window.get()));
        QVERIFY(QTest::qWaitForWindowActive(window.get()));
        window->findChild<QTabWidget *>(QStringLiteral("pageTabs"))->setCurrentIndex(2);
        auto *table = window->findChild<QTableView *>(QStringLiteral("parameterTable")); QVERIFY(table);
        auto *action = table->findChild<QAction *>(QStringLiteral("parameterDetailsAction")); QVERIFY(action);
        table->selectionModel()->clearCurrentIndex(); QVERIFY(!action->isEnabled());
        action->trigger(); QVERIFY(!table->findChild<QDialog *>());
        auto *search = window->findChild<QLineEdit *>(QStringLiteral("parameterSearch")); QVERIFY(search);
        search->setText(QStringLiteral("association.low_max_cost"));
        QCOMPARE(table->model()->rowCount(), 1);
        table->setCurrentIndex(table->model()->index(0, Table::DraftColumn));
        table->setFocus(); QVERIFY(action->isEnabled());
        QTest::keyClick(table, Qt::Key_F1);
        QTRY_VERIFY(table->findChild<QDialog *>(QStringLiteral("parameterDetailsDialog")));
        QPointer<QDialog> dialog = table->findChild<QDialog *>(QStringLiteral("parameterDetailsDialog"));
        QTRY_VERIFY(dialog->isVisible()); QVERIFY(!dialog->isModal());
        auto *text = dialog->findChild<QPlainTextEdit *>(QStringLiteral("parameterDetailsText")); QVERIFY(text);
        QVERIFY(text->isReadOnly()); QVERIFY(!text->accessibleName().isEmpty());
        QVERIFY(!text->accessibleDescription().isEmpty());
        QVERIFY(QAccessible::queryAccessibleInterface(text));
        QVERIFY(text->toPlainText().contains(QStringLiteral("当前精确值：—")));
        QVERIFY(text->toPlainText().contains(QStringLiteral("尚未从 Core")));
        QVERIFY(text->toPlainText().contains(table->currentIndex().data(Qt::ToolTipRole).toString()));
        const auto unknown = text->toPlainText();
        QTest::keyClick(text, Qt::Key_Tab);
        auto *close = dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Close); QVERIFY(close);
        QCOMPARE(close->text(), QStringLiteral("关闭"));
        QVERIFY(!close->accessibleName().isEmpty()); QVERIFY(!close->accessibleDescription().isEmpty());
        QTRY_VERIFY(close->hasFocus()); QTest::keyClick(close, Qt::Key_Space);
        QTRY_VERIFY(!dialog->isVisible());
        auto *edits = window->parameterEditModel();
        QVERIFY(edits->updateRuntimeSnapshot("details-core", 1, config.defaultValues()));
        const auto value = std::nextafter(0.55, 1.0);
        QVERIFY(edits->setDraftValue("association.low_max_cost", value));
        const auto hash = config.profileSha256(edits->draftValues());
        table->sortByColumn(Table::DraftColumn, Qt::DescendingOrder);
        action->trigger(); QTRY_VERIFY(dialog->isVisible());
        QVERIFY(text->toPlainText() != unknown);
        QVERIFY(text->toPlainText().contains(edits->valueText("association.low_max_cost", value)));
        QVERIFY(text->toPlainText().contains(QStringLiteral("默认值：")));
        QVERIFY(text->toPlainText().contains(QStringLiteral("打开时快照")));
        QVERIFY(text->toPlainText().contains(QStringLiteral("本地草稿")));
        edits->setRuntimeConnected(false);
        action->trigger(); QVERIFY(text->toPlainText().contains(QStringLiteral("历史快照")));
        const auto snapshot = text->toPlainText();
        QVERIFY(!table->model()->setData(table->currentIndex(), QStringLiteral("invalid-value")));
        QCOMPARE(text->toPlainText(), snapshot);
        action->trigger(); QVERIFY(text->toPlainText().contains(QStringLiteral("草稿精确值：invalid-value")));
        QVERIFY(text->toPlainText().contains(QStringLiteral("状态：输入错误")));
        QCOMPARE(config.profileSha256(edits->draftValues()), hash);
        const auto artifacts = QString::fromUtf8(AIME_GUI_TEST_ARTIFACT_DIR);
        QVERIFY(dialog->grab().save(artifacts + QStringLiteral("/U4d-details-dpr%1.png").arg(dialog->devicePixelRatioF())));
        QTest::keyClick(text, Qt::Key_Escape); QTRY_VERIFY(!dialog->isVisible());
        search->setText(QStringLiteral("no-such-parameter"));
        QCOMPARE(table->model()->rowCount(), 0); QVERIFY(!action->isEnabled());
        action->trigger(); QVERIFY(!dialog->isVisible());
        search->setText(QStringLiteral("gmc.max_features"));
        QModelIndex derived;
        for (int row = 0; row < table->model()->rowCount(); ++row) {
            const auto index = table->model()->index(row, Table::NameColumn);
            if (index.data(Table::ParameterNameRole).toString() == QStringLiteral("gmc.max_features")) derived = index;
        }
        QVERIFY(derived.isValid()); table->setCurrentIndex(derived);
        for (int attempt = 0; attempt < 4; ++attempt) action->trigger();
        QTRY_VERIFY(dialog->isVisible());
        QCOMPARE(table->findChildren<QDialog *>(QStringLiteral("parameterDetailsDialog")).size(), 1);
        QVERIFY(text->toPlainText().contains(QStringLiteral("技术 ID：gmc.max_features")));
        QVERIFY(text->toPlainText().contains(QStringLiteral("派生，只读")));
        text->selectAll(); QTest::keyClicks(text, "do-not-edit");
        QVERIFY(!text->toPlainText().contains(QStringLiteral("do-not-edit")));
        text->moveCursor(QTextCursor::Start);
        QCOMPARE(config.profileSha256(edits->draftValues()), hash);
        auto font = dialog->font(); font.setPointSizeF(font.pointSizeF() * 1.5); dialog->setFont(font);
        QTRY_VERIFY(dialog->rect().contains(QRect(close->mapTo(dialog, QPoint{}), close->size())));
        QVERIFY(dialog->grab().save(artifacts + QStringLiteral("/U4d-details-font-dpr%1.png").arg(dialog->devicePixelRatioF())));
        window.reset(); QVERIFY(dialog.isNull());
    }
    void parameterCopyKeepsCanonicalUnderFilteringAndSorting() {
        using Table = aime::desktop::ParameterTableModel;
        aimer::TrackingConfig config;
        aime::desktop::MainWindow window; window.resize(1120, 800); window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        window.findChild<QTabWidget *>(QStringLiteral("pageTabs"))->setCurrentWidget(window.findChild<QWidget *>(QStringLiteral("trackingPage")));
        auto *edits = window.parameterEditModel(); QVERIFY(edits);
        const auto current = config.defaultValues(); QVERIFY(edits->updateRuntimeSnapshot("copy-core", 1, current));
        const auto value = std::nextafter(0.55, 1.0);
        QVERIFY(edits->setDraftValue("association.low_max_cost", value));
        const auto hash = config.profileSha256(edits->draftValues());
        auto *search = window.findChild<QLineEdit *>(QStringLiteral("parameterSearch")); QVERIFY(search);
        search->setText(QStringLiteral("association.low_max_cost"));
        auto *table = window.findChild<QTableView *>(QStringLiteral("parameterTable")); QVERIFY(table);
        QCOMPARE(table->model()->rowCount(), 1);
        table->sortByColumn(Table::DraftColumn, Qt::DescendingOrder);
        const auto draft = table->model()->index(0, Table::DraftColumn);
        QCOMPARE(draft.data().toString(), QStringLiteral("0.55"));
        const auto text = edits->valueText("association.low_max_cost", value);
        auto *copy = table->findChild<QAction *>(QStringLiteral("copyParameterCellsAction")); QVERIFY(copy);
        table->setCurrentIndex(draft); table->scrollTo(draft); table->setFocus();
        QTRY_VERIFY_WITH_TIMEOUT((copy->trigger(), QApplication::clipboard()->text() == text), 3000);
        QTest::keyClick(table, Qt::Key_F2); QTRY_VERIFY(table->findChild<QLineEdit *>());
        auto *editor = table->findChild<QLineEdit *>(); QCOMPARE(editor->text(), text);
        QTest::keyClick(editor, Qt::Key_Escape);
        table->selectionModel()->clearSelection();
        const auto runtime = table->model()->index(0, Table::CurrentColumn);
        table->selectionModel()->select(runtime, QItemSelectionModel::Select);
        table->selectionModel()->select(draft, QItemSelectionModel::Select);
        const auto both = runtime.data(Table::ExactTextRole).toString() + QStringLiteral("\t") + text;
        QTRY_VERIFY_WITH_TIMEOUT((copy->trigger(), QApplication::clipboard()->text() == both), 3000);
        QCOMPARE(config.profileSha256(edits->draftValues()), hash);
        QVERIFY(window.grab().save(QString::fromUtf8(AIME_GUI_TEST_ARTIFACT_DIR)
            + QStringLiteral("/U4b-precise-dpr%1.png").arg(window.devicePixelRatioF())));
        QVERIFY(!table->model()->setData(draft, QStringLiteral("not-a-number")));
        table->setCurrentIndex(draft);
        QTRY_VERIFY_WITH_TIMEOUT((copy->trigger(), QApplication::clipboard()->text() == QStringLiteral("not-a-number")), 3000);
        QCOMPARE(config.profileSha256(edits->draftValues()), hash);
        search->setText(QStringLiteral("selection.body_first_head_fallback_enabled"));
        QCOMPARE(table->model()->rowCount(), 1); const auto boolean = table->model()->index(0, Table::DraftColumn);
        table->setCurrentIndex(boolean);
        const auto booleanText = edits->valueText("selection.body_first_head_fallback_enabled", *edits->draftValue("selection.body_first_head_fallback_enabled"));
        QTRY_VERIFY_WITH_TIMEOUT((copy->trigger(), QApplication::clipboard()->text() == booleanText), 3000);
        QVERIFY(window.grab().save(QString::fromUtf8(AIME_GUI_TEST_ARTIFACT_DIR)
            + QStringLiteral("/U4b-copy-dpr%1.png").arg(window.devicePixelRatioF())));
    }
    void parameterPageKeyboardAndLayout() {
        aimer::TrackingConfig config;
        aime::desktop::MainWindow window;
        auto *tabs = window.findChild<QTabWidget *>(QStringLiteral("pageTabs"));
        tabs->setCurrentIndex(2);
        window.show(); window.activateWindow();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *edits = window.parameterEditModel();
        QVERIFY(edits->updateRuntimeSnapshot(QStringLiteral("controlled-parameter-fixture"), 1, config.defaultValues()));
        auto *filter = window.findChild<QComboBox *>(QStringLiteral("parameterModuleFilter"));
        filter->setCurrentIndex(filter->findData(QStringLiteral("gmc")));
        auto *table = window.findChild<QTableView *>(QStringLiteral("parameterTable"));
        QCOMPARE(table->horizontalHeader()->sectionResizeMode(0), QHeaderView::Interactive);
        auto *proxy = qobject_cast<QSortFilterProxyModel *>(table->model()); QVERIFY(proxy);
        QModelIndex grid;
        for (int row = 0; row < proxy->rowCount(); ++row) {
            const auto index = proxy->index(row, aime::desktop::ParameterTableModel::DraftColumn);
            if (index.data(aime::desktop::ParameterTableModel::ParameterNameRole).toString() == QStringLiteral("gmc.grid_size")) grid = index;
        }
        QVERIFY(grid.isValid());
        table->setCurrentIndex(grid); table->scrollTo(grid); table->setFocus();
        QTest::keyClick(table, Qt::Key_F2);
        QTRY_VERIFY(table->findChild<QLineEdit *>());
        auto *editor = table->findChild<QLineEdit *>();
        QTest::keyClicks(editor, "5"); QTest::keyClick(editor, Qt::Key_Return);
        QTRY_COMPARE(std::get<std::int64_t>(*edits->draftValue("gmc.grid_size")), std::int64_t{5});
        QCOMPARE(std::get<std::int64_t>(*edits->draftValue("gmc.max_features")), std::int64_t{250});
        QTRY_VERIFY_WITH_TIMEOUT((QTest::keyClick(table, Qt::Key_C, Qt::ControlModifier),
            QApplication::clipboard()->text() == QStringLiteral("5")), 3000);
        auto *gridEditor = table->findChild<QLineEdit *>();
        if (gridEditor) QTest::qWait(10);
        table->setCurrentIndex(grid); table->setFocus();
        QTest::keyClick(table, Qt::Key_F2);
        QTRY_VERIFY(table->findChild<QLineEdit *>());
        gridEditor = table->findChild<QLineEdit *>();
        gridEditor->selectAll(); QTest::keyClicks(gridEditor, "65");
        QTest::keyClick(gridEditor, Qt::Key_Return); QTest::qWait(20);
        QVERIFY(edits->hasInvalidText("gmc.grid_size"));
        QCOMPARE(edits->invalidText("gmc.grid_size"), QStringLiteral("65"));
        const auto errorBeforeRefresh = window.findChild<QLabel *>(QStringLiteral("parameterEditError"))->text();
        QVERIFY(!errorBeforeRefresh.isEmpty());
        auto newer = config.defaultValues();
        QVERIFY(edits->updateRuntimeSnapshot(QStringLiteral("controlled-parameter-fixture"), 2, newer));
        QCOMPARE(window.findChild<QLabel *>(QStringLiteral("parameterEditError"))->text(), errorBeforeRefresh);
        QCOMPARE(edits->invalidText("gmc.grid_size"), QStringLiteral("65"));
        QVERIFY(edits->setDraftValue("gmc.grid_size", std::int64_t{5}));
        QVERIFY(window.findChild<QPushButton *>(QStringLiteral("cancelDraftButton"))->isEnabled());
        QVERIFY(!window.findChild<QPushButton *>(QStringLiteral("applyParameterDraftButton"))->isEnabled());
        QVERIFY(QAccessible::queryAccessibleInterface(table));
        const auto save = [&window](const QString &name) {
            return window.grab().save(QString::fromUtf8(AIME_GUI_TEST_ARTIFACT_DIR) + QStringLiteral("/") + name + QStringLiteral(".png"));
        };
        QVERIFY(save(QStringLiteral("A16-parameters")));
        window.resize(760, 460); QCoreApplication::processEvents();
        QVERIFY(table->isVisibleTo(&window));
        QVERIFY(save(QStringLiteral("A16-parameters-compact")));
        auto larger = window.font(); larger.setPointSizeF(larger.pointSizeF() * 1.5);
        window.setFont(larger); QCoreApplication::processEvents();
        QVERIFY(table->rowHeight(0) >= table->fontMetrics().height());
        QVERIFY(save(QStringLiteral("A16-parameters-font")));
        auto *importButton = window.findChild<QPushButton *>(QStringLiteral("importV1SettingsButton"));
        auto *page = window.findChild<QScrollArea *>(QStringLiteral("trackingContentScroll"));
        QVERIFY(importButton && page);
        QVERIFY(!importButton->isEnabled());
        QVERIFY(!importButton->accessibleName().isEmpty());
        auto *files = window.findChild<QPushButton *>(QStringLiteral("trackingFilesButton")); QVERIFY(files);
        files->setChecked(true); QCoreApplication::processEvents();
        QVERIFY(importButton->isVisibleTo(&window));
        QTRY_VERIFY2((page->ensureWidgetVisible(importButton),
                      page->viewport()->rect().contains(QRect(importButton->mapTo(page->viewport(), QPoint{}), importButton->size()))),
                     qPrintable(QStringLiteral("import %1,%2 %3x%4 viewport %5x%6")
                         .arg(importButton->mapTo(page->viewport(), QPoint{}).x()).arg(importButton->mapTo(page->viewport(), QPoint{}).y())
                         .arg(importButton->width()).arg(importButton->height()).arg(page->viewport()->width()).arg(page->viewport()->height())));
        QVERIFY(save(QStringLiteral("A19-import-actions")));
        if (qEnvironmentVariableIsSet("AIME_UI_CAPTURE_MS")) {
            window.setWindowTitle(QStringLiteral("AIMe v2.1 A19 UI 验证"));
            QTest::qWait((std::min)(30000, (std::max)(0, qEnvironmentVariableIntValue("AIME_UI_CAPTURE_MS"))));
        }
        table->setCurrentIndex(grid); table->setFocus();
        QTest::keyClick(table, Qt::Key_F2);
        QCoreApplication::processEvents();
    }

    void previewUnknownLayoutAndAccessibility() {
        aime::desktop::MainWindow window;
        window.resize(760, 460); window.show(); QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto *tabs = window.findChild<QTabWidget *>(QStringLiteral("pageTabs"));
        tabs->setCurrentIndex(1);
        auto *page = qobject_cast<QScrollArea *>(tabs->widget(1)); QVERIFY(page);
        QCoreApplication::processEvents();
        for (const auto *name : {"openPreviewButton", "closePreviewButton"}) {
            auto *button = window.findChild<QPushButton *>(QString::fromLatin1(name)); QVERIFY(button);
            QVERIFY(page->viewport()->rect().contains(QRect(button->mapTo(page->viewport(), QPoint{}), button->size())));
        }
        auto *details = window.findChild<QWidget *>(QStringLiteral("previewDetails")); QVERIFY(details && details->isHidden());
        auto *showDetails = window.findChild<QPushButton *>(QStringLiteral("previewDetailsButton")); QVERIFY(showDetails);
        QVERIFY(showDetails->isEnabled()); QVERIFY(!showDetails->accessibleDescription().isEmpty());
        page->ensureWidgetVisible(showDetails); QCoreApplication::processEvents(); showDetails->setFocus();
        QTest::keyClick(showDetails, Qt::Key_Space); QVERIFY(!details->isHidden());
        QTest::keyClick(showDetails, Qt::Key_Space); QVERIFY(details->isHidden());
        for (const auto &option : aime::desktop::previewOptions) {
            auto *check = window.findChild<QCheckBox *>(QString::fromLatin1(option.field)); QVERIFY(check);
            QCOMPARE(check->checkState(), Qt::PartiallyChecked); QVERIFY(!check->isEnabled());
            QVERIFY(!check->accessibleName().isEmpty()); QVERIFY(!check->accessibleDescription().isEmpty());
            auto *accessible = QAccessible::queryAccessibleInterface(check); QVERIFY(accessible);
            QCOMPARE(accessible->role(), QAccessible::CheckBox); QVERIFY(accessible->state().disabled);
            page->ensureWidgetVisible(check); QCoreApplication::processEvents();
            QVERIFY(page->viewport()->rect().contains(QRect(check->mapTo(page->viewport(), QPoint{}), check->size())));
        }
        for (const auto *name : {"openPreviewButton", "closePreviewButton"}) {
            auto *button = window.findChild<QPushButton *>(QString::fromLatin1(name)); QVERIFY(button);
            QVERIFY(!button->isEnabled()); page->ensureWidgetVisible(button); QCoreApplication::processEvents();
            QVERIFY(page->viewport()->rect().contains(QRect(button->mapTo(page->viewport(), QPoint{}), button->size())));
        }
        window.resize(QSize(1120, 860).boundedTo(window.screen()->availableGeometry().size()
            - (window.frameGeometry().size() - window.size())));
        window.move(window.screen()->availableGeometry().center()
            - QPoint(window.frameGeometry().width() / 2, window.frameGeometry().height() / 2));
        page->verticalScrollBar()->setValue(0); QCoreApplication::processEvents();
        const auto artifacts = QString::fromUtf8(AIME_GUI_TEST_ARTIFACT_DIR);
        QVERIFY(window.grab().save(artifacts + QStringLiteral("/A21-preview-top-%1.png").arg(window.screen()->devicePixelRatio())));
        page->ensureWidgetVisible(window.findChild<QPushButton *>(QStringLiteral("closePreviewButton")));
        QCoreApplication::processEvents();
        QVERIFY(window.grab().save(artifacts + QStringLiteral("/A21-preview-actions-%1.png").arg(window.screen()->devicePixelRatio())));
        page->verticalScrollBar()->setValue(0); QCoreApplication::processEvents();
        if (qEnvironmentVariableIsSet("AIME_UI_CAPTURE_MS")) {
            window.setWindowTitle(QStringLiteral("AIMe v2.1 A21 UI 验证"));
            QTest::qWait((std::min)(30000, (std::max)(0, qEnvironmentVariableIntValue("AIME_UI_CAPTURE_MS"))));
        }
    }
    void keyboardAndClose() {
        aime::desktop::MainWindow window;
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QVERIFY2(window.screen()->availableGeometry().contains(window.frameGeometry()),
            qPrintable(QStringLiteral("frame=%1,%2 %3x%4 available=%5,%6 %7x%8")
                .arg(window.frameGeometry().x()).arg(window.frameGeometry().y())
                .arg(window.frameGeometry().width()).arg(window.frameGeometry().height())
                .arg(window.screen()->availableGeometry().x()).arg(window.screen()->availableGeometry().y())
                .arg(window.screen()->availableGeometry().width()).arg(window.screen()->availableGeometry().height())));
        window.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *tabs = window.findChild<QTabWidget *>(QStringLiteral("pageTabs"));
        QTest::keyClick(&window, Qt::Key_2, Qt::ControlModifier);
        QCOMPARE(tabs->currentIndex(), 1);
        auto *navigation = window.findChild<QListWidget *>(QStringLiteral("pageNavigation")); QVERIFY(navigation);
        navigation->setFocus();
        QTest::keyClick(navigation, Qt::Key_Down);
        QCOMPARE(tabs->currentIndex(), 2);
        QCOMPARE(navigation->currentRow(), 2);
        QTest::keyClick(navigation, Qt::Key_Tab);
        QVERIFY(QApplication::focusWidget());
        QVERIFY(QApplication::focusWidget()->isVisibleTo(&window));
        QVERIFY(window.close());
        QVERIFY(!window.isVisible());
    }
    void hotkeyLayoutAndAccessibility() {
        aime::desktop::MainWindow window;
        window.resize(760, 460); window.show(); QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto *tabs = window.findChild<QTabWidget *>("pageTabs");
        auto *page = window.findChild<QScrollArea *>("hotkeysPage"); QVERIFY(page);
        tabs->setCurrentWidget(page);
        QCoreApplication::processEvents();
        QCOMPARE(window.findChild<QLabel *>(QStringLiteral("hotkeyDraftState"))->text(), QStringLiteral("等待热键确认"));
        for (const auto &option : aime::desktop::hotkeyOptions) {
            const auto name = QString::fromLatin1(option.field);
            auto *editor = window.findChild<aime::desktop::HotkeyEditor *>(name + QStringLiteral("Editor")); QVERIFY(editor);
            QVERIFY(!editor->isEnabled()); QVERIFY(!editor->accessibleName().isEmpty());
            auto *accessible = QAccessible::queryAccessibleInterface(editor); QVERIFY(accessible);
            QCOMPARE(accessible->role(), QAccessible::EditableText);
            page->ensureWidgetVisible(editor); QCoreApplication::processEvents();
            QTRY_VERIFY2(page->viewport()->rect().contains(QRect(editor->mapTo(page->viewport(), QPoint{}), editor->size())),
                qPrintable(QStringLiteral("%1 bounds %2,%3 %4x%5; viewport %6x%7")
                    .arg(name).arg(editor->mapTo(page->viewport(), QPoint{}).x()).arg(editor->mapTo(page->viewport(), QPoint{}).y())
                    .arg(editor->width()).arg(editor->height()).arg(page->viewport()->width()).arg(page->viewport()->height())));
        }
        for (const auto *name : {"applyHotkeysButton", "cancelHotkeysButton"}) {
            auto *button = window.findChild<QPushButton *>(QString::fromLatin1(name)); QVERIFY(button);
            QVERIFY(!button->accessibleName().isEmpty()); page->ensureWidgetVisible(button); QCoreApplication::processEvents();
            QVERIFY(page->viewport()->rect().contains(QRect(button->mapTo(page->viewport(), QPoint{}), button->size())));
        }
        window.resize(QSize(1120, 860).boundedTo(window.screen()->availableGeometry().size()
            - (window.frameGeometry().size() - window.size())));
        page->verticalScrollBar()->setValue(0); QTest::qWait(50);
        const auto artifacts = QString::fromUtf8(AIME_GUI_TEST_ARTIFACT_DIR);
        QVERIFY(window.grab().save(artifacts + QStringLiteral("/A22-hotkeys-top-%1.png").arg(window.screen()->devicePixelRatio())));
        page->ensureWidgetVisible(window.findChild<QPushButton *>("applyHotkeysButton")); QTest::qWait(50);
        QVERIFY(window.grab().save(artifacts + QStringLiteral("/A22-hotkeys-actions-%1.png").arg(window.screen()->devicePixelRatio())));
        if (qEnvironmentVariableIsSet("AIME_UI_CAPTURE_MS")) {
            window.setWindowTitle(QStringLiteral("AIMe v2.1 A22 UI 验证"));
            QTest::qWait((std::min)(30000, (std::max)(0, qEnvironmentVariableIntValue("AIME_UI_CAPTURE_MS"))));
        }
    }
    void responsiveSizes() {
        aime::desktop::MainWindow window;
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto *cards = window.findChild<QWidget *>(QStringLiteral("summaryCards"));
        auto *compact = window.findChild<QLabel *>(QStringLiteral("compactSummary"));
        const auto extra = window.frameGeometry().size() - window.size();
        const auto limit = window.screen()->availableGeometry().size() - extra;
        window.resize(QSize(1120, 860).boundedTo(limit));
        QCoreApplication::processEvents();
        QCOMPARE(cards->property("columns").toInt(), window.findChild<QScrollArea *>(QStringLiteral("runPage"))->viewport()->width() < 960 ? 2 : 4);
        window.resize(QSize(850, 760).boundedTo(limit));
        QCoreApplication::processEvents();
        QCOMPARE(cards->property("columns").toInt(), 2);
        window.resize(760, 460);
        QCoreApplication::processEvents();
        QCOMPARE(window.size(), QSize(760, 460));
        QVERIFY(compact->isVisible());
        QVERIFY(!cards->isVisible());
        auto *tabs = window.findChild<QTabWidget *>(QStringLiteral("pageTabs"));
        QVERIFY(tabs->height() > 100);
        for (const auto *button : window.findChildren<QPushButton *>())
            if (button->text() == QStringLiteral("停止") || button->text() == QStringLiteral("暂停"))
                QVERIFY(button->isVisibleTo(&window));
        QVERIFY(window.grab().save(QString::fromUtf8(AIME_GUI_TEST_ARTIFACT_DIR)
            + QStringLiteral("/GuiShellCompact-%1.png").arg(window.screen()->devicePixelRatio())));
    }
    void largeFont() {
        const auto originalFont = qApp->font();
        auto large = originalFont;
        large.setPointSizeF(originalFont.pointSizeF() * 1.5);
        qApp->setFont(large);
        {
            aime::desktop::MainWindow window;
            window.resize(760, 460);
            window.show();
            QCoreApplication::processEvents();
            auto *tabs = window.findChild<QTabWidget *>(QStringLiteral("pageTabs"));
            QVERIFY(tabs->isVisible());
            QVERIFY(tabs->height() > 40);
            QVERIFY(window.findChild<QLabel *>(QStringLiteral("connectionState"))->font().pointSizeF() >= large.pointSizeF());
        }
        qApp->setFont(originalFont);
    }
};

int main(int argc, char **argv) {
    const auto expected = qEnvironmentVariable("AIME_EXPECT_DPR");
    if (!expected.isEmpty()) {
        bool valid = false; const auto target = expected.toDouble(&valid);
        if (!valid || target < 1 || target > 2) return 2;
        const auto previous = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        if (!previous) return 3;
        const auto dpi = GetDpiForSystem();
        if (!SetThreadDpiAwarenessContext(previous) || !dpi) return 4;
        qunsetenv("QT_SCREEN_SCALE_FACTORS");
        qputenv("QT_SCALE_FACTOR", QByteArray::number(target * 96.0 / dpi, 'g', 17));
    }
    QApplication app(argc, argv);
    GuiShellTests tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "GuiShellTests.moc"
