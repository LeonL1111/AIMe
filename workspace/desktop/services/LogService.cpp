/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "LogService.hpp"
#include <QPointer>
#include "JsonSupport.hpp"
#include "RuntimeLog.hpp"
#include "WindowsPath.hpp"
#include <Windows.h>
#include <QDateTime>
#include <QMetaObject>
#include <QThread>
#include <QStringDecoder>
#include <QUuid>
#include <algorithm>
#include <array>
#include <stdexcept>
#include <utility>

namespace aime::desktop {
namespace {
using Json = runtime::detail::Json;
constexpr qsizetype maximumLine = 65536;
constexpr DWORD maximumRead = 128 * 1024;
struct Handle {
    HANDLE value = INVALID_HANDLE_VALUE;
    explicit Handle(HANDLE handle) : value(handle) {}
    ~Handle() { if (value != INVALID_HANDLE_VALUE) CloseHandle(value); }
    Handle(const Handle &) = delete;
    Handle &operator=(const Handle &) = delete;
};
bool slug(const std::string &text) {
    return !text.empty() && text.size() <= 128 && std::all_of(text.begin(), text.end(), [](unsigned char ch) {
        return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '-' || ch == '_';
    });
}
void scope(const runtime::RuntimeContext &context, const runtime::fs::path &path, bool worker = false) {
    if (context.logs_root.empty() || !runtime::isWithin(context.logs_root, context.data_root)
            || !runtime::isWithin(path, worker ? context.data_root / "state/benchmarks" : context.logs_root))
        throw std::runtime_error("LOG_READ_BOUNDARY");
    runtime::requireUnprotectedPath(path, context.protected_roots);
    runtime::checkedAbsolutePath(path);
}
void verifyHandle(HANDLE handle, const runtime::fs::path &path, BY_HANDLE_FILE_INFORMATION &info) {
    if (!GetFileInformationByHandle(handle, &info) || info.nNumberOfLinks != 1
            || (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
        throw std::runtime_error("LOG_READ_FILE_TYPE");
    std::array<wchar_t, 32768> finalName{};
    const auto size = GetFinalPathNameByHandleW(handle, finalName.data(), static_cast<DWORD>(finalName.size()), FILE_NAME_NORMALIZED);
    if (!size || size >= finalName.size()) throw std::runtime_error("LOG_READ_FILE_PATH");
    const auto finalPath = runtime::detail::ordinaryWindowsPath(runtime::fs::path(finalName.data()));
    auto expected = path; expected.make_preferred();
    if (_wcsicmp(finalPath.c_str(), expected.c_str())) throw std::runtime_error("LOG_READ_FILE_PATH");
}
std::string stringField(const Json &record, const char *name, std::size_t limit) {
    const auto &value = record.at(name);
    if (!value.is_string()) throw std::runtime_error("LOG_READ_FIELD");
    auto text = value.get<std::string>();
    if (text.size() > limit) throw std::runtime_error("LOG_READ_FIELD_SIZE");
    return text;
}
LogEntry decode(const QByteArray &line, const runtime::RuntimeContext &context,
        const std::string &producer, const std::vector<std::string> &secrets) {
    const auto record = runtime::detail::objectFromJson(std::string_view(line.constData(), static_cast<std::size_t>(line.size())), "LOG_READ");
    const auto schema = stringField(record, "schema", 32);
    if (schema == "aime.v2.log.v1")
        runtime::detail::keysExactly(record, {"schema", "producer", "instance_id", "namespace_id", "release_id", "build_id", "time",
            "level", "module", "message", "truncated", "encoding_replaced", "overrun_count"});
    else if (schema == "aime.v2.log.v2")
        runtime::detail::keysExactly(record, {"schema", "producer", "instance_id", "namespace_id", "release_id", "build_id", "time",
            "level", "module", "message", "truncated", "encoding_replaced", "overrun_count", "event"});
    else throw std::runtime_error("LOG_READ_SCHEMA");
    if (stringField(record, "producer", 32) != producer
            || stringField(record, "instance_id", 128) != context.instance_id
            || stringField(record, "namespace_id", 256) != context.namespace_id
            || stringField(record, "release_id", 128) != context.release_id
            || stringField(record, "build_id", 128) != context.build_id) throw std::runtime_error("LOG_READ_IDENTITY");
    const auto level = stringField(record, "level", 8);
    if (level != "debug" && level != "info" && level != "warning" && level != "error") throw std::runtime_error("LOG_READ_LEVEL");
    const auto time = QString::fromStdString(stringField(record, "time", 32));
    if (time.size() != 20 || !time.endsWith(QLatin1Char('Z')) || !QDateTime::fromString(time, Qt::ISODate).isValid())
        throw std::runtime_error("LOG_READ_TIME");
    if (!record.at("truncated").is_boolean() || !record.at("encoding_replaced").is_boolean()
            || !record.at("overrun_count").is_number_unsigned()) throw std::runtime_error("LOG_READ_FLAGS");
    const auto module = QString::fromStdString(runtime::redactLogText(stringField(record, "module", 64), secrets));
    const auto message = QString::fromStdString(runtime::redactLogText(stringField(record, "message", 65536), secrets));
    if (module.size() > 64 || message.size() > 65536) throw std::runtime_error("LOG_READ_REDACTED_SIZE");
    LogEntry entry{time, QString::fromStdString(level), module,
        QString::fromStdString(producer), QString::fromStdString(context.instance_id),
        message,
        record.at("truncated").get<bool>(), record.at("encoding_replaced").get<bool>()};
    entry.sourceSchema = QString::fromStdString(schema);
    if (schema == "aime.v2.log.v2" && !record.at("event").is_null()) {
        entry.event = runtime::parseErrorEvent(record.at("event").dump());
        if (module != QString::fromLatin1(runtime::errorName(entry.event->module))) throw std::runtime_error("LOG_READ_EVENT_MODULE");
        for (const auto *field : {&entry.event->event_id, &entry.event->parent_event_id, &entry.event->operation_id,
                &entry.event->request_id, &entry.event->code})
            if (runtime::redactLogText(*field, secrets) != *field) throw std::runtime_error("LOG_READ_EVENT_SECRET");
    }
    return entry;
}
LogEntry decodeWorker(const QByteArray &line, const runtime::RuntimeContext &context,
        const std::vector<std::string> &secrets) {
    QStringDecoder decoder(QStringDecoder::Utf8, QStringDecoder::Flag::Stateless);
    const QString text = decoder(line);
    if (decoder.hasError() || text.size() < 25 || text.at(23) != QLatin1Char(' '))
        throw std::runtime_error("LOG_READ_WORKER_RECORD");
    const auto separator = text.indexOf(QLatin1Char(' '), 24);
    const auto time = text.first(23);
    const auto format = QStringLiteral("yyyy-MM-dd HH:mm:ss,zzz");
    const auto parsed = QDateTime::fromString(time, format);
    if (separator < 25 || !parsed.isValid() || parsed.toString(format) != time)
        throw std::runtime_error("LOG_READ_WORKER_RECORD");
    const auto rawLevel = text.sliced(24, separator - 24);
    const auto level = rawLevel == QStringLiteral("CRITICAL") ? QStringLiteral("error") : rawLevel.toLower();
    if (level != QStringLiteral("debug") && level != QStringLiteral("info")
            && level != QStringLiteral("warning") && level != QStringLiteral("error"))
        throw std::runtime_error("LOG_READ_WORKER_LEVEL");
    const auto message = QString::fromStdString(runtime::redactLogText(text.sliced(separator + 1).toStdString(), secrets));
    if (message.size() > 65536) throw std::runtime_error("LOG_READ_REDACTED_SIZE");
    LogEntry entry{time, level, QStringLiteral("benchmark.process"), QStringLiteral("benchmark"),
        QString::fromStdString(context.instance_id), message};
    entry.sourceSchema = QStringLiteral("benchmark.process.v1"); return entry;
}
void addCredentials(const runtime::RuntimeContext &context, std::vector<std::string> &secrets) {
    if (context.credentials_file.empty() || !runtime::fs::exists(context.credentials_file)) return;
    if (!runtime::isWithin(context.credentials_file, context.state_root)
            || !runtime::isWithin(context.state_root, context.data_root)) throw std::runtime_error("LOG_READ_CREDENTIAL_BOUNDARY");
    runtime::requireUnprotectedPath(context.credentials_file, context.protected_roots);
    const auto value = runtime::detail::objectFromFile(context.credentials_file);
    runtime::detail::keysExactly(value, {"schema", "instance_id", "namespace_id", "auth_token"});
    if (value.value("schema", "") != "aime.v2.credentials.v1" || value.value("instance_id", "") != context.instance_id
            || value.value("namespace_id", "") != context.namespace_id)
        throw std::runtime_error("LOG_READ_CREDENTIAL_IDENTITY");
    const auto secret = stringField(value, "auth_token", 256);
    if (secret.size() < 8) throw std::runtime_error("LOG_READ_CREDENTIAL_SIZE");
    if (std::find(secrets.begin(), secrets.end(), secret) == secrets.end()) secrets.push_back(secret);
}
}
struct LogService::State {
    struct Cursor {
        runtime::RuntimeContext context;
        runtime::fs::path path;
        std::string producer;
        DWORD volume = 0, high = 0, low = 0;
        quint64 offset = 0;
        QByteArray partial;
        bool opened = false, discarding = false, enabled = true;
    };
    std::array<Cursor, 3> cursors;
};
struct LogService::Result {
    State state;
    QList<LogEntry> entries;
    quint64 errors = 0, rotations = 0;
    QString error;
};
LogService::LogService(QObject *parent) : QObject(parent), timer_(new QTimer(this)), pool_(new QThreadPool(this)) {
    pool_->setMaxThreadCount(1); timer_->setInterval(200);
    connect(timer_, &QTimer::timeout, this, [this] { poll(); });
}
LogService::~LogService() { timer_->stop(); pool_->waitForDone(); }
void LogService::requireThread() const {
    if (QThread::currentThread() != thread()) throw std::runtime_error("LOG_SERVICE_THREAD");
}
void LogService::bind(const runtime::RuntimeContext &context, const runtime::fs::path &desktopFile) {
    requireThread();
    if (!slug(context.instance_id)) throw std::runtime_error("LOG_READ_INSTANCE");
    scope(context, desktopFile);
    auto state = std::make_unique<State>();
    state->cursors[0].context = context; state->cursors[0].path = desktopFile; state->cursors[0].producer = "desktop";
    state->cursors[1].context = context; state->cursors[1].path = context.logs_root / ("core-" + context.instance_id + ".log");
    state->cursors[1].producer = "core";
    state->cursors[1].enabled = false;
    state->cursors[2].enabled = false;
    scope(context, state->cursors[1].path);
    state_ = std::move(state); ++generation_; error_.clear();
    if (!paused_) timer_->start();
    QPointer<LogService> guard(this);
    emit changed(); if (guard) poll();
}
void LogService::setCoreContext(const runtime::RuntimeContext &context) {
    requireThread();
    if (!state_) return;
    const auto &owner = state_->cursors[0].context;
    if (!slug(context.instance_id) || context.namespace_id != owner.namespace_id || context.data_root != owner.data_root
            || context.logs_root != owner.logs_root || context.release_id != owner.release_id
            || (owner.artifact_origin != "dev" && context.build_id != owner.build_id))
        throw std::runtime_error("LOG_READ_CORE_BOUNDARY");
    const auto path = context.logs_root / ("core-" + context.instance_id + ".log"); scope(context, path);
    if (state_->cursors[1].enabled && state_->cursors[1].context.instance_id == context.instance_id
            && state_->cursors[1].context.build_id == context.build_id) return;
    State::Cursor cursor; cursor.context = context; cursor.path = path; cursor.producer = "core";
    state_->cursors[1] = std::move(cursor); ++generation_;
    QPointer<LogService> guard(this);
    emit changed(); if (guard) poll();
}
void LogService::awaitCoreIdentity() {
    requireThread(); if (!state_) return;
    state_->cursors[1].enabled = false; state_->cursors[2].enabled = false; ++generation_; emit changed();
}
void LogService::setWorkerSession(const runtime::RuntimeContext &context, const QString &sessionId) {
    requireThread();
    if (!state_) return;
    if (sessionId.isEmpty()) {
        if (!state_->cursors[2].enabled) return;
        state_->cursors[2].enabled = false; ++generation_; emit changed(); return;
    }
    const auto &owner = state_->cursors[0].context;
    const QUuid id(sessionId);
    if (id.isNull() || id.toString(QUuid::WithoutBraces) != sessionId || !slug(context.instance_id)
            || context.namespace_id != owner.namespace_id || context.data_root != owner.data_root
            || context.logs_root != owner.logs_root || context.release_id != owner.release_id || context.build_id != owner.build_id)
        throw std::runtime_error("LOG_READ_WORKER_BOUNDARY");
    const auto path = context.data_root / "state/benchmarks" / sessionId.toStdString() / "process.log";
    scope(context, path, true);
    const auto &previous = state_->cursors[2];
    if (previous.enabled && previous.path == path && previous.context.instance_id == context.instance_id) return;
    State::Cursor cursor; cursor.context = context; cursor.path = path; cursor.producer = "benchmark";
    state_->cursors[2] = std::move(cursor); ++generation_;
    QPointer<LogService> guard(this);
    emit changed(); if (guard) poll();
}
void LogService::setPaused(bool paused) {
    requireThread(); if (paused_ == paused) return;
    paused_ = paused;
    if (paused_) { timer_->stop(); ++generation_; }
    else if (state_) { timer_->start(); poll(); }
    emit changed();
}
bool LogService::isPaused() const { return paused_; }
quint64 LogService::errorCount() const { return errors_; }
quint64 LogService::rotationCount() const { return rotations_; }
QString LogService::stateText() const {
    if (!state_) return tr("等待有效日志目录");
    if (!error_.isEmpty()) return tr("读取失败：%1；错误 %2；轮转 %3").arg(error_).arg(errors_).arg(rotations_);
    return tr("%1；读取错误 %2；轮转 %3；磁盘日志由各进程持续写入")
        .arg(paused_ ? tr("显示已暂停") : tr("每 200 ms 增量读取")).arg(errors_).arg(rotations_)
        + (state_->cursors[1].enabled ? QString{} : tr("；等待 Core 身份确认"));
}
void LogService::poll(bool terminal) {
    requireThread(); if (!state_ || running_ || (paused_ && !terminal)) return;
    running_ = true;
    const auto generation = generation_;
    pool_->start([this, state = *state_, generation]() mutable {
        auto result = read(std::move(state));
        QMetaObject::invokeMethod(this, [this, result = std::move(result), generation]() mutable {
            finished(std::move(result), generation);
        }, Qt::QueuedConnection);
    });
}
void LogService::finished(Result result, quint64 generation) {
    requireThread(); running_ = false;
    if (generation != generation_) { poll(); return; }
    *state_ = std::move(result.state); errors_ += result.errors; rotations_ += result.rotations;
    const bool newError = !result.error.isEmpty() && result.error != error_;
    error_ = result.error;
    QPointer<LogService> guard(this);
    if (!result.entries.isEmpty()) emit batchReady(result.entries);
    if (!guard) return;
    emit changed();
    if (guard && newError) emit errorOccurred(result.error);
}
LogService::Result LogService::read(State state) {
    Result result; result.state = std::move(state);
    std::vector<std::string> secrets;
    try { for (const auto &cursor : result.state.cursors) if (cursor.enabled) addCredentials(cursor.context, secrets); }
    catch (const std::exception &) { ++result.errors; result.error = QStringLiteral("LOG_READ_CREDENTIALS"); return result; }
    for (std::size_t source = 0; source < result.state.cursors.size(); ++source) {
        auto &cursor = result.state.cursors[source];
        if (!cursor.enabled) continue;
        try {
            scope(cursor.context, cursor.path, cursor.producer == "benchmark");
            Handle input(CreateFileW(runtime::detail::windowsApiPath(cursor.path).c_str(), GENERIC_READ,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
            if (input.value == INVALID_HANDLE_VALUE) {
                const auto code = GetLastError();
                if (code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND) continue;
                throw std::runtime_error("LOG_READ_OPEN");
            }
            BY_HANDLE_FILE_INFORMATION info = {}; verifyHandle(input.value, cursor.path, info);
            const auto size = (static_cast<quint64>(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
            if (cursor.opened && (cursor.volume != info.dwVolumeSerialNumber || cursor.high != info.nFileIndexHigh
                    || cursor.low != info.nFileIndexLow || size < cursor.offset)) {
                ++result.rotations; cursor.offset = 0; cursor.partial.clear(); cursor.discarding = false;
            }
            cursor.opened = true; cursor.volume = info.dwVolumeSerialNumber; cursor.high = info.nFileIndexHigh; cursor.low = info.nFileIndexLow;
            LARGE_INTEGER offset = {}; offset.QuadPart = static_cast<LONGLONG>(cursor.offset);
            if (!SetFilePointerEx(input.value, offset, nullptr, FILE_BEGIN)) throw std::runtime_error("LOG_READ_SEEK");
            QByteArray bytes(maximumRead, '\0'); DWORD count = 0;
            if (!ReadFile(input.value, bytes.data(), maximumRead, &count, nullptr)) throw std::runtime_error("LOG_READ_IO");
            cursor.offset += count;
            for (DWORD index = 0; index < count; ++index) {
                const auto ch = bytes.at(index);
                if (ch == '\n') {
                    if (!cursor.discarding && !cursor.partial.isEmpty()) {
                        try { result.entries.append(cursor.producer == "benchmark"
                            ? decodeWorker(cursor.partial, cursor.context, secrets)
                            : decode(cursor.partial, cursor.context, cursor.producer, secrets)); }
                        catch (const std::exception &) { ++result.errors; result.error = QStringLiteral("LOG_READ_RECORD"); }
                    }
                    cursor.partial.clear(); cursor.discarding = false;
                } else if (!cursor.discarding) {
                    if (cursor.partial.size() == maximumLine) {
                        cursor.partial.clear(); cursor.discarding = true;
                        ++result.errors; result.error = QStringLiteral("LOG_READ_LINE_SIZE");
                    } else cursor.partial.append(ch);
                }
            }
        } catch (const std::exception &) { ++result.errors; result.error = QStringLiteral("LOG_READ_IO_OR_BOUNDARY"); }
    }
    return result;
}
}
