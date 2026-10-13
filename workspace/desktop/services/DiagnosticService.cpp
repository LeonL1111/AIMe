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
bool DiagnosticService::exportSelected(const runtime::RuntimeContext &context, const QList<PresentedError> &errors,
        const QList<LogEntry> &selected) {
    if (QThread::currentThread() != thread()) throw std::logic_error("DIAGNOSTIC_THREAD");
    if (busy_) return false;
    if (errors.size() > 64 || selected.size() > LogModel::maximumEntries) { emit failed(QStringLiteral("DIAGNOSTIC_LIMIT")); return false; }
    busy_ = true;
    pool_->start(QRunnable::create([this, context, errors, selected] {
        QString output, error;
        try { output = write(context, errors, selected); }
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
        const QList<LogEntry> &selected, const storage::WriteObserver &observer) {
    if (errors.size() > 64 || selected.size() > LogModel::maximumEntries || context.components.size() > 64)
        throw std::runtime_error("DIAGNOSTIC_LIMIT");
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
    Json document = {{"schema", "aime.v2.diagnostic.v2"}, {"event_id", event.toStdString()},
        {"created_at", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs).toStdString()},
        {"identity", {{"app_version", field(context.app_version)}, {"runtime_id", field(context.runtime_id)},
            {"qt_version", qVersion()}, {"msvc_version", _MSC_FULL_VER},
            {"build_id", field(context.build_id)}, {"release_id", field(context.release_id)},
            {"namespace_id", field(context.namespace_id)}, {"instance_id", field(context.instance_id)}, {"mode", field(context.mode)}}},
        {"components", Json::object()}, {"dependency_hashes", Json::object()}, {"errors", Json::array()}, {"selected_logs", Json::array()}};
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
        document["selected_logs"].push_back({{"time", clean(entry.time, secrets)}, {"level", id(entry.level, secrets)},
            {"module", id(entry.module, secrets)}, {"producer", id(entry.producer, secrets)},
            {"instance_id", id(entry.instance, secrets)}, {"message", clean(entry.message, secrets)},
            {"truncated", entry.truncated || entry.message.size() > 2048}, {"encoding_replaced", entry.encodingReplaced},
            {"source_schema", schema.toStdString()}, {"event", eventValue(entry.event, secrets)}});
    }
    const auto bytes = QByteArray::fromStdString(document.dump(2, ' ', false, Json::error_handler_t::replace) + '\n');
    if (bytes.size() > 1024 * 1024) throw std::runtime_error("DIAGNOSTIC_SIZE");
    const auto root = context.data_root / "diagnostics" / event.toStdString();
    storage::directory(context, root);
    const auto file = root / "diagnostic.json";
    storage::atomicWrite(context, file, bytes, "DIAGNOSTIC", observer);
    if (storage::read(context, file) != bytes) throw std::runtime_error("DIAGNOSTIC_READBACK");
    return storage::name(file);
}
}
