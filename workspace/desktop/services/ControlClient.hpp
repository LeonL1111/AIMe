/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once
#include "CoreSupervisor.hpp"
#include <QByteArray>
#include <QObject>
#include <QString>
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
    void disconnectCore();
    void setTimeouts(std::chrono::milliseconds interaction, std::chrono::milliseconds handshake);
    bool isConnected() const;
    QByteArray identityJson() const;
    QByteArray statusJson() const;
signals:
    void identityReady(const QByteArray &identityJson);
    void statusReady(const QByteArray &statusJson);
    void operationFailed(const QString &code);
private:
    enum class Request : unsigned char { Identity, Status, };
    void requireThread() const;
    void startRequest(Request request);
    void readResponse(QTcpSocket *socket);
    void completeResponse(const QByteArray &frame);
    void closeSocket();
    void fail(const QString &code);
    runtime::RuntimeContext context_;
    CoreSupervisor *peer_;
    QTimer *deadline_;
    QTcpSocket *socket_ = nullptr;
    QByteArray response_;
    QByteArray identity_;
    QByteArray status_;
    std::string auth_;
    std::string request_id_;
    quint16 port_ = 0;
    Request request_ = Request::Identity;
    bool active_ = false;
    bool connected_ = false;
    bool status_pending_ = false;
    std::chrono::milliseconds interaction_timeout_ = interactionTimeout;
    std::chrono::milliseconds handshake_timeout_ = handshakeTimeout;
};
}
