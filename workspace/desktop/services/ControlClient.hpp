/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once
#include "CoreSupervisor.hpp"
#include <QByteArray>
#include <QList>
#include <QObject>
#include <QString>
#include <QVariant>
#include <QTcpSocket>
#include <QTimer>
#include <chrono>

namespace aime::desktop {
class ControlClient final : public QObject {
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(ControlClient)
public:
    static constexpr auto interactionTimeout = std::chrono::milliseconds(350);
    static constexpr auto handshakeTimeout = std::chrono::milliseconds(2000);
    static constexpr qsizetype maximumRequestBytes = 64 * 1024;
    static constexpr qsizetype maximumResponseBytes = 1024 * 1024;
    explicit ControlClient(QObject *parent = nullptr);
    ~ControlClient() override;
    bool attach(const runtime::RuntimeContext &context);
    bool refreshStatus();
    bool refreshParameters();
    bool refreshBenchmarkCapabilities();
    bool supportsInputBackend() const;
    bool supportsKeyTracking() const;
    bool supportsKeyTrackingToggle() const;
    bool supportsHotkeyVoice() const;
    bool configureKeyTracking(bool enabled, const QString &trigger, const QByteArray &hotkeys = {});
    bool setInputBackend(const QString &backend, std::uint64_t baseRevision, const QString &operationId, bool confirmed);
    bool queryInputBackendOperation(const QString &operationId);
    bool verifyCurrentInput(std::uint64_t baseRevision, const QString &operationId, std::uint64_t window, std::uint32_t processId);
    bool cancelInputVerification(const QString &operationId);
    static void validateInputBackend(const QByteArray &snapshot);
    bool applyParameters(std::uint64_t baseRevision, const QByteArray &parametersJson);
    bool sendCommand(const QString &command, const QVariant &value = {});
    void disconnectCore();
    void setTimeouts(std::chrono::milliseconds interaction, std::chrono::milliseconds handshake);
    bool isConnected() const;
    bool isAttaching() const;
    bool canWrite() const;
    void setBenchmarkProtected(bool active);
    bool benchmarkProtected() const;
    QByteArray identityJson() const;
    QByteArray statusJson() const;
    QByteArray parametersJson() const;
    std::chrono::steady_clock::time_point parametersRequestedAt() const;
    qint64 requestElapsedMs() const;
signals:
    void requestFailed(const QString &code, const QString &requestId, const QString &operationId);
    void identityReady(const QByteArray &identityJson);
    void statusReady(const QByteArray &statusJson);
    void parametersReady(const QByteArray &parametersJson);
    void benchmarkCapabilitiesReady(const QByteArray &response);
    void inputBackendReady(const QByteArray &snapshot);
    void operationFailed(const QString &code);
    void commandPending(const QString &command);
    void commandAck(const QString &command, const QByteArray &response, bool accepted);
    void commandUncertain(const QString &command);
    void commandCancelled(const QString &command, const QString &code);
private:
    enum class Request : unsigned char { Identity, Status, Parameters, Command, };
    struct PendingCommand { QString command; QVariant value; };
    void requireThread() const;
    void startRequest(Request request);
    void readResponse(QTcpSocket *socket);
    void completeResponse(const QByteArray &frame);
    void closeSocket();
    void fail(const QString &code);
    void pump();
    bool enqueueCommand(const QString &command, const QVariant &value);
    bool supportsFeature(const char *feature) const;
    void cancelQueued(const QString &code);
    runtime::RuntimeContext context_;
    CoreSupervisor *peer_;
    QTimer *deadline_;
    QTcpSocket *socket_ = nullptr;
    QByteArray response_;
    QByteArray identity_;
    QByteArray status_;
    QByteArray parameters_;
    QString command_;
    QVariant command_value_;
    QList<PendingCommand> command_queue_;
    std::string auth_;
    std::string request_id_;
    quint16 port_ = 0;
    Request request_ = Request::Identity;
    bool active_ = false;
    bool connected_ = false;
    bool status_pending_ = false;
    bool parameters_pending_ = false;
    bool reconciling_ = false;
    bool benchmark_protected_ = false;
    std::chrono::milliseconds interaction_timeout_ = interactionTimeout;
    std::chrono::milliseconds handshake_timeout_ = handshakeTimeout;
    std::chrono::steady_clock::time_point parameters_requested_at_ = {};
    std::chrono::steady_clock::time_point request_started_at_ = {};
    std::chrono::steady_clock::time_point parameters_snapshot_requested_at_ = {};
};
}
