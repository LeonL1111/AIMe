/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "DataMigration.hpp"
#include "JsonSupport.hpp"
#include <QDir>
#include <QFile>
#include <QSaveFile>
#include <windows.h>
#include <set>
#include <stdexcept>

namespace aime::desktop {
namespace {
using runtime::detail::Json;
[[noreturn]] void fail(const char *code) { throw std::runtime_error(code); }
Json contractDocument(const DataContracts &value) {
    for (const auto *text : {&value.settings_schema, &value.profile_schema})
        if (text->empty() || text->size() > 128 || text->find('\0') != std::string::npos) fail("DATA_CONTRACT_SCHEMA");
    for (const auto *hash : {&value.settings_definition_sha256, &value.parameters_manifest_sha256})
        if (hash->size() != 64 || hash->find_first_not_of("0123456789abcdef") != std::string::npos
                || *hash == std::string(64, '0')) fail("DATA_CONTRACT_HASH");
    return {{"settings_schema", value.settings_schema}, {"settings_definition_sha256", value.settings_definition_sha256},
        {"profile_schema", value.profile_schema}, {"parameters_manifest_sha256", value.parameters_manifest_sha256}};
}
QString name(const runtime::fs::path &path) {
    return QString::fromStdWString(path.native());
}
void save(const runtime::RuntimeContext &context, const runtime::fs::path &path, const QByteArray &bytes) {
    runtime::requireWritablePath(context, path);
    QSaveFile file(name(path));
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly)) fail("DATA_WRITE_OPEN");
    if (file.write(bytes) != bytes.size()) { file.cancelWriting(); fail("DATA_WRITE"); }
    runtime::requireWritablePath(context, path);
    if (!file.commit()) fail("DATA_WRITE_COMMIT");
}
class Owner final {
public:
    explicit Owner(const runtime::RuntimeContext &context) {
        const auto file = context.data_root / "settings-owner.lock";
        runtime::requireWritablePath(context, file);
        handle_ = CreateFileW(runtime::detail::windowsApiPath(file).c_str(), GENERIC_READ | GENERIC_WRITE,
            0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (handle_ == INVALID_HANDLE_VALUE) fail("DATA_SETTINGS_BUSY");
    }
    ~Owner() { CloseHandle(handle_); }
    Owner(const Owner &) = delete;
    Owner &operator=(const Owner &) = delete;
private:
    HANDLE handle_;
};
}
std::string dataContractsJson(const DataContracts &contracts) { return contractDocument(contracts).dump(); }
std::string dataCompatibilityId(const DataContracts &contracts) { return runtime::sha256Text(dataContractsJson(contracts)); }

bool migrateCommittedSettings(const runtime::RuntimeContext &context,
        const DataContracts &source, const DataContracts &target,
        const std::vector<SettingsFieldUpdate> &updates, const CommittedSettingsValidator &validate) {
    if (!validate) fail("DATA_VALIDATOR_REQUIRED");
    const auto sourceContract = contractDocument(source), targetContract = contractDocument(target);
    if (target.settings_schema != context.settings_schema) fail("DATA_CONTEXT_SCHEMA");
    const auto settings = context.data_root / "settings.json";
    runtime::requireWritablePath(context, settings);
    Owner owner(context);
    QFile input(name(settings));
    if (!input.open(QIODevice::ReadOnly) || input.size() > 1024 * 1024) fail("DATA_SETTINGS_READ");
    const auto bytes = input.read(1024 * 1024 + 1);
    if (input.error() != QFileDevice::NoError || bytes.size() != input.size() || bytes.size() > 1024 * 1024)
        fail("DATA_SETTINGS_READ");
    input.close();
    auto document = runtime::detail::objectFromJson(std::string_view(bytes.constData(), bytes.size()));
    if (!document.contains("data_contract") || !document.contains("schema")) fail("DATA_COMMITTED_CONTRACT_MISSING");
    const auto actual = document.at("data_contract");
    if (actual == targetContract) {
        if (document.at("schema") != target.settings_schema) fail("DATA_SETTINGS_SCHEMA");
        validate(std::string_view(bytes.constData(), bytes.size()), target);
        return false;
    }
    if (actual != sourceContract || document.at("schema") != source.settings_schema) fail("DATA_MIGRATION_SOURCE");
    validate(std::string_view(bytes.constData(), bytes.size()), source);
    if (updates.size() > 256) fail("DATA_UPDATE_LIMIT");
    std::size_t updateBytes = 0;
    for (const auto &update : updates) {
        if (update.value_json.size() > 1024 * 1024 - updateBytes) fail("DATA_UPDATE_LIMIT");
        updateBytes += update.value_json.size();
    }
    std::set<std::string> fields;
    try {
        for (const auto &update : updates) {
            if (update.json_pointer.empty() || update.json_pointer.size() > 512 || update.json_pointer.front() != '/'
                    || update.json_pointer == "/data_contract" || update.json_pointer.starts_with("/data_contract/")
                    || update.json_pointer == "/schema" || !fields.insert(update.json_pointer).second)
                fail("DATA_MIGRATION_FIELD");
            if (update.operation != "add" && update.operation != "replace" && update.operation != "remove")
                fail("DATA_MIGRATION_FIELD");
            Json change = {{"op", update.operation}, {"path", update.json_pointer}};
            if (update.operation == "remove") {
                if (!update.value_json.empty()) fail("DATA_MIGRATION_FIELD");
            } else {
                const auto wrapped = runtime::detail::objectFromJson("{\"value\":" + update.value_json + "}");
                runtime::detail::keysExactly(wrapped, {"value"});
                change["value"] = wrapped.at("value");
            }
            document = document.patch(Json::array({change}));
        }
    } catch (const Json::exception &) { fail("DATA_MIGRATION_FIELD"); }
    document["schema"] = target.settings_schema;
    document["data_contract"] = targetContract;
    const auto migrated = document.dump();
    if (migrated.size() > 1024 * 1024) fail("DATA_JSON_SIZE");
    validate(migrated, target);
    const auto history = context.data_root / "history";
    runtime::requireWritablePath(context, history);
    if (!QDir().mkpath(name(history))) fail("DATA_HISTORY_DIRECTORY");
    runtime::checkedAbsolutePath(history);
    const auto originalHash = runtime::sha256Text(std::string_view(bytes.constData(), bytes.size()));
    const auto backup = history / (originalHash + ".settings.json");
    runtime::requireWritablePath(context, backup);
    if (QFile::exists(name(backup))) {
        if (runtime::sha256File(backup) != originalHash) fail("DATA_HISTORY_CHANGED");
    } else {
        save(context, backup, bytes);
        if (runtime::sha256File(backup) != originalHash) fail("DATA_HISTORY_CHANGED");
    }
    // Check for writers that do not yet participate in the owner lock before committing.
    if (runtime::sha256File(settings) != originalHash) fail("DATA_SETTINGS_CHANGED");
    save(context, settings, QByteArray::fromStdString(migrated));
    return true;
}
}
