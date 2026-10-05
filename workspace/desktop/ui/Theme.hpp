/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once
#include <QString>
class QApplication;
class QWidget;
class QLabel;
namespace aime::desktop {
void applyTheme(QApplication &app, bool systemTheme);
bool systemHighContrast();
void applyTypography(QWidget &root);
void setStatusText(QLabel *label, const QString &text);
void statusProperties(QLabel *label, const QString &severity, bool pending = false, bool dirty = false);
}
