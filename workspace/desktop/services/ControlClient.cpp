/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "ControlClient.hpp"
#include "ErrorCode.hpp"
#include "CoreInstance.hpp"
#include "JsonSupport.hpp"
#include "ProfileCodec.hpp"
#include "PreviewOptions.hpp"
#include <QHostAddress>
#include <QNetworkProxy>
#include <QPointer>
#include <QThread>
#include <QUuid>
#include <windows.h>
#include <charconv>
#include <cmath>
#include <regex>
#include <limits>
#include <utility>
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
Json variantValue(const QVariant &value) {
    if (value.metaType().id() == QMetaType::QString) return value.toString().toStdString();
    if (value.metaType().id() == QMetaType::Bool) return value.toBool();
    return value.toDouble();
}
bool allowedCommand(const QString &command) {
    return command == QStringLiteral("get_benchmark_capabilities")
        || previewOption(command.toStdString()) || command == QStringLiteral("pause") || command == QStringLiteral("resume")
        || command == QStringLiteral("shutdown") || command == QStringLiteral("set_target")
        || command == QStringLiteral("set_game_sensitivity")
        || command == QStringLiteral("set_tracking_strength")
        || command == QStringLiteral("set_hotkey_pause") || command == QStringLiteral("set_hotkey_resume")
        || command == QStringLiteral("set_hotkey_ct_head") || command == QStringLiteral("set_hotkey_t_head")
        || command == QStringLiteral("set_hotkey_head_body_adaptive");
}
bool urgentCommand(const QString &command) {
    return command == QStringLiteral("pause") || command == QStringLiteral("shutdown");
}
}
ControlClient::ControlClient(QObject *parent)
    : QObject(parent), peer_(new CoreSupervisor(this)), deadline_(new QTimer(this)) {
    deadline_->setSingleShot(true);
    connect(deadline_, &QTimer::timeout, this, [this] {
        if (request_ == Request::Command && active_ && connected_) {
            const auto command = command_;
            const bool parameters = command == QStringLiteral("apply_tracking_parameters");
            reconciling_ = true;
            closeSocket(); command_.clear(); command_value_.clear();
            QPointer<ControlClient> guard(this);
            cancelQueued(QStringLiteral("CONTROL_RECONCILING"));
            if (!guard) return;
            emit commandUncertain(command);
            if (guard && active_ && connected_ && !socket_)
                startRequest(parameters ? Request::Parameters : Request::Status);
            return;
        }
        fail(QStringLiteral("CONTROL_TIMEOUT"));
    });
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
bool ControlClient::isAttaching() const { requireThread(); return active_ && status_.isEmpty(); }
bool ControlClient::canWrite() const { requireThread(); return connected_ && !status_.isEmpty() && !reconciling_; }
bool ControlClient::benchmarkProtected() const { requireThread(); return benchmark_protected_; }
void ControlClient::setBenchmarkProtected(bool active) {
    requireThread(); benchmark_protected_ = active;
    if (active) cancelQueued(QStringLiteral("CONTROL_BENCHMARK_PROTECTED"));
}
QByteArray ControlClient::identityJson() const { requireThread(); return identity_; }
QByteArray ControlClient::statusJson() const { requireThread(); return status_; }
QByteArray ControlClient::parametersJson() const { requireThread(); return parameters_; }
std::chrono::steady_clock::time_point ControlClient::parametersRequestedAt() const {
    requireThread(); return parameters_snapshot_requested_at_;
}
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
    active_ = false; connected_ = false; status_pending_ = false; parameters_pending_ = false;
    closeSocket(); peer_->detach();
    if (!auth_.empty()) SecureZeroMemory(auth_.data(), auth_.size());
    auth_.clear(); request_id_.clear(); identity_.clear(); status_.clear(); parameters_.clear(); port_ = 0;
    parameters_requested_at_ = {};
    parameters_snapshot_requested_at_ = {};
    command_.clear(); command_value_.clear(); reconciling_ = false;
    cancelQueued(QStringLiteral("CONTROL_DISCONNECTED"));
}
void ControlClient::cancelQueued(const QString &code) {
    const auto cancelled = std::exchange(command_queue_, {});
    QPointer<ControlClient> guard(this);
    for (const auto &entry : cancelled) {
        emit commandCancelled(entry.command, code);
        if (!guard) return;
    }
}
void ControlClient::fail(const QString &code) {
    if (!active_) return;
    const auto uncertain = request_ == Request::Command ? command_ : QString{};
    const auto requestId = QString::fromStdString(request_id_);
    QPointer<ControlClient> guard(this);
    disconnectCore();
    if (!guard) return;
    if (!uncertain.isEmpty()) emit commandUncertain(uncertain);
    if (guard) emit requestFailed(code, requestId, uncertain);
    if (guard) emit operationFailed(code);
}
bool ControlClient::sendCommand(const QString &command, const QVariant &value) {
    requireThread();
    if (!active_ || !canWrite() || !allowedCommand(command)) return false;
    if (command == QStringLiteral("set_target")) {
        if (value.metaType().id() != QMetaType::QString
                || !QStringList({QStringLiteral("ct"), QStringLiteral("ct_head"),
                                 QStringLiteral("t"), QStringLiteral("t_head")}).contains(value.toString())) return false;
    } else if (command.startsWith(QStringLiteral("set_hotkey_"))) {
        if (value.metaType().id() != QMetaType::QString || value.toString().isEmpty()
                || value.toString().toUtf8().size() > 64 || value.toString().contains(QChar{0})) return false;
    } else if (previewOption(command.toStdString())) {
        if (value.metaType().id() != QMetaType::Bool) return false;
    } else if (command.startsWith(QStringLiteral("set_"))) {
        const auto type = value.metaType().id();
        if (type != QMetaType::Double && type != QMetaType::Float && type != QMetaType::Int
                && type != QMetaType::UInt && type != QMetaType::LongLong && type != QMetaType::ULongLong) return false;
        const double number = value.toDouble();
        if (!std::isfinite(number) || number > static_cast<double>((std::numeric_limits<float>::max)())) return false;
        if (command == QStringLiteral("set_game_sensitivity") && number < 0.001) return false;
        if (command == QStringLiteral("set_tracking_strength") && (number < 0.5 || number > 1.5)) return false;
    } else if (value.isValid()) return false;
    return enqueueCommand(command, value);
}
bool ControlClient::applyParameters(std::uint64_t baseRevision, const QByteArray &parametersJson) {
    requireThread();
    if (!baseRevision || !active_ || !canWrite() || parametersJson.size() > maximumRequestBytes - 1024) return false;
    try {
        const aimer::TrackingConfig config;
        (void)aimer::ProfileCodec::decodeParameters(view(parametersJson), config);
        const auto parameters = runtime::detail::objectFromJson(view(parametersJson));
        const auto payload = bytes(Json{{"base_revision", baseRevision}, {"parameters", parameters}, {"source", "qt-profile"}});
        return enqueueCommand(QStringLiteral("apply_tracking_parameters"), payload);
    } catch (const std::invalid_argument &) { return false; }
    catch (const std::runtime_error &) { return false; }
}
bool ControlClient::enqueueCommand(const QString &command, const QVariant &value) {
    if (benchmark_protected_ && command != QStringLiteral("get_benchmark_capabilities")
            && !previewOption(command.toStdString())) return false;
    // Reserve two queue slots for pause/shutdown; total waiting requests never exceeds 64.
    if (command_queue_.size() >= (urgentCommand(command) ? 64 : 62)) return false;
    const PendingCommand pending = {command, value};
    if (urgentCommand(command)) {
        auto position = command_queue_.begin();
        while (position != command_queue_.end() && urgentCommand(position->command)) ++position;
        command_queue_.insert(position, pending);
    } else command_queue_.append(pending);
    QPointer<ControlClient> guard(this);
    emit commandPending(command);
    if (guard) pump();
    return true;
}
void ControlClient::pump() {
    if (socket_ || !active_ || !connected_) return;
    if (reconciling_ || command_queue_.isEmpty()) {
        if (status_pending_ || reconciling_) {
            status_pending_ = false;
            startRequest(Request::Status);
        } else if (parameters_pending_) {
            parameters_pending_ = false;
            startRequest(Request::Parameters);
        }
        return;
    }
    const auto pending = command_queue_.takeFirst();
    command_ = pending.command; command_value_ = pending.value;
    startRequest(Request::Command);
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
                {"request_id", request_id_}, {"auth_token", auth_}};
    if (request == Request::Identity) packet["command"] = "get_identity";
    else if (request == Request::Status) packet["command"] = "get_status";
    else if (request == Request::Parameters) packet["command"] = "get_tracking_parameters";
    else {
        packet["command"] = command_.toStdString();
        if (command_ == QStringLiteral("apply_tracking_parameters")) {
            const auto payload = runtime::detail::objectFromJson(view(command_value_.toByteArray()));
            for (const auto *key : {"base_revision", "parameters", "source"}) packet[key] = payload.at(key);
        } else if (command_value_.isValid()) packet["value"] = variantValue(command_value_);
    }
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
    deadline_->start(request == Request::Identity || request == Request::Parameters
        || command_ == QStringLiteral("apply_tracking_parameters") ? handshake_timeout_ : interaction_timeout_);
    if (request == Request::Parameters) parameters_requested_at_ = std::chrono::steady_clock::now();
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
                || !reply.at("ok").is_boolean())
            throw std::runtime_error("CONTROL_RESPONSE_ROUTE");
        const auto kind = request_;
        const bool accepted = reply.at("ok").get<bool>();
        if (kind == Request::Command && !accepted) {
            const auto upstream = reply.value("error_code", std::string{});
            const auto code = upstream == "already_locked" || upstream == "locked"
                ? std::string("CONTROL_BENCHMARK_PROTECTED")
                : upstream == "revision_conflict" ? std::string("PROFILE_REVISION_CHANGED")
                : runtime::stableErrorCode(upstream, "CONTROL_COMMAND_REJECTED");
            QPointer<ControlClient> guard(this);
            emit requestFailed(QString::fromStdString(code), QString::fromStdString(request_id_), command_);
            if (!guard) return;
        }
        if (kind == Request::Identity && !accepted) throw std::runtime_error("CONTROL_RESPONSE_ROUTE");
        if (kind == Request::Identity) {
            const auto &identity = reply.at("identity");
            runtime::verifyCoreIdentityJson(identity.dump(), context_);
            if (identity.at("control_port") != port_) throw std::runtime_error("CONTROL_CORE_ENDPOINT");
            identity_ = bytes(identity);
        } else if (kind == Request::Command && command_ == QStringLiteral("get_benchmark_capabilities")) {
            if (!accepted || reply.value("schema", std::string{}) != "aime.v2.benchmark-collection.v1"
                    || !reply.contains("fields") || !reply["fields"].is_object())
                throw std::runtime_error("CONTROL_BENCHMARK_CAPABILITIES");
            closeSocket(); command_.clear(); command_value_.clear();
            QPointer<ControlClient> guard(this);
            emit commandAck(QStringLiteral("get_benchmark_capabilities"), frame, true);
            if (!guard) return;
            emit benchmarkCapabilitiesReady(frame);
            if (guard) pump();
            return;
        } else if (kind == Request::Parameters
                || (kind == Request::Command && command_ == QStringLiteral("apply_tracking_parameters"))) {
            if ((kind == Request::Parameters && (!accepted || !reply.at("parameters").is_object()))
                    || !reply.at("revision").is_number_unsigned() || reply.at("revision").get<std::uint64_t>() == 0
                    || !reply.at("manifest_sha256").is_string()
                    || !reply.at("profile_sha256").is_string() || !reply.at("locked").is_boolean())
                throw std::runtime_error("CONTROL_PARAMETER_FIELDS");
            closeSocket();
            if (kind == Request::Command) {
                const auto command = command_;
                command_.clear(); command_value_.clear();
                parameters_pending_ = true;
                QPointer<ControlClient> guard(this);
                emit commandAck(command, frame, accepted);
                if (guard) pump();
                return;
            }
            parameters_ = bytes(reply);
            parameters_snapshot_requested_at_ = parameters_requested_at_;
            reconciling_ = false;
            QPointer<ControlClient> guard(this);
            const auto snapshot = parameters_;
            emit parametersReady(snapshot);
            if (guard) pump();
            return;
        } else {
            if ((kind == Request::Status && !accepted) || !reply.at("paused").is_boolean()
                    || !reply.at("running").is_boolean() || !reply.at("aim_anchor_revision").is_number_unsigned())
                throw std::runtime_error("CONTROL_STATUS_FIELDS");
            status_ = bytes(reply);
            if (kind == Request::Command) {
                const auto command = command_;
                const auto response = status_;
                closeSocket(); command_.clear(); command_value_.clear();
                QPointer<ControlClient> guard(this);
                emit commandAck(command, response, accepted);
                if (!guard || !active_) return;
                // Business rejection is an acknowledged result and still contains authoritative state.
                if (accepted) emit statusReady(response);
                if (guard) pump();
                return;
            }
        }
        closeSocket();
        QPointer<ControlClient> guard(this);
        if (kind == Request::Identity) {
            connected_ = true;
            status_pending_ = true;
            const auto identity = identity_;
            emit identityReady(identity);
            if (guard) pump();
        } else {
            reconciling_ = false;
            const auto status = status_;
            emit statusReady(status);
            if (guard) pump();
        }
    } catch (const std::exception &error) { fail(QString::fromStdString(runtime::stableErrorCode(error.what(), "CONTROL_RESPONSE_INVALID"))); }
}
bool ControlClient::refreshStatus() {
    requireThread();
    if (!active_ || !connected_) return false;
    if (socket_) { status_pending_ = true; return true; }
    status_pending_ = true;
    pump();
    return true;
}
bool ControlClient::refreshParameters() {
    requireThread();
    if (!active_ || !connected_) return false;
    parameters_pending_ = true;
    pump();
    return true;
}
bool ControlClient::refreshBenchmarkCapabilities() {
    requireThread();
    return canWrite() && enqueueCommand(QStringLiteral("get_benchmark_capabilities"), {});
}
}
