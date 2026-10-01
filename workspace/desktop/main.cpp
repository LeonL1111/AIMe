#include "BuildInfo.hpp"
/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include <QApplication>
#include <QLabel>
#include <QMainWindow>
#include <QTimer>

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("AIMe"));
    app.setApplicationVersion(QString::fromLatin1(aime::build::version().data()));
    QMainWindow window;
    window.setWindowTitle(QStringLiteral("AIMe v2.0"));
    auto *label = new QLabel(QStringLiteral("AIMe v2.0"), &window);
    label->setAlignment(Qt::AlignCenter);
    window.setCentralWidget(label);
    window.resize(1100, 760);
    window.show();
    if (app.arguments().contains(QStringLiteral("--smoke-test")))
        QTimer::singleShot(100, &app, &QCoreApplication::quit);
    return app.exec();
}
