/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "StoreFiles.hpp"
#include "WindowsPath.hpp"
#include <QDir>
#include <QFile>
#include <QSaveFile>
#include <QUuid>
#include <windows.h>
#include <stdexcept>

namespace aime::desktop::storage {
namespace {
[[noreturn]] void fail(const char *code, int native = 0) {
    throw std::runtime_error(native ? std::string(code) + ":" + std::to_string(native) : std::string(code));
}
void notify(const WriteObserver &observer, std::string_view kind, const char *phase, QSaveFile *file = nullptr) {
    if (observer) observer(std::string(kind) + "_" + phase, file);
}
}
QString name(const runtime::fs::path &path) { return QString::fromStdWString(path.native()); }
SettingsOwner::SettingsOwner(const runtime::RuntimeContext &context) {
    const auto path = context.data_root / "settings-owner.lock";
    runtime::requireWritablePath(context, path);
    handle_ = CreateFileW(runtime::detail::windowsApiPath(path).c_str(), GENERIC_READ | GENERIC_WRITE,
        0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle_ == INVALID_HANDLE_VALUE) fail("STORE_SETTINGS_BUSY");
}
SettingsOwner::~SettingsOwner() { CloseHandle(handle_); }
QByteArray read(const runtime::RuntimeContext &context, const runtime::fs::path &path, qint64 maximumBytes) {
    if (maximumBytes <= 0 || maximumBytes > maximumFileBytes) fail("STORE_LIMIT");
    runtime::requireWritablePath(context, path);
    QFile file(name(path));
    if (!file.open(QIODevice::ReadOnly) || file.size() < 0 || file.size() > maximumBytes)
        fail("STORE_READ");
    const auto bytes = file.read(maximumBytes + 1);
    if (file.error() != QFileDevice::NoError || bytes.size() != file.size() || bytes.size() > maximumBytes)
        fail("STORE_READ");
    return bytes;
}
void directory(const runtime::RuntimeContext &context, const runtime::fs::path &path) {
    runtime::requireWritablePath(context, path);
    if (!QDir().mkpath(name(path))) fail("STORE_DIRECTORY");
    runtime::requireWritablePath(context, path);
}
void atomicWrite(const runtime::RuntimeContext &context, const runtime::fs::path &path,
        const QByteArray &bytes, std::string_view kind, const WriteObserver &observer, qint64 maximumBytes) {
    if (maximumBytes <= 0 || maximumBytes > maximumFileBytes) fail("STORE_LIMIT");
    if (bytes.size() > maximumBytes) fail("STORE_SIZE");
    runtime::requireWritablePath(context, path);
    QSaveFile file(name(path));
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly)) fail("STORE_WRITE_OPEN", static_cast<int>(file.error()));
    notify(observer, kind, "opened", &file);
    // Two chunks expose an actual partial write for process-termination tests.
    const auto split = bytes.size() / 2;
    if (file.write(bytes.constData(), split) != split || !file.flush()) fail("STORE_WRITE", static_cast<int>(file.error()));
    notify(observer, kind, "partial", &file);
    if (file.write(bytes.constData() + split, bytes.size() - split) != bytes.size() - split)
        fail("STORE_WRITE", static_cast<int>(file.error()));
    if (!file.flush()) fail("STORE_WRITE", static_cast<int>(file.error()));
    notify(observer, kind, "written", &file);
    runtime::requireWritablePath(context, path);
    if (!file.commit()) fail("STORE_WRITE_COMMIT", static_cast<int>(file.error()));
    notify(observer, kind, "committed");
}
void immutableWrite(const runtime::RuntimeContext &context, const runtime::fs::path &path,
        const QByteArray &bytes, std::string_view kind, const WriteObserver &observer) {
    runtime::requireWritablePath(context, path);
    if (QFile::exists(name(path))) {
        if (read(context, path) != bytes) fail("STORE_IMMUTABLE_CHANGED");
        return;
    }
    const auto temporary = path.parent_path() / (".pending-" + QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString());
    atomicWrite(context, temporary, bytes, kind, observer);
    runtime::requireWritablePath(context, path);
    runtime::requireWritablePath(context, temporary);
    // No REPLACE_EXISTING: even a competing publisher cannot overwrite immutable bytes.
    if (!MoveFileExW(runtime::detail::windowsApiPath(temporary).c_str(),
            runtime::detail::windowsApiPath(path).c_str(), MOVEFILE_WRITE_THROUGH)) {
        const auto error = GetLastError();
        QFile::remove(name(temporary));
        if (error != ERROR_ALREADY_EXISTS && error != ERROR_FILE_EXISTS) fail("STORE_PUBLISH");
        if (read(context, path) != bytes) fail("STORE_IMMUTABLE_CHANGED");
    }
    if (read(context, path) != bytes) fail("STORE_READBACK");
    notify(observer, kind, "published");
}
}
