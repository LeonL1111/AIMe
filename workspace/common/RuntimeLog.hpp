/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once
#include "RuntimeContext.hpp"
#include "ErrorCode.hpp"
#include <cstddef>
#include <cstdint>
#include <chrono>
#include <functional>
#include <memory>
#include <streambuf>
#include <string>
#include <string_view>

namespace aime::runtime {
std::string redactLogText(std::string_view message, const std::vector<std::string> &secrets = {});
enum class LogLevel { Debug, Info, Warning, Error };
struct LogHealth {
    std::uint64_t overrun = 0;
    std::uint64_t errors = 0;
    std::uint64_t truncated = 0;
    std::uint64_t critical = 0;
    std::string last_error;
    std::string last_critical_error;
};
struct LogOptions {
    std::size_t queue_capacity = 8192;
    std::size_t file_bytes = 10 * 1024 * 1024;
    std::size_t retained_files = 5; // Includes the active file.
    std::size_t message_bytes = 16384;
    std::chrono::milliseconds flush_timeout{5000};
    // An IO fault/delay observer for deterministic validation; production leaves it empty.
    std::function<void()> before_write;
    std::streambuf *error_channel = nullptr;
    std::function<std::chrono::steady_clock::time_point()> event_clock;
};
class RuntimeLog final {
public:
    RuntimeLog(const RuntimeContext &context, std::string producer, LogOptions options = {});
    ~RuntimeLog();
    RuntimeLog(const RuntimeLog &) = delete;
    RuntimeLog &operator=(const RuntimeLog &) = delete;
    RuntimeLog(RuntimeLog &&) = delete;
    RuntimeLog &operator=(RuntimeLog &&) = delete;
    bool write(LogLevel level, std::string_view module, std::string_view message, bool source_truncated = false);
    // On success, returns the canonical event identity/count through event, including suppressed repetitions.
    bool writeEvent(ErrorEvent &event);
    bool flush();
    bool refreshSecrets();
    bool refreshSecrets(const RuntimeContext &source);
    void addSecret(std::string_view secret);
    std::string redact(std::string_view message) const;
    LogHealth health() const;
    const fs::path &file() const;
private:
    bool writeRecord(LogLevel level, std::string_view module, std::string_view message,
        bool source_truncated, const ErrorEvent *event);
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
class ConsoleLogBridge final {
public:
    explicit ConsoleLogBridge(RuntimeLog &log, bool mirror_stdout = false);
    ~ConsoleLogBridge();
    ConsoleLogBridge(const ConsoleLogBridge &) = delete;
    ConsoleLogBridge &operator=(const ConsoleLogBridge &) = delete;
    ConsoleLogBridge(ConsoleLogBridge &&) = delete;
    ConsoleLogBridge &operator=(ConsoleLogBridge &&) = delete;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
