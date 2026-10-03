/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once
#include "RuntimeContext.hpp"
#include <QByteArray>
#include <QString>
#include <QSaveFile>
#include <functional>
#include <string_view>

namespace aime::desktop::storage {
// Optional observation/fault-injection seam. Production leaves this empty.
using WriteObserver = std::function<void(std::string_view, QSaveFile *)>;
class SettingsOwner final {
public:
    explicit SettingsOwner(const runtime::RuntimeContext &context);
    ~SettingsOwner();
    SettingsOwner(const SettingsOwner &) = delete;
    SettingsOwner &operator=(const SettingsOwner &) = delete;
private:
    void *handle_;
};
QString name(const runtime::fs::path &path);
QByteArray read(const runtime::RuntimeContext &context, const runtime::fs::path &path);
void directory(const runtime::RuntimeContext &context, const runtime::fs::path &path);
void atomicWrite(const runtime::RuntimeContext &context, const runtime::fs::path &path,
    const QByteArray &bytes, std::string_view kind, const WriteObserver &observe = {});
void immutableWrite(const runtime::RuntimeContext &context, const runtime::fs::path &path,
    const QByteArray &bytes, std::string_view kind, const WriteObserver &observe = {});
}
