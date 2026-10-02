/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "DataMigration.hpp"
#include "JsonSupport.hpp"
#include "TrackingConfig.hpp"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QSaveFile>
#include <windows.h>
#include <algorithm>
#include <cctype>
#include <fstream>
#include <iostream>

namespace rt = aime::runtime;
namespace dt = aime::desktop;
using Json = rt::detail::Json;
void require(bool condition, const char *message) { if (!condition) throw std::runtime_error(message); }
template<class F> void rejects(F operation, std::string_view code) {
    try { operation(); }
    catch (const std::runtime_error &error) {
        require(std::string_view(error.what()).starts_with(code), "Unexpected migration error"); return;
    }
    throw std::runtime_error("Invalid migration accepted");
}
QString name(const rt::fs::path &path) { return QString::fromStdWString(path.native()); }
void write(const rt::RuntimeContext &context, const rt::fs::path &path, const std::string &text) {
    rt::requireWritablePath(context, path);
    require(QDir().mkpath(name(path.parent_path())), "Fixture directory failed");
    rt::checkedAbsolutePath(path.parent_path());
    QSaveFile file(name(path)); file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly))
        throw std::runtime_error("Fixture open failed: " + file.errorString().toStdString() + " (" + name(path).toStdString() + ")");
    require(file.write(text.data(), text.size()) == text.size() && file.commit(), "Fixture commit failed");
}
rt::RuntimeContext context(const Json &row) {
    rt::LoadOptions options;
    options.consumer_file = rt::pathFromUtf8(row.at("consumer_file").get<std::string>());
    options.developer_root = rt::pathFromUtf8(row.at("developer_root").get<std::string>());
    options.local_app_data_override = rt::pathFromUtf8(row.at("local_app_data_override").get<std::string>());
    return rt::loadRuntimeContext(rt::pathFromUtf8(row.at("file").get<std::string>()), options);
}
int main(int argc, char **argv) {
    QCoreApplication application(argc, argv);
    try {
        const auto cases = Json::parse(std::ifstream(rt::pathFromUtf8(AIME_CONTEXT_FIXTURE_ROOT) / "cases.json"));
        auto dev = context(cases.at(0));
        const auto settings = dev.data_root / "settings.json";
        const auto profile = rt::detail::objectFromFile(rt::pathFromUtf8(AIME_PROFILE_TEMPLATE));
        const auto profileBytes = profile.dump();
        const auto rawHash = rt::sha256Text(profileBytes);
        const auto profileFile = dev.data_root / "profiles" / (rawHash + ".json");
        write(dev, profileFile, profileBytes);
        aimer::TrackingConfig config;
        dt::DataContracts source = {dev.settings_schema, rt::sha256Text("synthetic-settings-contract-1"),
            profile.at("schema").get<std::string>(), config.snapshot()->manifestSha256()};
        std::transform(source.parameters_manifest_sha256.begin(), source.parameters_manifest_sha256.end(),
            source.parameters_manifest_sha256.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        auto target = source; target.settings_definition_sha256 = rt::sha256Text("synthetic-settings-contract-2");
        auto current = Json{{"schema", source.settings_schema}, {"data_contract", Json::parse(dt::dataContractsJson(source))},
            {"target", "synthetic-target"}, {"sensitivity", 1.25}, {"window", {{"theme", "light"}, {"width", 1000}}},
            {"profile", {{"path", "profiles/" + rawHash + ".json"}, {"document_sha256", rawHash}}}};
        write(dev, settings, current.dump(2));
        const auto original = rt::sha256File(settings);
        int validationCount = 0;
        const auto validate = [&](std::string_view text, const dt::DataContracts &contract) {
            ++validationCount;
            const auto value = rt::detail::objectFromJson(text);
            require(value.at("schema") == contract.settings_schema, "Profile validation schema");
            const auto file = rt::checkedAbsolutePath(dev.data_root / rt::pathFromUtf8(value.at("profile").at("path").get<std::string>()));
            rt::requireWritablePath(dev, file);
            require(rt::sha256File(file) == value.at("profile").at("document_sha256").get<std::string>(), "PROFILE_RAW_HASH");
            const auto document = rt::detail::objectFromFile(file);
            require(contract.parameters_manifest_sha256 == source.parameters_manifest_sha256, "PROFILE_CONTRACT");
            require(document.at("schema") == contract.profile_schema, "PROFILE_SCHEMA");
            require(document.at("manifest_sha256") == config.snapshot()->manifestSha256(), "PROFILE_MANIFEST");
            aimer::TrackingConfig::Values values;
            for (const auto &definition : config.definitions()) {
                const auto &item = document.at("parameters").at(definition.name);
                if (definition.type == aimer::TrackingParameterType::Boolean) {
                    require(item.is_boolean(), "PROFILE_BOOLEAN"); values[definition.name] = item.get<bool>();
                } else if (definition.type == aimer::TrackingParameterType::Integer) {
                    require(item.is_number_integer(), "PROFILE_INTEGER"); values[definition.name] = item.get<std::int64_t>();
                } else {
                    require(item.is_number_float(), "PROFILE_FLOAT"); values[definition.name] = item.get<double>();
                }
            }
            require(values.size() == document.at("parameters").size() && config.validate(values).ok(), "PROFILE_VALUES");
            aimer::TrackingConfig verified;
            require(verified.replaceAll(values, verified.snapshot()->revision()).ok(), "PROFILE_APPLY_VALIDATION");
            require(document.at("profile_sha256") == verified.snapshot()->profileSha256(), "PROFILE_CANONICAL_HASH");
        };
        const std::vector<dt::SettingsFieldUpdate> changes{{"/window/theme", "\"dark\""}};
        require(dt::migrateCommittedSettings(dev, source, target, changes, validate), "Migration missing");
        require(validationCount == 2, "Source/target Profile not validated");
        const auto backup = dev.data_root / "history" / (original + ".settings.json");
        require(rt::sha256File(backup) == original, "Committed backup changed");
        auto expected = current; expected["window"]["theme"] = "dark";
        expected["data_contract"] = Json::parse(dt::dataContractsJson(target));
        require(rt::detail::objectFromFile(settings) == expected, "Unaffected fields changed");
        const auto after = rt::sha256File(settings);
        dev.build_id = rt::sha256Text("UI/tracking/worker rebuild");
        require(!dt::migrateCommittedSettings(dev, source, target, changes, validate), "Contract migrated twice");
        require(rt::sha256File(settings) == after && rt::sha256File(backup) == original, "Compatible build rewrote settings");
        auto next = target; next.settings_definition_sha256 = rt::sha256Text("synthetic-settings-contract-3");
        rejects([&] { dt::migrateCommittedSettings(dev, source, next, changes, validate); }, "DATA_MIGRATION_SOURCE");
        rejects([&] { dt::migrateCommittedSettings(dev, target, next, {{"/profile/document_sha256", "\"invalid\""}}, validate); }, "PROFILE_RAW_HASH");
        rejects([&] { dt::migrateCommittedSettings(dev, target, next, {{"/missing", "1"}}, validate); }, "DATA_MIGRATION_FIELD");
        require(rt::sha256File(settings) == after, "Failed preparation changed Settings");
        HANDLE held = CreateFileW(rt::detail::windowsApiPath(settings).c_str(), GENERIC_READ,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        require(held != INVALID_HANDLE_VALUE, "Fault injection lock failed");
        try {
            rejects([&] { dt::migrateCommittedSettings(dev, target, next, {{"/window/width", "1100"}}, validate); }, "DATA_WRITE_COMMIT");
        } catch (...) { CloseHandle(held); throw; }
        CloseHandle(held);
        require(rt::sha256File(settings) == after && rt::sha256File(dev.data_root / "history" / (after + ".settings.json")) == after,
            "Commit failure lost committed Settings/backup");
        require(dt::migrateCommittedSettings(dev, target, next, {{"/window/width", "1100"}}, validate), "Retry failed");
        require(!dt::migrateCommittedSettings(dev, target, next, {{"/window/width", "1100"}}, validate), "Retry migrated twice");
        auto added = next; added.settings_definition_sha256 = rt::sha256Text("synthetic-settings-contract-4");
        require(dt::migrateCommittedSettings(dev, next, added, {{"/window/font_scale", "1.25", "add"}}, validate), "Field addition failed");
        auto removed = added; removed.settings_definition_sha256 = rt::sha256Text("synthetic-settings-contract-5");
        require(dt::migrateCommittedSettings(dev, added, removed, {{"/window/font_scale", "", "remove"}}, validate), "Field removal failed");
        require(!rt::detail::objectFromFile(settings).at("window").contains("font_scale"), "Removed field retained");
        const auto guardedValidator = [&](std::string_view bytes, const dt::DataContracts &contract) {
            rejects([&] { dt::migrateCommittedSettings(dev, added, removed, {}, validate); }, "DATA_SETTINGS_BUSY");
            validate(bytes, contract);
        };
        require(!dt::migrateCommittedSettings(dev, added, removed, {}, guardedValidator), "Compatible lock check changed Settings");
        auto protectedContext = dev; protectedContext.data_root = L"D:/AIMe";
        rejects([&] { dt::migrateCommittedSettings(protectedContext, source, target, changes, validate); }, "CTX_PROTECTED_ROOT");
        for (const auto index : {1, 3}) {
            const auto isolated = context(cases.at(index));
            require(isolated.data_root != dev.data_root && !QFile::exists(name(isolated.data_root / "settings.json")),
                "Test/release inherited dev Settings");
        }
        require(rt::sha256File(profileFile) == rawHash, "Migration altered immutable Profile");
        std::cout << "D01 Settings checks passed: one contract migration, unchanged fields, validated Profile, committed backup, commit failure/retry and isolated data domains.\n";
        return 0;
    } catch (const std::exception &error) { std::cerr << "Data migration failed: " << error.what() << '\n'; return 1; }
}
