/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "AppController.hpp"
#include "ErrorCode.hpp"
#include "../services/ErrorPresenter.hpp"
#include "../services/PreviewOptions.hpp"
#include "CoreInstance.hpp"
#include "JsonSupport.hpp"
#include <QProcessEnvironment>
#include <QUuid>
#include <charconv>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace aime::desktop {
namespace {
using Json = runtime::detail::Json;
void makeDirectory(const runtime::RuntimeContext &context, const runtime::fs::path &path) {
    runtime::requireWritablePath(context, path);
    std::error_code error;
    runtime::fs::create_directories(path, error);
    if (error) throw std::runtime_error("APP_DIRECTORY_CREATE");
    runtime::checkedAbsolutePath(path);
}
}
AppController::AppController(QObject *parent) : QObject(parent), supervisor_(new CoreSupervisor(this)),
    startup_timer_(new QTimer(this)), startup_deadline_(new QTimer(this)), stop_deadline_(new QTimer(this)), input_timer_(new QTimer(this)) {
    input_timer_->setInterval(250);
    connect(input_timer_, &QTimer::timeout, this, [this] {
        if (input_cancel_pending_ && client_ && client_->canWrite()) {
            if (client_->cancelInputVerification(input_operation_id_)) input_cancel_pending_ = false;
            return;
        }
        if (client_ && client_->canWrite() && !input_operation_id_.isEmpty()
                && !hasPending(QStringLiteral("get_input_backend_operation")))
            (void)client_->queryInputBackendOperation(input_operation_id_);
    });
    startup_timer_->setInterval(200);
    startup_deadline_->setSingleShot(true); stop_deadline_->setSingleShot(true);
    connect(startup_timer_, &QTimer::timeout, this, &AppController::readStartup);
    connect(startup_deadline_, &QTimer::timeout, this, [this] {
        failure(QStringLiteral("APP_START_TIMEOUT"));
        if (ownsCore()) { forced_ = true; supervisor_->cancelOwned(1); }
    });
    connect(stop_deadline_, &QTimer::timeout, this, [this] {
        restart_pending_ = false;
        if (ownsCore()) {
            forced_ = true; operation_text_ = tr("Core 停止超时，正在终止当前自有实例");
            supervisor_->cancelOwned(1);
            emit changed();
        } else failure(QStringLiteral("APP_PEER_STOP_TIMEOUT"));
    });
    connect(supervisor_, &CoreSupervisor::operationFailed, this, [this](const QString &code) { failure(code); });
    connect(supervisor_, &CoreSupervisor::processExited, this, [this](quint32 code) {
        const bool wasStarting = starting_;
        QString startupError;
        if (starting_ && context_) {
            try {
                const auto value = runtime::detail::objectFromFile(context_->state_root / "instance.json");
                if (value.at("instance_id") == context_->instance_id && value.at("namespace_id") == context_->namespace_id) {
                    const auto failure = value.value("error_code", std::string{});
                    if (!failure.empty()) startupError = QString::fromStdString(runtime::stableErrorCode(failure, "APP_CORE_INITIALIZATION_FAILED"));
                }
            } catch (const std::exception &) { /* The process exit status remains authoritative before instance publication. */ }
        }
        const bool requested = stopping_;
        const bool restart = restart_pending_;
        const bool forced = forced_;
        startup_timer_->stop(); startup_deadline_->stop(); stop_deadline_->stop();
        core_ready_ = false;
        starting_ = false; stopping_ = false; attaching_ = false; restart_pending_ = false;
        if (client_) client_->disconnectCore();
        pending_.clear(); uncertain_ = false; forced_ = false;
        input_timer_->stop(); input_operation_id_.clear(); input_backend_.clear(); input_cancel_pending_ = false;
        operation_text_ = tr("Core 已退出，退出码 %1%2").arg(code).arg(forced ? tr("（强制终止）") : QString{});
        if (!startupError.isEmpty() || (!requested && (wasStarting || code != 0))) {
            const auto error = startupError.isEmpty() ? QStringLiteral("CORE_PROCESS_EXITED:%1").arg(code) : startupError;
            operation_text_ = ErrorPresenter::text(ErrorPresenter::describe(error, QStringLiteral("core-exit")));
            QPointer<AppController> guard(this);
            emit errorOccurred(error, QStringLiteral("core-exit"));
            if (!guard) return;
        }
        emit changed();
        if (requested) emit stopped(code, forced);
        if (restart && !forced && code == 0) QTimer::singleShot(0, this, [this] { start(); });
    });
}
void AppController::bind(ControlClient &client, const runtime::RuntimeContext &context,
                         const QString &contextFile, const runtime::LoadOptions &options) {
    if (client_) throw std::runtime_error("APP_CONTROLLER_ALREADY_BOUND");
    context_ = context; context_file_ = contextFile; options_ = options;
    client_ = &client;
    connect(&client, &ControlClient::identityReady, this, &AppController::observePeer);
    connect(&client, &ControlClient::statusReady, this, &AppController::acceptStatus);
    connect(&client, &ControlClient::inputBackendReady, this, &AppController::acceptInputBackend);
    connect(&client, &ControlClient::commandPending, this, [this](const QString &name) {
        ++pending_[name]; operation_text_ = tr("%1 · Pending，等待 Core ack").arg(name); emit changed();
    });
    connect(&client, &ControlClient::commandAck, this, [this](const QString &name, const QByteArray &response, bool accepted) {
        settle(name, accepted ? tr("Core 已确认") : tr("Core 拒绝请求"));
        if (name == QStringLiteral("get_input_backend_operation")) uncertain_ = false;
        if (!accepted && (name == QStringLiteral("set_input_backend") || name == QStringLiteral("verify_current_input")
                || name == QStringLiteral("get_input_backend_operation") || name == QStringLiteral("cancel_input_verification"))) {
            const auto value = runtime::detail::objectFromJson(response.toStdString());
            if (name != QStringLiteral("cancel_input_verification")) {
                const auto id = std::exchange(input_operation_id_, {});
                input_timer_->stop(); input_cancel_pending_ = false; emit inputOperationFinished(id);
            }
            emit errorOccurred(QString::fromStdString(value.value("error_code", std::string("INPUT_OPERATION_FAILED"))), QStringLiteral("input-control"));
        }
    });
    connect(&client, &ControlClient::commandCancelled, this, [this](const QString &name, const QString &) {
        settle(name, tr("请求已取消，等待状态确认"));
    });
    connect(&client, &ControlClient::commandUncertain, this, [this](const QString &name) {
        if (const auto it = pending_.find(name); it != pending_.end() && --it->second == 0) pending_.erase(it);
        uncertain_ = true;
        operation_text_ = input_operation_id_.isEmpty() ? tr("%1 未确认，正在重新读取 Core 状态").arg(name)
            : tr("%1 未确认，正在查询原操作 %2").arg(name, input_operation_id_);
        emit changed();
    });
    connect(&client, &ControlClient::operationFailed, this, [this](const QString &code) {
        input_timer_->stop();
        if (!stopping_) failure(code);
    });
}
bool AppController::ownsCore() const noexcept { return supervisor_->hasProcess() && supervisor_->isOwned(); }
bool AppController::isBusy() const noexcept { return starting_ || stopping_; }
bool AppController::canStart() const noexcept {
    return context_.has_value() && !context_file_.isEmpty() && !isBusy() && !supervisor_->hasProcess()
        && client_ && !client_->isConnected() && !client_->isAttaching() && !client_->benchmarkProtected();
}
bool AppController::hasPending(const QString &command) const {
    const auto it = pending_.find(command);
    return uncertain_ || (it != pending_.end() && it->second > 0);
}
const runtime::RuntimeContext &AppController::context() const {
    if (!context_) throw std::runtime_error("APP_CONTEXT_REQUIRED");
    return *context_;
}
QString AppController::operationText() const { return operation_text_; }
bool AppController::hasPending() const { return !pending_.empty() || inputOperationActive(); }
void AppController::failure(const QString &code, const QString &explicitStage) {
    const bool cancelStartup = starting_ && ownsCore();
    const auto stage = !explicitStage.isEmpty() ? explicitStage
        : starting_ ? QStringLiteral("core-startup") : stopping_ ? QStringLiteral("core-stop") : QStringLiteral("core-control");
    startup_timer_->stop(); startup_deadline_->stop(); stop_deadline_->stop();
    starting_ = false; stopping_ = false; attaching_ = false; restart_pending_ = false;
    operation_text_ = ErrorPresenter::text(ErrorPresenter::describe(code, stage,
        context_ ? QString::fromStdString(context_->instance_id) : QString{}));
    if (cancelStartup) { core_ready_ = false; forced_ = true; supervisor_->cancelOwned(1); }
    QPointer<AppController> guard(this);
    emit changed();
    if (guard) emit errorOccurred(code, stage);
}
void AppController::settle(const QString &name, const QString &result) {
    if (const auto it = pending_.find(name); it != pending_.end() && --it->second == 0) pending_.erase(it);
    operation_text_ = pending_.empty() ? name + QStringLiteral(" · ") + result : tr("Pending：尚有请求等待 Core ack");
    emit changed();
}
void AppController::observePeer(const QByteArray &bytes) {
    try {
        const auto value = runtime::detail::objectFromJson(bytes.toStdString());
        runtime::verifyCoreIdentityJson(value.dump(), context());
        const auto text = value.at("process_creation_filetime").get<std::string>();
        std::uint64_t time = 0;
        const auto parsed = std::from_chars(text.data(), text.data() + text.size(), time);
        if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size()) throw std::runtime_error("APP_PROCESS_IDENTITY");
        const ChildProcessIdentity identity = {value.at("core_pid").get<std::uint32_t>(), time, context().core_exe};
        if (!supervisor_->hasProcess()) {
            if (!supervisor_->attach(identity)) throw std::runtime_error("APP_PEER_IDENTITY");
        } else {
            const auto observed = supervisor_->identity();
            if (!observed || observed->pid != identity.pid || observed->creation_filetime != identity.creation_filetime)
                throw std::runtime_error("APP_PROCESS_IDENTITY");
        }
        core_ready_ = true;
    } catch (const std::exception &) { failure(QStringLiteral("APP_PROCESS_IDENTITY")); }
}
void AppController::acceptStatus(const QByteArray &bytes) {
    try {
        const auto value = runtime::detail::objectFromJson(bytes.toStdString());
        if (value.contains("input_backend")) acceptInputBackend(QByteArray::fromStdString(value.at("input_backend").dump()));
        if (value.contains("target") && value.at("target").is_string())
            target_ = QString::fromStdString(value.at("target").get<std::string>());
        if (value.contains("game_sensitivity") && value.at("game_sensitivity").is_number())
            sensitivity_ = value.at("game_sensitivity").get<double>();
        if (value.contains("tracking_strength") && value.at("tracking_strength").is_number())
            strength_ = value.at("tracking_strength").get<double>();
        if (starting_) {
            startup_timer_->stop(); startup_deadline_->stop(); starting_ = false; attaching_ = false;
            operation_text_ = tr("Core 已就绪，正在等待配置确认");
            if (configuration_required_) emit ownedReady();
        }
        if (uncertain_) { uncertain_ = false; operation_text_ = tr("已重新读取 Core 状态，请确认后再操作"); }
        emit changed();
    } catch (const std::exception &) { failure(QStringLiteral("APP_STATUS_INVALID")); }
}
bool AppController::start() {
    if (!canStart()) return false;
    try {
        // Revalidate the supplied context using the original caller's explicit workspace.
        auto templateValue = runtime::detail::objectFromFile(runtime::fs::path(context_file_.toStdWString()));
        const auto original = runtime::loadRuntimeContext(runtime::fs::path(context_file_.toStdWString()), options_);
        if (original.namespace_id != context().namespace_id || original.build_id != context().build_id)
            throw std::runtime_error("APP_CONTEXT_CHANGED");
        const auto id = QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
        auto next = original;
        next.instance_id = id; next.state_root = next.data_root / "state/instances" / id;
        next.temp_root = next.data_root / "temp" / id; next.credentials_file = next.state_root / "credentials.json";
        templateValue["instance_id"] = id;
        for (const auto &[key, path] : std::map<std::string, runtime::fs::path>{
                {"state_root", next.state_root}, {"temp_root", next.temp_root}, {"credentials_file", next.credentials_file}})
            templateValue["paths"][key] = runtime::pathToUtf8(path);
        makeDirectory(next, next.state_root); makeDirectory(next, next.temp_root); makeDirectory(next, next.logs_root);
        const auto file = next.state_root / "launch-context.json";
        runtime::writeRuntimeJson(next, file, templateValue.dump());
        const auto validated = runtime::loadRuntimeContext(file, options_);
        ChildProcessLaunch launch;
        launch.context = validated; launch.executable = validated.core_exe; launch.working_directory = validated.package_root;
        launch.arguments = {L"--context", file.wstring(), L"--name", L"cs2", L"--target", target_.toStdWString(),
            L"--game-sensitivity", QString::number(sensitivity_, 'g', 17).toStdWString(),
            L"--tracking-strength", QString::number(strength_, 'g', 17).toStdWString()};
        if (!options_.developer_root.empty()) {
            launch.arguments.push_back(L"--workspace"); launch.arguments.push_back(options_.developer_root.wstring());
        }
        const auto environment = QProcessEnvironment::systemEnvironment();
        const auto windows = environment.value(QStringLiteral("SystemRoot"));
        if (windows.isEmpty()) throw std::runtime_error("APP_SYSTEM_ROOT");
        launch.environment = {{L"SystemRoot", windows.toStdWString()}, {L"WINDIR", windows.toStdWString()},
            {L"PATH", (windows + QStringLiteral("/System32")).toStdWString()},
            {L"TEMP", validated.temp_root.wstring()}, {L"TMP", validated.temp_root.wstring()}};
        for (const auto *key : {"USERPROFILE", "LOCALAPPDATA"}) {
            const auto name = QString::fromLatin1(key);
            if (environment.contains(name)) launch.environment[name.toStdWString()] = environment.value(name).toStdWString();
        }
        launch.stdout_file = validated.logs_root / ("core-" + id + ".stdout.log");
        launch.stderr_file = validated.logs_root / ("core-" + id + ".stderr.log");
        client_->disconnectCore(); context_ = validated;
        input_timer_->stop(); input_operation_id_.clear(); input_backend_.clear(); input_cancel_pending_ = false;
        core_ready_ = false; starting_ = true; attaching_ = false; forced_ = false;
        configuration_ready_ = !configuration_required_;
        operation_text_ = tr("正在启动 Core，等待真实初始化阶段");
        emit instanceChanged(); emit changed();
        if (!supervisor_->start(launch)) { starting_ = false; return false; }
        // Cold GPU cache generation has the design's separate bounded 120 second budget.
        startup_deadline_->start(120000); startup_timer_->start();
        return true;
    } catch (const std::exception &error) {
        failure(QString::fromStdString(runtime::stableErrorCode(error.what(), "APP_START_FAILED")), QStringLiteral("core-startup"));
        return false;
    }
}
void AppController::readStartup() {
    if (!starting_ || attaching_ || !client_) return;
    try {
        const auto file = context().state_root / "instance.json";
        if (!runtime::fs::exists(file)) return;
        const auto value = runtime::detail::objectFromFile(file);
        if (value.at("instance_id") != context().instance_id || value.at("namespace_id") != context().namespace_id)
            throw std::runtime_error("APP_START_IDENTITY");
        const auto stage = value.at("stage").get<std::string>();
        if (stage == "failed" || stage == "exited") {
            const auto code = value.value("error_code", std::string{});
            failure(QString::fromStdString(runtime::stableErrorCode(code, "APP_CORE_INITIALIZATION_FAILED"))); return;
        }
        operation_text_ = tr("Core 初始化阶段：%1").arg(QString::fromStdString(stage)); emit changed();
        if (stage == "ready") { attaching_ = true; if (!client_->attach(context())) attaching_ = false; }
    } catch (const std::exception &) { failure(QStringLiteral("APP_START_IDENTITY")); }
}
bool AppController::command(const QString &name, const QVariant &value) {
    if (!client_ || isBusy() || !client_->canWrite() || hasPending(name)) return false;
    if (inputOperationActive() && name != QStringLiteral("pause") && name != QStringLiteral("shutdown")) return false;
    return client_->sendCommand(name, value);
}
QByteArray AppController::inputBackendJson() const { return input_backend_; }
QString AppController::inputOperationId() const { return input_operation_id_; }
bool AppController::inputOperationActive() const { return !input_operation_id_.isEmpty(); }
void AppController::acceptInputBackend(const QByteArray &snapshot) {
    ControlClient::validateInputBackend(snapshot);
    const auto value = runtime::detail::objectFromJson(snapshot.toStdString());
    if (!input_backend_.isEmpty()) {
        const auto previous = runtime::detail::objectFromJson(input_backend_.toStdString());
        if (value.at("revision").get<std::uint64_t>() < previous.at("revision").get<std::uint64_t>()) return;
    }
    input_backend_ = snapshot;
    const auto &operation = value.at("operation");
    if (!operation.is_null()) {
        const auto id = QString::fromStdString(operation.at("operation_id").get<std::string>());
        const bool running = operation.at("state") == "pending" || operation.at("state") == "running"
            || operation.at("state") == "cancelling";
        if (running && (input_operation_id_.isEmpty() || input_operation_id_ == id)) {
            if (input_operation_id_.isEmpty()) {
                input_operation_id_ = id;
                input_operation_kind_ = QString::fromStdString(operation.at("kind").get<std::string>());
            }
            if (!input_timer_->isActive()) input_timer_->start();
        } else if (!running && id == input_operation_id_) {
            input_operation_id_.clear(); input_timer_->stop(); input_cancel_pending_ = false; uncertain_ = false;
            emit inputOperationFinished(id);
        }
    }
    emit inputBackendChanged(snapshot); emit changed();
}
bool AppController::setInputBackend(const QString &backend, bool confirmed) {
    if (!client_ || !client_->canWrite() || !client_->supportsInputBackend() || isBusy() || hasPending()
            || input_backend_.isEmpty()) return false;
    const auto value = runtime::detail::objectFromJson(input_backend_.toStdString());
    input_operation_id_ = QUuid::createUuid().toString(QUuid::WithoutBraces);
    input_operation_kind_ = QStringLiteral("set_backend");
    if (!client_->setInputBackend(backend, value.at("revision").get<std::uint64_t>(), input_operation_id_, confirmed)) {
        input_operation_id_.clear(); return false;
    }
    input_timer_->start(); emit changed(); return true;
}
bool AppController::verifyCurrentInput(std::uint64_t window, std::uint32_t pid) {
    if (!client_ || !client_->canWrite() || !client_->supportsInputBackend() || isBusy() || hasPending()
            || input_backend_.isEmpty() || client_->benchmarkProtected()) return false;
    const auto status = runtime::detail::objectFromJson(client_->statusJson().toStdString());
    const auto value = runtime::detail::objectFromJson(input_backend_.toStdString());
    if (!status.at("paused").get<bool>() || value.at("stage") != "ready") return false;
    input_operation_id_ = QUuid::createUuid().toString(QUuid::WithoutBraces);
    input_operation_kind_ = QStringLiteral("verify_input");
    if (!client_->verifyCurrentInput(value.at("revision").get<std::uint64_t>(), input_operation_id_, window, pid)) {
        input_operation_id_.clear(); return false;
    }
    input_timer_->start(); emit changed(); return true;
}
bool AppController::cancelInputVerification() {
    if (!client_ || input_operation_kind_ != QStringLiteral("verify_input") || input_operation_id_.isEmpty()) return false;
    input_cancel_pending_ = true;
    if (client_->canWrite() && client_->cancelInputVerification(input_operation_id_)) input_cancel_pending_ = false;
    if (client_->isConnected()) input_timer_->start();
    return true;
}
bool AppController::pause() { return command(QStringLiteral("pause")); }
void AppController::requireStartupConfiguration(bool required) {
    configuration_required_ = required; configuration_ready_ = !required;
}
void AppController::setConfigurationReady(bool ready) { configuration_ready_ = ready; }
bool AppController::resume() { return configuration_ready_ && command(QStringLiteral("resume")); }
bool AppController::setTarget(const QString &target) { return command(QStringLiteral("set_target"), target); }
bool AppController::setGameSensitivity(double value) { return command(QStringLiteral("set_game_sensitivity"), value); }
bool AppController::setTrackingStrength(double value) { return command(QStringLiteral("set_tracking_strength"), value); }
bool AppController::setPreview(const QString &name, bool enabled) {
    return previewOption(name.toStdString()) && command(name, enabled);
}
bool AppController::refresh() { return client_ && client_->refreshStatus(); }
bool AppController::detachCoreForBackground() {
    if (!context_ || starting_ || stopping_ || !client_ || !core_ready_ || !supervisor_->hasProcess()
            || inputOperationActive()
            || (ownsCore() && (uncertain_ || !pending_.empty()))) return false;
    client_->disconnectCore();
    supervisor_->detach();
    pending_.clear(); uncertain_ = false; core_ready_ = false;
    return true;
}
bool AppController::stop() {
    if (client_ && client_->benchmarkProtected()) return false;
    restart_pending_ = false;
    if (!client_ || stopping_) return false;
    if (!ownsCore() && client_->isAttaching()) {
        client_->disconnectCore(); supervisor_->detach();
        startup_timer_->stop(); startup_deadline_->stop(); stop_deadline_->stop();
        starting_ = false; attaching_ = false; core_ready_ = false;
        pending_.clear(); uncertain_ = false;
        operation_text_ = tr("已取消连接，外部 Core 会话继续运行");
        emit changed(); return true;
    }
    if (!supervisor_->hasProcess()) return false;
    core_ready_ = false;
    if (starting_) {
        startup_timer_->stop(); startup_deadline_->stop(); starting_ = false;
        stopping_ = true; operation_text_ = tr("正在取消本次 Core 启动");
        const bool sent = supervisor_->cancelOwned(0); emit changed(); return sent;
    }
    if (!client_->canWrite()) {
        if (!ownsCore()) return false;
        stopping_ = true; stop_deadline_->start(4000);
        operation_text_ = tr("连接失效，等待当前自有实例退出；超时将终止其已持有句柄");
        emit changed(); return true;
    }
    stopping_ = true; operation_text_ = tr("正在停止当前实例，等待 shutdown ack 与进程退出");
    stop_deadline_->start(4000);
    if (!client_->sendCommand(QStringLiteral("shutdown"))) { stop_deadline_->stop(); stopping_ = false; return false; }
    emit changed(); return true;
}
bool AppController::restart() {
    if (isBusy() || (client_ && client_->isAttaching())) return false;
    if (!stop()) return false;
    restart_pending_ = true;
    return true;
}
bool AppController::restoreDefaults() {
    if (!client_ || isBusy() || hasPending(QStringLiteral("set_target"))
            || hasPending(QStringLiteral("set_game_sensitivity")) || hasPending(QStringLiteral("set_tracking_strength"))) return false;
    return setTarget(QStringLiteral("ct_head")) && setGameSensitivity(1.0) && setTrackingStrength(1.0);
}
}
