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
#include <algorithm>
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
        || command == QStringLiteral("set_hotkey_head_body_adaptive")
        || command == QStringLiteral("set_hotkey_key_tracking_toggle")
        || command == QStringLiteral("set_hotkey_voice_enabled") || command == QStringLiteral("set_hotkey_recording")
        || command == QStringLiteral("set_configuration_applying");
}
bool urgentCommand(const QString &command) {
    return command == QStringLiteral("pause") || command == QStringLiteral("shutdown")
        || command == QStringLiteral("cancel_input_verification") || command == QStringLiteral("set_hotkey_recording");
}
bool inputCommand(const QString &command) {
    return command == QStringLiteral("set_input_backend") || command == QStringLiteral("get_input_backend_operation")
        || command == QStringLiteral("verify_current_input") || command == QStringLiteral("cancel_input_verification");
}
bool validOperationId(const QString &id) {
    return std::regex_match(id.toStdString(), std::regex("[A-Za-z0-9_.-]{1,128}"));
}
}
ControlClient::ControlClient(QObject *parent)
    : QObject(parent), peer_(new CoreSupervisor(this)), deadline_(new QTimer(this)) {
    deadline_->setSingleShot(true);
    connect(deadline_, &QTimer::timeout, this, [this] {
        if (request_ == Request::Command && active_ && connected_) {
            const auto command = command_;
            const auto timedOutRequest = QString::fromStdString(request_id_);
            const bool parameters = command == QStringLiteral("apply_tracking_parameters");
            const auto inputOperation = inputCommand(command)
                ? runtime::detail::objectFromJson(view(command_value_.toByteArray())).at("operation_id").get<std::string>() : std::string{};
            if (command == QStringLiteral("get_input_backend_operation")) {
                fail(QStringLiteral("CONTROL_TIMEOUT")); return;
            }
            reconciling_ = true;
            closeSocket(); command_.clear(); command_value_.clear();
            QPointer<ControlClient> guard(this);
            cancelQueued(QStringLiteral("CONTROL_RECONCILING"));
            if (!guard) return;
            emit requestFailed(QStringLiteral("CONTROL_TIMEOUT"), timedOutRequest,
                inputOperation.empty() ? command : QString::fromStdString(inputOperation));
            if (!guard) return;
            emit commandUncertain(command);
            if (guard && active_ && connected_ && !socket_) {
                if (!inputOperation.empty()) {
                    command_ = QStringLiteral("get_input_backend_operation");
                    command_value_ = bytes(Json{{"operation_id", inputOperation}});
                    startRequest(Request::Command);
                } else startRequest(parameters ? Request::Parameters : Request::Status);
            }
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
    const auto operationId = inputCommand(uncertain) && command_value_.isValid()
        ? QString::fromStdString(runtime::detail::objectFromJson(view(command_value_.toByteArray())).at("operation_id").get<std::string>())
        : uncertain;
    QPointer<ControlClient> guard(this);
    disconnectCore();
    if (!guard) return;
    if (!uncertain.isEmpty()) emit commandUncertain(uncertain);
    if (guard) emit requestFailed(code, requestId, operationId);
    if (guard) emit operationFailed(code);
}
qint64 ControlClient::requestElapsedMs() const {
    requireThread();
    if (request_started_at_ == std::chrono::steady_clock::time_point{}) return 0;
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - request_started_at_).count();
}
bool ControlClient::sendCommand(const QString &command, const QVariant &value) {
    requireThread();
    if (!active_ || !canWrite() || !allowedCommand(command)) return false;
    if (command == QStringLiteral("set_target")) {
        if (value.metaType().id() != QMetaType::QString
                || !QStringList({QStringLiteral("ct"), QStringLiteral("ct_head"),
                                 QStringLiteral("t"), QStringLiteral("t_head")}).contains(value.toString())) return false;
    } else if (command == QStringLiteral("set_configuration_applying")) {
        if (!supportsKeyTracking() || value.metaType().id() != QMetaType::Bool
            || (value.toBool() && benchmarkProtected())) return false;
    } else if (command == QStringLiteral("set_hotkey_recording")) {
        if (!supportsKeyTracking() || value.metaType().id() != QMetaType::Bool
            || (value.toBool() && benchmarkProtected())) return false;
    } else if (command == QStringLiteral("set_hotkey_voice_enabled")) {
        if (!supportsHotkeyVoice() || value.metaType().id() != QMetaType::Bool) return false;
    } else if (command.startsWith(QStringLiteral("set_hotkey_"))) {
        if (command == QStringLiteral("set_hotkey_key_tracking_toggle") && !supportsKeyTrackingToggle()) return false;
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
            && command != QStringLiteral("get_input_backend_operation") && command != QStringLiteral("cancel_input_verification")
            && !(command == QStringLiteral("set_hotkey_recording") && value.metaType().id() == QMetaType::Bool && !value.toBool())
            && !(command == QStringLiteral("set_configuration_applying") && value.metaType().id() == QMetaType::Bool && !value.toBool())
            && !previewOption(command.toStdString())) return false;
    if (command == QStringLiteral("set_hotkey_recording")) {
        const auto first = std::remove_if(command_queue_.begin(), command_queue_.end(),
            [&](const PendingCommand &pending) { return pending.command == command; });
        const auto replaced = std::distance(first, command_queue_.end());
        command_queue_.erase(first, command_queue_.end());
        QPointer<ControlClient> guard(this);
        for (auto index = replaced; index > 0; --index) {
            emit commandCancelled(command, QStringLiteral("CONTROL_RECORDING_REPLACED"));
            if (!guard) return false;
        }
    }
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
    request_started_at_ = std::chrono::steady_clock::now();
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
        } else if (inputCommand(command_) || command_ == QStringLiteral("configure_key_tracking")) {
            const auto payload = runtime::detail::objectFromJson(view(command_value_.toByteArray()));
            for (const auto &[key, value] : payload.items()) packet[key] = value;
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
        if (reply.contains("control_event") && !reply.at("control_event").is_null())
            (void)runtime::parseErrorEvent(reply.at("control_event").dump());
        if (kind == Request::Command && !accepted && !inputCommand(command_)) {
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
        } else if (kind == Request::Command && inputCommand(command_)) {
            const auto snapshot = bytes(reply.at("input_backend"));
            validateInputBackend(snapshot);
            const auto payload = runtime::detail::objectFromJson(view(command_value_.toByteArray()));
            const auto &operation = reply.at("input_backend").at("operation");
            if (accepted && (operation.is_null() || operation.at("operation_id") != payload.at("operation_id")))
                throw std::runtime_error("CONTROL_INPUT_OPERATION_ROUTE");
            if (accepted && (command_ == QStringLiteral("set_input_backend") || command_ == QStringLiteral("verify_current_input"))
                    && (operation.at("base_revision") != payload.at("base_revision")
                        || operation.at("kind") != (command_ == QStringLiteral("set_input_backend") ? "set_backend" : "verify_input")
                        || (command_ == QStringLiteral("set_input_backend") && operation.at("backend") != payload.at("backend"))))
                throw std::runtime_error("CONTROL_INPUT_OPERATION_ROUTE");
            const auto command = command_;
            closeSocket(); command_.clear(); command_value_.clear(); reconciling_ = false;
            status_pending_ = true;
            QPointer<ControlClient> guard(this);
            emit commandAck(command, frame, accepted);
            if (guard) emit inputBackendReady(snapshot);
            if (guard) pump();
            return;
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
            for (const auto *key : {"key_tracking_enabled", "hotkey_voice_enabled", "hotkey_voice_available", "hotkey_recording", "configuration_applying"})
                if (reply.contains(key) && !reply.at(key).is_boolean()) throw std::runtime_error("CONTROL_STATUS_FIELDS");
            if (kind == Request::Command && command_ == QStringLiteral("set_hotkey_recording") &&
                (!reply.contains("hotkey_recording") || !reply.at("hotkey_recording").is_boolean()))
                throw std::runtime_error("CONTROL_STATUS_FIELDS");
            for (const auto *key : {"hotkey_tracking_trigger", "hotkey_key_tracking_toggle", "hotkey_voice_stage", "hotkey_voice_error_code", "preview_output_message"})
                if (reply.contains(key) && (!reply.at(key).is_string() || reply.at(key).get_ref<const std::string &>().size() > 512))
                    throw std::runtime_error("CONTROL_STATUS_FIELDS");
            if (reply.contains("output_permission") && !reply.at("output_permission").is_object())
                throw std::runtime_error("CONTROL_STATUS_FIELDS");
            for (const auto *field : {"runtime_failure_event", "hotkey_voice_event", "trigger_monitor_event", "control_event"})
                if (reply.contains(field) && !reply.at(field).is_null()) (void)runtime::parseErrorEvent(reply.at(field).dump());
            status_ = bytes(reply);
            if (reply.contains("input_backend")) validateInputBackend(bytes(reply.at("input_backend")));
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
            if (guard) {
                const auto value = runtime::detail::objectFromJson(view(status));
                if (value.contains("input_backend")) emit inputBackendReady(bytes(value.at("input_backend")));
            }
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
bool ControlClient::supportsInputBackend() const {
    return supportsFeature("input_backend_choice.v1");
}
bool ControlClient::supportsKeyTracking() const {
    return supportsFeature("key_tracking_hold.v1");
}
bool ControlClient::supportsKeyTrackingToggle() const {
    return supportsFeature("key_tracking_toggle.v1");
}
bool ControlClient::supportsHotkeyVoice() const {
    return supportsFeature("hotkey_voice.v1");
}
bool ControlClient::supportsFeature(const char *feature) const {
    requireThread();
    if (identity_.isEmpty()) return false;
    const auto identity = runtime::detail::objectFromJson(view(identity_));
    const auto capabilities = identity.find("capture_capabilities");
    if (capabilities == identity.end() || !capabilities->is_object()) return false;
    const auto features = capabilities->find("features");
    return features != capabilities->end() && features->is_array()
        && std::find(features->begin(), features->end(), Json(feature)) != features->end();
}
bool ControlClient::configureKeyTracking(const bool enabled, const QString &trigger, const QByteArray &hotkeys) {
    requireThread();
    if (!canWrite() || !supportsKeyTracking() || trigger.isEmpty() || trigger.toUtf8().size() > 64
        || trigger.contains(QChar{0}) || (enabled && trigger == QStringLiteral("none"))) return false;
    Json payload{{"enabled", enabled}, {"trigger", trigger.toStdString()}};
    try {
        const auto status = runtime::detail::objectFromJson(view(status_));
        const auto &revision = status.at("key_tracking_revision");
        if (!revision.is_number_unsigned() || revision == 0) return false;
        payload["base_revision"] = revision;
    } catch (const std::exception &) { return false; }
    if (!hotkeys.isEmpty()) {
        try {
            const auto keys = runtime::detail::objectFromJson(view(hotkeys));
            if (keys.size() != (supportsKeyTrackingToggle() ? 6 : 5)) return false;
            for (const auto *key : {"pause", "resume", "ct_head", "t_head", "head_body_adaptive"})
                if (!keys.at(key).is_string()) return false;
            if (supportsKeyTrackingToggle() && !keys.at("key_tracking_toggle").is_string()) return false;
            payload["hotkeys"] = keys;
        } catch (const std::exception &) { return false; }
    }
    return enqueueCommand(QStringLiteral("configure_key_tracking"), bytes(payload));
}
void ControlClient::validateInputBackend(const QByteArray &snapshot) {
    const auto value = runtime::detail::objectFromJson(view(snapshot));
    const auto oneOf = [&value](const char *key, std::initializer_list<const char *> choices) {
        if (!value.at(key).is_string()) return false;
        for (const auto *choice : choices) if (value.at(key) == choice) return true;
        return false;
    };
    if (value.at("schema") != "aime.v2.input-backend.v1" || !value.at("revision").is_number_unsigned()
            || !value.at("supported").is_boolean()
            || !oneOf("requested_backend", {"logitech", "windows_standard", "none"})
            || !oneOf("active_backend", {"logitech", "windows_standard", "none"})
            || !oneOf("stage", {"initializing", "ready", "unavailable", "switching", "verifying"})
            || !oneOf("effect", {"unverified", "api_accepted", "desktop_observed", "not_observed", "inconclusive"})
            || !oneOf("native_domain", {"none", "Win32", "NTSTATUS", "HRESULT", "IbInputSimulator", "QFileDevice", "ExitStatus", "Socket"})
            || !value.at("error_code").is_string() || !value.at("native_domain").is_string()
            || (!value.at("native_value").is_null() && (!value.at("native_value").is_string()
                || !std::regex_match(value.at("native_value").get<std::string>(), std::regex("-?[0-9]{1,20}")))))
        throw std::runtime_error("CONTROL_INPUT_FIELDS");
    if (!runtime::errorIdentifier(value.at("error_code").get<std::string>(), true)
            || (value.at("native_domain") == "none") != value.at("native_value").is_null())
        throw std::runtime_error("CONTROL_INPUT_NATIVE_FIELDS");
    if (!value.at("native_value").is_null()) {
        const auto text = value.at("native_value").get<std::string>();
        std::int64_t number = 0;
        const auto result = std::from_chars(text.data(), text.data() + text.size(), number);
        if (result.ec != std::errc{} || result.ptr != text.data() + text.size() || std::to_string(number) != text)
            throw std::runtime_error("CONTROL_INPUT_NATIVE_FIELDS");
    }
    if (!value.at("event").is_null()) (void)runtime::parseErrorEvent(value.at("event").dump());
    const auto &operation = value.at("operation");
    if (!operation.is_null()) {
        if (!operation.is_object() || !operation.at("operation_id").is_string()
                || !validOperationId(QString::fromStdString(operation.at("operation_id").get<std::string>()))
                || !operation.at("base_revision").is_number_unsigned()
                || (operation.at("backend") != "logitech" && operation.at("backend") != "windows_standard")
                || (operation.at("state") != "pending" && operation.at("state") != "running"
                    && operation.at("state") != "cancelling"
                    && operation.at("state") != "succeeded" && operation.at("state") != "failed" && operation.at("state") != "cancelled")
                || (operation.at("kind") != "set_backend" && operation.at("kind") != "verify_input"))
            throw std::runtime_error("CONTROL_INPUT_OPERATION_FIELDS");
    }
}
bool ControlClient::setInputBackend(const QString &backend, std::uint64_t revision, const QString &id, bool confirmed) {
    requireThread();
    if (!canWrite() || !supportsInputBackend() || !validOperationId(id)
            || (backend != QStringLiteral("logitech") && backend != QStringLiteral("windows_standard"))
            || (backend == QStringLiteral("windows_standard") && !confirmed)) return false;
    return enqueueCommand(QStringLiteral("set_input_backend"), bytes(Json{{"backend", backend.toStdString()},
        {"base_revision", revision}, {"operation_id", id.toStdString()}, {"confirmed", confirmed}}));
}
bool ControlClient::queryInputBackendOperation(const QString &id) {
    requireThread();
    return canWrite() && supportsInputBackend() && validOperationId(id)
        && enqueueCommand(QStringLiteral("get_input_backend_operation"), bytes(Json{{"operation_id", id.toStdString()}}));
}
bool ControlClient::verifyCurrentInput(std::uint64_t revision, const QString &id, std::uint64_t window, std::uint32_t pid) {
    requireThread();
    if (!canWrite() || !supportsInputBackend() || !validOperationId(id) || !window || !pid) return false;
    return enqueueCommand(QStringLiteral("verify_current_input"), bytes(Json{{"base_revision", revision},
        {"operation_id", id.toStdString()}, {"diagnostic_window", window}, {"process_id", pid}}));
}
bool ControlClient::cancelInputVerification(const QString &id) {
    requireThread();
    return canWrite() && supportsInputBackend() && validOperationId(id)
        && enqueueCommand(QStringLiteral("cancel_input_verification"), bytes(Json{{"operation_id", id.toStdString()}}));
}
}
