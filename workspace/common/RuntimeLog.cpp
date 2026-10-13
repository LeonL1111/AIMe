/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "RuntimeLog.hpp"
#include "JsonSupport.hpp"
#include "WindowsPath.hpp"
#include <Windows.h>
#include <spdlog/async_logger.h>
#include <spdlog/details/thread_pool.h>
#include <spdlog/sinks/base_sink.h>
#include <spdlog/sinks/rotating_file_sink.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <charconv>
#include <condition_variable>
#include <ctime>
#include <iostream>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <utility>

namespace aime::runtime {
namespace {
using Json = detail::Json;
constexpr std::size_t maximumSecrets = 8;
constexpr std::size_t consoleLineLimit = 16384;
constexpr const char *flushLoggerName = "__aime_log_barrier__";
std::string utf8Prefix(std::string_view text, std::size_t limit) {
    auto length = (std::min)(text.size(), limit);
    if (length < text.size())
        while (length && (static_cast<unsigned char>(text[length]) & 0xC0) == 0x80) --length;
    return std::string(text.substr(0, length));
}
const char *levelName(LogLevel level) {
    switch (level) {
    case LogLevel::Debug: return "debug";
    case LogLevel::Info: return "info";
    case LogLevel::Warning: return "warning";
    case LogLevel::Error: return "error";
    }
    throw std::invalid_argument("LOG_LEVEL");
}
std::string timestamp() {
    const auto now = std::chrono::system_clock::now();
    const auto time = std::chrono::system_clock::to_time_t(now);
    std::tm utc{};
    if (gmtime_s(&utc, &time)) throw std::runtime_error("LOG_TIME");
    char output[32]{};
    if (!std::strftime(output, sizeof(output), "%Y-%m-%dT%H:%M:%SZ", &utc)) throw std::runtime_error("LOG_TIME");
    return output;
}
bool slug(std::string_view value, std::size_t maximum) {
    return !value.empty() && value.size() <= maximum && std::all_of(value.begin(), value.end(), [](unsigned char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
    });
}
struct SharedState {
    std::atomic<std::uint64_t> errors{0}, truncated{0}, critical{0};
    mutable std::mutex mutex;
    std::string error;
    std::string last_critical;
    std::vector<std::string> secrets;
    std::mutex channel_mutex;
    std::streambuf *channel = nullptr;
    std::mutex flush_mutex;
    std::condition_variable flushed;
    std::uint64_t flush_sequence = 0;

