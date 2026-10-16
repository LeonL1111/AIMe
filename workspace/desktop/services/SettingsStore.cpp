/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "SettingsStore.hpp"
#include "JsonSupport.hpp"
#include "WindowsPath.hpp"
#include <QDir>
#include <QDirListing>
#include <QFile>
#include <QRegularExpression>
#include <windows.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>
#include <set>
#include <stdexcept>
#include <utility>

namespace aime::desktop {
namespace {
using runtime::detail::Json;
constexpr std::string_view fourHotkeyDefinition = "cc2f6e78197d8e0e0e1ebf9bb7de485f5c862eb3bcb52524fe2538947ce7c805";
constexpr std::string_view fiveHotkeyDefinition = "30f7ba7480163880a47dfbfa5a226b0a82b225225af8c6fd6787e80fbb99fb4e";
constexpr std::string_view v211Definition = "00a75252e584d6597bb6d083b2f744caa3d0bfba7257d6c43c9c4133b9c74809";
constexpr std::string_view v211SourceDefinition = "619b183229b4c4a68b49be8312ae8ad7ab0ad55daaa70404d09038fdbb52ac63";
[[noreturn]] void fail(const char *code) { throw std::runtime_error(code); }
bool readableContract(const Json &supplied, Json expected) {
    for (const auto definition : {std::string_view(AIME_SETTINGS_DEFINITION_SHA256), v211Definition,
            v211SourceDefinition, fiveHotkeyDefinition, fourHotkeyDefinition}) {
        expected["settings_definition_sha256"] = definition;
        if (supplied == expected) return true;
    }
    return false;
}
std::string rawHash(const QByteArray &bytes) {
    return runtime::sha256Text(std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())));
}
std::string text(const Json &object, const char *field, std::size_t limit = 512) {
    const auto &value = object.at(field);
    if (!value.is_string()) fail("SETTINGS_TYPE");
    const auto result = value.get<std::string>();
    if (result.size() > limit || result.find('\0') != std::string::npos) fail("SETTINGS_TEXT");
    return result;
}
std::string validateHotkey(std::string_view value, bool allowPrimaryMouse = false) {
    if (value == "none") return {};
    const auto binding = QString::fromUtf8(value.data(), static_cast<qsizetype>(value.size()));
    static const QRegularExpression expression(QStringLiteral(
        "^(Ctrl\\+)?(Alt\\+)?(Shift\\+)?(Mouse[1-5]|F([1-9]|1[0-9]|2[0-4])|Numpad([0-9]|Add|Subtract|Multiply|Divide|Decimal)|[A-Z0-9]|Space|Tab|Enter|Backspace|Insert|Delete|Home|End|PageUp|PageDown|Up|Down|Left|Right|CapsLock)$"));
    if (!expression.match(binding).hasMatch()) fail("SETTINGS_HOTKEY");
    const auto trigger = binding.section('+', -1);
    if (!allowPrimaryMouse && (trigger == QStringLiteral("Mouse1") || trigger == QStringLiteral("Mouse2")))
        fail("SETTINGS_HOTKEY");
    const bool modified = binding.contains('+');
    if (!modified && !trigger.startsWith("Mouse") && !(trigger.startsWith('F') && trigger.size() > 1)
            && !trigger.startsWith("Numpad"))
        fail("SETTINGS_HOTKEY");
    if ((binding.contains("Alt+") && (trigger == "Tab" || trigger == "F4"))
            || (binding.contains("Ctrl+") && binding.contains("Alt+") && trigger == "Delete"))
        fail("SETTINGS_HOTKEY");
    return trigger.toStdString();
}
Json preferences(std::string_view bytes) {
    auto value = runtime::detail::objectFromJson(bytes, "SETTINGS");
    runtime::detail::keysExactly(value, {"target", "game_sensitivity", "tracking_strength", "hotkey_pause",
        "hotkey_resume", "hotkey_ct_head", "hotkey_t_head", "hotkey_head_body_adaptive", "hotkey_voice_enabled",
        "key_tracking_enabled", "hotkey_tracking_trigger", "hotkey_key_tracking_toggle", "tracking_profile_name", "benchmark_draft", "window"});
    for (const auto *key : {"hotkey_voice_enabled", "key_tracking_enabled"})
        if (!value.at(key).is_boolean()) fail("SETTINGS_TYPE");
    const auto target = text(value, "target");
    if (target != "ct" && target != "ct_head" && target != "t" && target != "t_head") fail("SETTINGS_TARGET");
    for (const auto *key : {"game_sensitivity", "tracking_strength"}) {
        if (!value.at(key).is_number()) fail("SETTINGS_TYPE");
        const auto number = value.at(key).get<double>();
        if (!std::isfinite(number) || (std::string_view(key) == "game_sensitivity"
                ? number < 0.001 || number > (std::numeric_limits<float>::max)()
                : number < 0.5 || number > 1.5)) fail("SETTINGS_RANGE");
    }
    (void)text(value, "tracking_profile_name", 256);
    std::set<std::string> triggers;
    for (const auto *key : {"hotkey_pause", "hotkey_resume", "hotkey_ct_head", "hotkey_t_head", "hotkey_head_body_adaptive",
            "hotkey_tracking_trigger", "hotkey_key_tracking_toggle"}) {
        const auto trigger = validateHotkey(text(value, key, 64), std::string_view(key) == "hotkey_tracking_trigger");
        if (!trigger.empty() && !triggers.insert(trigger).second) fail("SETTINGS_HOTKEY_CONFLICT");
    }
    if (value.at("key_tracking_enabled").get<bool>() && value.at("hotkey_tracking_trigger") == "none")
        fail("SETTINGS_HOTKEY");
    const auto &draft = value.at("benchmark_draft");
    runtime::detail::keysExactly(draft, {"scenario", "target", "duration_minutes", "map_name", "weapon", "distance_m",
        "game_fps_cap", "resolution", "msaa", "fsr_profile"});
    // Draft strings may be incomplete while the user is editing; launch validation belongs to the coordinator.
    for (const auto &[key, item] : draft.items()) (void)text(draft, key.c_str());
    const auto &window = value.at("window");
    runtime::detail::keysExactly(window, {"width", "height"});
    for (const auto *key : {"width", "height"}) {
        const auto &dimension = window.at(key);
        if (!dimension.is_number_integer() || dimension < 1 || dimension > 32768) fail("SETTINGS_WINDOW");
    }
    return value;
}
Json referenceJson(const ProfileReference &reference) {
    ProfileService::validateReference(reference);
    return {{"relative_profile_path", reference.relative_profile_path}, {"document_sha256", reference.document_sha256},
        {"profile_sha256", reference.profile_sha256}, {"manifest_sha256", reference.manifest_sha256}};
}
std::uint64_t sequence(const Json &document) {
    const auto &value = document.at("commit_sequence");
    if (!value.is_number_unsigned() || value == 0) fail("SETTINGS_SEQUENCE");
    return value.get<std::uint64_t>();
}
void compareCurrent(const runtime::RuntimeContext &context, const runtime::fs::path &file, std::string_view expected) {
    runtime::requireWritablePath(context, file);
    const auto exists = QFile::exists(storage::name(file));
    if (expected.empty() ? exists : !exists || rawHash(storage::read(context, file)) != expected)
        fail("STORE_SETTINGS_CHANGED");
}
bool historyDirectory(const runtime::RuntimeContext &context, const runtime::fs::path &path) {
    runtime::requireWritablePath(context, path);
    const auto native = runtime::detail::windowsApiPath(path);
    const auto attributes = GetFileAttributesW(native.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        const auto error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return false;
        fail("STORE_HISTORY_READ");
    }
    if (!(attributes & FILE_ATTRIBUTE_DIRECTORY)) fail("STORE_HISTORY_DIRECTORY");
    const auto handle = CreateFileW(native.c_str(), FILE_LIST_DIRECTORY,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE) fail("STORE_HISTORY_READ");
    CloseHandle(handle);
    return true;
}
}
SettingsStore::SettingsStore(runtime::RuntimeContext context, const aimer::TrackingConfig &config,
        storage::WriteObserver observer) : context_(std::move(context)), config_(config),
        profiles_(context_, config_), observer_(std::move(observer)) {
    if (context_.settings_schema != desktopSettingsSchema) fail("SETTINGS_CONTEXT_SCHEMA");
}
DataContracts SettingsStore::contracts(const aimer::TrackingConfig &config) {
    auto manifest = config.snapshot()->manifestSha256();
    std::transform(manifest.begin(), manifest.end(), manifest.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return {std::string(desktopSettingsSchema), AIME_SETTINGS_DEFINITION_SHA256,
        std::string(aimer::trackingProfileSchema), manifest};
}
std::string SettingsStore::defaultValues() {
    return Json{{"target", "ct_head"}, {"game_sensitivity", 1.0}, {"tracking_strength", 1.0},
        {"hotkey_pause", "none"}, {"hotkey_resume", "none"}, {"hotkey_ct_head", "none"}, {"hotkey_t_head", "none"},
        {"hotkey_head_body_adaptive", "none"},
        {"hotkey_voice_enabled", false}, {"key_tracking_enabled", false}, {"hotkey_tracking_trigger", "none"},
        {"hotkey_key_tracking_toggle", "none"},
        {"tracking_profile_name", "默认参数"}, {"benchmark_draft", {{"scenario", "实战观察"}, {"target", "CT Head"},
            {"duration_minutes", "30"}, {"map_name", ""}, {"weapon", ""}, {"distance_m", ""}, {"game_fps_cap", "100"},
            {"resolution", "2048x1536"}, {"msaa", "4x"}, {"fsr_profile", "关闭"}}},
        {"window", {{"width", 1120}, {"height", 860}}}}.dump();
}
std::string SettingsStore::validateValues(std::string_view values) { return preferences(values).dump(); }
bool SettingsStore::canReadContracts(std::string_view contract, const aimer::TrackingConfig &config) {
    const auto supplied = runtime::detail::objectFromJson(contract, "SETTINGS");
    return readableContract(supplied, Json::parse(dataContractsJson(contracts(config))));
}
DesktopSettings SettingsStore::decode(std::string_view bytes) const {
    return decodeDocument(bytes, false);
}
DesktopSettings SettingsStore::decodeForInheritance(std::string_view bytes) const {
    return decodeDocument(bytes, true);
}
DesktopSettings SettingsStore::decodeDocument(std::string_view bytes, bool inheritance) const {
    const auto document = runtime::detail::objectFromJson(bytes, "SETTINGS");
    runtime::detail::keysExactly(document, {"schema", "data_contract", "commit_sequence", "profile", "values"});
    const auto &contract = document.at("data_contract");
    bool readable = canReadContracts(contract.dump(), config_);
    if (!readable && inheritance) {
        auto expected = Json::parse(dataContractsJson(contracts(config_)));
        auto manifest = std::string(aimer::legacyTrackingManifestSha256);
        std::transform(manifest.begin(), manifest.end(), manifest.begin(), [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        });
        expected["parameters_manifest_sha256"] = manifest;
        readable = readableContract(contract, std::move(expected));
    }
    if (text(document, "schema") != desktopSettingsSchema || !readable) fail("SETTINGS_CONTRACT");
    auto values = runtime::detail::objectFromJson(document.at("values").dump(), "SETTINGS");
    const auto definition = contract.at("settings_definition_sha256").get<std::string>();
    if (definition == fourHotkeyDefinition) {
        if (values.contains("hotkey_head_body_adaptive")) fail("SETTINGS_CONTRACT");
        values["hotkey_head_body_adaptive"] = "none";
    }
    if (definition == fourHotkeyDefinition || definition == fiveHotkeyDefinition) {
        for (const auto *key : {"hotkey_voice_enabled", "key_tracking_enabled", "hotkey_tracking_trigger"})
            if (values.contains(key)) fail("SETTINGS_CONTRACT");
        values["hotkey_voice_enabled"] = false;
        values["key_tracking_enabled"] = false;
        values["hotkey_tracking_trigger"] = "none";
    }
    if (definition != AIME_SETTINGS_DEFINITION_SHA256) {
        if (values.contains("hotkey_key_tracking_toggle")) fail("SETTINGS_CONTRACT");
        values["hotkey_key_tracking_toggle"] = "none";
    }
    const auto &profile = document.at("profile");
    runtime::detail::keysExactly(profile, {"relative_profile_path", "document_sha256", "profile_sha256", "manifest_sha256"});
    ProfileReference reference = {text(profile, "relative_profile_path"), text(profile, "document_sha256"),
        text(profile, "profile_sha256"), text(profile, "manifest_sha256")};
    ProfileService::validateReference(reference);
    auto manifest = contract.at("parameters_manifest_sha256").get<std::string>();
    std::transform(manifest.begin(), manifest.end(), manifest.begin(), [](unsigned char c) {
        return static_cast<char>(std::toupper(c));
    });
    if (reference.manifest_sha256 != manifest) fail("SETTINGS_PROFILE_CONTRACT");
    return {sequence(document), std::move(reference), preferences(values.dump()).dump()};
}
std::string SettingsStore::encode(const DesktopSettings &settings) const {
    if (!settings.commit_sequence) fail("SETTINGS_SEQUENCE");
    const auto bytes = Json{{"schema", desktopSettingsSchema}, {"data_contract", Json::parse(dataContractsJson(contracts(config_)))},
        {"commit_sequence", settings.commit_sequence}, {"profile", referenceJson(settings.profile)},
        {"values", preferences(settings.values_json)}}.dump(2) + "\n";
    if (bytes.size() > 1024 * 1024) fail("SETTINGS_JSON_SIZE");
    return bytes;
}
SettingsRecovery SettingsStore::inspect() const {
    SettingsRecovery result;
    const auto current = context_.data_root / "settings.json";
    try {
        runtime::requireWritablePath(context_, current);
        if (QFile::exists(storage::name(current))) {
            const auto bytes = storage::read(context_, current);
            auto settings = decode(std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())));
            (void)profiles_.load(settings.profile);
            result.current = CommittedSettings{std::move(settings), rawHash(bytes)};
        }
    } catch (const std::runtime_error &error) { result.current_error = error.what(); }
    const auto history = context_.data_root / "history";
    try {
        if (!historyDirectory(context_, history)) return result;
    } catch (const std::runtime_error &error) {
        result.history_error = error.what();
        return result;
    }
    // Streaming, bounded discovery; never recurse into data/Profile/temp directories.
    std::size_t count = 0;
    qsizetype totalBytes = 0;
    for (const auto &entry : QDirListing(storage::name(history), {"*.settings.json"}, QDirListing::IteratorFlag::FilesOnly)) {
        if (++count > 1024) {
            result.history_error = "STORE_HISTORY_LIMIT";
            result.history.clear();
            break;
        }
        const auto file = entry.fileName();
        if (entry.size() < 0 || entry.size() > 1024 * 1024 || entry.size() > 16 * 1024 * 1024 - totalBytes) {
            result.history_error = "STORE_HISTORY_SIZE";
            result.history.clear();
            break;
        }
        totalBytes += entry.size();
        try {
            const auto bytes = storage::read(context_, history / runtime::pathFromUtf8(file.toStdString()));
            const auto digest = rawHash(bytes);
            if (file.toStdString() != digest + ".settings.json") fail("STORE_HISTORY_HASH");
            auto settings = decode(std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())));
            (void)profiles_.load(settings.profile);
            result.history.push_back({std::move(settings), digest});
        } catch (const std::runtime_error &error) {
            result.rejected_history.push_back(file.toStdString() + ":" + error.what());
        }
    }
    std::sort(result.history.begin(), result.history.end(), [](const auto &left, const auto &right) {
        if (left.settings.commit_sequence != right.settings.commit_sequence)
            return left.settings.commit_sequence > right.settings.commit_sequence;
        return left.document_sha256 < right.document_sha256;
    });
    return result;
}
CommittedSettings SettingsStore::commit(const ProfileReference &profile, std::string_view values,
        std::string_view expected) const {
    (void)profiles_.load(profile);
    const auto validated = preferences(values).dump();
    storage::directory(context_, context_.data_root);
    storage::SettingsOwner owner(context_);
    const auto current = context_.data_root / "settings.json";
    compareCurrent(context_, current, expected);
    std::uint64_t next = 1;
    if (!expected.empty()) {
        const auto bytes = storage::read(context_, current);
        const auto old = decode(std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())));
        (void)profiles_.load(old.profile);
        if (old.commit_sequence == (std::numeric_limits<std::uint64_t>::max)()) fail("SETTINGS_SEQUENCE_OVERFLOW");
        next = old.commit_sequence + 1;
        storage::directory(context_, context_.data_root / "history");
        storage::immutableWrite(context_, context_.data_root / "history" / (std::string(expected) + ".settings.json"),
            bytes, "history", observer_);
    }
    DesktopSettings settings = {next, profile, validated};
    const auto encoded = encode(settings);
    compareCurrent(context_, current, expected);
    storage::atomicWrite(context_, current, QByteArray::fromStdString(encoded), "settings", observer_);
    return {std::move(settings), runtime::sha256Text(encoded)};
}
CommittedSettings SettingsStore::restore(std::string_view selected, std::string_view expected) const {
    if (selected.size() != 64 || selected.find_first_not_of("0123456789abcdef") != std::string_view::npos)
        fail("STORE_HISTORY_REFERENCE");
    storage::SettingsOwner owner(context_);
    const auto current = context_.data_root / "settings.json";
    compareCurrent(context_, current, expected);
    const auto bytes = storage::read(context_, context_.data_root / "history" / (std::string(selected) + ".settings.json"));
    if (rawHash(bytes) != selected) fail("STORE_HISTORY_HASH");
    auto settings = decode(std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())));
    (void)profiles_.load(settings.profile);
    if (!expected.empty() && expected != selected) {
        const auto original = storage::read(context_, current);
        auto suffix = ".invalid-settings.json";
        try {
            const auto old = decode(std::string_view(original.constData(), static_cast<std::size_t>(original.size())));
            (void)profiles_.load(old.profile);
            suffix = ".settings.json";
        } catch (const std::runtime_error &) { /* Preserve damaged bytes outside recovery candidates. */ }
        storage::directory(context_, context_.data_root / "history");
        storage::immutableWrite(context_, context_.data_root / "history" / (std::string(expected) + suffix), original,
            "history", observer_);
    }
    compareCurrent(context_, current, expected);
    storage::atomicWrite(context_, current, bytes, "settings", observer_);
    return {std::move(settings), std::string(selected)};
}
}
