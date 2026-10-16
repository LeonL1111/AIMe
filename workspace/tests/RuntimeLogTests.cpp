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
#include <objbase.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <fstream>
#include <future>
#include <iostream>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <thread>

namespace rt = aime::runtime;
using rt::detail::Json;
void require(bool condition, const char *code) { if (!condition) throw std::runtime_error(code); }
rt::RuntimeContext fixture(const std::string &name) {
    GUID guid{}; require(SUCCEEDED(CoCreateGuid(&guid)), "FIXTURE_GUID");
    wchar_t id[40]{}; require(StringFromGUID2(guid, id, 40) != 0, "FIXTURE_GUID_TEXT");
    rt::RuntimeContext context;
    context.mode = "dev"; context.namespace_id = "dev:log-tests:" + name; context.instance_id = "log-test-instance";
    context.build_id = rt::sha256Text("log fixture"); context.release_id = "";
    context.package_root = rt::currentExecutable().parent_path();
    context.data_root = rt::checkedAbsolutePath(rt::fs::path(AIME_LOG_FIXTURE_ROOT) / rt::fs::path(id));
    context.logs_root = context.data_root / "logs";
    context.state_root = context.data_root / "state";
    context.credentials_file = context.state_root / "credentials.json";
    return context;
}
std::vector<Json> records(const rt::RuntimeContext &context, std::string *raw = nullptr) {
    std::vector<Json> result;
    for (const auto &entry : rt::fs::directory_iterator(context.logs_root)) {
        if (entry.path().extension() != ".log") continue;
        std::ifstream stream(entry.path(), std::ios::binary); require(bool(stream), "LOG_READ");
        std::string line;
        while (std::getline(stream, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (raw) *raw += line + '\n';
            const auto value = rt::detail::objectFromJson(line);
            require(value.at("schema") == "aime.v2.log.v2" && value.contains("event"), "LOG_SCHEMA"); result.push_back(value);
        }
        require(stream.eof(), "LOG_READ_FAILED");
    }
    return result;
}
void normalizationSecretsAndConsole() {
    auto context = fixture("privacy"); std::stringbuf errorChannel;
    rt::LogOptions options; options.error_channel = &errorChannel;
    rt::RuntimeLog log(context, "test", options);
    require(!MoveFileW(rt::detail::windowsApiPath(context.logs_root).c_str(),
        rt::detail::windowsApiPath(context.data_root / "moved-logs").c_str()), "ACTIVE_LOG_DIRECTORY_MOVED");
    rt::requireWritablePath(context, context.state_root); rt::fs::create_directories(context.state_root);
    rt::writeRuntimeJson(context, context.credentials_file,
        Json{{"schema", "aime.v2.credentials.v1"}, {"namespace_id", context.namespace_id},
             {"instance_id", context.instance_id}, {"auth_token", "fixture-exact-auth-token"}}.dump());
    require(log.refreshSecrets(), "SECRET_LOAD");
    require(log.write(rt::LogLevel::Info, "privacy", "raw fixture-exact-auth-token and auth_token=unknown-secret"), "LOG_POST");
    require(log.write(rt::LogLevel::Info, "privacy", "Authorization: Bearer unknown-bearer-token with spaces"), "LOG_BEARER");
    require(log.write(rt::LogLevel::Info, "privacy", Json{{"auth_token", "prefix\"private-tail"},
        {"password", "quoted\\password-tail"}, {"private_key", "value\"key-tail"}}.dump()), "LOG_ESCAPED_FIELD");
    require(log.write(rt::LogLevel::Info, "privacy", "{\"AuTh_ToKeN\"\n:\n\"multiline-token-tail\", \"password\"\r\n :\t\"case-sensitive-tail\"}"), "LOG_MULTILINE_FIELD");
    require(log.write(rt::LogLevel::Warning, "unicode", "中文日志\n第二行"), "LOG_UTF8");
    require(log.write(rt::LogLevel::Info, "encoding", std::string("broken \xff", 8)), "LOG_ENCODING");
    {
        rt::ConsoleLogBridge bridge(log);
        std::cout << "split " << "message" << std::endl;
        std::cerr << "credential fixture-exact-" << "auth-token" << std::endl;
        std::cout << std::string(16380, 'x') << "fixture-exact-auth-token" << '\n';
        std::cout << "-----BEGIN PRIVATE KEY-----\nsecret-body\n-----END PRIVATE KEY-----\n";
        std::cout << "{\"auth_token\":\"" << std::string(16000, 'a') << "\"}\n";
        std::cout << "after long quoted field\n";
    }
    require(log.flush(), "LOG_FLUSH");
    std::string raw; const auto values = records(context, &raw);
    require(raw.find("fixture-exact-auth-token") == std::string::npos && raw.find("unknown-secret") == std::string::npos
        && raw.find("secret-body") == std::string::npos && raw.find("unknown-bearer-token") == std::string::npos
        && raw.find("fixture-exact-") == std::string::npos && raw.find("private-tail") == std::string::npos
        && raw.find("password-tail") == std::string::npos && raw.find("key-tail") == std::string::npos
        && raw.find("multiline-token-tail") == std::string::npos && raw.find("case-sensitive-tail") == std::string::npos, "LOG_SECRET_LEAK");
    bool split = false, replaced = false, unicode = false, afterLong = false;
    for (const auto &value : values) {
        split |= value.at("message") == "split message";
        replaced |= value.at("encoding_replaced").get<bool>();
        unicode |= value.at("message") == "中文日志\n第二行";
        afterLong |= value.at("message") == "after long quoted field";
        require(value.at("instance_id") == context.instance_id && value.at("namespace_id") == context.namespace_id, "LOG_IDENTITY");
    }
    require(split && replaced && unicode && afterLong, "LOG_CONTENT"); require(log.health().errors == 0, "LOG_UNEXPECTED_ERROR");
}
void boundedRotationAndTruncation() {
    const auto context = fixture("rotation"); rt::LogOptions options;
    options.file_bytes = 2048; options.retained_files = 5; options.message_bytes = 256; options.queue_capacity = 128;
    rt::RuntimeLog log(context, "test", options);
    for (int index = 0; index < 100; ++index) require(log.write(rt::LogLevel::Info, "rotation", "row " + std::to_string(index) + std::string(100, 'x')), "ROTATE_WRITE");
    require(log.flush(), "ROTATE_BEFORE_CRITICAL");
    require(log.write(rt::LogLevel::Error, "critical", std::string(70000, 'z')), "TRUNCATE_WRITE");
    require(log.flush(), "ROTATE_FLUSH");
    std::size_t count = 0;
    for (const auto &entry : rt::fs::directory_iterator(context.logs_root)) {
        ++count; require(rt::fs::file_size(entry.path()) <= options.file_bytes, "ROTATE_FILE_LIMIT");
    }
    require(count > 1 && count <= 5, "ROTATE_RETENTION");
    require(log.health().truncated == 1, "TRUNCATION_COUNTER");
    bool critical = false;
    for (const auto &value : records(context)) critical |= value.at("level") == "error" && value.at("truncated") == true;
    require(critical, "CRITICAL_MISSING");
}
void queuePressureAndCritical() {
    const auto context = fixture("pressure"); rt::LogOptions options; options.queue_capacity = 4;
    std::mutex mutex; std::condition_variable changed; bool entered = false, release = false;
    options.before_write = [&] {
        std::unique_lock lock(mutex);
        if (entered) return;
        entered = true; changed.notify_all(); changed.wait(lock, [&] { return release; });
    };
    rt::RuntimeLog log(context, "test", options);
    struct Release {
        std::mutex &mutex; std::condition_variable &changed; bool &release;
        ~Release() { { std::lock_guard lock(mutex); release = true; } changed.notify_all(); }
    } releaseGuard{mutex, changed, release};
    require(log.write(rt::LogLevel::Info, "pressure", "first"), "PRESSURE_FIRST");
    { std::unique_lock lock(mutex); require(changed.wait_for(lock, std::chrono::seconds(3), [&] { return entered; }), "PRESSURE_TIMEOUT"); }
    for (int index = 0; index < 200; ++index) require(log.write(rt::LogLevel::Info, "pressure", std::to_string(index)), "PRESSURE_POST");
    require(log.health().overrun > 0, "OVERRUN_NOT_REPORTED");
    { std::lock_guard lock(mutex); release = true; } changed.notify_all();
    require(log.write(rt::LogLevel::Error, "critical", "critical survives a full queue"), "CRITICAL_WRITE");
    require(log.flush(), "PRESSURE_FLUSH");
    bool found = false;
    for (const auto &value : records(context)) found |= value.at("message") == "critical survives a full queue";
    require(found, "CRITICAL_DROPPED");
}
void ioFailureAndPermission() {
    auto context = fixture("failure"); std::stringbuf errorChannel; std::atomic<bool> fail{false};
    rt::LogOptions options; options.error_channel = &errorChannel;
    options.before_write = [&] { if (fail.load()) throw std::runtime_error("No space left on device"); };
    rt::RuntimeLog log(context, "test", options);
    fail = true; require(!log.write(rt::LogLevel::Error, "disk", "critical failure"), "DISK_FAILURE_SILENT");
    require(log.health().errors > 0 && log.health().last_error.find("LOG_IO_FAILED") != std::string::npos, "DISK_STATUS_MISSING");
    require(errorChannel.str().find("No space left on device") != std::string::npos, "SYNC_ERROR_MISSING");
    fail = false; require(log.write(rt::LogLevel::Error, "disk", "recovered"), "DISK_RECOVERY"); require(log.flush(), "DISK_FLUSH");
    const auto deniedContext = fixture("denied"); rt::fs::create_directories(deniedContext.logs_root);
    const auto deniedFile = deniedContext.logs_root / "test-log-test-instance.log";
    HANDLE handle = CreateFileW(rt::detail::windowsApiPath(deniedFile).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    require(handle != INVALID_HANDLE_VALUE, "DENIED_FIXTURE");
    bool rejected = false;
    try { rt::RuntimeLog denied(deniedContext, "test"); }
    catch (const std::exception &) { rejected = true; }
    require(CloseHandle(handle) != 0, "DENIED_HANDLE_CLOSE"); require(rejected, "DENIED_OPEN_ACCEPTED");
    auto outside = context; outside.logs_root = context.data_root.parent_path() / "outside-logs";
    rejected = false;
    try { rt::RuntimeLog denied(outside, "test"); }
    catch (const std::exception &) { rejected = true; }
    require(rejected && !rt::fs::exists(outside.logs_root), "LOG_BOUNDARY_ACCEPTED");
}
void flushDeadlinesAndRetryTickets() {
    const auto context = fixture("flush-retry"); rt::LogOptions options;
    options.queue_capacity = 4; options.flush_timeout = std::chrono::milliseconds(150);
    std::mutex mutex; std::condition_variable changed; int entered = 0; bool releaseFirst = false, releaseSecond = false;
    options.before_write = [&] {
        std::unique_lock lock(mutex);
        ++entered; changed.notify_all();
        if (entered == 1) changed.wait(lock, [&] { return releaseFirst; });
        if (entered == 2) changed.wait(lock, [&] { return releaseSecond; });
    };
    std::stringbuf errorChannel; options.error_channel = &errorChannel;
    rt::RuntimeLog log(context, "test", options);
    struct Release {
        std::mutex &mutex; std::condition_variable &changed; bool &first, &second;
        ~Release() { { std::lock_guard lock(mutex); first = true; second = true; } changed.notify_all(); }
    } release{mutex, changed, releaseFirst, releaseSecond};
    require(log.write(rt::LogLevel::Info, "flush", "first"), "FLUSH_FIRST");
    { std::unique_lock lock(mutex); require(changed.wait_for(lock, std::chrono::seconds(2), [&] { return entered == 1; }), "FLUSH_ENTER"); }
    require(!log.flush(), "FLUSH_TIMEOUT_SILENT");
    require(log.write(rt::LogLevel::Info, "flush", "after old timed-out barrier"), "FLUSH_SECOND");
    std::promise<void> started;
    auto retry = std::async(std::launch::async, [&] { started.set_value(); return log.flush(); });
    started.get_future().wait();
    require(retry.wait_for(std::chrono::milliseconds(30)) == std::future_status::timeout, "FLUSH_RETRY_NOT_WAITING");
    { std::lock_guard lock(mutex); releaseFirst = true; } changed.notify_all();
    { std::unique_lock lock(mutex); require(changed.wait_for(lock, std::chrono::seconds(2), [&] { return entered == 2; }), "FLUSH_SECOND_ENTER"); }
    require(!retry.get(), "OLD_BARRIER_CONFIRMED_NEW_FLUSH");
    auto begin = std::chrono::steady_clock::now();
    require(!log.flush(), "FLUSH_RETRY_TIMEOUT_SILENT");
    require(std::chrono::steady_clock::now() - begin < std::chrono::seconds(2), "FLUSH_RETRY_UNBOUNDED");
    for (int index = 0; index < 10; ++index) require(log.write(rt::LogLevel::Info, "flush", "queued"), "FLUSH_FILL");
    begin = std::chrono::steady_clock::now();
    require(!log.flush(), "FULL_QUEUE_TIMEOUT_SILENT");
    require(std::chrono::steady_clock::now() - begin < std::chrono::seconds(2), "FLUSH_QUEUE_UNBOUNDED");
    require(log.health().overrun > 0 && log.health().last_error == "LOG_FLUSH_TIMEOUT", "FLUSH_HEALTH");
    { std::lock_guard lock(mutex); releaseSecond = true; } changed.notify_all();
    require(log.flush(), "FLUSH_RECOVERY");
    bool second = false;
    for (const auto &value : records(context)) second |= value.at("message") == "after old timed-out barrier";
    require(second, "FLUSH_RECOVERY_RECORD");
}
void structuredEventsAndAggregation() {
    const auto context = fixture("events"); std::stringbuf errorChannel;
    auto now = std::chrono::steady_clock::time_point{};
    rt::LogOptions options; options.error_channel = &errorChannel; options.event_clock = [&] { return now; };
    rt::RuntimeLog log(context, "test", options); log.addSecret("private-event-token");
    rt::ErrorEvent event;
    event.event_id = "first-event"; event.module = rt::ErrorModule::Input; event.stage = rt::ErrorStage::Dispatch;
    event.code = "INPUT_DISPATCH_FAILED"; event.native_domain = rt::NativeErrorDomain::IbInputSimulator;
    event.native_value = -7; event.backend = rt::InputBackend::Logitech; event.operation_id = "operation-one";
    event.request_id = "request-one"; event.parent_event_id = "initialization-event";
    require(log.writeEvent(event), "EVENT_FIRST");
    event.event_id = "duplicate-event";
    for (int index = 0; index < 10; ++index) require(log.writeEvent(event), "EVENT_DUPLICATE");
    require(event.event_id == "first-event" && event.occurrence_count == 11, "EVENT_CANONICAL_ID_NOT_RETURNED");
    now += std::chrono::milliseconds(4999); require(log.writeEvent(event), "EVENT_BEFORE_DEADLINE");
    require(log.flush(), "EVENT_FLUSH"); auto values = records(context);
    require(values.size() == 1 && values.front().at("event").at("occurrence_count") == 1, "EVENT_RATE_LIMIT");
    now += std::chrono::milliseconds(1); require(log.writeEvent(event), "EVENT_SUMMARY");
    event.event_id = "recovered-event"; event.state = rt::ErrorState::Ready; event.result = rt::ErrorResult::Succeeded;
    require(log.writeEvent(event), "EVENT_STATE_CHANGE"); require(log.flush(), "EVENT_STATE_FLUSH");
    values = records(context); require(values.size() == 3, "EVENT_STATE_DELAYED");
    const auto &summary = values.at(1).at("event");
    require(summary.at("event_id") == "first-event" && summary.at("occurrence_count") == 13, "EVENT_SUMMARY_ID_COUNT");
    require(summary.at("native_domain") == "IbInputSimulator" && summary.at("native_value") == "-7", "EVENT_NATIVE_CHANGED");
    require(summary.at("request_id") == "request-one" && summary.at("parent_event_id") == "initialization-event", "EVENT_LINK_CHANGED");
    require(values.at(2).at("event").at("event_id") == "recovered-event", "EVENT_RECOVERY_ID");
    event.state = rt::ErrorState::Failed; event.result = rt::ErrorResult::Failed;
    event.native_domain = rt::NativeErrorDomain::NTSTATUS; event.native_value = 3221225781LL;
    require(rt::parseErrorEvent(rt::serializeErrorEvent(event)).native_value == event.native_value, "EVENT_NATIVE_ROUNDTRIP");
    auto invalid = event; invalid.event_id = "private-event-token"; require(!log.writeEvent(invalid), "EVENT_SECRET_ACCEPTED");
    invalid = event; invalid.stage = static_cast<rt::ErrorStage>(999); require(!log.writeEvent(invalid), "EVENT_ENUM_ACCEPTED");
    invalid = event; invalid.native_domain = rt::NativeErrorDomain::None; require(!log.writeEvent(invalid), "EVENT_NATIVE_DOMAIN_ACCEPTED");
    invalid = event; invalid.code = "vendor exception C:/Users/private"; require(!log.writeEvent(invalid), "EVENT_TEXT_ACCEPTED");
    require(log.write(rt::LogLevel::Info, "ordinary", "password=private-value"), "EVENT_ORDINARY"); require(log.flush(), "EVENT_FINAL_FLUSH");
    std::string raw; values = records(context, &raw);
    require(values.back().at("event").is_null() && raw.find("private-value") == std::string::npos
        && raw.find("private-event-token") == std::string::npos, "EVENT_SECRET_LEAK");
    for (const auto *field : {"extra", "native_value", "state", "occurrence_count"}) {
        auto bad = Json::parse(rt::serializeErrorEvent(event));
        if (std::string(field) == "extra") bad[field] = true;
        else if (std::string(field) == "native_value") bad[field] = 3221225781LL;
        else if (std::string(field) == "state") bad[field] = "unknown";
        else bad[field] = 0;
        bool rejected = false; try { (void)rt::parseErrorEvent(bad.dump()); } catch (const std::exception &) { rejected = true; }
        require(rejected, "EVENT_MALFORMED_ACCEPTED");
    }
}
void structuredEventCapacityAndRecovery() {
    const auto context = fixture("event-capacity"); std::stringbuf errorChannel; bool fail = true;
    rt::LogOptions options; options.error_channel = &errorChannel;
    options.event_clock = [] { return std::chrono::steady_clock::time_point{}; };
    options.before_write = [&] { if (fail) throw std::runtime_error("event IO failure"); };
    rt::RuntimeLog log(context, "test", options);
    rt::ErrorEvent event; event.event_id = "capacity-event"; event.code = "INPUT_DEVICE_OPEN_FAILED";
    event.module = rt::ErrorModule::Input; event.native_domain = rt::NativeErrorDomain::Win32; event.native_value = 5;
    require(!log.writeEvent(event) && log.health().errors > 0, "EVENT_IO_FAILURE_HIDDEN");
    fail = false; require(log.writeEvent(event), "EVENT_IO_RETRY_SUPPRESSED");
    for (int index = 0; index < 129; ++index) {
        event.native_value = 100 + index; event.event_id = "capacity-" + std::to_string(index);
        require(log.writeEvent(event), "EVENT_CAPACITY_WRITE");
    }
    event.native_value = 5; event.event_id = "capacity-revisit"; require(log.writeEvent(event), "EVENT_CAPACITY_EVICTION");
    require(log.flush(), "EVENT_CAPACITY_FLUSH"); const auto values = records(context);
    require(values.size() == 131 && values.back().at("event").at("event_id") == "capacity-revisit", "EVENT_CAPACITY_UNBOUNDED");
}
int main() {
    try {
        normalizationSecretsAndConsole(); boundedRotationAndTruncation(); queuePressureAndCritical(); ioFailureAndPermission();
        flushDeadlinesAndRetryTickets();
        structuredEventsAndAggregation(); structuredEventCapacityAndRecovery();
        std::cout << "RuntimeLogTests passed: privacy, UTF8, console, rotation, pressure, critical, IO failure, access and boundary\n";
        return 0;
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
