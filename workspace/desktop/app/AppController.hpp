/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once
#include "../services/ControlClient.hpp"
#include "../services/CoreSupervisor.hpp"
#include <map>
#include <QObject>
#include <QPointer>
#include <QTimer>
#include <optional>

namespace aime::desktop {
class AppController final : public QObject {
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(AppController)
public:
    explicit AppController(QObject *parent = nullptr);
    void bind(ControlClient &client, const runtime::RuntimeContext &context,
              const QString &contextFile, const runtime::LoadOptions &options = {});
    bool start();
    bool pause();
    bool resume();
    bool stop();
    bool detachCoreForBackground();
    bool setTarget(const QString &target);
    bool setGameSensitivity(double value);
    bool setTrackingStrength(double value);
    bool setPreview(const QString &command, bool enabled);
    bool refresh();
    bool restart();
    bool ownsCore() const noexcept;
    bool isBusy() const noexcept;
    bool canStart() const noexcept;
    bool hasPending(const QString &command) const;
    bool hasPending() const;
    bool restoreDefaults();
    bool setInputBackend(const QString &backend, bool confirmed = false);
    bool verifyCurrentInput(std::uint64_t window, std::uint32_t processId);
    bool cancelInputVerification();
    bool inputOperationActive() const;
    QByteArray inputBackendJson() const;
    QString inputOperationId() const;
    void requireStartupConfiguration(bool required);
    void setConfigurationReady(bool ready);
    const runtime::RuntimeContext &context() const;
    QString operationText() const;
signals:
    void errorOccurred(const QString &code, const QString &stage);
    void changed();
    void instanceChanged();
    void stopped(quint32 exitCode, bool forced);
    void ownedReady();
    void actionUnavailable(const QString &action);
    void inputBackendChanged(const QByteArray &snapshot);
    void inputOperationFinished(const QString &operationId);
private:
    bool command(const QString &name, const QVariant &value = {});
    void readStartup();
    void observePeer(const QByteArray &identity);
    void acceptStatus(const QByteArray &status);
    void acceptInputBackend(const QByteArray &snapshot);
    void settle(const QString &command, const QString &result);
    void failure(const QString &code, const QString &stage = {});
    QPointer<ControlClient> client_;
    std::optional<runtime::RuntimeContext> context_ = std::nullopt;
    runtime::LoadOptions options_;
    QString context_file_;
    CoreSupervisor *supervisor_;
    QTimer *startup_timer_;
    QTimer *startup_deadline_;
    QTimer *stop_deadline_;
    QTimer *input_timer_;
    QByteArray input_backend_;
    QString input_operation_id_, input_operation_kind_;
    bool input_cancel_pending_ = false;
    std::map<QString, int> pending_;
    QString operation_text_;
    QString target_ = QStringLiteral("ct_head");
    double sensitivity_ = 1.0;
    double strength_ = 1.0;
    bool core_ready_ = false;
    bool starting_ = false;
    bool stopping_ = false;
    bool attaching_ = false;
    bool restart_pending_ = false;
    bool uncertain_ = false;
    bool forced_ = false;
    bool configuration_required_ = false;
    bool configuration_ready_ = true;
};
}
