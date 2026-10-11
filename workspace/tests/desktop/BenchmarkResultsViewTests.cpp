/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "../../desktop/ui/BenchmarkResultsView.hpp"
#include "JsonSupport.hpp"
#include <QAbstractItemModelTester>
#include <QAccessible>
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QSignalSpy>
#include <QTableView>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QtTest>
namespace dt = aime::desktop;
class BenchmarkResultsViewTests final : public QObject {
    Q_OBJECT
private slots:
    void overviewPreservesVerdictsAndDoesNotInferMissingStrategy() {
        dt::BenchmarkResultsView view; view.resize(960, 700); view.show();
        dt::BenchmarkResult result; result.read_state = dt::BenchmarkReadState::Current;
        result.source_document = R"({"app_version":"v2.1","mode":"test","artifact_origin":"dev"})";
        result.verdicts_document = R"({"PERFORMANCE_PASS":"INCONCLUSIVE","TRACKING_QUALITY_PASS":"FAIL"})";
        result.profile_document = R"({"version":"v1.23","parameters":{"control.x_enabled":false,"control.y_enabled":true,"control.x_tracking_ratio":0.5,"control.y_tracking_ratio":1.0}})";
        view.displayResult(result);
        auto *details = view.findChild<QTabWidget *>(QStringLiteral("benchmarkReportDetails")); QVERIFY(details);
        QCOMPARE(details->currentIndex(), 0); QCOMPARE(details->tabText(0), QStringLiteral("概要"));
        auto *summary = view.findChild<QLabel *>(QStringLiteral("benchmarkResultSummary")); QVERIFY(summary);
        QVERIFY(summary->text().contains(QStringLiteral("跟踪质量：失败")));
        QVERIFY(summary->text().contains(QStringLiteral("性能：证据不足")));
        QVERIFY(summary->text().contains(QStringLiteral("水平 X：关闭 · 跟踪需求比例 0.5")));
        QVERIFY(summary->text().contains(QStringLiteral("垂直 Y：开启")));
        QVERIFY(summary->text().contains(QStringLiteral("不代表可直接比较")));
        QVERIFY(QAccessible::queryAccessibleInterface(summary));
        QCOMPARE(view.metricModel()->result().verdicts_document, result.verdicts_document);
        QCOMPARE(view.metricModel()->result().profile_document, result.profile_document);
        QVERIFY(view.findChild<QPlainTextEdit *>(QStringLiteral("benchmarkResultSource"))->toPlainText().contains(QStringLiteral("FAIL")));
        result.profile_document.clear(); view.displayResult(result);
        QVERIFY(summary->text().contains(QStringLiteral("不推断轴配置")));
        QVERIFY(!summary->text().contains(QStringLiteral("水平 X：关闭")));
        result.read_state = dt::BenchmarkReadState::UnsupportedMajor; view.displayResult(result);
        QVERIFY(!summary->text().contains(QStringLiteral("跟踪质量：失败")));
        QVERIFY(summary->text().contains(QStringLiteral("此格式未识别")));
    }
    void legacyPackageOverviewUsesOriginalProfile() {
        dt::BenchmarkResultsView view; QSignalSpy loaded(&view, &dt::BenchmarkResultsView::reportLoaded);
        view.loadPath(QString::fromUtf8(AIME_ARCHIVE_FIXTURES) + QStringLiteral("/b03-legacy-129.zip"));
        QTRY_COMPARE_WITH_TIMEOUT(loaded.size(), 1, 10000);
        const auto profile = aime::runtime::detail::Json::parse(view.metricModel()->result().profile_document);
        QCOMPARE(profile["parameters"].size(), std::size_t{129});
        auto *summary = view.findChild<QLabel *>(QStringLiteral("benchmarkResultSummary")); QVERIFY(summary);
        QVERIFY(summary->text().contains(QStringLiteral("129 项")));
        QVERIFY(summary->text().contains(QStringLiteral("水平 X：原 Profile 未记录")));
        QVERIFY(summary->text().contains(QStringLiteral("垂直 Y：原 Profile 未记录")));
        QVERIFY(!summary->text().contains(QStringLiteral("跟踪需求比例 1")));
        QVERIFY(view.findChild<QPlainTextEdit *>(QStringLiteral("benchmarkResultSource"))->toPlainText()
            .contains(QString::fromStdString(profile["manifest_sha256"].get<std::string>())));
    }
    void emptyReportIsShortAndFailedFirstReadStaysEmpty() {
        dt::BenchmarkResultsView view; view.show(); QVERIFY(QTest::qWaitForWindowExposed(&view));
        auto *content = view.findChild<QWidget *>(QStringLiteral("benchmarkReportContent")); QVERIFY(content);
        auto *open = view.findChild<QPushButton *>(QStringLiteral("benchmarkOpenReportButton")); QVERIFY(open && open->isEnabled());
        auto *cancel = view.findChild<QPushButton *>(QStringLiteral("benchmarkCancelReadButton")); QVERIFY(cancel && cancel->isHidden());
        auto *state = view.findChild<QLabel *>(QStringLiteral("benchmarkResultState")); QVERIFY(state);
        QVERIFY(state->text().contains(QStringLiteral("无需连接 Core"))); QVERIFY(content->isHidden());
        QVERIFY(view.findChild<QLabel *>(QStringLiteral("benchmarkResultPath"))->isHidden());
        QVERIFY(!view.findChild<QTableView *>(QStringLiteral("benchmarkMetricTable"))->isVisibleTo(&view));
        QVERIFY(QAccessible::queryAccessibleInterface(open));
        QSignalSpy errors(&view, &dt::BenchmarkResultsView::reportFailed);
        view.loadPath(QString::fromUtf8(AIME_ARCHIVE_FIXTURES) + QStringLiteral("/b03-version-hash.zip"));
        QVERIFY(cancel->isVisible()); QVERIFY(!open->isEnabled()); QVERIFY(content->isHidden());
        QTRY_COMPARE_WITH_TIMEOUT(errors.size(), 1, 10000);
        QVERIFY(content->isHidden()); QVERIFY(cancel->isHidden()); QVERIFY(open->isEnabled());
        QVERIFY(state->text().contains(QStringLiteral("尚未打开报告")));
        QVERIFY(!state->text().contains(QStringLiteral("上次打开")));
        QSignalSpy loaded(&view, &dt::BenchmarkResultsView::reportLoaded);
        view.loadPath(QString::fromUtf8(AIME_ARCHIVE_FIXTURES) + QStringLiteral("/b03-current.zip"));
        QTRY_COMPARE_WITH_TIMEOUT(loaded.size(), 1, 10000);
        QVERIFY(content->isVisible()); QVERIFY(view.findChild<QLabel *>(QStringLiteral("benchmarkResultPath"))->isVisible());
        QVERIFY(cancel->isHidden()); QCOMPARE(view.metricModel()->rowCount(), 79);
    }
    void newestReportWaitsForCurrentRead_data() {
        QTest::addColumn<QString>("name"); QTest::addColumn<bool>("valid");
        QTest::newRow("new-current-report") << QStringLiteral("b03-minor.zip") << true;
        QTest::newRow("new-report-failure") << QStringLiteral("b03-version-hash.zip") << false;
    }
    void newestReportWaitsForCurrentRead() {
        QFETCH(QString, name); QFETCH(bool, valid);
        dt::BenchmarkResultsView view;
        QSignalSpy loaded(&view, &dt::BenchmarkResultsView::reportLoaded);
        QSignalSpy errors(&view, &dt::BenchmarkResultsView::reportFailed);
        const auto root = QString::fromUtf8(AIME_ARCHIVE_FIXTURES) + QLatin1Char('/');
        view.loadPath(root + QStringLiteral("b03-current.zip")); QVERIFY(view.loading());
        view.loadPath(root + name);
        QTRY_COMPARE_WITH_TIMEOUT(loaded.size() + errors.size(), 1, 10000);
        QCOMPARE(loaded.size(), valid ? 1 : 0); QCOMPARE(errors.size(), valid ? 0 : 1);
        QVERIFY(!view.loading());
        if (valid) {
            QCOMPARE(view.findChild<QLabel *>(QStringLiteral("benchmarkResultPath"))->text(), root + name);
            QCOMPARE(view.metricModel()->rowCount(), 80);
        }
    }
    void interactiveScreenCapture() {
        if (!qEnvironmentVariableIsSet("AIME_B03_SCREEN_CAPTURE")) QSKIP("Interactive capture runs separately");
        dt::BenchmarkResultsView view;
        view.setWindowTitle(QStringLiteral("AIMe Benchmark 报告验证"));
        view.setWindowFlag(Qt::WindowStaysOnTopHint);
        view.resize(1120, 700); view.show();
        QSignalSpy loaded(&view, &dt::BenchmarkResultsView::reportLoaded);
        view.loadPath(QString::fromUtf8(AIME_ARCHIVE_FIXTURES) + QStringLiteral("/b03-minor.zip"));
        QTRY_COMPARE_WITH_TIMEOUT(loaded.size(), 1, 10000);
        view.findChild<QTabWidget *>(QStringLiteral("benchmarkReportDetails"))->setCurrentIndex(1);
        view.findChild<QLineEdit *>(QStringLiteral("benchmarkMetricFilter"))->setText(QStringLiteral("future_metric"));
        QTest::qWait(30000);
    }
    void modelContractAndMissingValues() {
        dt::BenchmarkMetricModel model;
        QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        dt::BenchmarkResult result;
        result.metrics = {{"missing", {}, "unavailable", "ms", {}, {}},
            {"zero", std::uint64_t{0}, "legacy", "ratio", std::uint64_t{0}, {}},
            {"sentinel", std::int64_t{-1}, "insufficient", "ms", {}, {}},
            {"large", std::uint64_t{18446744073709551615ULL}, "available", "count", {}, {}}};
        model.setResult(result);
        QCOMPARE(model.rowCount(), 4); QCOMPARE(model.columnCount(), 6);
        QCOMPARE(model.data(model.index(0, dt::BenchmarkMetricModel::Value)).toString(), QStringLiteral("—"));
        QCOMPARE(model.data(model.index(1, dt::BenchmarkMetricModel::Value), Qt::UserRole).toString(), QStringLiteral("0"));
        QCOMPARE(model.data(model.index(2, dt::BenchmarkMetricModel::Value), Qt::UserRole).toString(), QStringLiteral("-1"));
        QCOMPARE(model.data(model.index(3, dt::BenchmarkMetricModel::Value), Qt::UserRole).toString(), QStringLiteral("18446744073709551615"));
        if (model.flags(model.index(0, 0)).testFlag(Qt::ItemIsEditable)) QFAIL("Metrics must be read-only");
        QVERIFY(!model.data(QModelIndex()).isValid());
        model.setResult({}); QCOMPARE(model.rowCount(), 0);
    }
    void supportedAndFuturePackageDisplay() {
        for (const auto *name : {"b03-current.zip", "b03-minor.zip", "b03-major.zip", "b03-major-layout.zip"}) {
            dt::BenchmarkResultsView view;
            view.resize(1120, 700); view.show();
            QSignalSpy loaded(&view, &dt::BenchmarkResultsView::reportLoaded);
            QSignalSpy errors(&view, &dt::BenchmarkResultsView::reportFailed);
            view.loadPath(QString::fromUtf8(AIME_ARCHIVE_FIXTURES) + QChar('/') + QString::fromUtf8(name));
            QTRY_COMPARE_WITH_TIMEOUT(loaded.size() + errors.size(), 1, 10000);
            QVERIFY2(errors.isEmpty(), errors.isEmpty() ? "" : qPrintable(errors.at(0).at(0).toString()));
            QVERIFY(!view.loading());
            for (const auto &[family, reference] : view.metricModel()->result().versions) {
                Q_UNUSED(family);
                const auto hash = QString::fromStdString(reference.definition_sha256);
                if (hash.size() == 64)
                    QVERIFY(view.findChild<QLabel *>(QStringLiteral("benchmarkResultVersions"))->text()
                        .contains(hash.left(16) + QChar(' ') + hash.mid(16, 16) + QChar(' ')
                            + hash.mid(32, 16) + QChar(' ') + hash.mid(48, 16)));
            }
            auto *filter = view.findChild<QLineEdit *>(QStringLiteral("benchmarkMetricFilter"));
            auto *table = view.findChild<QTableView *>(QStringLiteral("benchmarkMetricTable"));
            QVERIFY(QAccessible::queryAccessibleInterface(table));
            if (QString::fromUtf8(name).contains(QStringLiteral("major"))) {
                QCOMPARE(table->model()->rowCount(), 0);
                QVERIFY(view.findChild<QPlainTextEdit *>(QStringLiteral("benchmarkResultRaw"))->toPlainText().isEmpty());
                QVERIFY(view.findChild<QLabel *>(QStringLiteral("benchmarkResultState"))->text().contains(QStringLiteral("不支持")));
            } else {
                QCOMPARE(table->model()->rowCount(), QString::fromUtf8(name).contains(QStringLiteral("minor")) ? 80 : 79);
                auto *details = view.findChild<QTabWidget *>(QStringLiteral("benchmarkReportDetails")); QVERIFY(details);
                QCOMPARE(details->currentIndex(), 0);
                QVERIFY(view.findChild<QLabel *>(QStringLiteral("benchmarkResultSummary"))->text().contains(QStringLiteral("跟踪需求比例")));
                QVERIFY(view.grab().save(QString::fromUtf8(AIME_ARCHIVE_FIXTURES) + QStringLiteral("/")
                    + QString::fromUtf8(name) + QStringLiteral(".overview.png")));
                details->setCurrentIndex(1);
                filter->setFocus(); QTest::keyClicks(filter, "capture_fps_avg");
                QTRY_COMPARE(table->model()->rowCount(), 1);
                QCOMPARE(table->model()->data(table->model()->index(0, dt::BenchmarkMetricModel::Value)).toString(), QStringLiteral("—"));
                filter->clear();
            }
            QVERIFY(view.grab().save(QString::fromUtf8(AIME_ARCHIVE_FIXTURES) + QStringLiteral("/") + QString::fromUtf8(name) + QStringLiteral(".png")));
            view.resize(760, 460); QCoreApplication::processEvents();
            QVERIFY(view.findChild<QPushButton *>(QStringLiteral("benchmarkOpenReportButton"))->isEnabled());
        }
    }
    void malformedPackagePreservesDisplayedReport() {
        dt::BenchmarkResultsView view;
        dt::BenchmarkResult previous; previous.metrics = {{"previous", 1.0, "available", "ms", {}, {}}};
        view.displayResult(previous, QStringLiteral("previous.zip"));
        QSignalSpy errors(&view, &dt::BenchmarkResultsView::reportFailed);
        view.loadPath(QString::fromUtf8(AIME_ARCHIVE_FIXTURES) + QStringLiteral("/b03-version-hash.zip"));
        QTRY_COMPARE_WITH_TIMEOUT(errors.size(), 1, 10000);
        QCOMPARE(view.metricModel()->rowCount(), 1);
        QCOMPARE(view.findChild<QLabel *>(QStringLiteral("benchmarkResultPath"))->text(), QStringLiteral("previous.zip"));
        QVERIFY(errors.at(0).at(0).toString().contains(QStringLiteral("BENCH_DEFINITION_HASH")));
    }
    void standaloneLegacyTextIsUnversioned_data() {
        QTest::addColumn<QString>("fileName");
        QTest::newRow("CSV") << QStringLiteral("report.csv");
        QTest::newRow("Markdown") << QStringLiteral("report.md");
    }
    void standaloneLegacyTextIsUnversioned() {
        QFETCH(QString, fileName);
        QTemporaryDir temporary; QVERIFY(temporary.isValid());
        const auto name = temporary.filePath(fileName);
        QFile file(name);
        const bool opened = file.open(QIODevice::WriteOnly);
        QVERIFY(opened);
        QCOMPARE(file.write("value\r\n0\r\n\r\n"), qint64{12}); file.close();
        dt::BenchmarkResultsView view;
        QSignalSpy loaded(&view, &dt::BenchmarkResultsView::reportLoaded);
        view.loadPath(name); QTRY_COMPARE_WITH_TIMEOUT(loaded.size(), 1, 10000);
        QCOMPARE(view.metricModel()->result().read_state, dt::BenchmarkReadState::Unversioned);
        QCOMPARE(view.metricModel()->rowCount(), 0);
        QVERIFY(view.metricModel()->result().versions.empty());
        QVERIFY(view.findChild<QPlainTextEdit *>(QStringLiteral("benchmarkResultRaw"))->toPlainText().contains(QStringLiteral("0")));
        const bool reopened = file.open(QIODevice::ReadOnly);
        QVERIFY(reopened); QCOMPARE(file.readAll(), QByteArray("value\r\n0\r\n\r\n"));
    }
    void standaloneJsonDoesNotClaimPackageProfile() {
        dt::BenchmarkResultsView view; QSignalSpy loaded(&view, &dt::BenchmarkResultsView::reportLoaded);
        view.loadPath(QString::fromUtf8(AIME_ARCHIVE_FIXTURES) + QStringLiteral("/benchmark-writer/run.json"));
        QTRY_COMPARE_WITH_TIMEOUT(loaded.size(), 1, 10000);
        QCOMPARE(view.metricModel()->result().read_state, dt::BenchmarkReadState::Current);
        QVERIFY(view.metricModel()->result().profile_document.empty());
        auto *summary = view.findChild<QLabel *>(QStringLiteral("benchmarkResultSummary")); QVERIFY(summary);
        QVERIFY(summary->text().contains(QStringLiteral("不推断轴配置")));
        QTemporaryDir temporary; QVERIFY(temporary.isValid());
        const auto path = temporary.filePath(QStringLiteral("legacy.json"));
        const QByteArray bytes(R"({"version":"v1.23","metrics":{"zero":0},"verdicts":{"TRACKING_QUALITY_PASS":"FAIL"}})");
        QFile file(path); const bool opened = file.open(QIODevice::WriteOnly); QVERIFY(opened);
        QCOMPARE(file.write(bytes), static_cast<qint64>(bytes.size())); file.close();
        view.loadPath(path); QTRY_COMPARE_WITH_TIMEOUT(loaded.size(), 2, 10000);
        QCOMPARE(view.metricModel()->result().read_state, dt::BenchmarkReadState::Legacy);
        QVERIFY(summary->text().contains(QStringLiteral("跟踪质量：失败")));
        QVERIFY(summary->text().contains(QStringLiteral("不推断轴配置")));
        const bool reopened = file.open(QIODevice::ReadOnly); QVERIFY(reopened); QCOMPARE(file.readAll(), bytes);
    }
    void destroyDuringReadJoinsOwnedWorker() {
        auto view = std::make_unique<dt::BenchmarkResultsView>();
        view->loadPath(QString::fromUtf8(AIME_ARCHIVE_FIXTURES) + QStringLiteral("/b03-current.zip"));
        QVERIFY(view->loading());
        view.reset();
        QCoreApplication::processEvents();
    }
    void destroyDuringCompletionNotification() {
        for (const auto *mode : {"loaded", "failed", "reset"}) {
            auto *view = new dt::BenchmarkResultsView;
            QPointer<dt::BenchmarkResultsView> guard(view);
            if (QString::fromUtf8(mode) == QStringLiteral("loaded"))
                connect(view, &dt::BenchmarkResultsView::reportLoaded, this, [view] { delete view; });
            else if (QString::fromUtf8(mode) == QStringLiteral("failed"))
                connect(view, &dt::BenchmarkResultsView::reportFailed, this, [view] { delete view; });
            else connect(view->metricModel(), &QAbstractItemModel::modelReset, this, [view] { delete view; });
            view->loadPath(QString::fromUtf8(AIME_ARCHIVE_FIXTURES) + (QString::fromUtf8(mode) == QStringLiteral("failed")
                ? QStringLiteral("/b03-version-hash.zip") : QStringLiteral("/b03-current.zip")));
            QTRY_VERIFY_WITH_TIMEOUT(guard.isNull(), 10000);
            QCoreApplication::processEvents();
        }
    }
};
QTEST_MAIN(BenchmarkResultsViewTests)
#include "BenchmarkResultsViewTests.moc"
