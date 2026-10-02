/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "CoreSupervisor.hpp"
#include <QThread>
#include <stdexcept>
#include <utility>

namespace aime::desktop {
CoreSupervisor::CoreSupervisor(QObject *parent) : QObject(parent), deadline_(new QTimer(this)) {
    deadline_->setSingleShot(true);
    connect(deadline_, &QTimer::timeout, this, [this] { cancelOwned(deadline_exit_code_); });
}
CoreSupervisor::~CoreSupervisor() {
    deadline_->stop(); disableNotifier(); process_.reset();
}
void CoreSupervisor::requireThread() const {
    if (QThread::currentThread() != thread()) throw std::runtime_error("SUPERVISOR_THREAD");
}
void CoreSupervisor::disableNotifier() {
    if (!notifier_) return;
    notifier_->setEnabled(false);
    notifier_->deleteLater(); notifier_ = nullptr;
}
void CoreSupervisor::watch(WindowsChildProcess process) {
    process_.emplace(std::move(process));
    notifier_ = new QWinEventNotifier(process_->handle(), this);
    const auto watched = notifier_;
    connect(notifier_, &QWinEventNotifier::activated, this, [this, watched] {
        if (notifier_ != watched || !process_) return;
        // A signaled process stays signaled; disable before querying or closing its handle.
        notifier_->setEnabled(false);
        try {
            const auto code = process_->exitCode();
            if (!code) { notifier_->setEnabled(true); return; }
            deadline_->stop(); disableNotifier(); process_.reset();
            emit processExited(*code);
        } catch (const std::exception &error) {
            deadline_->stop(); disableNotifier(); process_.reset();
            emit operationFailed(QString::fromUtf8(error.what()));
        }
    });
    const auto &value = process_->identity();
    emit processStarted(value.pid, QString::number(value.creation_filetime));
}
bool CoreSupervisor::start(const ChildProcessLaunch &options) {
    requireThread();
    if (process_) { emit operationFailed(QStringLiteral("SUPERVISOR_ALREADY_ACTIVE")); return false; }
    try {
        const auto &ctx = options.context;
        const auto core = ctx.components.at("core");
        if (!runtime::isWithin(options.executable, ctx.core_exe) || !runtime::isWithin(ctx.core_exe, options.executable)
                || runtime::sha256File(options.executable) != core.artifact_sha256) throw std::runtime_error("SUPERVISOR_CORE_ARTIFACT");
        watch(WindowsChildProcess::launch(options));
        return true;
    } catch (const std::exception &error) {
        disableNotifier();
        if (process_ && process_->isOwned()) {
            try { process_->terminateOwned(1); }
            catch (const std::exception &cleanup) { emit operationFailed(QString::fromUtf8(cleanup.what())); }
        }
        process_.reset(); emit operationFailed(QString::fromUtf8(error.what())); return false;
    }
}
bool CoreSupervisor::attach(const ChildProcessIdentity &value) {
    requireThread();
    if (process_) { emit operationFailed(QStringLiteral("SUPERVISOR_ALREADY_ACTIVE")); return false; }
    try { watch(WindowsChildProcess::openPeer(value)); return true; }
    catch (const std::exception &error) { disableNotifier(); process_.reset(); emit operationFailed(QString::fromUtf8(error.what())); return false; }
}
bool CoreSupervisor::cancelOwned(std::uint32_t exitCode) {
    requireThread();
    if (!process_) { emit operationFailed(QStringLiteral("SUPERVISOR_NO_PROCESS")); return false; }
    try { process_->terminateOwned(exitCode); return true; }
    catch (const std::exception &error) { emit operationFailed(QString::fromUtf8(error.what())); return false; }
}
bool CoreSupervisor::terminateOwnedAfter(int milliseconds, std::uint32_t exitCode) {
    requireThread();
    if (!process_ || !process_->isOwned()) { emit operationFailed(QStringLiteral("PROCESS_NOT_OWNED")); return false; }
    if (milliseconds < 1 || milliseconds > 120000) { emit operationFailed(QStringLiteral("SUPERVISOR_DEADLINE")); return false; }
    deadline_exit_code_ = exitCode; deadline_->start(milliseconds); return true;
}
void CoreSupervisor::disarmDeadline() { requireThread(); deadline_->stop(); }
void CoreSupervisor::detach() { requireThread(); deadline_->stop(); disableNotifier(); process_.reset(); }
bool CoreSupervisor::hasProcess() const noexcept { return process_.has_value(); }
bool CoreSupervisor::isOwned() const noexcept { return process_ && process_->isOwned(); }
std::optional<ChildProcessIdentity> CoreSupervisor::identity() const {
    requireThread();
    return process_ ? std::optional<ChildProcessIdentity>(process_->identity()) : std::nullopt;
}
}
