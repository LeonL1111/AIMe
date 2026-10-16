/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "MainWindow.hpp"
#include "../services/ErrorPresenter.hpp"
#include "../ui/Theme.hpp"
#include "../services/PathService.hpp"
#include "../services/ControlClient.hpp"
#include "BuildInfo.hpp"
#include "JsonSupport.hpp"
#include <QApplication>
#include <QCommandLineParser>
#include <QMessageBox>
#include <QTimer>
#include <QUuid>
#include <exception>
#include <stdexcept>

int main(int argc, char **argv) {
    try {
        const auto package = aime::runtime::currentExecutable().parent_path();
        if (std::filesystem::exists(package / "release.json")) {
            const auto root = QString::fromStdWString(package.native());
            for (const auto *name : {"QT_QPA_PLATFORM", "QT_STYLE_OVERRIDE", "QT_QPA_PLATFORMTHEME",
                    "QML_IMPORT_PATH", "QML2_IMPORT_PATH", "QT_CONF_PATH"}) qunsetenv(name);
            qputenv("QT_PLUGIN_PATH", root.toUtf8());
            qputenv("QT_QPA_PLATFORM_PLUGIN_PATH", (root + QStringLiteral("/platforms")).toUtf8());
            QCoreApplication::setLibraryPaths({root});
        }
    } catch (const std::exception &) { return 1; }
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("AIMe"));
    app.setApplicationVersion(QString::fromLatin1(aime::build::version().data()));
    QCommandLineParser arguments;
    arguments.addHelpOption();
    arguments.addOption({QStringLiteral("context"), QObject::tr("显式 v2 运行上下文"), QStringLiteral("file")});
    arguments.addOption({QStringLiteral("workspace"), QObject::tr("开发或测试工作根"), QStringLiteral("directory")});
    arguments.addOption({QStringLiteral("smoke-test"), QObject::tr("自动退出的启动检查")});
    arguments.addOption({QStringLiteral("control-smoke"), QObject::tr("只读 Core 身份与状态检查")});
    arguments.addOption({QStringLiteral("control-smoke-output"), QObject::tr("检查结果文件，须位于本上下文日志目录"), QStringLiteral("file")});
    arguments.process(app);
    try {
        if ((arguments.isSet(QStringLiteral("control-smoke")) && arguments.isSet(QStringLiteral("smoke-test")))
                || (arguments.isSet(QStringLiteral("control-smoke-output")) && !arguments.isSet(QStringLiteral("control-smoke"))))
            throw std::runtime_error("CONTROL_SMOKE_OPTIONS");
        aime::desktop::applyTheme(app, aime::desktop::systemHighContrast());
        aime::desktop::MainWindow window;
        aime::desktop::ControlClient client(&window);
        {
            aime::runtime::LoadOptions options;
            options.consumer_file = aime::runtime::currentExecutable();
            if (arguments.isSet(QStringLiteral("workspace")))
                options.developer_root = std::filesystem::path(arguments.value(QStringLiteral("workspace")).toStdWString());
            auto contextFile = arguments.value(QStringLiteral("context"));
            if (!arguments.isSet(QStringLiteral("context"))) {
                const auto context = aime::runtime::createReleaseRuntimeContext(options,
                    QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString());
                contextFile = aime::desktop::PathService::selectReleaseContext(context, options);
            }
            const auto paths = aime::desktop::PathService::load(contextFile, options);
            window.setDataLocation(paths.dataRoot());
            window.bindRuntime(client, paths.context(), !arguments.isSet(QStringLiteral("control-smoke"))
                               && !arguments.isSet(QStringLiteral("smoke-test")),
                               contextFile, options);
            if (arguments.isSet(QStringLiteral("control-smoke"))) {
                const auto context = paths.context();
                aime::runtime::requireWritablePath(context, context.logs_root);
                std::error_code directoryError;
                std::filesystem::create_directories(context.logs_root, directoryError);
                if (directoryError) throw std::runtime_error("CONTROL_SMOKE_LOG_DIRECTORY");
                aime::runtime::checkedAbsolutePath(context.logs_root);
                const auto output = arguments.isSet(QStringLiteral("control-smoke-output"))
                    ? aime::runtime::checkedAbsolutePath(std::filesystem::path(arguments.value(QStringLiteral("control-smoke-output")).toStdWString()))
                    : context.logs_root / ("control-smoke-" + context.instance_id + ".json");
                if (!aime::runtime::isWithin(output, context.logs_root)) throw std::runtime_error("CONTROL_SMOKE_OUTPUT_BOUNDARY");
                const auto finish = [&app, context, output](const aime::runtime::detail::Json &result, int code) {
                    try { aime::runtime::writeRuntimeJson(context, output, result.dump()); }
                    catch (const std::exception &) { app.exit(3); return; }
                    app.exit(code);
                };
                const auto report = [&client, &window, finish](const QByteArray &) {
                        if (client.statusJson().isEmpty() || client.parametersJson().isEmpty()
                                || !window.parameterEditModel()->hasRuntimeSnapshot()) return;
                        const auto identity = aime::runtime::detail::objectFromJson(client.identityJson().toStdString());
                        const auto value = aime::runtime::detail::objectFromJson(client.statusJson().toStdString());
                        const auto parameters = aime::runtime::detail::objectFromJson(client.parametersJson().toStdString());
                        auto groups = aime::runtime::detail::Json::array();
                        for (int index = 0; index < 8; ++index) groups.push_back(window.runtimeState()->groupText(index).toStdString());
                        finish({{"schema", "aime.v2.control-smoke.v1"}, {"result", "passed"},
                                {"identity", identity}, {"status", value}, {"parameters", parameters},
                                {"ui_state", {{"connection", window.runtimeState()->connectionText().toStdString()},
                                              {"core", window.runtimeState()->coreText().toStdString()},
                                              {"fresh", window.runtimeState()->isFresh()}, {"groups", groups}}}}, 0);
                    };
                QObject::connect(&client, &aime::desktop::ControlClient::statusReady, &app, report);
                QObject::connect(&client, &aime::desktop::ControlClient::parametersReady, &app, report);
                QObject::connect(&client, &aime::desktop::ControlClient::operationFailed, &app,
                    [finish](const QString &code) {
                        finish({{"schema", "aime.v2.control-smoke.v1"}, {"result", "failed"},
                                {"error_code", code.toStdString()}}, 2);
                    });
                QTimer::singleShot(std::chrono::seconds(6), &window, [finish, &client, &window] {
                    finish({{"schema", "aime.v2.control-smoke.v1"}, {"result", "failed"},
                            {"error_code", "CONTROL_SMOKE_TIMEOUT"},
                            {"received", {{"identity", !client.identityJson().isEmpty()},
                                          {"status", !client.statusJson().isEmpty()},
                                          {"parameters", !client.parametersJson().isEmpty()},
                                          {"runtime_snapshot", window.parameterEditModel()->hasRuntimeSnapshot()}}}}, 2);
                });
                QTimer::singleShot(0, &client, [&client, context] { client.attach(context); });
            }
        }
        window.show();
        if (arguments.isSet(QStringLiteral("smoke-test")))
            QTimer::singleShot(100, &window, &QWidget::close);
        return app.exec();
    } catch (const std::exception &error) {
        if (arguments.isSet(QStringLiteral("smoke-test")) || arguments.isSet(QStringLiteral("control-smoke"))
                || arguments.isSet(QStringLiteral("control-smoke-output")))
            return 1;
        QMessageBox::critical(nullptr, QObject::tr("AIMe 启动失败"), aime::desktop::ErrorPresenter::text(
            aime::desktop::ErrorPresenter::describe(QString::fromUtf8(error.what()), QStringLiteral("desktop-startup"))));
        return 1;
    }
}
