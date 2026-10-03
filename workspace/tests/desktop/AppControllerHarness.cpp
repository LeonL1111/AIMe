/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "AppController.hpp"
#include "MainWindow.hpp"
#include "../ui/Theme.hpp"
#include "JsonSupport.hpp"
#include <QApplication>
#include <QLabel>
#include <QPushButton>
#include <QLineEdit>
#include <QTest>
#include <QCommandLineParser>
#include <QTimer>
#include <iostream>

namespace rt = aime::runtime;
namespace dt = aime::desktop;
using Json = rt::detail::Json;
int main(int argc, char **argv) {
    QApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    dt::applyTheme(app, dt::systemHighContrast());
    dt::MainWindow window;
    window.resize(760, 460);
    window.show();
    QCommandLineParser parser;
    parser.addOption({QStringLiteral("context"), QStringLiteral("Fixture context"), QStringLiteral("file")});
    parser.addOption({QStringLiteral("workspace"), QStringLiteral("Explicit fixture workspace"), QStringLiteral("directory")});
    parser.addOption({QStringLiteral("cancel-start"), QStringLiteral("Cancel the owned startup")});
    parser.addOption({QStringLiteral("observe-ui"), QStringLiteral("Hold the paused UI for external observation")});
    parser.addOption({QStringLiteral("attach-only"), QStringLiteral("Close an attached window while preserving peer Core")});
    parser.addOption({QStringLiteral("stop-peer"), QStringLiteral("Explicitly stop only the authenticated peer")});
    parser.process(app);
    dt::ControlClient client;
    auto &controller = *window.findChild<dt::AppController *>();
    Json report = {{"result", "failed"}, {"instances", Json::array()}, {"acks", Json::array()}};
    int stage = 0;
    bool finishing = false;
    const auto finish = [&](int code) {
        if (finishing) return;
        finishing = true;
        report["result"] = code == 0 ? "passed" : "failed";
        std::cout << report.dump() << '\n';
        app.exit(code);
    };
    try {
        rt::LoadOptions options;
        options.consumer_file = rt::currentExecutable();
        options.developer_root = rt::fs::path(parser.value(QStringLiteral("workspace")).toStdWString());
        const auto file = parser.value(QStringLiteral("context"));
        const auto context = rt::loadRuntimeContext(rt::fs::path(file.toStdWString()), options);
        window.bindRuntime(client, context, true, file, options, false);
        QObject::connect(&controller, &dt::AppController::instanceChanged, &app, [&] {
            report["instances"].push_back(controller.context().instance_id);
        });
        QObject::connect(&client, &dt::ControlClient::commandAck, &app,
            [&](const QString &name, const QByteArray &bytes, bool accepted) {
                const auto value = rt::detail::objectFromJson(bytes.toStdString());
                report["acks"].push_back({{"command", name.toStdString()}, {"accepted", accepted}, {"paused", value.at("paused")}});
                if (!accepted || value.at("paused") != true) { finish(3); return; }
                if (name == QStringLiteral("set_tracking_strength") && stage == 1) {
                    stage = 2;
                    if (!controller.restart()) finish(4);
                }
            });
        QObject::connect(&client, &dt::ControlClient::statusReady, &app, [&](const QByteArray &bytes) {
            if (controller.isBusy()) return;
            const auto value = rt::detail::objectFromJson(bytes.toStdString());
            if (value.at("paused") != true) { finish(5); return; }
            if (stage == 0 && (parser.isSet(QStringLiteral("attach-only")) || parser.isSet(QStringLiteral("stop-peer")))) {
                report["attached_peer"] = !controller.ownsCore();
                if (controller.ownsCore()) { finish(19); return; }
                stage = 4;
                if (parser.isSet(QStringLiteral("stop-peer"))) {
                    if (!controller.stop()) finish(20);
                } else {
                    window.close();
                    report["closed_attached_window"] = !window.isVisible();
                    finish(report.at("closed_attached_window").get<bool>() ? 0 : 21);
                }
            } else if (stage == 0) {
                stage = 1;
                const bool uiReady = window.runtimeState()->isFresh()
                    && window.findChild<QPushButton *>(QStringLiteral("pauseCoreButton"))->isEnabled()
                    && !window.findChild<QPushButton *>(QStringLiteral("startCoreButton"))->isEnabled();
                report["ui_ready"] = uiReady;
                if (!uiReady) { finish(16); return; }
                const auto screenshot = controller.context().logs_root / "a14-controls.png";
                rt::requireWritablePath(controller.context(), screenshot);
                report["screenshot"] = rt::pathToUtf8(screenshot);
                if (!window.grab().save(QString::fromStdWString(screenshot.wstring()))) { finish(17); return; }
                auto *editor = window.findChild<QLineEdit *>(QStringLiteral("gameSensitivityEditor"));
                editor->setFocus(); editor->selectAll(); QTest::keyClicks(editor, "1e");
                QTimer::singleShot(parser.isSet(QStringLiteral("observe-ui")) ? 20000 : 1100, &app, [&] {
                    auto *edit = window.findChild<QLineEdit *>(QStringLiteral("gameSensitivityEditor"));
                    report["draft_preserved"] = edit->text() == QStringLiteral("1e");
                    if (!report.at("draft_preserved").get<bool>()) { finish(18); return; }
                    if (!controller.setTarget(QStringLiteral("t_head")) || !controller.setGameSensitivity(1.25)
                            || !controller.setTrackingStrength(1.1)) finish(6);
                });
            } else if (stage == 2 && report.at("instances").size() == 2) {
                if (value.at("target") != "t_head" || value.at("game_sensitivity") != 1.25
                        || value.at("tracking_strength") != 1.1) { finish(7); return; }
                stage = 3;
                window.close();
            }
        });
        QObject::connect(&controller, &dt::AppController::stopped, &app, [&](quint32 code, bool forced) {
            if (parser.isSet(QStringLiteral("cancel-start"))) {
                report["cancelled_owned_start"] = true;
                finish(code == 0 && !forced ? 0 : 9);
            } else if (stage == 3 || stage == 4) {
                report["exit_code"] = code; report["forced"] = forced;
                finish(code == 0 && !forced ? 0 : 10);
            }
        });
        QObject::connect(&controller, &dt::AppController::changed, &app, [&] {
            const auto text = controller.operationText();
            if (text.startsWith(QStringLiteral("APP_"))) { report["error"] = text.toStdString(); finish(11); }
        });
        QTimer::singleShot(130000, &app, [&] { finish(12); });
        QTimer::singleShot(0, &app, [&] {
            if (parser.isSet(QStringLiteral("attach-only")) || parser.isSet(QStringLiteral("stop-peer"))) return;
            if (!controller.start()) { finish(13); return; }
            if (parser.isSet(QStringLiteral("cancel-start")))
                QTimer::singleShot(100, &app, [&] { if (!controller.stop()) finish(14); });
        });
        return app.exec();
    } catch (const std::exception &) {
        report["error"] = "HARNESS_CONTEXT_OR_PROTOCOL";
        std::cout << report.dump() << '\n'; return 15;
    }
}
