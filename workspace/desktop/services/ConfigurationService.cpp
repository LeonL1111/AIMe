/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "ConfigurationService.hpp"
#include "JsonSupport.hpp"
#include <QFile>
#include <QDateTime>
#include <QRegularExpression>
#include <windows.h>
#include <algorithm>
#include <cctype>
#include <limits>
#include <stdexcept>
#include <utility>

namespace aime::desktop {
namespace {
using runtime::detail::Json;
constexpr std::string_view catalogSchema = "aime.v2.configuration-catalog.v1";
constexpr std::size_t releaseLimit = 128;
[[noreturn]] void fail(const char *code) { throw std::runtime_error(code); }
bool releaseMode(const runtime::RuntimeContext &context) {
    return context.mode == "release";
}
void identifier(std::string_view value) {
    static const QRegularExpression pattern(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._-]{0,127}$"));
    if (!pattern.match(QString::fromUtf8(value.data(), static_cast<qsizetype>(value.size()))).hasMatch()
            || value == "." || value == "..") fail("CONFIG_RELEASE_ID");
}
std::string hash(const Json &value, bool uppercase = false) {
    if (!value.is_string()) fail("CONFIG_HASH");
    auto text = value.get<std::string>();
    if (text.size() != 64 || text.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos)
        fail("CONFIG_HASH");
    std::transform(text.begin(), text.end(), text.begin(), [uppercase](unsigned char c) {
        return static_cast<char>(uppercase ? std::toupper(c) : std::tolower(c));
    });
    return text;
}
std::string readSelected(const runtime::fs::path &file) {
    const auto path = runtime::checkedAbsolutePath(file);
    QFile input(storage::name(path));
    if (!input.open(QIODevice::ReadOnly) || input.size() < 0 || input.size() > 1024 * 1024)
        fail("CONFIG_INPUT_READ");
    const auto bytes = input.read(1024 * 1024 + 1);
    if (input.error() != QFileDevice::NoError || bytes.size() != input.size() || bytes.size() > 1024 * 1024)
        fail("CONFIG_INPUT_READ");
    return bytes.toStdString();
}
Json emptyCatalog() { return {{"schema", catalogSchema}, {"latest_release_id", ""}, {"releases", Json::object()}}; }
Json readCatalog(const runtime::RuntimeContext &context) {
    const auto file = context.data_root / "catalog.json";
    runtime::requireWritablePath(context, file);
    if (!QFile::exists(storage::name(file))) return emptyCatalog();
    const auto bytes = storage::read(context, file);
    auto catalog = runtime::detail::objectFromJson(bytes.toStdString(), "CATALOG");
    runtime::detail::keysExactly(catalog, {"schema", "latest_release_id", "releases"});
    if (catalog.at("schema") != Json(catalogSchema) || !catalog.at("latest_release_id").is_string()
            || !catalog.at("releases").is_object() || catalog.at("releases").size() > releaseLimit)
        fail("CONFIG_CATALOG_FORMAT");
    const auto latest = catalog.at("latest_release_id").get<std::string>();
    if (!latest.empty()) { identifier(latest); if (!catalog.at("releases").contains(latest)) fail("CONFIG_CATALOG_LATEST"); }
    for (const auto &[id, entry] : catalog.at("releases").items()) {
        identifier(id);
        runtime::detail::keysExactly(entry, {"settings_document_sha256", "data_contract"});
        if (hash(entry.at("settings_document_sha256")) != entry.at("settings_document_sha256").get<std::string>()) fail("CONFIG_CATALOG_HASH");
        const auto &contract = entry.at("data_contract");
        runtime::detail::keysExactly(contract, {"settings_schema", "settings_definition_sha256", "profile_schema", "parameters_manifest_sha256"});
        if (!contract.at("settings_schema").is_string() || !contract.at("profile_schema").is_string()) fail("CONFIG_CATALOG_CONTRACT");
        const DataContracts parsed{contract.at("settings_schema").get<std::string>(),
            hash(contract.at("settings_definition_sha256")), contract.at("profile_schema").get<std::string>(),
            hash(contract.at("parameters_manifest_sha256"))};
        if (Json::parse(dataContractsJson(parsed)) != contract) fail("CONFIG_CATALOG_CONTRACT");
    }
    return catalog;
}
}
ConfigurationService::ConfigurationService(runtime::RuntimeContext context, const aimer::TrackingConfig &config,
        storage::WriteObserver observer) : context_(std::move(context)), config_(config), observer_(std::move(observer)) {}
runtime::RuntimeContext ConfigurationService::catalogContext() const {
    if (!releaseMode(context_) || context_.namespace_id != "default") fail("CONFIG_CATALOG_MODE");
    identifier(context_.release_id);
    const auto slot = runtime::checkedAbsolutePath(context_.data_root);
    if (slot.filename() != runtime::pathFromUtf8(context_.release_id) || slot.parent_path().filename() != "releases")
        fail("CONFIG_CATALOG_BOUNDARY");
    auto catalog = context_;
    catalog.data_root = runtime::checkedAbsolutePath(slot.parent_path().parent_path());
    runtime::requireUnprotectedPath(catalog.data_root, catalog.protected_roots);
    if (runtime::isWithin(catalog.package_root, catalog.data_root) || runtime::isWithin(catalog.data_root, catalog.package_root))
        fail("CONFIG_CATALOG_BOUNDARY");
    // Only the fixed catalog and owner-lock names are used with this private context.
    return catalog;
}
void ConfigurationService::recordCommitted(const CommittedSettings &settings) const {
    if (!releaseMode(context_)) return;
    // All publishers take the slot lock before the namespace catalog lock. Settings
    // cannot advance between validation and index publication.
    storage::SettingsOwner slotOwner(context_);
    const auto store = SettingsStore(context_, config_).inspect();
    if (!store.current || !store.current_error.empty() || store.current->document_sha256 != settings.document_sha256)
        fail("CONFIG_SETTINGS_CHANGED");
    const auto catalog = catalogContext();
    storage::directory(catalog, catalog.data_root);
    storage::SettingsOwner owner(catalog);
    auto document = readCatalog(catalog);
    const auto sourceBytes = storage::read(context_, context_.data_root / "settings.json");
    if (runtime::sha256Text(sourceBytes.toStdString()) != settings.document_sha256) fail("CONFIG_SETTINGS_CHANGED");
    const auto sourceDocument = runtime::detail::objectFromJson(sourceBytes.toStdString());
    const Json entry = {{"settings_document_sha256", settings.document_sha256},
        {"data_contract", sourceDocument.at("data_contract")}};
    const bool same = document.at("releases").contains(context_.release_id)
        && document.at("releases").at(context_.release_id) == entry;
    if (same) return; // A compatible restart or rollback never rewrites the index.
    if (!document.at("releases").contains(context_.release_id) && document.at("releases").size() >= releaseLimit)
        fail("CONFIG_CATALOG_LIMIT");
    document["releases"][context_.release_id] = entry;
    document["latest_release_id"] = context_.release_id;
    const auto current = SettingsStore(context_, config_).inspect();
    if (!current.current || current.current->document_sha256 != settings.document_sha256) fail("CONFIG_SETTINGS_CHANGED");
    storage::atomicWrite(catalog, catalog.data_root / "catalog.json",
        QByteArray::fromStdString(document.dump(2) + "\n"), "catalog", observer_);
}
ConfigurationLoad ConfigurationService::initialize() const {
    const auto recovery = SettingsStore(context_, config_).inspect();
    if (!recovery.current_error.empty()) throw std::runtime_error(recovery.current_error);
    if (recovery.current) {
        ConfigurationLoad result = {recovery.current, {}};
        try { recordCommitted(*result.current); }
        catch (const std::runtime_error &error) { result.notice = error.what(); }
        return result;
    }
    if (!releaseMode(context_)) return {};
    // Catalog errors or incompatible committed sources are disclosed while native defaults
    // remain available. A target write failure propagates and keeps startup paused.
    std::string sourceBytes, profileBytes;
    DesktopSettings source;
    try {
        const auto catalog = readCatalog(catalogContext());
        const auto id = catalog.at("latest_release_id").get<std::string>();
        if (id.empty()) return {};
        if (id == context_.release_id) fail("CONFIG_INHERIT_CURRENT_MISSING");
        const auto &entry = catalog.at("releases").at(id);
        auto prior = context_;
        prior.data_root = runtime::checkedAbsolutePath(context_.data_root.parent_path() / runtime::pathFromUtf8(id));
        runtime::requireUnprotectedPath(prior.data_root, context_.protected_roots);
        auto bytes = storage::read(prior, prior.data_root / "settings.json");
        sourceBytes = bytes.toStdString();
        const auto indexedHash = entry.at("settings_document_sha256").get<std::string>();
        if (runtime::sha256Text(sourceBytes) != indexedHash) {
            // Settings publication can precede catalog publication. The existing index
            // still authorizes exactly its previously committed, immutable snapshot.
            const auto history = prior.data_root / "history" / (indexedHash + ".settings.json");
            if (!QFile::exists(storage::name(history))) fail("CONFIG_INHERIT_SETTINGS_HASH");
            sourceBytes = storage::read(prior, history).toStdString();
            if (runtime::sha256Text(sourceBytes) != indexedHash) fail("CONFIG_INHERIT_SETTINGS_HASH");
        }
        if (runtime::detail::objectFromJson(sourceBytes).at("data_contract") != entry.at("data_contract"))
            fail("CONFIG_INHERIT_INCOMPATIBLE");
        source = SettingsStore(prior, config_).decodeForInheritance(sourceBytes);
        profileBytes = storage::read(prior, prior.data_root / runtime::pathFromUtf8(source.profile.relative_profile_path)).toStdString();
        if (runtime::sha256Text(profileBytes) != source.profile.document_sha256) fail("CONFIG_INHERIT_PROFILE_HASH");
        aimer::TrackingProfile profile;
        try { profile = aimer::ProfileCodec::decodeCompatible(profileBytes, config_); }
        catch (const std::invalid_argument &error) { throw std::runtime_error(error.what()); }
        if (profile.profileSha256 != source.profile.profile_sha256 || profile.manifestSha256 != source.profile.manifest_sha256)
            fail("CONFIG_INHERIT_PROFILE_HASH");
        if (profile.manifestSha256 != config_.snapshot()->manifestSha256()) {
            const auto converted = aimer::ProfileCodec::convertForApplication(profileBytes, config_,
                QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs).toStdString());
            profileBytes = aimer::ProfileCodec::encode(converted, config_);
        }
    } catch (const std::runtime_error &error) { return {std::nullopt, error.what()}; }
    const auto reference = ProfileService(context_, config_, observer_).prepare(profileBytes);
    auto committed = SettingsStore(context_, config_, observer_).commit(reference, source.values_json, "");
    ConfigurationLoad result = {std::move(committed), {}};
    try { recordCommitted(*result.current); }
    catch (const std::runtime_error &error) { result.notice = error.what(); }
    return result;
}
ImportedConfiguration ConfigurationService::readV1(const runtime::fs::path &settingsFile) const {
    const auto selected = runtime::checkedAbsolutePath(settingsFile);
    const auto selectedBytes = readSelected(selected);
    const auto settings = runtime::detail::objectFromJson(selectedBytes, "IMPORT");
    if (settings.contains("schema") && settings.at("schema") == std::string(desktopSettingsSchema)) {
        const auto source = SettingsStore(context_, config_).decodeForInheritance(selectedBytes);
        const auto profileFile = runtime::checkedAbsolutePath(
            selected.parent_path() / runtime::pathFromUtf8(source.profile.relative_profile_path));
        if (!runtime::isWithin(profileFile, selected.parent_path())) fail("CONFIG_IMPORT_BOUNDARY");
        const auto profileBytes = readSelected(profileFile);
        if (runtime::sha256Text(profileBytes) != source.profile.document_sha256) fail("CONFIG_IMPORT_PROFILE_HASH");
        const auto profile = aimer::ProfileCodec::decodeCompatible(profileBytes, config_);
        if (profile.profileSha256 != source.profile.profile_sha256 ||
            profile.manifestSha256 != source.profile.manifest_sha256) fail("CONFIG_IMPORT_PROFILE_HASH");
        return {profileBytes, source.values_json};
    }
    if (settings.contains("schema") || settings.contains("data_contract")) fail("CONFIG_IMPORT_SCHEMA");
    auto values = Json::parse(SettingsStore::defaultValues());
    for (const auto *key : {"target", "game_sensitivity", "tracking_strength", "hotkey_pause", "hotkey_resume",
            "hotkey_ct_head", "hotkey_t_head", "hotkey_head_body_adaptive", "tracking_profile_name"})
        if (settings.contains(key)) values[key] = settings.at(key);
    if (!settings.contains("hotkey_pause") && settings.contains("hotkey_pause_toggle")) values["hotkey_pause"] = settings.at("hotkey_pause_toggle");
    if (settings.contains("benchmark_draft")) {
        const auto &draft = settings.at("benchmark_draft");
        if (!draft.is_object()) fail("CONFIG_IMPORT_DRAFT");
        for (const auto &[key, defaultValue] : std::as_const(values["benchmark_draft"]).items())
            if (draft.contains(key)) values["benchmark_draft"][key] = draft.at(key);
    }
    auto validated = SettingsStore::validateValues(values.dump());
    const auto stringField = [&settings](const char *key) {
        if (!settings.contains(key)) return std::string{};
        if (!settings.at(key).is_string()) fail("CONFIG_IMPORT_PROFILE");
        const auto value = settings.at(key).get<std::string>();
        if (value.size() > 32768 || value.find('\0') != std::string::npos) fail("CONFIG_IMPORT_PROFILE");
        return value;
    };
    const auto path = stringField("tracking_profile_path"), digest = stringField("tracking_profile_sha256");
    if (path.empty() != digest.empty()) fail("CONFIG_IMPORT_PROFILE");
    if (path.empty()) {
        // Missing active Profile means original defaults, never an uncommitted orphan.
        const auto profile = aimer::ProfileCodec::defaults(config_,
            QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs).toStdString());
        return {aimer::ProfileCodec::encode(profile, config_), std::move(validated)};
    }
    const auto expected = hash(Json(digest), true);
    auto file = runtime::pathFromUtf8(path);
    if (!file.is_absolute()) {
        file = runtime::checkedAbsolutePath(selected.parent_path() / file);
        if (!runtime::isWithin(file, selected.parent_path())) fail("CONFIG_IMPORT_BOUNDARY");
    } else {
        bool missingDrive = false;
        try { file = runtime::checkedAbsolutePath(file); }
        catch (const std::runtime_error &error) {
            const auto code = std::string_view(error.what());
            const auto root = file.root_path().native();
            missingDrive = root.size() == 3 && root[1] == L':'
                && ((root[0] >= L'A' && root[0] <= L'Z') || (root[0] >= L'a' && root[0] <= L'z'))
                && GetDriveTypeW(root.c_str()) == DRIVE_NO_ROOT_DIR
                && (code == "CTX_PATH_ROOT" || code == "CTX_PATH_ACCESS");
            if (!missingDrive) throw; // Device paths, invalid components and reparse points remain errors.
        }
        if (missingDrive || !QFile::exists(storage::name(file)))
            file = runtime::checkedAbsolutePath(selected.parent_path() / file.filename());
    }
    const auto bytes = readSelected(file);
    aimer::TrackingProfile profile;
    try { profile = aimer::ProfileCodec::decodeCompatible(bytes, config_); }
    catch (const std::invalid_argument &error) { throw std::runtime_error(error.what()); }
    if (profile.profileSha256 != expected) fail("CONFIG_IMPORT_PROFILE_HASH");
    return {bytes, std::move(validated)};
}
bool ConfigurationService::migrateDev(const DataContracts &source,
        const std::vector<SettingsFieldUpdate> &updates, const CommittedSettingsValidator &sourceValidator) const {
    if (context_.mode != "dev" || !sourceValidator) fail("CONFIG_MIGRATION_MODE");
    const auto target = SettingsStore::contracts(config_);
    // This adapter changes Settings fields; parameter/Profile contract changes need their own codec.
    if (source.profile_schema != target.profile_schema || source.parameters_manifest_sha256 != target.parameters_manifest_sha256)
        fail("CONFIG_MIGRATION_PROFILE_CONTRACT");
    const auto validator = [this, &sourceValidator, &target](std::string_view bytes, const DataContracts &contract) {
        if (dataCompatibilityId(contract) != dataCompatibilityId(target)) { sourceValidator(bytes, contract); return; }
        const auto settings = SettingsStore(context_, config_).decode(bytes);
        (void)ProfileService(context_, config_).load(settings.profile);
    };
    return migrateCommittedSettings(context_, source, target, updates, validator);
}
}
