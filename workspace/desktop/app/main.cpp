/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "MainWindow.hpp"
#include "../ui/Theme.hpp"
#include "BuildInfo.hpp"
#include <QApplication>
#include <QMessageBox>
#include <QTimer>
#include <exception>

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("AIMe"));
    app.setApplicationVersion(QString::fromLatin1(aime::build::version().data()));
    try {
        aime::desktop::applyTheme(app, aime::desktop::systemHighContrast());
        aime::desktop::MainWindow window;
        window.show();
        if (app.arguments().contains(QStringLiteral("--smoke-test")))
            QTimer::singleShot(100, &window, &QWidget::close);
        return app.exec();
    } catch (const std::exception &error) {
        QMessageBox::critical(nullptr, QObject::tr("AIMe 启动失败"), QString::fromUtf8(error.what()));
        return 1;
    }
}
