/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once
#include <QString>
class QWidget;
class QPushButton;
namespace aime::desktop { class ParameterEditModel; }
namespace aime::desktop {
QPushButton *unavailableAction(const QString &text, QWidget *parent);
QWidget *createRunPage(QWidget *parent);
QWidget *createPreviewPage(QWidget *parent);
QWidget *createTrackingPage(QWidget *parent, ParameterEditModel *model);
QWidget *createBenchmarkPage(QWidget *parent);
QWidget *createOtherFeaturesPage(QWidget *parent);
QWidget *createHotkeysPage(QWidget *parent);
QWidget *createDiagnosticsPage(QWidget *parent);
}
