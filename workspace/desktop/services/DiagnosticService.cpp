/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "DiagnosticService.hpp"
#include "ErrorCode.hpp"
#include "JsonSupport.hpp"
#include <QDateTime>
#include <QRegularExpression>
#include <QPointer>
#include <QRunnable>
#include <QThread>
#include <QUuid>
#include <QtGlobal>
#include <stdexcept>

namespace aime::desktop {
using runtime::detail::Json;
namespace {
std::string clean(const QString &value, const std::vector<std::string> &secrets) {
    return ErrorPresenter::redact(value, secrets).toUtf8().toStdString();
}
std::string id(const QString &value, const std::vector<std::string> &secrets) {
    return clean(ErrorPresenter::identifier(value), secrets);
}
bool validHash(const QString &value) {
    static const QRegularExpression pattern(QStringLiteral("\\A[0-9a-f]{64}\\z"));
    return pattern.match(value).hasMatch();
}
Json eventValue(const std::optional<runtime::ErrorEvent> &event, const std::vector<std::string> &secrets) {
    if (!event) return nullptr;
    const auto bytes = runtime::serializeErrorEvent(*event);
    for (const auto *field : {&event->event_id, &event->parent_event_id, &event->operation_id, &event->request_id, &event->code})
        if (clean(QString::fromStdString(*field), secrets) != *field) throw std::runtime_error("DIAGNOSTIC_EVENT_SECRET");
    return Json::parse(bytes);
}
}
DiagnosticService::DiagnosticService(QObject *parent) : QObject(parent), pool_(new QThreadPool(this)) {
    pool_->setMaxThreadCount(1);
}
DiagnosticService::~DiagnosticService() { pool_->waitForDone(); }
bool DiagnosticService::busy() const noexcept { return busy_; }
QString DiagnosticService::inputBackendText(const QByteArray &snapshot) {
    if (snapshot.isEmpty()) return tr("输入后端：等待支持此功能的 Core 状态");
    const auto value = runtime::detail::objectFromJson(snapshot.toStdString());
    const auto backend = [](const Json &name) {
        return name == "logitech" ? QStringLiteral("Logitech") : name == "windows_standard"
            ? QStringLiteral("Windows Standard Input") : tr("不可用");
    };
    const auto stage = value.at("stage").get<std::string>();
    const auto effect = value.at("effect").get<std::string>();
    const auto state = stage == "ready" ? tr("已初始化") : stage == "switching" ? tr("正在切换")
        : stage == "verifying" ? tr("正在验证") : stage == "initializing" ? tr("正在初始化") : tr("不可用，输出已关闭");
    const auto evidence = effect == "api_accepted" ? tr("接口接受，实际输入效果待验证")
        : effect == "desktop_observed" ? tr("已观察到桌面位移；游戏内效果需实测确认")
        : effect == "not_observed" ? tr("未观察到桌面位移")
        : effect == "inconclusive" ? tr("结果不确定") : tr("实际输入效果待验证");
    auto text = tr("请求后端：%1\n实际后端：%2 · %3\n证据：%4")
        .arg(backend(value.at("requested_backend")), backend(value.at("active_backend")), state, evidence);
    text += tr("\n端点归属、驱动活动及目标游戏接收：未知");
    if (!value.at("event").is_null()) {
        const auto event = runtime::parseErrorEvent(value.at("event").dump());
        if (event.result != runtime::ErrorResult::Succeeded)
            text += QLatin1Char('\n') + ErrorPresenter::text(ErrorPresenter::describe(event));
    } else if (!value.at("error_code").get<std::string>().empty()) {
        auto error = ErrorPresenter::describe(QString::fromStdString(value.at("error_code").get<std::string>()), QStringLiteral("input"));
        error.nativeDomain = QString::fromStdString(value.at("native_domain").get<std::string>());
        error.nativeCode = value.at("native_value").is_null() ? QString{} : QString::fromStdString(value.at("native_value").get<std::string>());
        text += QLatin1Char('\n') + ErrorPresenter::text(error);
    }
    const auto &operation = value.at("operation");
    if (!operation.is_null()) {
        const auto state = operation.at("state").get<std::string>();
        const auto result = state == "pending" ? tr("已受理") : state == "running" ? tr("进行中")
            : state == "cancelling" ? tr("正在取消并恢复鼠标位置")
            : state == "succeeded" ? tr("已完成") : state == "cancelled" ? tr("已取消") : tr("失败");
        text += tr("\n操作：%1 · %2").arg(QString::fromStdString(operation.at("operation_id").get<std::string>()), result);
    }
    return text;
}
bool DiagnosticService::exportSelected(const runtime::RuntimeContext &context, const QList<PresentedError> &errors,
        const QList<LogEntry> &selected, DiagnosticRange range) {
    if (QThread::currentThread() != thread()) throw std::logic_error("DIAGNOSTIC_THREAD");
    if (busy_) return false;
    if (errors.size() > LogModel::maximumEntries || selected.size() > LogModel::maximumEntries) { emit failed(QStringLiteral("DIAGNOSTIC_LIMIT")); return false; }
    busy_ = true;
    pool_->start(QRunnable::create([this, context, errors, selected, range] {
        QString output, error;
        try { output = write(context, errors, selected, range); }
        catch (const std::exception &ex) { error = QString::fromStdString(runtime::stableErrorCode(ex.what(), "DIAGNOSTIC_WRITE_FAILED")); }
        QMetaObject::invokeMethod(this, [this, output, error] {
            busy_ = false;
            // Keep changed last: completion receivers may close the owning window.
            QPointer<DiagnosticService> guard(this);
            if (error.isEmpty()) emit exported(output); else emit failed(error);
            if (guard) emit changed();
        }, Qt::QueuedConnection);
    }));
    emit changed(); return true;
}
QString DiagnosticService::write(const runtime::RuntimeContext &context, const QList<PresentedError> &errors,
        const QList<LogEntry> &selected, DiagnosticRange range, const storage::WriteObserver &observer) {
    if (errors.size() > LogModel::maximumEntries || selected.size() > LogModel::maximumEntries || context.components.size() > 64)
        throw std::runtime_error("DIAGNOSTIC_LIMIT");
    if (range.loadedCount < selected.size() || range.loadedCount > LogModel::maximumEntries
            || (!range.selectedOnly && range.loadedCount != selected.size()) || (range.selectedOnly && selected.isEmpty()))
        throw std::runtime_error("DIAGNOSTIC_RANGE");
    for (const auto &entry : selected) {
        if ((entry.level != "debug" && entry.level != "info" && entry.level != "warning" && entry.level != "error")
                || entry.time.size() > 64 || entry.module.size() > 64 || entry.producer.size() > 32
                || entry.instance.size() > 128 || entry.message.size() > 65536)
            throw std::runtime_error("DIAGNOSTIC_LOG_ENTRY");
    }
    std::vector<std::string> secrets;
    if (!context.credentials_file.empty()) {
        runtime::requireWritablePath(context, context.credentials_file);
        if (runtime::fs::exists(context.credentials_file)) {
            const auto credentials = runtime::detail::objectFromJson(storage::read(context, context.credentials_file).toStdString(), "DIAGNOSTIC_CREDENTIALS");
            if (!credentials.is_object() || credentials.size() != 4) throw std::runtime_error("DIAGNOSTIC_CREDENTIALS");
            runtime::detail::keysExactly(credentials, {"schema", "namespace_id", "instance_id", "auth_token"});
            if (credentials.at("schema") != "aime.v2.credentials.v1" || credentials.at("namespace_id") != context.namespace_id
                    || credentials.at("instance_id") != context.instance_id || !credentials.at("auth_token").is_string())
                throw std::runtime_error("DIAGNOSTIC_CREDENTIALS");
            const auto token = credentials.at("auth_token").get<std::string>();
            if (token.size() < 8 || token.size() > 256) throw std::runtime_error("DIAGNOSTIC_CREDENTIALS");
            secrets.push_back(token);
        }
    }
    const auto event = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const auto field = [&secrets](const std::string &value) { return id(QString::fromStdString(value), secrets); };
    Json document = {{"schema", "aime.v2.diagnostic.v3"}, {"event_id", event.toStdString()},
        {"created_at", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs).toStdString()},
        {"identity", {{"app_version", field(context.app_version)}, {"runtime_id", field(context.runtime_id)},
            {"qt_version", qVersion()}, {"msvc_version", _MSC_FULL_VER},
            {"build_id", field(context.build_id)}, {"release_id", field(context.release_id)},
            {"namespace_id", field(context.namespace_id)}, {"instance_id", field(context.instance_id)}, {"mode", field(context.mode)}}},
        {"components", Json::object()}, {"dependency_hashes", Json::object()}, {"errors", Json::array()}, {"logs", Json::array()},
        {"scope", {{"kind", range.selectedOnly ? "selected" : "loaded_all"}, {"loaded_count", range.loadedCount},
            {"exported_count", selected.size()}, {"evicted_count", range.evictedCount}, {"truncated_count", 0},
            {"encoding_replaced_count", 0}, {"disk_history_complete", false}}}};
    if (!context.manifest_file.empty()) document["dependency_hashes"]["payload_manifest"] = runtime::sha256File(context.manifest_file, 1024 * 1024);
    if (!context.contracts_dir.empty()) {
        for (const auto *contract : {"MODEL_CONTRACT.json", "TRACKING_PARAMETERS.json"})
            document["dependency_hashes"][contract] = runtime::sha256File(context.contracts_dir / contract, 1024 * 1024);
    }
    for (const auto &[name, component] : context.components) {
        const auto role = field(name); if (role.empty()) continue;
        const auto digest = QString::fromStdString(component.artifact_sha256);
        document["components"][role] = {{"component_id", field(component.component_id)},
            {"sha256", validHash(digest) ? clean(digest, secrets) : std::string{}}};
    }
    for (const auto &error : errors) {
        // Reconstruct static prose; callers cannot insert arbitrary fields or exception text.
        auto normalized = error.event ? ErrorPresenter::describe(*error.event, error.instanceId)
            : ErrorPresenter::describe(error.code + (error.nativeCode.isEmpty() ? QString{} : QLatin1Char(':') + error.nativeCode),
                error.stage, error.instanceId, error.requestId, error.operationId);
        if (!error.event && !normalized.nativeCode.isEmpty()) {
            for (const auto *domain : runtime::nativeErrorDomainNames)
                if (error.nativeDomain == QString::fromLatin1(domain) && error.nativeDomain != QStringLiteral("none"))
                    normalized.nativeDomain = error.nativeDomain;
        }
        document["errors"].push_back({{"event_id", id(error.event ? normalized.eventId : error.eventId, secrets)}, {"code", clean(normalized.code, secrets)},
            {"stage", id(normalized.stage, secrets)}, {"instance_id", id(normalized.instanceId, secrets)},
            {"request_id", id(normalized.requestId, secrets)}, {"operation_id", id(normalized.operationId, secrets)},
            {"native_domain", id(normalized.nativeDomain, secrets)}, {"native_code", id(normalized.nativeCode, secrets)},
            {"reason", clean(normalized.reason, secrets)}, {"action", clean(normalized.action, secrets)}, {"event", eventValue(error.event, secrets)}});
    }
    for (const auto &entry : selected) {
        auto schema = entry.sourceSchema;
        if (schema.isEmpty()) schema = entry.producer == QStringLiteral("benchmark") ? QStringLiteral("benchmark.process.v1") : QStringLiteral("aime.v2.log.v1");
        if (schema != QStringLiteral("aime.v2.log.v1") && schema != QStringLiteral("aime.v2.log.v2") && schema != QStringLiteral("benchmark.process.v1"))
            throw std::runtime_error("DIAGNOSTIC_LOG_SCHEMA");
        if (entry.event && (schema != QStringLiteral("aime.v2.log.v2")
                || entry.module != QString::fromLatin1(runtime::errorName(entry.event->module)))) throw std::runtime_error("DIAGNOSTIC_LOG_EVENT");
        const auto summary = entry.event ? QString::fromStdString(entry.event->code) + QStringLiteral(" · ")
            + ErrorPresenter::describe(*entry.event, entry.instance).reason : entry.message;
        const bool truncated = entry.truncated || entry.message.size() > 2048 || summary.size() > 2048;
        if (truncated) document["scope"]["truncated_count"] = document["scope"]["truncated_count"].get<int>() + 1;
        if (entry.encodingReplaced) document["scope"]["encoding_replaced_count"] = document["scope"]["encoding_replaced_count"].get<int>() + 1;
        document["logs"].push_back({{"time", clean(entry.time, secrets)}, {"level", id(entry.level, secrets)},
            {"module", id(entry.module, secrets)}, {"producer", id(entry.producer, secrets)},
            {"instance_id", id(entry.instance, secrets)}, {"message", clean(entry.message, secrets)},
            {"summary", clean(summary, secrets)}, {"truncated", truncated}, {"encoding_replaced", entry.encodingReplaced},
            {"source_schema", schema.toStdString()}, {"event", eventValue(entry.event, secrets)}});
    }
    const auto bytes = QByteArray::fromStdString(document.dump(2, ' ', false, Json::error_handler_t::replace) + '\n');
    // 1000 logs (<32 KiB each), 1000 errors (<32 KiB each) and bounded metadata fit this limit.
    if (bytes.size() > maximumOutputBytes) throw std::runtime_error("DIAGNOSTIC_SIZE");
    const auto root = context.data_root / "diagnostics" / event.toStdString();
    storage::directory(context, root);
    const auto file = root / "diagnostic.json";
    storage::atomicWrite(context, file, bytes, "DIAGNOSTIC", observer, maximumOutputBytes);
    if (storage::read(context, file, maximumOutputBytes) != bytes) throw std::runtime_error("DIAGNOSTIC_READBACK");
    return storage::name(file);
}
}
