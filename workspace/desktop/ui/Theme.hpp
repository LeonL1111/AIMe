/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once
class QApplication;
namespace aime::desktop {
void applyTheme(QApplication &app, bool systemTheme);
bool systemHighContrast();
}
