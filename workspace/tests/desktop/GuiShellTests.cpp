/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "../../desktop/app/MainWindow.hpp"
#include "../../desktop/ui/Theme.hpp"
#include "../../desktop/services/PathService.hpp"
#include <QAccessible>
#include <QApplication>
#include <QCheckBox>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QPushButton>
#include <QPixmap>
#include <QScreen>
#include <QStyle>
#include <QTabBar>
#include <QTabWidget>
#include <QTableView>
#include <QtTest>
#include <stdexcept>

class GuiShellTests final : public QObject {
    Q_OBJECT
private slots:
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
        QVERIFY(window.findChild<QLabel *>(QStringLiteral("connectionState"))->accessibleName().contains(QStringLiteral("已连接")));
        for (int i = 0; i < 8; ++i) QVERIFY(window.findChild<QLabel *>(QStringLiteral("statusDetail%1").arg(i)));
        QCOMPARE(draft->text(), QStringLiteral("本地未保存草稿")); QCOMPARE(draft->selectedText(), selected);
        QCOMPARE(window.findChild<QLabel *>(QStringLiteral("saveState"))->text(), saved);
        window.resize(760, 460); QCoreApplication::processEvents();
        auto *compact = window.findChild<QLabel *>(QStringLiteral("compactSummary"));
        QVERIFY(compact->isVisible()); QVERIFY(compact->text().contains(QStringLiteral("Core get_status")));
        for (const auto *button : window.findChildren<QPushButton *>())
            if (button->text() == QStringLiteral("停止") || button->text() == QStringLiteral("暂停")) QVERIFY(button->isVisibleTo(&window));
        model->setConnection(aime::desktop::RuntimeStateModel::Connection::ConnectionLost, QStringLiteral("CONTROL_TIMEOUT"));
        QCOMPARE(window.findChild<QLabel *>(QStringLiteral("coreState"))->text(), QStringLiteral("Core 状态未知"));
        QVERIFY(window.findChild<QLabel *>(QStringLiteral("statusDataSource"))->text().contains(QStringLiteral("已过期")));
        QCOMPARE(draft->text(), QStringLiteral("本地未保存草稿"));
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
        status["tracking_trace_recording"] = false; QVERIFY(model->acceptStatus(encode(status)));
        QCOMPARE(window.pollingInterval(), std::chrono::milliseconds(1000));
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
    void disconnectedAndFivePages() {
        aime::desktop::MainWindow window;
        auto *tabs = window.findChild<QTabWidget *>(QStringLiteral("pageTabs"));
        QVERIFY(tabs);
        const QStringList names{QStringLiteral("运行与状态"), QStringLiteral("实时预览"),
            QStringLiteral("跟踪诊断"), QStringLiteral("Benchmark"), QStringLiteral("热键与日志")};
        QCOMPARE(tabs->count(), names.size());
        for (int index = 0; index < tabs->count(); ++index) {
            QCOMPARE(tabs->tabText(index), names[index]);
            tabs->setCurrentIndex(index);
            QVERIFY(tabs->currentWidget());
        }
        QCOMPARE(window.findChild<QLabel *>(QStringLiteral("connectionState"))->text(),
                 QStringLiteral("未连接 · Disconnected"));
        QCOMPARE(window.findChild<QLabel *>(QStringLiteral("coreState"))->text(), QStringLiteral("Core 状态未知"));
        QCOMPARE(window.findChild<QLabel *>(QStringLiteral("saveState"))->text(), QStringLiteral("尚未加载设置"));
        const auto buttons = window.findChildren<QPushButton *>();
        QVERIFY(buttons.size() >= 20);
        for (const auto *button : buttons) {
            QVERIFY(button->property("requiresCore").toBool());
            QVERIFY(!button->isEnabled());
            QVERIFY(!button->accessibleName().isEmpty());
            QVERIFY(!button->accessibleDescription().isEmpty());
        }
        for (const auto *box : window.findChildren<QCheckBox *>()) {
            QVERIFY(!box->isEnabled());
            QCOMPARE(box->checkState(), Qt::PartiallyChecked);
        }
        auto *table = window.findChild<QTableView *>(QStringLiteral("parameterTable"));
        QVERIFY(table);
        QCOMPARE(table->model()->rowCount(), 0);
        QCOMPARE(table->model()->columnCount(), 5);
        auto *accessible = QAccessible::queryAccessibleInterface(tabs);
        QVERIFY(accessible);
        QCOMPARE(accessible->text(QAccessible::Name), QStringLiteral("控制面板页面"));
    }
    void keyboardAndClose() {
        aime::desktop::MainWindow window;
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QVERIFY(window.screen()->availableGeometry().contains(window.frameGeometry()));
        window.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *tabs = window.findChild<QTabWidget *>(QStringLiteral("pageTabs"));
        QTest::keyClick(&window, Qt::Key_2, Qt::ControlModifier);
        QCOMPARE(tabs->currentIndex(), 1);
        tabs->tabBar()->setFocus();
        QTest::keyClick(tabs->tabBar(), Qt::Key_Right);
        QCOMPARE(tabs->currentIndex(), 2);
        QTest::keyClick(tabs->tabBar(), Qt::Key_Tab);
        QVERIFY(QApplication::focusWidget());
        QVERIFY(QApplication::focusWidget()->isVisibleTo(&window));
        QVERIFY(window.close());
        QVERIFY(!window.isVisible());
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
        QCOMPARE(cards->property("columns").toInt(), window.width() < 950 ? 2 : 4);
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

QTEST_MAIN(GuiShellTests)
#include "GuiShellTests.moc"