    std::string redact(std::string_view source) const {
        std::lock_guard lock(mutex); return redactLogText(source, secrets);
    }
    void failure(const std::string &code) {
        ++errors;
        const auto cleaned = Json::parse(Json(redact(code)).dump(-1, ' ', false, Json::error_handler_t::replace)).get<std::string>();
        const auto safe = utf8Prefix(cleaned, 1024);
        { std::lock_guard lock(mutex); error = safe; }
        std::lock_guard lock(channel_mutex);
        if (channel) {
            const auto line = std::string("AIMe RuntimeLog: ") + safe + '\n';
            // This is the original synchronous error channel, never the redirected cerr buffer.
            if (channel->sputn(line.data(), static_cast<std::streamsize>(line.size())) != static_cast<std::streamsize>(line.size())
                    || channel->pubsync() != 0) {
                std::lock_guard errorLock(mutex); error = "LOG_ERROR_CHANNEL_FAILED";
            }
        }
    }
    void notifyFlush(std::uint64_t ticket) {
        { std::lock_guard lock(flush_mutex); flush_sequence = (std::max)(flush_sequence, ticket); }
        flushed.notify_all();
    }
};
class CheckedRotatingSink final : public spdlog::sinks::base_sink<std::mutex> {
public:
    CheckedRotatingSink(RuntimeContext context, fs::path path, const LogOptions &options,
                        std::shared_ptr<SharedState> state)
        : context_(std::move(context)), path_(std::move(path)), count_(options.retained_files),
          bytes_(options.file_bytes), observer_(options.before_write), state_(std::move(state)) {
        checkPaths();
        directory_ = CreateFileW(detail::windowsApiPath(context_.logs_root).c_str(), FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (directory_ == INVALID_HANDLE_VALUE) throw std::runtime_error("LOG_DIRECTORY_LOCK");
        try {
            BY_HANDLE_FILE_INFORMATION info{};
            if (!GetFileInformationByHandle(directory_, &info) || !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                    || (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) throw std::runtime_error("LOG_DIRECTORY_TYPE");
            checkedAbsolutePath(context_.logs_root);
        inner_ = std::make_unique<spdlog::sinks::rotating_file_sink_mt>(detail::windowsApiPath(path_), options.file_bytes, count_ - 1);
        inner_->set_pattern("%v");
        } catch (...) { CloseHandle(directory_); directory_ = INVALID_HANDLE_VALUE; throw; }
    }
    ~CheckedRotatingSink() override {
        inner_.reset();
        if (directory_ != INVALID_HANDLE_VALUE) CloseHandle(directory_);
    }
protected:
    void sink_it_(const spdlog::details::log_msg &message) override {
        if (message.logger_name == spdlog::string_view_t(flushLoggerName)) {
            std::uint64_t ticket = 0;
            const auto parsed = std::from_chars(message.payload.data(), message.payload.data() + message.payload.size(), ticket);
            if (parsed.ec != std::errc{} || parsed.ptr != message.payload.data() + message.payload.size())
                throw std::runtime_error("LOG_FLUSH_TICKET");
            try { inner_->flush(); }
            catch (const std::exception &) {
                state_->failure("LOG_FLUSH_IO_FAILED"); state_->notifyFlush(ticket); return;
            }
            state_->notifyFlush(ticket); return;
        }
        if (fs::file_size(path_) + message.payload.size() + 2 > bytes_) checkPaths();
        if (observer_) observer_();
        inner_->log(message);
        inner_->flush(); // Makes each batch visible without a global spdlog registry or a GUI drain.
    }
    void flush_() override {
        inner_->flush();
    }
private:
    void checkPaths() const {
        for (std::size_t index = 0; index < count_; ++index) {
            const auto value = spdlog::sinks::rotating_file_sink_mt::calc_filename(path_.native(), index);
            requireWritablePath(context_, fs::path(value));
        }
    }
    RuntimeContext context_;
    fs::path path_;
    std::size_t count_;
    std::size_t bytes_;
    std::function<void()> observer_;
    std::shared_ptr<SharedState> state_;
    std::unique_ptr<spdlog::sinks::rotating_file_sink_mt> inner_;
    HANDLE directory_ = INVALID_HANDLE_VALUE;
};
class ConsoleBuffer final : public std::streambuf {
public:
    ConsoleBuffer(RuntimeLog &log, LogLevel level, std::streambuf *mirror)
        : log_(log), level_(level), mirror_(mirror) { pending_.reserve(consoleLineLimit); }
    void finish() { std::lock_guard lock(mutex_); publish(); }
protected:
    std::streamsize xsputn(const char *data, std::streamsize count) override {
        if (count < 0) return 0;
        std::lock_guard lock(mutex_);
        for (std::streamsize index = 0; index < count; ++index) {
            if (data[index] == '\n') publish();
            else if (!overflowed_) {
                if (pending_.size() == consoleLineLimit) { pending_.clear(); overflowed_ = true; continue; }
                pending_.push_back(data[index]);
            }
        }
        return count;
    }
    int_type overflow(int_type value) override {
        if (traits_type::eq_int_type(value, traits_type::eof())) return traits_type::not_eof(value);
        const char ch = traits_type::to_char_type(value);
        return xsputn(&ch, 1) == 1 ? value : traits_type::eof();
    }
    int sync() override {
        // cerr is unit-buffered: publishing on each insertion could split credentials.
        // Complete lines are published by xsputn; the final partial line is emitted at shutdown.
        return 0;
    }
private:
    void publish() {
        if (pending_.empty() && !overflowed_) return;
        if (!pending_.empty() && pending_.back() == '\r') pending_.pop_back();
        if (pending_.find("BEGIN") != std::string::npos && pending_.find("PRIVATE KEY") != std::string::npos) private_key_ = true;
        const auto safe = overflowed_ ? std::string("LOG_CONSOLE_LINE_TRUNCATED")
            : private_key_ ? std::string("[REDACTED PRIVATE KEY]") : log_.redact(pending_);
        (void)log_.write(level_, level_ == LogLevel::Error ? "core.stderr" : "core.stdout", safe, overflowed_);
        if (mirror_) {
            const auto line = safe + '\n';
            if (mirror_->sputn(line.data(), static_cast<std::streamsize>(line.size())) != static_cast<std::streamsize>(line.size())
                    || mirror_->pubsync() != 0) (void)log_.write(LogLevel::Error, "console", "LOG_CONSOLE_MIRROR_FAILED");
        }
        if (pending_.find("END") != std::string::npos && pending_.find("PRIVATE KEY") != std::string::npos) private_key_ = false;
        pending_.clear(); overflowed_ = false;
    }
    RuntimeLog &log_;
    LogLevel level_;
    std::streambuf *mirror_;
    std::mutex mutex_;
    std::string pending_;
    bool private_key_ = false;
    bool overflowed_ = false;
};
}
std::string serializeErrorEvent(const ErrorEvent &event) {
    validateErrorEvent(event);
    const Json value{{"event_id", event.event_id}, {"module", errorName(event.module)}, {"stage", errorName(event.stage)},
        {"code", event.code}, {"native_domain", errorName(event.native_domain)},
        {"native_value", event.native_value ? Json(std::to_string(*event.native_value)) : Json(nullptr)},
        {"state", errorName(event.state)}, {"result", errorName(event.result)}, {"backend", errorName(event.backend)},
        {"parent_event_id", event.parent_event_id}, {"operation_id", event.operation_id}, {"request_id", event.request_id},
        {"occurrence_count", event.occurrence_count}};
    return value.dump();
}
ErrorEvent parseErrorEvent(std::string_view bytes) {
    if (bytes.size() > 2048) throw std::invalid_argument("ERROR_EVENT_SIZE");
    const auto value = detail::objectFromJson(bytes, "ERROR_EVENT");
    detail::keysExactly(value, {"event_id", "module", "stage", "code", "native_domain", "native_value", "state", "result",
        "backend", "parent_event_id", "operation_id", "request_id", "occurrence_count"});
    const auto text = [&value](const char *key) {
        if (!value.at(key).is_string()) throw std::invalid_argument("ERROR_EVENT_TYPE");
        return value.at(key).get<std::string>();
    };
    const auto enumeration = [&text]<class Enum, std::size_t N>(const char *key, const std::array<const char *, N> &names, Enum) {
        const auto name = text(key);
        for (std::size_t index = 0; index < names.size(); ++index)
            if (name == names[index]) return static_cast<Enum>(index);
        throw std::invalid_argument("ERROR_EVENT_ENUM");
    };
    ErrorEvent event;
    event.event_id = text("event_id"); event.code = text("code");
    event.module = enumeration("module", errorModuleNames, ErrorModule{});
    event.stage = enumeration("stage", errorStageNames, ErrorStage{});
    event.native_domain = enumeration("native_domain", nativeErrorDomainNames, NativeErrorDomain{});
    event.state = enumeration("state", errorStateNames, ErrorState{});
    event.result = enumeration("result", errorResultNames, ErrorResult{});
    event.backend = enumeration("backend", inputBackendNames, InputBackend{});
    event.parent_event_id = text("parent_event_id"); event.operation_id = text("operation_id"); event.request_id = text("request_id");
    if (!value.at("native_value").is_null()) {
        const auto native = text("native_value"); std::int64_t number = 0;
        const auto parsed = std::from_chars(native.data(), native.data() + native.size(), number);
        if (parsed.ec != std::errc{} || parsed.ptr != native.data() + native.size() || std::to_string(number) != native)
            throw std::invalid_argument("ERROR_EVENT_NATIVE_VALUE");
        event.native_value = number;
    }
    if (!value.at("occurrence_count").is_number_unsigned()) throw std::invalid_argument("ERROR_EVENT_COUNT");
    event.occurrence_count = value.at("occurrence_count").get<std::uint64_t>();
    validateErrorEvent(event); return event;
}
std::string redactLogText(std::string_view source, const std::vector<std::string> &secrets) {
    if (secrets.size() > maximumSecrets) throw std::invalid_argument("LOG_SECRET_LIMIT");
    if (source.size() > 65536) return "LOG_MESSAGE_TRUNCATED";
    std::string text(source);
    for (const auto &secret : secrets) {
        if (secret.size() < 8 || secret.size() > 256) throw std::invalid_argument("LOG_SECRET_SIZE");
        std::size_t position = 0;
        while ((position = text.find(secret, position)) != std::string::npos) {
            text.replace(position, secret.size(), "[REDACTED]"); position += 10;
        }
    }
    // A linear scanner avoids recursive regex evaluation for long escaped quoted values.
    constexpr std::string_view names[] = {"auth_token", "private_key", "password", "authorization"};
    const auto identifier = [](unsigned char ch) {
        return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_';
    };
    const auto lower = [](unsigned char ch) { return ch >= 'A' && ch <= 'Z' ? ch + ('a' - 'A') : ch; };
    const auto whitespace = [](char ch) { return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n'; };
    std::string output; output.reserve(text.size());
    for (std::size_t index = 0; index < text.size();) {
        auto valueStart = index;
        bool field = false;
        if (!index || !identifier(static_cast<unsigned char>(text[index - 1]))) {
            const bool quotedKey = text[index] == '"';
            const auto keyStart = index + (quotedKey ? 1 : 0);
            for (const auto name : names) {
                if (keyStart + name.size() > text.size()) continue;
                bool same = true;
                for (std::size_t ch = 0; ch < name.size(); ++ch)
                    same &= lower(static_cast<unsigned char>(text[keyStart + ch])) == name[ch];
                if (!same) continue;
                auto end = keyStart + name.size();
                if (quotedKey) { if (end >= text.size() || text[end] != '"') continue; ++end; }
                else if (end < text.size() && identifier(static_cast<unsigned char>(text[end]))) continue;
                while (end < text.size() && whitespace(text[end])) ++end;
                if (end >= text.size() || (text[end] != ':' && text[end] != '=')) continue;
                ++end;
                while (end < text.size() && whitespace(text[end])) ++end;
                valueStart = end; field = true; break;
            }
        }
        if (!field) { output.push_back(text[index++]); continue; }
        auto end = valueStart;
        if (end < text.size() && text[end] == '"') {
            ++end;
            while (end < text.size()) {
                if (text[end] == '\\' && end + 1 < text.size()) { end += 2; continue; }
                if (text[end++] == '"') break;
            }
        } else {
            while (end < text.size() && text[end] != ',' && text[end] != ';' && text[end] != '}'
                    && text[end] != '\r' && text[end] != '\n') ++end;
        }
        output.append(text, index, valueStart - index); output += "[REDACTED]"; index = end;
    }
    text = std::move(output);
    if (text.find("PRIVATE KEY") != std::string::npos) return "[REDACTED PRIVATE KEY]";
    return text;
}
struct RuntimeLog::Impl {
    RuntimeContext context;
    fs::path path;
    Json metadata;
    LogOptions options;
    std::shared_ptr<SharedState> state = std::make_shared<SharedState>();
    std::shared_ptr<spdlog::details::thread_pool> pool;
    std::shared_ptr<spdlog::async_logger> async;
    std::shared_ptr<spdlog::async_logger> barrier;
    std::shared_ptr<spdlog::logger> critical;
    mutable std::mutex submission;
    std::uint64_t flush_ticket = 0;
    struct RepeatedEvent {
        ErrorEvent event;
        std::chrono::steady_clock::time_point written;
    };
    std::vector<RepeatedEvent> repeated;

    Impl(const RuntimeContext &value, const std::string &producer, LogOptions config) : context(value), options(std::move(config)) {
        if (!slug(producer, 32) || producer == flushLoggerName || !slug(context.instance_id, 128) || context.namespace_id.size() > 256
                || context.release_id.size() > 128 || context.build_id.size() > 128
                || options.queue_capacity < 2 || options.queue_capacity > 65536
                || options.file_bytes < 2048 || options.file_bytes > 1024ULL * 1024 * 1024
                || options.retained_files < 2 || options.retained_files > 16
                || options.message_bytes < 16 || options.message_bytes > 65536
                || options.flush_timeout < std::chrono::milliseconds(50)
                || options.flush_timeout > std::chrono::seconds(30)) throw std::invalid_argument("LOG_OPTIONS");
        state->channel = options.error_channel ? options.error_channel : std::cerr.rdbuf();
        requireWritablePath(context, context.logs_root);
        std::error_code error;
        fs::create_directories(context.logs_root, error);
        if (error) throw std::runtime_error("LOG_DIRECTORY_FAILED");
        checkedAbsolutePath(context.logs_root);
        const auto suffix = producer == "desktop" ? "-" + std::to_string(GetCurrentProcessId()) : "";
        path = checkedAbsolutePath(context.logs_root / (producer + "-" + context.instance_id + suffix + ".log"));
        metadata = {{"schema", "aime.v2.log.v2"}, {"producer", producer}, {"instance_id", context.instance_id},
                    {"namespace_id", context.namespace_id}, {"release_id", context.release_id}, {"build_id", context.build_id}};
        if (metadata.dump().size() > 1024) throw std::invalid_argument("LOG_METADATA_SIZE");
        auto sink = std::make_shared<CheckedRotatingSink>(context, path, options, state);
        pool = std::make_shared<spdlog::details::thread_pool>(options.queue_capacity, 1);
        async = std::make_shared<spdlog::async_logger>(producer, sink, pool, spdlog::async_overflow_policy::overrun_oldest);
        barrier = std::make_shared<spdlog::async_logger>(flushLoggerName, sink, pool, spdlog::async_overflow_policy::overrun_oldest);
        critical = std::make_shared<spdlog::logger>(producer + "-critical", sink);
        const auto handler = [state = state](const std::string &message) { state->failure("LOG_IO_FAILED: " + message); };
        async->set_error_handler(handler); critical->set_error_handler(handler); barrier->set_error_handler(handler);
        async->set_level(spdlog::level::trace); critical->set_level(spdlog::level::trace);
        barrier->set_level(spdlog::level::trace);
    }
};
RuntimeLog::RuntimeLog(const RuntimeContext &context, std::string producer, LogOptions options)
    : impl_(std::make_unique<Impl>(context, producer, std::move(options))) {}
RuntimeLog::~RuntimeLog() {
    (void)flush();
    impl_->pool.reset(); // Dedicated pool drains and joins before sinks and error state disappear.
}
const fs::path &RuntimeLog::file() const { return impl_->path; }
std::string RuntimeLog::redact(std::string_view message) const { return impl_->state->redact(message); }
void RuntimeLog::addSecret(std::string_view secret) {
    if (secret.size() < 8 || secret.size() > 256) throw std::invalid_argument("LOG_SECRET_SIZE");
    std::lock_guard lock(impl_->state->mutex);
    auto &secrets = impl_->state->secrets;
    if (std::find(secrets.begin(), secrets.end(), secret) != secrets.end()) return;
    if (secrets.size() == maximumSecrets) secrets.erase(secrets.begin());
    secrets.emplace_back(secret);
}
bool RuntimeLog::refreshSecrets() {
    return refreshSecrets(impl_->context);
}
bool RuntimeLog::refreshSecrets(const RuntimeContext &source) {
    try {
        if (source.namespace_id != impl_->context.namespace_id || source.data_root != impl_->context.data_root)
            throw std::runtime_error("LOG_CREDENTIAL_BOUNDARY");
        requireWritablePath(source, source.credentials_file);
        if (!fs::exists(source.credentials_file)) return true;
        const auto value = detail::objectFromFile(source.credentials_file);
        detail::keysExactly(value, {"schema", "namespace_id", "instance_id", "auth_token"});
        if (value.at("schema") != "aime.v2.credentials.v1" || value.at("namespace_id") != source.namespace_id
                || value.at("instance_id") != source.instance_id || !value.at("auth_token").is_string())
            throw std::runtime_error("LOG_CREDENTIAL_IDENTITY");
        addSecret(value.at("auth_token").get<std::string>()); return true;
    } catch (const std::exception &) { impl_->state->failure("LOG_CREDENTIAL_READ_FAILED"); return false; }
}
bool RuntimeLog::write(LogLevel level, std::string_view module, std::string_view message, bool source_truncated) {
    std::lock_guard lock(impl_->submission);
    return writeRecord(level, module, message, source_truncated, nullptr);
}
bool RuntimeLog::writeEvent(ErrorEvent &source) {
    std::lock_guard lock(impl_->submission);
    try {
        auto event = source;
        validateErrorEvent(event);
        // Identifiers are machine references: reject credentials rather than corrupting their linkage by redaction.
        for (const auto *field : {&event.event_id, &event.parent_event_id, &event.operation_id, &event.request_id, &event.code})
            if (redact(*field) != *field) throw std::invalid_argument("ERROR_EVENT_SECRET");
        const auto now = impl_->options.event_clock ? impl_->options.event_clock() : std::chrono::steady_clock::now();
        const auto same = [&event](const Impl::RepeatedEvent &record) {
            const auto &old = record.event;
            return old.code == event.code && old.module == event.module && old.stage == event.stage && old.backend == event.backend
                && old.native_domain == event.native_domain && old.native_value == event.native_value;
        };
        auto found = std::find_if(impl_->repeated.begin(), impl_->repeated.end(), same);
        const bool unchanged = found != impl_->repeated.end() && found->event.state == event.state && found->event.result == event.result
            && found->event.operation_id == event.operation_id && found->event.request_id == event.request_id
            && found->event.parent_event_id == event.parent_event_id;
        if (unchanged) {
            if (found->event.occurrence_count != (std::numeric_limits<std::uint64_t>::max)()) ++found->event.occurrence_count;
            if (now - found->written < std::chrono::seconds(5)) { source = found->event; return true; }
            event = found->event;
        } else event.occurrence_count = 1;
        const auto level = event.result == ErrorResult::Succeeded || event.result == ErrorResult::Cancelled ? LogLevel::Info : LogLevel::Error;
        if (!writeRecord(level, errorName(event.module), event.code, false, &event)) return false;
        if (found != impl_->repeated.end()) *found = {event, now};
        else {
            if (impl_->repeated.size() == 128) {
                const auto oldest = std::min_element(impl_->repeated.begin(), impl_->repeated.end(),
                    [](const auto &left, const auto &right) { return left.written < right.written; });
                impl_->repeated.erase(oldest);
            }
            impl_->repeated.push_back({event, now});
        }
        source = event; return true;
    } catch (const std::exception &) { impl_->state->failure("LOG_EVENT_INVALID"); return false; }
}
bool RuntimeLog::writeRecord(LogLevel level, std::string_view module, std::string_view message,
        bool source_truncated, const ErrorEvent *event) {
    if (module.empty() || module.size() > 64) { impl_->state->failure("LOG_MODULE_SIZE"); return false; }
    try {
        const auto before = impl_->state->errors.load();
        auto text = redact(message);
        const auto limit = (std::min)(impl_->options.message_bytes, (impl_->options.file_bytes - 1024) / 6);
        const bool truncated = source_truncated || message.size() > 65536 || text.size() > limit;
        if (truncated) { text.resize((std::min)(text.size(), limit)); ++impl_->state->truncated; }
        const bool invalidUtf8 = !text.empty() && !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0);
        auto value = impl_->metadata;
        value["time"] = timestamp(); value["level"] = levelName(level); value["module"] = redact(module);
        value["message"] = std::move(text); value["truncated"] = truncated; value["encoding_replaced"] = invalidUtf8;
        value["overrun_count"] = impl_->pool->overrun_counter();
        value["event"] = event ? Json::parse(serializeErrorEvent(*event)) : Json(nullptr);
        const auto record = value.dump(-1, ' ', false, Json::error_handler_t::replace);
        if (record.size() + 2 > impl_->options.file_bytes) { impl_->state->failure("LOG_RECORD_SIZE"); return false; }
        if (level == LogLevel::Error) {
            ++impl_->state->critical;
            const auto safeMessage = Json::parse(record).at("message").get<std::string>();
            { std::lock_guard errorLock(impl_->state->mutex); impl_->state->last_critical = utf8Prefix(safeMessage, 1024); }
            impl_->critical->log(spdlog::level::err, "{}", record);
        }
        else impl_->async->log(level == LogLevel::Warning ? spdlog::level::warn : level == LogLevel::Debug ? spdlog::level::debug : spdlog::level::info, "{}", record);
        return impl_->state->errors.load() == before;
    } catch (const std::exception &) { impl_->state->failure("LOG_RECORD_FAILED"); return false; }
}
bool RuntimeLog::flush() {
    std::lock_guard submit(impl_->submission);
    if (!impl_->pool) return true;
    auto &state = *impl_->state;
    const auto errors = state.errors.load();
    const auto expected = ++impl_->flush_ticket;
    // The barrier shares the dedicated FIFO, and cannot wait indefinitely for a queue slot.
    // Any displaced record remains visible in overrun_count; ticket identity survives retries.
    impl_->barrier->log(spdlog::level::info, "{}", expected);
    std::unique_lock lock(state.flush_mutex);
    if (!state.flushed.wait_for(lock, impl_->options.flush_timeout, [&] { return state.flush_sequence >= expected; })) {
        lock.unlock(); state.failure("LOG_FLUSH_TIMEOUT"); return false;
    }
    return state.errors.load() == errors;
}
LogHealth RuntimeLog::health() const {
    LogHealth result;
    result.overrun = impl_->pool ? impl_->pool->overrun_counter() : 0;
    result.errors = impl_->state->errors.load(); result.truncated = impl_->state->truncated.load();
    result.critical = impl_->state->critical.load();
    std::lock_guard lock(impl_->state->mutex);
    result.last_error = impl_->state->error; result.last_critical_error = impl_->state->last_critical; return result;
}
struct ConsoleLogBridge::Impl {
    std::streambuf *out = std::cout.rdbuf(), *err = std::cerr.rdbuf();
    ConsoleBuffer output, error;
    Impl(RuntimeLog &log, bool mirror) : output(log, LogLevel::Info, mirror ? out : nullptr), error(log, LogLevel::Error, nullptr) {
        std::cout.rdbuf(&output); std::cerr.rdbuf(&error);
    }
    ~Impl() {
        output.finish(); error.finish(); std::cout.rdbuf(out); std::cerr.rdbuf(err);
    }
};
ConsoleLogBridge::ConsoleLogBridge(RuntimeLog &log, bool mirror_stdout) : impl_(std::make_unique<Impl>(log, mirror_stdout)) {}
ConsoleLogBridge::~ConsoleLogBridge() = default;
}
