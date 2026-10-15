/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "RuntimeStateModel.hpp"
#include <QLocale>
#include <QSignalSpy>
#include <QTest>
#include <QThread>

namespace dt = aime::desktop;
using Json = aime::runtime::detail::Json;
using namespace std::chrono_literals;
class RuntimeStateModelTests final : public QObject {
    Q_OBJECT
    Json fixture_;
    QByteArray encoded(const Json &value) { return QByteArray::fromStdString(value.dump()); }
    void connectModel(dt::RuntimeStateModel &model) {
        model.beginConnecting(QStringLiteral("state-fixture"));
        QVERIFY(model.acceptIdentity(encoded(fixture_.at("identity"))));
        QVERIFY(model.acceptStatus(encoded(fixture_.at("status"))));
    }
private slots:
    void initTestCase() { fixture_ = aime::runtime::detail::objectFromFile(aime::runtime::pathFromUtf8(AIME_STATE_FIXTURE_FILE)); }
    void eightGroupsAndImmutableIntegers() {
        dt::RuntimeStateModel model;
        QCOMPARE(model.connection(), dt::RuntimeStateModel::Connection::Disconnected);
        QCOMPARE(model.coreText(), QStringLiteral("Core 状态未知"));
        QVERIFY_EXCEPTION_THROWN(model.cardValue(-1), std::runtime_error);
        QVERIFY_EXCEPTION_THROWN(model.cardValue(4), std::runtime_error);
        connectModel(model);
        QCOMPARE(model.groupNames().size(), 8);
        for (int i = 0; i < 8; ++i) {
            QCOMPARE(model.groupNames().at(i), QString::fromStdString(fixture_.at("group_names").at(i).get<std::string>()));
            QVERIFY(model.groupText(i).contains(QString::fromStdString(fixture_.at("expected_group_fragments").at(i).get<std::string>())));
        }
        QCOMPARE(model.coreText(), QStringLiteral("Core 已暂停"));
        const auto old = model.snapshot();
        QCOMPARE(old->at("aim_anchor_revision").get<std::uint64_t>(), 9007199254740993ULL);
        const auto exact = QLocale().toString(qulonglong{9007199254740993ULL});
        QVERIFY(model.groupText(1).contains(exact)); QVERIFY(model.groupText(3).contains(exact));
        auto newer = fixture_.at("status"); newer["paused"] = false; newer["aim_anchor_revision"] = std::uint64_t{2};
        QVERIFY(model.acceptStatus(encoded(newer))); QCOMPARE(model.coreText(), QStringLiteral("Core 运行中"));
        QVERIFY(old->at("paused").get<bool>()); QCOMPARE(old->at("aim_anchor_revision").get<std::uint64_t>(), 9007199254740993ULL);
    }
    void aimPointStatesRequireFreshCompleteFields() {
        dt::RuntimeStateModel model; connectModel(model);
        auto status = fixture_.at("status");
        for (int body : {0, 2}) {
            status["body_class_id"] = body; status["head_class_id"] = body + 1;
            for (bool adaptive : {false, true}) {
                status["head_body_adaptive_enabled"] = adaptive;
                status["selected_class_id"] = body; status["active_aim_region"] = "body";
                QVERIFY(model.acceptStatus(encoded(status)));
                QCOMPARE(model.aimPointText(), adaptive ? QStringLiteral("身体优先") : QStringLiteral("精确身体"));
                status["selected_class_id"] = body + 1; status["active_aim_region"] = "head";
                QVERIFY(model.acceptStatus(encoded(status)));
                QCOMPARE(model.aimPointText(), adaptive ? QStringLiteral("头部回退") : QStringLiteral("精确头部"));
            }
        }
        status["selected_class_id"] = -1; status["active_aim_region"] = "none";
        QVERIFY(model.acceptStatus(encoded(status))); QCOMPARE(model.aimPointText(), QStringLiteral("未锁定"));
        status["selected_class_id"] = 2; status["active_aim_region"] = "head";
        QVERIFY(model.acceptStatus(encoded(status))); QCOMPARE(model.aimPointText(), QStringLiteral("未知"));
        status["selected_class_id"] = 3; status.erase("head_body_adaptive_enabled");
        QVERIFY(model.acceptStatus(encoded(status))); QCOMPARE(model.aimPointText(), QStringLiteral("未知"));
        status["head_body_adaptive_enabled"] = true; status["selected_class_id"] = std::uint64_t{9007199254740993ULL};
        QVERIFY(model.acceptStatus(encoded(status))); QCOMPARE(model.aimPointText(), QStringLiteral("未知"));
        status["selected_class_id"] = 3;
        QVERIFY(model.acceptStatus(encoded(status))); QCOMPARE(model.aimPointText(), QStringLiteral("头部回退"));
        model.setFreshnessBudget(1ms); QTest::qWait(5); model.refreshFreshness();
        QCOMPARE(model.aimPointText(), QStringLiteral("未知"));
        QVERIFY(model.acceptStatus(encoded(status)));
        model.setConnection(dt::RuntimeStateModel::Connection::ConnectionLost);
        QCOMPARE(model.aimPointText(), QStringLiteral("未知"));
    }
    void missingAndUnknownValues() {
        dt::RuntimeStateModel model; connectModel(model);
        auto status = fixture_.at("status"); status.erase("infer_fps"); status.erase("capture_window_found");
        status["lock_state"] = "future-lock-state"; status["infer_pipeline_ms_p95"] = "wrong-number";
        status["driver"] = std::string(2000, 'x'); status["uptime"] = 1.5;
        QVERIFY(model.acceptStatus(encoded(status)));
        QCOMPARE(model.cardValue(0), QStringLiteral("未获取"));
        QVERIFY(model.groupText(3).contains(QStringLiteral("future-lock-state")));
        QVERIFY(model.groupText(4).contains(QStringLiteral("类型无效")));
        QVERIFY(model.groupText(5).contains(QStringLiteral("未获取")));
        QVERIFY(model.groupText(1).contains(QStringLiteral("已截断")));
        QVERIFY(model.groupText(1).contains(QStringLiteral("类型无效")));
        status["pipeline_sample_count"] = 0; status["infer_total_sample_count"] = 0; status["near_target_samples"] = 0;
        QVERIFY(model.acceptStatus(encoded(status)));
        QVERIFY(model.cardValue(1).contains(QStringLiteral("尚无有效样本")));
        QVERIFY(model.groupText(2).contains(QStringLiteral("尚无有效样本")));
        QVERIFY(model.groupText(4).contains(QStringLiteral("尚无有效样本")));
    }
    void connectionRunningAndStaleAreIndependent() {
        dt::RuntimeStateModel model; connectModel(model);
        const auto last = model.snapshot(); model.setFreshnessBudget(5ms); QTest::qWait(15); model.refreshFreshness();
        QCOMPARE(model.connection(), dt::RuntimeStateModel::Connection::Connected); QVERIFY(!model.isFresh());
        QCOMPARE(model.coreText(), QStringLiteral("Core 状态未知")); QVERIFY(model.sourceText().contains(QStringLiteral("已过期")));
        model.setConnection(dt::RuntimeStateModel::Connection::ConnectionLost, QStringLiteral("CONTROL_TIMEOUT"));
        QVERIFY(model.snapshot() == last); QCOMPARE(model.coreText(), QStringLiteral("Core 状态未知"));
        QVERIFY(model.groupText(7).contains(QStringLiteral("CONTROL_TIMEOUT")));
        model.beginConnecting(QStringLiteral("new-instance")); QVERIFY(!model.snapshot());
        QVERIFY(!model.acceptStatus(encoded(fixture_.at("status"))));
    }
    void trackingCardUsesKnownChineseStates() {
        dt::RuntimeStateModel model; connectModel(model);
        auto status = fixture_.at("status");
        status["capture_effective_mode"] = "primary-center";
        for (const auto &[state, label] : {std::pair{"searching", "搜索中"}, std::pair{"locked", "已锁定"},
                std::pair{"lost", "已丢失"}, std::pair{"future-lock-state", "future-lock-state"}}) {
            status["lock_state"] = state;
            QVERIFY(model.acceptStatus(encoded(status)));
            QCOMPARE(model.cardValue(3), QStringLiteral("主屏中心 / ") + QString::fromUtf8(label));
            QCOMPARE(model.snapshot()->at("lock_state"), Json(state));
        }
    }
    void wrongRouteAndTypesRejected() {
        dt::RuntimeStateModel model; connectModel(model); QSignalSpy failed(&model, &dt::RuntimeStateModel::validationFailed);
        auto status = fixture_.at("status"); status["aim_anchor_revision"] = 1.5;
        QVERIFY(!model.acceptStatus(encoded(status))); QCOMPARE(failed.size(), 1);
        QCOMPARE(model.connection(), dt::RuntimeStateModel::Connection::ConnectionLost);
        QVERIFY_EXCEPTION_THROWN(model.setFreshnessBudget(0ms), std::runtime_error);
        QVERIFY_EXCEPTION_THROWN(model.groupText(8), std::runtime_error);
    }
};
QTEST_GUILESS_MAIN(RuntimeStateModelTests)
#include "RuntimeStateModelTests.moc"
