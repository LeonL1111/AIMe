/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "AppController.hpp"
#include "MainWindow.hpp"
#include "../services/ProfileCoordinator.hpp"
#include "../services/HotkeyCodec.hpp"
#include "../ui/HotkeyEditor.hpp"
#include "../ui/Theme.hpp"
#include "JsonSupport.hpp"
#include <QApplication>
#include <QCommandLineParser>
#include <QLabel>
#include <QPushButton>
#include <QTabWidget>
#include <QTimer>
#include <QTest>
#include <QScrollArea>
#include <iostream>

namespace rt = aime::runtime;
namespace dt = aime::desktop;
using rt::detail::Json;
int main(int argc, char **argv) {
    QApplication app(argc, argv); app.setQuitOnLastWindowClosed(false);
    dt::applyTheme(app, dt::systemHighContrast());
    QCommandLineParser parser;
    parser.addOption({"context", "Isolated context", "file"}); parser.addOption({"workspace", "Explicit workspace", "directory"});
    parser.addOption({"observe-ui", "Hold the confirmed paused UI for capture"});
    parser.addOption({"conflict", "Exercise a second authenticated CAS client"});
    parser.addOption({"hotkeys", "Apply native hotkey drafts and verify restart restoration"});
    parser.process(app);
    Json report = {{"result", "failed"}, {"acks", Json::array()}, {"instances", Json::array()}};
    bool finished = false;
    const auto finish = [&](int code) {
        if (finished) return;
        finished = true; report["result"] = code == 0 ? "passed" : "failed";
        std::cout << report.dump() << '\n'; app.exit(code);
    };
    try {
        rt::LoadOptions options; options.consumer_file = rt::currentExecutable();
        options.developer_root = rt::fs::path(parser.value("workspace").toStdWString());
        const auto file = parser.value("context");
        const auto context = rt::loadRuntimeContext(rt::fs::path(file.toStdWString()), options);
        aimer::TrackingConfig config;
        auto profile = aimer::ProfileCodec::defaults(config, "2026-10-03T00:00:00Z");
        profile.parameters["motion.ocm_history_capacity"] = std::int64_t{11};
        profile.profileSha256 = config.profileSha256(profile.parameters);
        const auto reference = dt::ProfileService(context, config).prepare(aimer::ProfileCodec::encode(profile, config));
        auto preferences = Json::parse(dt::SettingsStore::defaultValues());
        preferences["target"] = "t_head"; preferences["game_sensitivity"] = 1.23456789; preferences["tracking_strength"] = 1.123456789;
        const auto saved = dt::SettingsStore(context, config).commit(reference, preferences.dump(), "");
        dt::MainWindow window; window.resize(760, 460); window.show();
        dt::ControlClient client;
        auto &controller = *window.findChild<dt::AppController *>();
        window.bindRuntime(client, context, true, file, options);
        auto &operation = *window.findChild<dt::ProfileCoordinator *>();
        dt::ControlClient competitor;
        std::uint64_t originalRevision = 0;
        int cycle = 0;
        bool competitor_ready = false;
        bool conflict_pending = false;
        bool conflict_observed = false;
        bool stop_requested = false;
        bool hotkeys_submitted = false;
        bool hotkeys_confirmed = false;
        std::string conflict_disk_hash;
        QObject::connect(&controller, &dt::AppController::instanceChanged, &app, [&] {
            stop_requested = false;
            report["instances"].push_back(controller.context().instance_id);
        });
        QObject::connect(&controller, &dt::AppController::changed, &app, [&] {
            if (cycle == 0 && !controller.ownsCore() && !controller.isBusy() && !report.at("instances").empty()
                    && controller.operationText().startsWith(QStringLiteral("Core 已退出"))) finish(19);
        });
        QObject::connect(&client, &dt::ControlClient::commandAck, &app,
            [&](const QString &command, const QByteArray &bytes, bool accepted) {
                const auto response = Json::parse(bytes.toStdString());
                Json ack = {{"command", command.toStdString()}, {"accepted", accepted}};
                if (response.contains("paused")) ack["paused"] = response.at("paused");
                if (response.contains("revision")) ack["revision"] = response.at("revision");
                report["acks"].push_back(ack);
                if (!accepted) {
                    if (parser.isSet("conflict") && command == "apply_tracking_parameters") return;
                    finish(3); return;
                }
                if (command == "resume") {
                    const auto values = window.parameterEditModel()->currentValues();
                    if (!values || *values != profile.parameters || operation.state() != dt::ProfileCoordinator::State::Idle
                            || response.at("target") != preferences.at("target")
                            || response.at("game_sensitivity").get<float>() != preferences.at("game_sensitivity").get<float>()
                            || response.at("tracking_strength").get<float>() != preferences.at("tracking_strength").get<float>()) {
                        finish(4); return;
                    }
                    for (const auto &option : dt::hotkeyOptions)
                        if (response.at(option.field) != preferences.at(option.field)) { finish(23); return; }
                    if (!controller.pause()) finish(5);
                } else if (command == "pause") {
                    if (response.at("paused") != true) { finish(6); return; }
                    if (parser.isSet("conflict")) {
                        const auto disk = dt::SettingsStore(controller.context(), config).inspect().current;
                        if (!disk) { finish(20); return; }
                        conflict_disk_hash = disk->document_sha256;
                        if (!competitor_ready) { competitor_ready = true; competitor.attach(controller.context()); }
                        return;
                    }
                    const auto disk = dt::SettingsStore(controller.context(), config).inspect().current;
                    if (!disk || disk->settings.profile.profile_sha256 != profile.profileSha256) { finish(7); return; }
                    report["confirmed_paused_profile"] = profile.profileSha256;
                    if (parser.isSet("hotkeys") && !hotkeys_submitted) {
                        hotkeys_submitted = true;
                        for (const auto *field : {"target", "game_sensitivity", "tracking_strength"}) preferences[field] = response.at(field);
                        const dt::HotkeyValues bindings = {QStringLiteral("Ctrl+F20"), QStringLiteral("F21"), QStringLiteral("Mouse4"), QStringLiteral("Alt+Numpad8"), QStringLiteral("F22")};
                        window.findChild<QTabWidget *>("pageTabs")->setCurrentWidget(window.findChild<QWidget *>("hotkeysPage"));
                        for (std::size_t index = 0; index < dt::hotkeyOptions.size(); ++index) {
                            auto *editor = window.findChild<dt::HotkeyEditor *>(QString::fromLatin1(dt::hotkeyOptions[index].field) + QStringLiteral("Editor"));
                            editor->selectAll(); QTest::keyClicks(editor, bindings[index]);
                            preferences[dt::hotkeyOptions[index].field] = bindings[index].toStdString();
                        }
                        auto *apply = window.findChild<QPushButton *>("applyHotkeysButton");
                        apply->setFocus();
                        if (!apply->isEnabled()) { finish(24); return; }
                        apply->click(); return;
                    }
                    if (cycle == 0) { cycle = 1; stop_requested = true; if (!controller.restart()) finish(8); }
                    else {
                        cycle = 2;
                        window.findChild<QTabWidget *>("pageTabs")->setCurrentIndex(2);
                        const auto screenshot = controller.context().logs_root / "a18-profile-controls.png";
                        rt::requireWritablePath(controller.context(), screenshot);
                        if (!window.grab().save(QString::fromStdWString(screenshot.wstring()))) { finish(21); return; }
                        rt::writeRuntimeJson(controller.context(), controller.context().logs_root / "a18-ui-ready.json", "{\"ready\":true}");
                        QTimer::singleShot(parser.isSet("observe-ui") ? 60000 : 50, &app, [&] { stop_requested = true; if (!controller.stop()) finish(9); });
                    }
                }
            });
        QObject::connect(&competitor, &dt::ControlClient::statusReady, &app, [&](const QByteArray &) {
            if (conflict_pending) return;
            conflict_pending = true; originalRevision = *window.parameterEditModel()->currentRevision();
            auto external = profile; external.parameters["motion.ocm_history_capacity"] = std::int64_t{14};
            external.profileSha256 = config.profileSha256(external.parameters);
            const auto parameters = Json::parse(aimer::ProfileCodec::encode(external, config)).at("parameters").dump();
            if (!competitor.applyParameters(originalRevision, QByteArray::fromStdString(parameters))) finish(10);
        });
        QObject::connect(&competitor, &dt::ControlClient::commandAck, &app, [&](const QString &command, const QByteArray &, bool accepted) {
            if (command != "apply_tracking_parameters") return;
            if (!accepted) { finish(11); return; }
            // The primary model retains its original snapshot, forcing a real stale-revision CAS.
            auto *model = window.parameterEditModel();
            if (model->currentRevision() != originalRevision || !model->setDraftValue("motion.ocm_history_capacity", std::int64_t{12})
                    || !operation.applyDraft()) finish(12);
        });
        QObject::connect(&operation, &dt::ProfileCoordinator::changed, &app, [&] {
            if (parser.isSet("hotkeys") && hotkeys_submitted && !hotkeys_confirmed
                    && operation.state() == dt::ProfileCoordinator::State::Idle) {
                const auto disk = dt::SettingsStore(controller.context(), config).inspect().current;
                if (!disk || Json::parse(disk->settings.values_json) != preferences) { finish(25); return; }
                hotkeys_confirmed = true; report["saved_hotkeys"] = preferences;
                QTimer::singleShot(50, &app, [&] {
                    auto *page = window.findChild<QScrollArea *>("hotkeysPage");
                    auto *apply = window.findChild<QPushButton *>("applyHotkeysButton");
                    if (!page || !apply) { finish(28); return; }
                    page->ensureWidgetVisible(apply);
                    QCoreApplication::processEvents();
                    const QRect rect(apply->mapTo(page->viewport(), QPoint{}), apply->size());
                    report["hotkey_apply_visible"] = page->viewport()->rect().contains(rect);
                    if (!report.at("hotkey_apply_visible").get<bool>()) { finish(29); return; }
                    const auto screenshot = controller.context().logs_root / "a22-hotkey-controls.png";
                    rt::requireWritablePath(controller.context(), screenshot);
                    if (!window.grab().save(QString::fromStdWString(screenshot.wstring()))) { finish(26); return; }
                    cycle = 1; stop_requested = true; if (!controller.restart()) finish(27);
                });
                return;
            }
            if (!parser.isSet("conflict") || conflict_observed || operation.state() != dt::ProfileCoordinator::State::Conflict) return;
            conflict_observed = true; client.refreshParameters();
        });
        QObject::connect(&client, &dt::ControlClient::parametersReady, &app, [&](const QByteArray &) {
            if (!conflict_observed || cycle == 2) return;
            const auto *model = window.parameterEditModel();
            if (model->currentRevision() != originalRevision + 1
                    || std::get<std::int64_t>(*model->currentValue("motion.ocm_history_capacity")) != 14) { finish(22); return; }
            const auto disk = dt::SettingsStore(controller.context(), config).inspect().current;
            if (!disk || disk->document_sha256 != conflict_disk_hash
                    || disk->settings.profile.profile_sha256 != saved.settings.profile.profile_sha256) { finish(13); return; }
            report["stale_cas_rejected"] = true;
            report["runtime_revision"] = *window.parameterEditModel()->currentRevision();
            competitor.disconnectCore(); cycle = 2;
            stop_requested = true;
            if (!controller.stop()) finish(14);
        });
        QObject::connect(&controller, &dt::AppController::stopped, &app, [&](quint32 code, bool forced) {
            if (cycle != 2) return;
            report["exit_code"] = code; report["forced"] = forced; finish(code == 0 && !forced ? 0 : 15);
        });
        QObject::connect(&client, &dt::ControlClient::operationFailed, &app, [&](const QString &code) {
            // Socket/process-exit notifications can precede the owned HANDLE signal during
            // requested shutdown. Successful closure still requires stopped(0, false).
            if (stop_requested) return;
            report["error"] = code.toStdString(); finish(16);
        });
        QTimer::singleShot(320000, &app, [&] { finish(17); });
        return app.exec();
    } catch (const std::exception &) { report["error"] = "HARNESS_CONTEXT_OR_PROFILE"; finish(18); return 18; }
}
