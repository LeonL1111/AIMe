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
#include "../../desktop/services/PreviewOptions.hpp"
#include <QApplication>
#include <QLabel>
#include <QPushButton>
#include <QLineEdit>
#include <QCheckBox>
#include <QTabWidget>
#include <QTest>
#include <QCommandLineParser>
#include <QTimer>
#include <QElapsedTimer>
#include <iostream>
#include <Windows.h>

namespace rt = aime::runtime;
namespace dt = aime::desktop;
using Json = rt::detail::Json;
namespace {
struct NativePreview { DWORD pid; HWND handle = nullptr; };
HWND ownedPreview(DWORD pid) {
    NativePreview probe = {pid};
    if (!EnumWindows([](HWND handle, LPARAM data) -> BOOL {
        auto &value = *reinterpret_cast<NativePreview *>(data);
        DWORD actual = 0; GetWindowThreadProcessId(handle, &actual);
        wchar_t name[64]{};
        if (actual == value.pid && GetClassNameW(handle, name, 64)
                && std::wstring_view(name) == L"AIMeV121DebugPreviewWindow") value.handle = handle;
        return TRUE;
    }, reinterpret_cast<LPARAM>(&probe))) throw std::runtime_error("HARNESS_ENUM_WINDOWS");
    return probe.handle;
}
}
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
    parser.addOption({QStringLiteral("preview-check"), QStringLiteral("Verify original preview commands with the owned paused Core")});
    parser.addOption({QStringLiteral("background-close"), QStringLiteral("Explicitly leave the owned Core running after window close")});
    parser.process(app);
    dt::ControlClient client;
    auto &controller = *window.findChild<dt::AppController *>();
    Json report = {{"result", "failed"}, {"instances", Json::array()}, {"acks", Json::array()}};
    int stage = 0;
    bool finishing = false;
    std::size_t previewStep = 0;
    bool previewAwaiting = false;
    QElapsedTimer stopElapsed;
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
        report["preview_checks"] = Json::array();
        const auto nextPreview = [&] {
            const auto &option = dt::previewOptions.at(previewStep / 2);
            const bool desired = previewStep % 2 == 0;
            auto *check = window.findChild<QCheckBox *>(QString::fromLatin1(option.field));
            if (!check || !check->isEnabled()) { finish(22); return; }
            const bool before = check->isChecked();
            previewAwaiting = true;
            if (!controller.setPreview(QString::fromLatin1(option.command), desired)
                    || check->isChecked() != before || check->isEnabled()) finish(23);
        };
        QObject::connect(&controller, &dt::AppController::instanceChanged, &app, [&] {
            report["instances"].push_back(controller.context().instance_id);
        });
        QObject::connect(&client, &dt::ControlClient::commandPending, &app, [&](const QString &name) {
            if (name == QStringLiteral("shutdown")) stopElapsed.start();
        });
        QObject::connect(&client, &dt::ControlClient::commandAck, &app,
            [&](const QString &name, const QByteArray &bytes, bool accepted) {
                const auto value = rt::detail::objectFromJson(bytes.toStdString());
                report["acks"].push_back({{"command", name.toStdString()}, {"accepted", accepted}, {"paused", value.at("paused")}});
                if (name == QStringLiteral("shutdown") && stopElapsed.isValid()) report["shutdown_ack_ms"] = stopElapsed.elapsed();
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
            if (parser.isSet(QStringLiteral("preview-check"))) {
                if (stage == 0) {
                    stage = 1;
                    window.findChild<QTabWidget *>(QStringLiteral("pageTabs"))->setCurrentIndex(1);
                    QTimer::singleShot(1500, &app, nextPreview);
                } else if (stage == 1 && previewAwaiting) {
                    const auto &option = dt::previewOptions.at(previewStep / 2);
                    if (controller.hasPending(QString::fromLatin1(option.command))) return;
                    const bool desired = previewStep % 2 == 0;
                    auto *check = window.findChild<QCheckBox *>(QString::fromLatin1(option.field));
                    if (!value.contains(option.field) || !value.at(option.field).is_boolean()
                            || value.at(option.field).get<bool>() != desired || !check->isEnabled()
                            || check->isChecked() != desired) { finish(24); return; }
                    report["preview_checks"].push_back({{"command", option.command}, {"value", desired}, {"ui_confirmed", true}});
                    previewAwaiting = false;
                    if (++previewStep < dt::previewOptions.size() * 2) QTimer::singleShot(0, &app, nextPreview);
                    else {
                        report["preview_status"] = {{"state", value.at("preview_state")}, {"error", value.at("preview_error")},
                            {"fps", value.at("preview_fps")}, {"publish", value.at("preview_publish_count")}};
                        const auto screenshot = controller.context().logs_root / "a21-preview-controls.png";
                        rt::requireWritablePath(controller.context(), screenshot);
                        if (!window.grab().save(QString::fromStdWString(screenshot.wstring()))) { finish(25); return; }
                        report["screenshot"] = rt::pathToUtf8(screenshot);
                        stage = 5;
                        QTimer::singleShot(parser.isSet(QStringLiteral("observe-ui")) ? 20000 : 0, &app, [&] {
                            if (!controller.setPreview(QStringLiteral("set_preview_enabled"), true)) finish(26);
                        });
                    }
                } else if (stage == 5 && value.at("preview_state") == "waiting_frame") {
                    const auto identity = rt::detail::objectFromJson(client.identityJson().toStdString());
                    const auto handle = ownedPreview(identity.at("core_pid").get<DWORD>());
                    RECT rectangle = {};
                    if (!handle || !IsWindowVisible(handle) || !GetClientRect(handle, &rectangle)) { finish(27); return; }
                    const auto style = GetWindowLongPtrW(handle, GWL_STYLE);
                    const auto extended = GetWindowLongPtrW(handle, GWL_EXSTYLE);
                    if ((style & WS_OVERLAPPEDWINDOW) != WS_OVERLAPPEDWINDOW || (style & WS_CHILD)
                            || !(extended & WS_EX_TOPMOST) || !(extended & WS_EX_NOACTIVATE)
                            || rectangle.right <= 0 || rectangle.bottom <= 0) { finish(28); return; }
                    report["native_window"] = {{"width", rectangle.right}, {"height", rectangle.bottom},
                        {"dpi", GetDpiForWindow(handle)}, {"state", "waiting_frame"}};
                    stage = 6;
                    if (!PostMessageW(handle, WM_CLOSE, 0, 0)) finish(29);
                } else if (stage == 6 && value.at("preview_enabled") == false && value.at("preview_state") == "disabled") {
                    auto *check = window.findChild<QCheckBox *>(QStringLiteral("preview_enabled"));
                    auto *open = window.findChild<QPushButton *>(QStringLiteral("openPreviewButton"));
                    if (check->isChecked() || !open->isEnabled()) { finish(30); return; }
                    report["native_user_close_confirmed"] = true; stage = 7; open->click();
                } else if (stage == 7 && value.at("preview_state") == "waiting_frame") {
                    auto *close = window.findChild<QPushButton *>(QStringLiteral("closePreviewButton"));
                    if (!close->isEnabled()) { finish(31); return; }
                    report["native_reopen_confirmed"] = true; stage = 8; close->click();
                } else if (stage == 8 && value.at("preview_enabled") == false && value.at("preview_state") == "disabled") {
                    stage = 4;
                    QTimer::singleShot(1100, &app, [&] { if (!controller.stop()) finish(32); });
                } else if (stage >= 5 && stage <= 8 && value.at("preview_state") == "error") {
                    report["native_window_error"] = value.at("preview_error"); finish(33);
                }
                return;
            }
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
                report["restart_configuration"] = {{"target", value.at("target")}, {"game_sensitivity", value.at("game_sensitivity")},
                    {"tracking_strength", value.at("tracking_strength")}};
                if (value.at("target") != "t_head" || value.at("game_sensitivity").get<float>() != 1.25F
                        || value.at("tracking_strength").get<float>() != 1.1F) { finish(7); return; }
                if (parser.isSet(QStringLiteral("background-close"))) {
                    auto *editor = window.findChild<QLineEdit *>(QStringLiteral("gameSensitivityEditor"));
                    editor->setText(QStringLiteral("1.25")); editor->setProperty("draftDirty", false); editor->clearFocus();
                    stage = 9; controller.refresh(); return;
                }
                stage = 3;
                window.close();
            } else if (stage == 9) {
                auto *background = window.findChild<QPushButton *>(QStringLiteral("closeBackgroundButton"));
                if (!background->isEnabled()) { finish(34); return; }
                background->click();
                report["explicit_background_close"] = !window.isVisible() && !controller.ownsCore();
                finish(report.at("explicit_background_close").get<bool>() ? 0 : 35);
            }
        });
        QObject::connect(&controller, &dt::AppController::stopped, &app, [&](quint32 code, bool forced) {
            if (parser.isSet(QStringLiteral("cancel-start"))) {
                report["cancelled_owned_start"] = true;
                finish(code == 0 && !forced ? 0 : 9);
            } else if (stage == 3 || stage == 4) {
                report["exit_code"] = code; report["forced"] = forced;
                if (stopElapsed.isValid()) report["shutdown_to_exit_ms"] = stopElapsed.elapsed();
                finish(code == 0 && !forced ? 0 : 10);
            }
        });
        QObject::connect(&controller, &dt::AppController::errorOccurred, &app,
            [&](const QString &code, const QString &stage) {
                report["error"] = code.toStdString(); report["error_stage"] = stage.toStdString(); finish(11);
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
