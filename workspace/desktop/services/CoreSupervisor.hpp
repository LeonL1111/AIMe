/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once
#include "WindowsChildProcess.hpp"
#include <QObject>
#include <QTimer>
#include <QWinEventNotifier>

namespace aime::desktop {
class CoreSupervisor final : public QObject {
    Q_OBJECT
public:
    explicit CoreSupervisor(QObject *parent = nullptr);
    ~CoreSupervisor() override;
    bool start(const ChildProcessLaunch &options);
    bool attach(const ChildProcessIdentity &identity);
    bool cancelOwned(std::uint32_t exitCode = 1);
    bool terminateOwnedAfter(int milliseconds, std::uint32_t exitCode = 1);
    void disarmDeadline();
    void detach();
    bool hasProcess() const noexcept;
    bool isOwned() const noexcept;
    std::optional<ChildProcessIdentity> identity() const;
signals:
    void processStarted(quint32 pid, const QString &creationFiletime);
    void processExited(quint32 exitCode);
    void operationFailed(const QString &code);
private:
    void requireThread() const;
    void watch(WindowsChildProcess process);
    void disableNotifier();
    std::optional<WindowsChildProcess> process_ = std::nullopt;
    QWinEventNotifier *notifier_ = nullptr;
    QTimer *deadline_;
    std::uint32_t deadline_exit_code_ = 1;
};
}
