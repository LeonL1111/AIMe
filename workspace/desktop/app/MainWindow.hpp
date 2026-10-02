/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once
#include <QMainWindow>
#include <QPointer>
#include "../models/RuntimeStateModel.hpp"
#include <array>
#include <optional>
class QGridLayout;
class QLabel;
class QResizeEvent;
class QCloseEvent;
class QShowEvent;
class QTimer;
class QFileSystemWatcher;
namespace aime::desktop {
class AppController;
class ControlClient;
class MainWindow final : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget *parent = nullptr);
    void setDataLocation(const QString &path);
    void bindRuntime(ControlClient &client, const runtime::RuntimeContext &context, bool automaticPolling = true, const QString &contextFile = {}, const runtime::LoadOptions &options = {});
    RuntimeStateModel *runtimeState() noexcept;
    const RuntimeStateModel *runtimeState() const noexcept;
    std::chrono::milliseconds pollingInterval() const;
protected:
    void closeEvent(QCloseEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void changeEvent(QEvent *event) override;
private:
    void connectActions();
    void renderControls();
    void updateSummary();
    void renderRuntime();
    void updatePollingBudget();
    void pollRuntime();
    RuntimeStateModel *state_;
    QPointer<ControlClient> client_;
    AppController *controller_ = nullptr;
    std::optional<runtime::RuntimeContext> context_ = std::nullopt;
    bool closing_ = false;
    bool close_confirmed_ = false;
    QTimer *poll_timer_;
    QTimer *freshness_timer_;
    QFileSystemWatcher *instance_watcher_;
    bool attaching_ = false;
    bool automatic_polling_ = false;
    QWidget *cards_ = nullptr;
    QGridLayout *cardLayout_ = nullptr;
    QLabel *compactSummary_ = nullptr;
    QLabel *dataLocation_ = nullptr;
    QLabel *instanceLocation_ = nullptr;
    std::array<QWidget *, 4> statusCards_{};
    int columns_ = 0;
    bool initialPlacement_ = true;
};
}
