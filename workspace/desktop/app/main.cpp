/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "MainWindow.hpp"
#include "../ui/Theme.hpp"
#include "../services/PathService.hpp"
#include "BuildInfo.hpp"
#include <QApplication>
#include <QCommandLineParser>
#include <QMessageBox>
#include <QTimer>
#include <exception>
#include <stdexcept>

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("AIMe"));
    app.setApplicationVersion(QString::fromLatin1(aime::build::version().data()));
    QCommandLineParser arguments;
    arguments.addHelpOption();
    arguments.addOption({QStringLiteral("context"), QObject::tr("显式 v2 运行上下文"), QStringLiteral("file")});
    arguments.addOption({QStringLiteral("workspace"), QObject::tr("开发或测试工作根"), QStringLiteral("directory")});
    arguments.addOption({QStringLiteral("smoke-test"), QObject::tr("自动退出的启动检查")});
    arguments.process(app);
    try {
        if (!arguments.isSet(QStringLiteral("context")))
            throw std::runtime_error("CTX_CONTEXT_REQUIRED");
        aime::desktop::applyTheme(app, aime::desktop::systemHighContrast());
        aime::desktop::MainWindow window;
        if (arguments.isSet(QStringLiteral("context"))) {
            aime::runtime::LoadOptions options;
            options.consumer_file = aime::runtime::currentExecutable();
            if (arguments.isSet(QStringLiteral("workspace")))
                options.developer_root = std::filesystem::path(arguments.value(QStringLiteral("workspace")).toStdWString());
            const auto paths = aime::desktop::PathService::load(arguments.value(QStringLiteral("context")), options);
            window.setDataLocation(paths.dataRoot());
        }
        window.show();
        if (arguments.isSet(QStringLiteral("smoke-test")))
            QTimer::singleShot(100, &window, &QWidget::close);
        return app.exec();
    } catch (const std::exception &error) {
        if (arguments.isSet(QStringLiteral("smoke-test")))
            return 1;
        QMessageBox::critical(nullptr, QObject::tr("AIMe 启动失败"), QString::fromUtf8(error.what()));
        return 1;
    }
}
