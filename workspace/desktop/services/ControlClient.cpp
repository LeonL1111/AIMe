/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "ControlClient.hpp"
#include "CoreInstance.hpp"
#include "JsonSupport.hpp"
#include <QHostAddress>
#include <QNetworkProxy>
#include <QPointer>
#include <QThread>
#include <QUuid>
#include <windows.h>
#include <charconv>
#include <regex>
#include <stdexcept>

namespace aime::desktop {
namespace {
using Json = runtime::detail::Json;
QByteArray bytes(const Json &value) {
    const auto text = value.dump();
    return QByteArray(text.data(), static_cast<qsizetype>(text.size()));
}
std::string_view view(const QByteArray &value) {
    return {value.constData(), static_cast<std::size_t>(value.size())};
}
}
ControlClient::ControlClient(QObject *parent)
    : QObject(parent), peer_(new CoreSupervisor(this)), deadline_(new QTimer(this)) {
    deadline_->setSingleShot(true);
    connect(deadline_, &QTimer::timeout, this, [this] { fail(QStringLiteral("CONTROL_TIMEOUT")); });
    connect(peer_, &CoreSupervisor::processExited, this, [this] { fail(QStringLiteral("CONTROL_CORE_EXITED")); });
    connect(peer_, &CoreSupervisor::operationFailed, this, [this] { fail(QStringLiteral("CONTROL_CORE_PROCESS")); });
}
ControlClient::~ControlClient() {
    deadline_->stop();
    if (socket_) { QObject::disconnect(socket_, nullptr, this, nullptr); socket_->abort(); }
    if (!auth_.empty()) SecureZeroMemory(auth_.data(), auth_.size());
}
void ControlClient::requireThread() const {
    if (QThread::currentThread() != thread()) throw std::runtime_error("CONTROL_CLIENT_THREAD");
}
void ControlClient::setTimeouts(std::chrono::milliseconds interaction, std::chrono::milliseconds handshake) {
    requireThread();
    if (active_ || interaction < std::chrono::milliseconds(1) || interaction > std::chrono::seconds(10)
            || handshake < std::chrono::milliseconds(1) || handshake > std::chrono::seconds(120))
        throw std::runtime_error("CONTROL_TIMEOUT_BUDGET");
    interaction_timeout_ = interaction; handshake_timeout_ = handshake;
}
bool ControlClient::isConnected() const { requireThread(); return connected_; }
QByteArray ControlClient::identityJson() const { requireThread(); return identity_; }
QByteArray ControlClient::statusJson() const { requireThread(); return status_; }
void ControlClient::closeSocket() {
    deadline_->stop();
    const auto socket = socket_;
    socket_ = nullptr; response_.clear();
    if (socket) {
        QObject::disconnect(socket, nullptr, this, nullptr);
        socket->abort(); socket->deleteLater();
    }
}
void ControlClient::disconnectCore() {
    requireThread();
    active_ = false; connected_ = false; status_pending_ = false;
    closeSocket(); peer_->detach();
    if (!auth_.empty()) SecureZeroMemory(auth_.data(), auth_.size());
    auth_.clear(); request_id_.clear(); identity_.clear(); status_.clear(); port_ = 0;
}
void ControlClient::fail(const QString &code) {
    if (!active_) return;
    disconnectCore();
    emit operationFailed(code);
}
bool ControlClient::attach(const runtime::RuntimeContext &context) {
    requireThread();
    if (active_) { emit operationFailed(QStringLiteral("CONTROL_ALREADY_ACTIVE")); return false; }
    active_ = true; context_ = context;
    try {
        const auto identity = runtime::detail::objectFromFile(context_.state_root / "instance.json");
        runtime::verifyCoreIdentityJson(identity.dump(), context_);
        if (runtime::sha256File(context_.core_exe) != context_.components.at("core").artifact_sha256)
            throw std::runtime_error("CONTROL_CORE_ARTIFACT");
        auto credentials = runtime::detail::objectFromFile(context_.credentials_file);
        runtime::detail::keysExactly(credentials, {"schema", "instance_id", "namespace_id", "auth_token"});
        if (credentials.at("schema") != "aime.v2.credentials.v1"
                || credentials.at("instance_id") != context_.instance_id
                || credentials.at("namespace_id") != context_.namespace_id
                || !credentials.at("auth_token").is_string()) throw std::runtime_error("CONTROL_CREDENTIALS");
        auto &token = credentials.at("auth_token").get_ref<std::string &>();
        if (!std::regex_match(token, std::regex("[A-Za-z0-9_-]{43}"))) throw std::runtime_error("CONTROL_CREDENTIALS");
        auth_ = token; SecureZeroMemory(token.data(), token.size());
        const auto creation = identity.at("process_creation_filetime").get<std::string>();
        std::uint64_t filetime = 0;
        const auto parsed = std::from_chars(creation.data(), creation.data() + creation.size(), filetime);
        if (parsed.ec != std::errc{} || parsed.ptr != creation.data() + creation.size() || !filetime)
            throw std::runtime_error("CONTROL_CORE_PROCESS");
        const ChildProcessIdentity process = {identity.at("core_pid").get<std::uint32_t>(), filetime, context_.core_exe};
        port_ = identity.at("control_port").get<quint16>();
        if (!peer_->attach(process)) return false;
        startRequest(Request::Identity);
        return true;
    } catch (const std::exception &) {
        // Never surface parser diagnostics containing credential or untrusted JSON bytes.
        fail(QStringLiteral("CONTROL_ATTACH_IDENTITY")); return false;
    }
}
void ControlClient::startRequest(Request request) {
    request_ = request;
    request_id_ = QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
    Json packet = {{"protocol_schema", runtime::controlProtocolSchema}, {"instance_id", context_.instance_id},
                {"request_id", request_id_}, {"auth_token", auth_},
                {"command", request == Request::Identity ? "get_identity" : "get_status"}};
    auto body = bytes(packet); body.append('\n');
    auto &packetToken = packet.at("auth_token").get_ref<std::string &>();
    SecureZeroMemory(packetToken.data(), packetToken.size());
    if (body.size() > maximumRequestBytes) { fail(QStringLiteral("CONTROL_REQUEST_SIZE")); return; }
    auto socket = new QTcpSocket(this);
    socket_ = socket; response_.clear();
    socket->setProxy(QNetworkProxy::NoProxy);
    socket->setReadBufferSize(maximumResponseBytes + 1);
    connect(socket, &QTcpSocket::connected, this, [this, socket, body = std::move(body)]() mutable {
        if (socket_ != socket) return;
        const auto length = body.size();
        const auto written = socket->write(body);
        SecureZeroMemory(body.data(), static_cast<SIZE_T>(body.size()));
        if (written != length) fail(QStringLiteral("CONTROL_SOCKET_WRITE"));
    });
    connect(socket, &QTcpSocket::readyRead, this, [this, socket] { if (socket_ == socket) readResponse(socket); });
    connect(socket, &QTcpSocket::disconnected, this, [this, socket] {
        if (socket_ != socket) return;
        if (socket->bytesAvailable()) readResponse(socket);
        if (socket_ == socket) fail(QStringLiteral("CONTROL_RESPONSE_TRUNCATED"));
    });
    connect(socket, &QTcpSocket::errorOccurred, this, [this, socket](QAbstractSocket::SocketError error) {
        if (socket_ != socket) return;
        if (error == QAbstractSocket::RemoteHostClosedError) {
            if (socket->bytesAvailable()) readResponse(socket);
            return;
        }
        fail(QStringLiteral("CONTROL_SOCKET_ERROR"));
    });
    deadline_->start(request == Request::Identity ? handshake_timeout_ : interaction_timeout_);
    socket->connectToHost(QHostAddress::LocalHost, port_);
}
void ControlClient::readResponse(QTcpSocket *socket) {
    const auto remaining = maximumResponseBytes - response_.size();
    const auto chunk = socket->read(remaining + 1);
    response_.append(chunk);
    if (response_.size() > maximumResponseBytes) { fail(QStringLiteral("CONTROL_RESPONSE_SIZE")); return; }
    const auto newline = response_.indexOf('\n');
    if (newline < 0) return;
    if (newline != response_.size() - 1 || socket->bytesAvailable()) {
        fail(QStringLiteral("CONTROL_RESPONSE_FRAMING")); return;
    }
    const auto frame = response_.first(newline);
    completeResponse(frame);
}
void ControlClient::completeResponse(const QByteArray &frame) {
    try {
        if (frame.contains(QByteArray(auth_.data(), static_cast<qsizetype>(auth_.size()))))
            throw std::runtime_error("CONTROL_RESPONSE_SECRET");
        const auto reply = runtime::detail::objectFromJson(view(frame), "CONTROL");
        const auto canonicalReply = reply.dump();
        if (canonicalReply.find(auth_) != std::string::npos || canonicalReply.find("\"auth_token\":") != std::string::npos)
            throw std::runtime_error("CONTROL_RESPONSE_SECRET");
        if (reply.contains("auth_token") || reply.at("protocol_schema").get<std::string>() != runtime::controlProtocolSchema
                || reply.at("instance_id").get<std::string>() != context_.instance_id
                || reply.at("request_id").get<std::string>() != request_id_
                || !reply.at("ok").is_boolean() || !reply.at("ok").get<bool>())
            throw std::runtime_error("CONTROL_RESPONSE_ROUTE");
        const auto kind = request_;
        if (kind == Request::Identity) {
            const auto &identity = reply.at("identity");
            runtime::verifyCoreIdentityJson(identity.dump(), context_);
            if (identity.at("control_port") != port_) throw std::runtime_error("CONTROL_CORE_ENDPOINT");
            identity_ = bytes(identity);
        } else {
            if (!reply.at("paused").is_boolean() || !reply.at("running").is_boolean()
                    || !reply.at("aim_anchor_revision").is_number_unsigned())
                throw std::runtime_error("CONTROL_STATUS_FIELDS");
            status_ = bytes(reply);
        }
        closeSocket();
        QPointer<ControlClient> guard(this);
        if (kind == Request::Identity) {
            connected_ = true;
            const auto identity = identity_;
            emit identityReady(identity);
            if (guard && active_ && connected_ && !socket_) startRequest(Request::Status);
        } else {
            const bool pending = status_pending_;
            status_pending_ = false;
            const auto status = status_;
            emit statusReady(status);
            if (guard && active_ && connected_ && pending && !socket_) startRequest(Request::Status);
        }
    } catch (const std::exception &) { fail(QStringLiteral("CONTROL_RESPONSE_INVALID")); }
}
bool ControlClient::refreshStatus() {
    requireThread();
    if (!active_ || !connected_) return false;
    if (socket_) { status_pending_ = true; return true; }
    startRequest(Request::Status);
    return true;
}
}
