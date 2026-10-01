/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "Theme.hpp"
#include <QApplication>
#include <QFile>
#include <QFont>
#include <QPalette>
#include <QStyleFactory>
#include <QDebug>
#include <algorithm>
#include <stdexcept>
#include <windows.h>

namespace aime::desktop {
bool systemHighContrast() {
    HIGHCONTRASTW contrast = {sizeof(HIGHCONTRASTW)};
    if (!SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0)) {
        qWarning() << "Cannot read Windows high-contrast preference:" << GetLastError();
        return true;
    }
    return (contrast.dwFlags & HCF_HIGHCONTRASTON) != 0;
}

void applyTheme(QApplication &app, bool systemTheme) {
    if (systemTheme)
        return;
    auto *style = QStyleFactory::create(QStringLiteral("Fusion"));
    if (!style)
        throw std::runtime_error("Qt Fusion style is unavailable");
    app.setStyle(style);
    QPalette palette;
    palette.setColor(QPalette::Window, QColor("#101214"));
    palette.setColor(QPalette::WindowText, QColor("#F2F4F7"));
    palette.setColor(QPalette::Base, QColor("#20242A"));
    palette.setColor(QPalette::AlternateBase, QColor("#181B1F"));
    palette.setColor(QPalette::Text, QColor("#F2F4F7"));
    palette.setColor(QPalette::Button, QColor("#20242A"));
    palette.setColor(QPalette::ButtonText, QColor("#F2F4F7"));
    palette.setColor(QPalette::Highlight, QColor("#91B5FF"));
    palette.setColor(QPalette::HighlightedText, QColor("#101214"));
    palette.setColor(QPalette::ToolTipBase, QColor("#20242A"));
    palette.setColor(QPalette::ToolTipText, QColor("#F2F4F7"));
    palette.setColor(QPalette::PlaceholderText, QColor("#ABB3BF"));
    palette.setColor(QPalette::Link, QColor("#91B5FF"));
    palette.setColor(QPalette::Disabled, QPalette::Text, QColor("#7A8492"));
    palette.setColor(QPalette::Disabled, QPalette::ButtonText, QColor("#7A8492"));
    app.setPalette(palette);
    QFont font = app.font();
    font.setFamilies({QStringLiteral("Segoe UI Variable"), QStringLiteral("Segoe UI"),
                      QStringLiteral("Microsoft YaHei UI")});
    font.setPointSizeF((std::max)(12.0, font.pointSizeF() * 12.0 / 9.0));
    app.setFont(font);
    QFile sheet(QStringLiteral(":/aime/resources/theme.qss"));
    if (!sheet.open(QIODevice::ReadOnly))
        throw std::runtime_error("Desktop theme resource is unavailable");
    app.setStyleSheet(QString::fromUtf8(sheet.readAll()));
}
}
