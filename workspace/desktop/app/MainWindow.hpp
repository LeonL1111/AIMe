/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once
#include <QMainWindow>
#include <array>
class QGridLayout;
class QLabel;
class QResizeEvent;
class QShowEvent;
namespace aime::desktop {
class MainWindow final : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget *parent = nullptr);
    void setDataLocation(const QString &path);
protected:
    void resizeEvent(QResizeEvent *event) override;
    void showEvent(QShowEvent *event) override;
private:
    void updateSummary();
    QWidget *cards_ = nullptr;
    QGridLayout *cardLayout_ = nullptr;
    QLabel *compactSummary_ = nullptr;
    QLabel *dataLocation_ = nullptr;
    std::array<QWidget *, 4> statusCards_{};
    int columns_ = 0;
    bool initialPlacement_ = true;
};
}
