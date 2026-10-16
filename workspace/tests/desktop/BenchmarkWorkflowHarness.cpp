/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "../../desktop/app/MainWindow.hpp"
#include "../../desktop/app/AppController.hpp"
#include "../../desktop/ui/BenchmarkPage.hpp"
#include "../../desktop/ui/BenchmarkResultsView.hpp"
#include "../../desktop/ui/Theme.hpp"
#include "JsonSupport.hpp"
#include <QApplication>
#include <QCommandLineParser>
#include <QPushButton>
#include <QMessageBox>
#include <QTabWidget>
#include <QTest>
#include <QTimer>
#include <iostream>

namespace rt = aime::runtime;
namespace dt = aime::desktop;
using rt::detail::Json;
int main(int argc, char **argv) {
    QApplication app(argc, argv); app.setQuitOnLastWindowClosed(false);
    dt::applyTheme(app, dt::systemHighContrast());
    QCommandLineParser parser;
    parser.addOption({"context", "Isolated development context", "file"});
    parser.addOption({"workspace", "Development root", "directory"});
    parser.addOption({"case", "complete, stop or close-stop", "case", "stop"});
    parser.process(app);
    Json report = {{"result", "failed"}, {"gui_reopened", false}, {"report_loaded", false}};
    bool finished = false;
    const auto finish = [&](int code) {
        if (finished) return;
        finished = true; report["result"] = code == 0 ? "passed" : "failed";
        std::cout << report.dump() << std::endl; app.exit(code);
    };
    try {
        rt::LoadOptions options; options.consumer_file = rt::currentExecutable();
        options.developer_root = rt::fs::path(parser.value("workspace").toStdWString());
        const auto file = parser.value("context");
        auto context = rt::loadRuntimeContext(rt::fs::path(file.toStdWString()), options);
        const aimer::TrackingConfig config;
        const auto profile = aimer::ProfileCodec::defaults(config, "2026-10-05T00:00:00Z");
        const auto reference = dt::ProfileService(context, config).prepare(aimer::ProfileCodec::encode(profile, config));
        auto preferences = Json::parse(dt::SettingsStore::defaultValues());
        preferences["benchmark_draft"]["duration_minutes"] = "1";
        preferences["benchmark_draft"]["scenario"] = "A26 controlled desktop workflow";
        (void)dt::SettingsStore(context, config).commit(reference, preferences.dump(), "");
        auto client = std::make_unique<dt::ControlClient>();
        auto window = std::make_unique<dt::MainWindow>();
        window->resize(760, 460); window->show(); window->bindRuntime(*client, context, true, file, options);
        window->findChild<QTabWidget *>("pageTabs")->setCurrentWidget(window->findChild<QWidget *>("benchmarkPage"));
        QTimer tick, deadline; tick.setInterval(50); deadline.setSingleShot(true);
        std::optional<dt::WindowsChildProcess> core = std::nullopt;
        std::optional<dt::WindowsChildProcess> worker = std::nullopt;
        std::string savedSha, sessionId;
        int phase = 0;
        bool stopSent = false, resumeSent = false;
        const auto watchReport = [&] {
            QObject::connect(window->findChild<dt::BenchmarkResultsView *>(), &dt::BenchmarkResultsView::reportLoaded, &app, [&] {
                report["report_loaded"] = true;
            });
            QObject::connect(window->findChild<dt::BenchmarkResultsView *>(), &dt::BenchmarkResultsView::reportFailed, &app,
                [&](const QString &error) { report["reader_error"] = error.toStdString(); finish(15); });
        };
        watchReport();
        QObject::connect(&deadline, &QTimer::timeout, &app, [&] {
            report["error"] = "A26_TIMEOUT"; report["phase"] = phase;
            if (window) {
                report["state_fresh"] = window->runtimeState()->isFresh();
                const auto status = window->runtimeState()->snapshot();
                if (status && status->contains("paused")) report["paused"] = status->at("paused");
            }
            finish(16);
        });
        QObject::connect(&tick, &QTimer::timeout, &app, [&] {
            if (finished) return;
            try {
                auto *coordinator = window->findChild<dt::BenchmarkCoordinator *>();
                auto *profiles = window->findChild<dt::ProfileCoordinator *>();
                auto *controller = window->findChild<dt::AppController *>();
                if (phase == 0) {
                    if (!profiles || !profiles->canResume() || !window->runtimeState()->isFresh()) return;
                    const auto status = Json::parse(client->statusJson().toStdString());
                    if (!resumeSent) {
                        if (status.at("paused") != true) { report["error"] = "A26_STARTUP_NOT_PAUSED"; finish(21); return; }
                        auto *resume = window->findChild<QPushButton *>("resumeCoreButton");
                        if (!resume || !resume->isEnabled()) return;
                        report["startup_paused"] = true;
                        auto *tabs = window->findChild<QTabWidget *>("pageTabs");
                        tabs->setCurrentWidget(window->findChild<QWidget *>("runPage"));
                        resume->click(); resumeSent = true;
                        tabs->setCurrentWidget(window->findChild<QWidget *>("benchmarkPage"));
                        return;
                    }
                    if (status.at("paused") != false) return;
                    context = controller->context();
                    savedSha = dt::SettingsStore(context, config).inspect().current->document_sha256;
                    auto *start = window->findChild<QPushButton *>("startBenchmarkButton");
                    start->setFocus();
                    if (!start->isEnabled()) return;
                    start->click();
                    report["core_instance"] = context.instance_id;
                    phase = 1;
                } else if (phase == 1) {
                    if (coordinator->sessionJson().isEmpty()) {
                        if (!coordinator->protectedSession() && !profiles->isBusy()) { report["error"] = coordinator->stateText().toStdString(); finish(3); }
                        return;
                    }
                    if (window->pollingInterval() != std::chrono::milliseconds(10000)
                            || window->parameterPollingInterval() != std::chrono::milliseconds(10000)) { finish(20); return; }
                    const auto session = Json::parse(coordinator->sessionJson().toStdString());
                    if (session.at("state") != "warmup" && session.at("state") != "recording") return;
                    const auto identity = Json::parse(client->identityJson().toStdString());
                    core.emplace(dt::WindowsChildProcess::openPeer({identity.at("core_pid").get<std::uint32_t>(),
                        std::stoull(identity.at("process_creation_filetime").get<std::string>()), context.core_exe}));
                    worker.emplace(dt::WindowsChildProcess::openPeer({session.at("pid").get<std::uint32_t>(),
                        std::stoull(session.at("process_creation_filetime").get<std::string>()),
                        rt::pathFromUtf8(session.at("python_exe").get<std::string>())}));
                    sessionId = session.at("session_id").get<std::string>(); report["session_id"] = sessionId;
                    if (window->close()) { finish(4); return; }
                    auto *dialog = window->findChild<QMessageBox *>(QStringLiteral("benchmarkCloseDialog"));
                    if (!dialog) { finish(4); return; }
                    QTest::keyClick(dialog, Qt::Key_Escape);
                    QCoreApplication::sendPostedEvents(dialog, QEvent::DeferredDelete);
                    if (!window->isVisible() || core->exitCode() || worker->exitCode()) { finish(4); return; }
                    if (window->close()) { finish(4); return; }
                    dialog = window->findChild<QMessageBox *>(QStringLiteral("benchmarkCloseDialog"));
                    const auto action = parser.value("case") == "close-stop" ? QStringLiteral("endBenchmarkBeforeCloseButton")
                        : QStringLiteral("backgroundBenchmarkCloseButton");
                    auto *button = dialog ? dialog->findChild<QPushButton *>(action) : nullptr;
                    if (!button || !button->isEnabled()) { finish(4); return; }
                    button->click();
                    if (parser.value("case") == "close-stop") { stopSent = true; phase = 2; return; }
                    if (window->isVisible()) { finish(4); return; }
                    window.reset(); client.reset();
                    if (core->exitCode() || worker->exitCode()) { finish(5); return; }
                    client = std::make_unique<dt::ControlClient>(); window = std::make_unique<dt::MainWindow>();
                    window->resize(760, 460); window->show();
                    window->bindRuntime(*client, context, true, QString::fromStdWString((context.state_root / "launch-context.json").wstring()), options);
                    window->findChild<QTabWidget *>("pageTabs")->setCurrentWidget(window->findChild<QWidget *>("benchmarkPage"));
                    watchReport(); report["gui_reopened"] = true; phase = 2;
                } else if (phase == 2) {
                    if (coordinator->sessionJson().isEmpty()) return;
                    const auto session = Json::parse(coordinator->sessionJson().toStdString());
                    if (session.at("session_id") != sessionId) { finish(6); return; }
                    if (session.at("state") == "warmup" || session.at("state") == "recording") {
                        if (!coordinator->protectedSession() || controller->stop()) { finish(7); return; }
                        if (!coordinator->canStop()) return;
                        if (parser.value("case") != "complete" && !stopSent) {
                            if (parser.value("case") == "close-stop") {
                                if (window->close()) { finish(8); return; }
                                auto *end = window->findChild<QPushButton *>(QStringLiteral("endBenchmarkBeforeCloseButton"));
                                if (!end || !end->isEnabled()) { finish(8); return; }
                                end->click();
                            } else if (!coordinator->stop()) { finish(8); return; }
                            stopSent = true;
                        }
                        return;
                    }
                    if (coordinator->protectedSession()) return;
                    const auto expected = parser.value("case") == "complete" ? "complete" : "interrupted";
                    if (session.at("state") != expected) { report["session"] = session; finish(9); return; }
                    if (!report.at("report_loaded").get<bool>() || !profiles || profiles->isBusy()) return;
                    const auto saved = dt::SettingsStore(context, config).inspect().current;
                    if (!saved || saved->document_sha256 != savedSha || (core->exitCode() && parser.value("case") != "close-stop")) { finish(10); return; }
                    const auto parameters = Json::parse(client->parametersJson().toStdString());
                    if (parameters.at("locked") != false) { client->refreshParameters(); return; }
                    const auto directory = rt::fs::path(coordinator->outputPath().toStdWString());
                    const auto run = rt::detail::objectFromFile(directory / "run.json");
                    if (run.at("source").at("session_id") != sessionId || run.at("source").at("instance_id") != context.instance_id
                            || run.at("source").at("producer_id") != context.components.at("benchmark").component_id
                            || run.at("metrics").size() != 79) { finish(11); return; }
                    report["state"] = expected; report["source"] = run.at("source"); report["versions"] = run.at("benchmark_versions");
                    report["settings_preserved"] = true; report["output"] = rt::pathToUtf8(directory);
                    if (parser.value("case") != "close-stop" && !controller->stop()) { finish(12); return; }
                    phase = 3;
                } else if (phase == 3 && core->exitCode()) {
                    if (*core->exitCode() != 0) { finish(13); return; }
                    if (parser.value("case") == "close-stop" && window->isVisible()) { finish(13); return; }
                    finish(0);
                }
            } catch (const std::exception &) { report["error"] = "A26_HARNESS_CHECK"; finish(14); }
        });
        deadline.start(240000); tick.start(); return app.exec();
    } catch (const std::exception &) { report["error"] = "A26_HARNESS_SETUP"; finish(1); return 1; }
}
