/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "ConfigurationService.hpp"
#include "JsonSupport.hpp"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QScopeGuard>
#include <QtTest>
#include <windows.h>

namespace dt = aime::desktop;
namespace rt = aime::runtime;
using rt::detail::Json;
namespace {
rt::RuntimeContext context(const QString &root, std::string mode = "dev", std::string release = "release-1") {
    rt::RuntimeContext result;
    result.mode = mode; result.release_id = release; result.namespace_id = mode == "release" ? "default" : "dev:test:default";
    result.settings_schema = std::string(dt::desktopSettingsSchema);
    const auto base = rt::fs::path(root.toStdWString());
    result.package_root = base / "package";
    result.data_root = mode == "release" ? base / "LocalAppData/AIMe2/releases" / rt::pathFromUtf8(release) : base / "dev-data";
    result.protected_roots = {rt::fs::path(L"D:/AIMe")};
    dt::storage::directory(result, result.data_root);
    return result;
}
std::string profileBytes(const aimer::TrackingConfig &config, std::int64_t value = 11) {
    auto profile = aimer::ProfileCodec::defaults(config, "2026-10-03T00:00:00Z");
    profile.parameters["motion.ocm_history_capacity"] = value;
    profile.profileSha256 = config.profileSha256(profile.parameters);
    return aimer::ProfileCodec::encode(profile, config);
}
dt::CommittedSettings commit(const rt::RuntimeContext &ctx, const aimer::TrackingConfig &config, std::string_view expected = "") {
    const auto profile = dt::ProfileService(ctx, config).prepare(profileBytes(config));
    auto values = Json::parse(dt::SettingsStore::defaultValues()); values["game_sensitivity"] = 1.23456789;
    values["tracking_profile_name"] = "继承配置";
    values["hotkey_voice_enabled"] = true; values["key_tracking_enabled"] = true;
    values["hotkey_tracking_trigger"] = "Ctrl+Mouse2";
    return dt::SettingsStore(ctx, config).commit(profile, values.dump(), expected);
}
void write(const rt::RuntimeContext &ctx, const rt::fs::path &file, std::string_view text) {
    dt::storage::directory(ctx, file.parent_path());
    dt::storage::atomicWrite(ctx, file, QByteArray(text.data(), static_cast<qsizetype>(text.size())), "fixture");
}
template<class F> void rejects(F operation, std::string_view prefix) {
    bool rejected = false;
    try { operation(); }
    catch (const std::runtime_error &error) { rejected = true; QVERIFY2(std::string_view(error.what()).starts_with(prefix), error.what()); }
    QVERIFY(rejected);
}
QString pattern() { return QCoreApplication::applicationDirPath() + "/a19-XXXXXX"; }
Json legacy(const aimer::TrackingConfig &config, std::string path) {
    return {{"target", "t_head"}, {"game_sensitivity", 1.25}, {"tracking_strength", 1.125},
        {"hotkey_pause", "F8"}, {"tracking_profile_name", "v1 显式配置"},
        {"tracking_profile_path", std::move(path)}, {"tracking_profile_sha256", config.profileSha256(
            aimer::ProfileCodec::decode(profileBytes(config), config).parameters)},
        {"benchmark_draft", {{"scenario", "旧版场景"}, {"ignored", "not adopted"}}},
        {"core_pid", 1234}, {"port", 47639}, {"unrelated", Json::object()}};
}
Json legacySlot(const rt::RuntimeContext &ctx, const aimer::TrackingConfig &config, bool priorDefinition) {
    QFile fixture(QString::fromUtf8(AIME_LEGACY_PROFILE));
    if (!fixture.open(QIODevice::ReadOnly)) throw std::runtime_error("FIXTURE_READ");
    const auto bytes = fixture.readAll();
    if (fixture.error() != QFileDevice::NoError) throw std::runtime_error("FIXTURE_READ");
    auto profile = aimer::ProfileCodec::decodeCompatible(bytes.toStdString(), config);
    profile.parameters["selection.body_first_head_fallback_enabled"] = true;
    profile.parameters["control.body_anchor_offset_ratio"] = 0.15;
    std::string canonical;
    Json parameters = Json::object();
    for (const auto &definition : config.definitions())
        if (profile.parameters.contains(definition.name)) {
            const auto &value = profile.parameters.at(definition.name);
            canonical += definition.name + "=" + config.parameterText(definition.name, value) + "\n";
            parameters[definition.name] = std::visit([](auto item) { return Json(item); }, value);
        }
    auto document = Json::parse(bytes.toStdString());
    document["parameters"] = parameters;
    document["profile_sha256"] = aimer::TrackingConfig::canonicalProfileSha256(canonical);
    const auto raw = document.dump(2) + "\n", digest = rt::sha256Text(raw);
    auto contract = Json::parse(dt::dataContractsJson(dt::SettingsStore::contracts(config)));
    contract["settings_definition_sha256"] = "30f7ba7480163880a47dfbfa5a226b0a82b225225af8c6fd6787e80fbb99fb4e";
    contract["parameters_manifest_sha256"] = QString::fromStdString(profile.manifestSha256).toLower().toStdString();
    auto values = Json::parse(dt::SettingsStore::defaultValues());
    values["game_sensitivity"] = 1.23456789; values["tracking_strength"] = 1.125;
    values["hotkey_pause"] = "F8"; values["hotkey_head_body_adaptive"] = "F9";
    values["benchmark_draft"]["scenario"] = "旧槽草稿";
    for (const auto *key : {"hotkey_voice_enabled", "key_tracking_enabled", "hotkey_tracking_trigger", "hotkey_key_tracking_toggle"}) values.erase(key);
    if (priorDefinition) {
        contract["settings_definition_sha256"] = "cc2f6e78197d8e0e0e1ebf9bb7de485f5c862eb3bcb52524fe2538947ce7c805";
        values.erase("hotkey_head_body_adaptive");
    }
    const Json settings = {{"schema", dt::desktopSettingsSchema}, {"data_contract", contract},
        {"commit_sequence", std::uint64_t{7}}, {"values", values}, {"profile", {
            {"relative_profile_path", "profiles/" + digest + ".json"}, {"document_sha256", digest},
            {"profile_sha256", document["profile_sha256"]}, {"manifest_sha256", profile.manifestSha256}}}};
    write(ctx, ctx.data_root / "profiles" / (digest + ".json"), raw);
    write(ctx, ctx.data_root / "settings.json", settings.dump());
    auto catalogContext = ctx; catalogContext.data_root = ctx.data_root.parent_path().parent_path();
    write(catalogContext, catalogContext.data_root / "catalog.json",
        Json{{"schema", "aime.v2.configuration-catalog.v1"}, {"latest_release_id", ctx.release_id},
            {"releases", {{ctx.release_id, {{"settings_document_sha256", rt::sha256Text(settings.dump())},
                {"data_contract", contract}}}}}}.dump());
    return settings;
}
}
class ConfigurationServiceTests final : public QObject {
    Q_OBJECT
private slots:
    void compatibleBuildReusesBytes() {
        QTemporaryDir temp(pattern()); QVERIFY(temp.isValid()); aimer::TrackingConfig config;
        auto ctx = context(temp.path()); const auto saved = commit(ctx, config);
        dt::ConfigurationService service(ctx, config); const auto first = service.initialize();
        QVERIFY(first.current); QCOMPARE(first.current->document_sha256, saved.document_sha256);
        ctx.build_id = rt::sha256Text("new GUI Core worker build"); ctx.instance_id = "new-instance";
        const auto again = dt::ConfigurationService(ctx, config).initialize();
        QVERIFY(again.current); QCOMPARE(again.current->document_sha256, saved.document_sha256);
        QVERIFY(!QFile::exists(dt::storage::name(ctx.data_root / "history")));
        QVERIFY(!QFile::exists(dt::storage::name(ctx.data_root / "catalog.json")));
    }
    void explicitModernSettingsPreservesWholeConfiguration_data() {
        QTest::addColumn<QString>("definition");
        QTest::newRow("current Settings") << QString::fromUtf8(AIME_SETTINGS_DEFINITION_SHA256);
        QTest::newRow("five hotkey Settings") << QStringLiteral("30f7ba7480163880a47dfbfa5a226b0a82b225225af8c6fd6787e80fbb99fb4e");
        QTest::newRow("v211 published Settings") << QStringLiteral("00a75252e584d6597bb6d083b2f744caa3d0bfba7257d6c43c9c4133b9c74809");
        QTest::newRow("v211 source Settings") << QStringLiteral("619b183229b4c4a68b49be8312ae8ad7ab0ad55daaa70404d09038fdbb52ac63");
    }
    void explicitModernSettingsPreservesWholeConfiguration() {
        QFETCH(QString, definition);
        QTemporaryDir temp(pattern()); QVERIFY(temp.isValid()); aimer::TrackingConfig config;
        const auto old = context(temp.path(), "release", "source");
        const auto target = context(temp.path(), "release", "target");
        auto profile = aimer::ProfileCodec::defaults(config, "2026-10-03T00:00:00Z");
        profile.parameters["control.x_enabled"] = true; profile.parameters["control.y_enabled"] = false;
        profile.parameters["control.x_tracking_ratio"] = 0.65;
        profile.parameters["control.y_tracking_ratio"] = 1.35;
        profile.parameters["control.cs2_jacobian_calibration_x"] = 2.0;
        profile.parameters["selection.body_first_head_fallback_enabled"] = true;
        profile.profileSha256 = config.profileSha256(profile.parameters);
        const auto bytes = aimer::ProfileCodec::encode(profile, config);
        const auto reference = dt::ProfileService(old, config).prepare(bytes);
        auto values = Json::parse(dt::SettingsStore::defaultValues());
        values["hotkey_head_body_adaptive"] = "Alt+C";
        values["hotkey_pause"] = "F9";
        values["key_tracking_enabled"] = true; values["hotkey_tracking_trigger"] = "Ctrl+Mouse4";
        values["hotkey_voice_enabled"] = true;
        values["hotkey_key_tracking_toggle"] = "Shift+F8";
        const auto saved = dt::SettingsStore(old, config).commit(reference, values.dump(), "");
        const auto savedDocument = Json::parse(dt::storage::read(old, old.data_root / "settings.json").toStdString());
        auto document = savedDocument;
        document["data_contract"]["settings_definition_sha256"] = definition.toStdString();
        if (definition != QString::fromUtf8(AIME_SETTINGS_DEFINITION_SHA256)) {
            document["values"].erase("hotkey_key_tracking_toggle");
            values["hotkey_key_tracking_toggle"] = "none";
        }
        if (definition.startsWith("30f7ba")) {
            for (const auto *key : {"hotkey_voice_enabled", "key_tracking_enabled", "hotkey_tracking_trigger"})
                document["values"].erase(key);
            values["hotkey_voice_enabled"] = false; values["key_tracking_enabled"] = false;
            values["hotkey_tracking_trigger"] = "none";
        }
        const auto selected = old.data_root / "settings.json";
        write(old, selected, document.dump());
        const auto settingsHash = rt::sha256File(selected);
        const auto profileHash = rt::sha256File(old.data_root / rt::pathFromUtf8(reference.relative_profile_path));
        const auto imported = dt::ConfigurationService(target, config).readV1(selected);
        QCOMPARE(Json::parse(imported.values_json), values);
        QCOMPARE(aimer::ProfileCodec::decodeCompatible(imported.profile_document, config).parameters, profile.parameters);
        QVERIFY(!dt::SettingsStore(target, config).inspect().current);
        QCOMPARE(rt::sha256File(selected), settingsHash);
        QCOMPARE(rt::sha256File(old.data_root / rt::pathFromUtf8(reference.relative_profile_path)), profileHash);
        document["profile"]["profile_sha256"] = std::string(64, 'A');
        write(old, selected, document.dump());
        rejects([&] { (void)dt::ConfigurationService(target, config).readV1(selected); }, "CONFIG_IMPORT_PROFILE_HASH");
        document = savedDocument;
        document["data_contract"]["settings_definition_sha256"] = std::string(64, '0');
        write(old, selected, document.dump());
        rejects([&] { (void)dt::ConfigurationService(target, config).readV1(selected); }, "SETTINGS_CONTRACT");
        document = savedDocument;
        document["profile"]["relative_profile_path"] = "../outside.json";
        write(old, selected, document.dump());
        QVERIFY_EXCEPTION_THROWN((void)dt::ConfigurationService(target, config).readV1(selected), std::runtime_error);
        QVERIFY(!dt::SettingsStore(target, config).inspect().current);
    }
    void explicitSelectedSettingsReadOnlyProbe() {
        const auto selection = qEnvironmentVariable("AIME_TEST_SELECTED_SETTINGS");
        if (selection.isEmpty()) QSKIP("Optional explicitly selected Settings source not supplied");
        QTemporaryDir temp(pattern()); QVERIFY(temp.isValid()); aimer::TrackingConfig config;
        const auto target = context(temp.path(), "release", "selected-target");
        const auto selected = rt::fs::path(selection.toStdWString());
        auto sourceContext = target;
        sourceContext.data_root = selected.parent_path();
        const auto raw = dt::storage::read(sourceContext, selected).toStdString();
        const auto settings = dt::SettingsStore(target, config).decodeForInheritance(raw);
        const auto profileFile = selected.parent_path() / rt::pathFromUtf8(settings.profile.relative_profile_path);
        const auto settingsHash = rt::sha256File(selected), profileHash = rt::sha256File(profileFile);
        const auto imported = dt::ConfigurationService(target, config).readV1(selected);
        QCOMPARE(Json::parse(imported.values_json), Json::parse(settings.values_json));
        QCOMPARE(imported.profile_document, dt::storage::read(sourceContext, profileFile).toStdString());
        QCOMPARE(aimer::ProfileCodec::decodeCompatible(imported.profile_document, config).parameters.size(), std::size_t{133});
        QCOMPARE(rt::sha256File(selected), settingsHash); QCOMPARE(rt::sha256File(profileFile), profileHash);
        QVERIFY(!dt::SettingsStore(target, config).inspect().current);
    }
    void explicitV1ReadPreservesAllInputs() {
        QTemporaryDir temp(pattern()); QVERIFY(temp.isValid()); aimer::TrackingConfig config;
        const auto ctx = context(temp.path()); const auto old = ctx.data_root / "旧版 数据";
        write(ctx, old / "AIMeTrackingProfile.json", profileBytes(config));
        const auto source = old / "settings.json"; const auto document = legacy(config, rt::pathToUtf8(old / "AIMeTrackingProfile.json"));
        write(ctx, source, document.dump()); const auto before = rt::sha256File(source);
        const auto parsed = dt::ConfigurationService(ctx, config).readV1(source);
        QCOMPARE(parsed.profile_document, profileBytes(config));
        const auto values = Json::parse(parsed.values_json);
        QCOMPARE(values.at("target").get<std::string>(), std::string("t_head"));
        QCOMPARE(values.at("hotkey_pause").get<std::string>(), std::string("F8"));
        QCOMPARE(values.at("hotkey_voice_enabled"), Json(false));
        QCOMPARE(values.at("key_tracking_enabled"), Json(false));
        QCOMPARE(values.at("hotkey_tracking_trigger"), Json("none"));
        QCOMPARE(values.at("benchmark_draft").at("scenario").get<std::string>(), std::string("旧版场景"));
        QVERIFY(!values.contains("core_pid")); QVERIFY(!values.contains("port"));
        QVERIFY(!values.at("benchmark_draft").contains("ignored"));
        QCOMPARE(rt::sha256File(source), before);
        QCOMPARE(rt::sha256File(old / "AIMeTrackingProfile.json"), rt::sha256Text(parsed.profile_document));
        QVERIFY(!dt::SettingsStore(ctx, config).inspect().current);
    }
    void explicitLegacyManifestReadPreservesSourceIdentity() {
        QTemporaryDir temp(pattern()); QVERIFY(temp.isValid()); aimer::TrackingConfig config;
        const auto ctx = context(temp.path()); const auto old = ctx.data_root / "old";
        QFile fixture(QString::fromUtf8(AIME_LEGACY_PROFILE));
        if (!fixture.open(QIODevice::ReadOnly)) QFAIL("Legacy fixture read failed");
        const auto bytes = fixture.readAll().toStdString();
        QCOMPARE(fixture.error(), QFileDevice::NoError);
        const auto profile = aimer::ProfileCodec::decodeCompatible(bytes, config);
        write(ctx, old / "profile.json", bytes);
        auto settings = legacy(config, "profile.json");
        settings["tracking_profile_sha256"] = profile.profileSha256;
        write(ctx, old / "settings.json", settings.dump());
        const auto settingsHash = rt::sha256File(old / "settings.json");
        const auto parsed = dt::ConfigurationService(ctx, config).readV1(old / "settings.json");
        QCOMPARE(parsed.profile_document, bytes);
        QCOMPARE(aimer::ProfileCodec::decodeCompatible(parsed.profile_document, config).parameters.size(), std::size_t{129});
        QCOMPARE(rt::sha256File(old / "settings.json"), settingsHash);
        QCOMPARE(rt::sha256File(old / "profile.json"), rt::sha256Text(bytes));
        QVERIFY(!dt::SettingsStore(ctx, config).inspect().current);
        settings["tracking_profile_sha256"] = config.snapshot()->profileSha256();
        write(ctx, old / "settings.json", settings.dump());
        rejects([&] { (void)dt::ConfigurationService(ctx, config).readV1(old / "settings.json"); },
                "CONFIG_IMPORT_PROFILE_HASH");
        QVERIFY(!dt::SettingsStore(ctx, config).inspect().current);
    }
    void relocatedV1UsesOnlyNamedAdjacentProfile() {
        QTemporaryDir temp(pattern()); aimer::TrackingConfig config; const auto ctx = context(temp.path());
        auto source = ctx.data_root / "moved/settings.json";
        write(ctx, source.parent_path() / "profile.json", profileBytes(config));
        auto value = legacy(config, rt::pathToUtf8(ctx.data_root / "missing/profile.json"));
        write(ctx, source, value.dump());
        const auto parsed = dt::ConfigurationService(ctx, config).readV1(source);
        QCOMPARE(parsed.profile_document, profileBytes(config));
        value["tracking_profile_sha256"] = std::string(64, 'A'); write(ctx, source, value.dump());
        rejects([&] { (void)dt::ConfigurationService(ctx, config).readV1(source); }, "CONFIG_IMPORT_PROFILE_HASH");
        value = legacy(config, "../moved/profile.json"); write(ctx, source, value.dump());
        rejects([&] { (void)dt::ConfigurationService(ctx, config).readV1(source); }, "CTX_PATH_COMPONENT");
    }
    void malformedImport_data() {
        QTest::addColumn<QString>("document"); QTest::addColumn<QString>("code");
        QTest::newRow("duplicate") << QStringLiteral("{\"target\":\"ct\",\"target\":\"t\"}") << QStringLiteral("IMPORT_JSON_DUPLICATE_KEY");
        QTest::newRow("v2") << QStringLiteral("{\"schema\":\"v2\"}") << QStringLiteral("CONFIG_IMPORT_SCHEMA");
        QTest::newRow("known type") << QStringLiteral("{\"game_sensitivity\":true}") << QStringLiteral("SETTINGS_TYPE");
        QTest::newRow("known range") << QStringLiteral("{\"tracking_strength\":2}") << QStringLiteral("SETTINGS_RANGE");
        QTest::newRow("partial reference") << QStringLiteral("{\"tracking_profile_path\":\"profile.json\"}") << QStringLiteral("CONFIG_IMPORT_PROFILE");
        QTest::newRow("hotkey conflict") << QStringLiteral("{\"hotkey_pause\":\"F8\",\"hotkey_resume\":\"F8\"}") << QStringLiteral("SETTINGS_HOTKEY_CONFLICT");
    }
    void malformedImport() {
        QFETCH(QString, document); QFETCH(QString, code); QTemporaryDir temp(pattern()); aimer::TrackingConfig config;
        const auto ctx = context(temp.path()); const auto input = ctx.data_root / "old/settings.json";
        write(ctx, input, document.toStdString()); const auto before = rt::sha256File(input);
        rejects([&] { (void)dt::ConfigurationService(ctx, config).readV1(input); }, code.toStdString());
        QCOMPARE(rt::sha256File(input), before); QVERIFY(!dt::SettingsStore(ctx, config).inspect().current);
    }
    void firstUseDefaultsAndLegacyAlias() {
        QTemporaryDir temp(pattern()); aimer::TrackingConfig config; const auto ctx = context(temp.path());
        const auto file = ctx.data_root / "v1/settings.json";
        write(ctx, file, "{\"hotkey_pause_toggle\":\"F8\",\"core_pid\":9}");
        const auto imported = dt::ConfigurationService(ctx, config).readV1(file);
        QCOMPARE(aimer::ProfileCodec::decode(imported.profile_document, config).parameters, config.defaultValues());
        QCOMPARE(Json::parse(imported.values_json).at("hotkey_pause").get<std::string>(), std::string("F8"));
    }
    void absentDriveFallbackStillChecksHash() {
        QTemporaryDir temp(pattern()); aimer::TrackingConfig config; const auto ctx = context(temp.path());
        wchar_t absent = L'\0';
        for (wchar_t drive = L'Z'; drive >= L'A'; --drive) {
            const std::wstring root = {drive, L':', L'\\'};
            if (GetDriveTypeW(root.c_str()) == DRIVE_NO_ROOT_DIR) { absent = drive; break; }
        }
        QVERIFY(absent != L'\0');
        const auto source = ctx.data_root / "old/settings.json";
        write(ctx, source.parent_path() / "profile.json", profileBytes(config));
        const auto unavailable = rt::fs::path(std::wstring(1, absent) + L":/removed/profile.json");
        auto value = legacy(config, rt::pathToUtf8(unavailable)); write(ctx, source, value.dump());
        QCOMPARE(dt::ConfigurationService(ctx, config).readV1(source).profile_document, profileBytes(config));
        value["tracking_profile_sha256"] = std::string(64, 'A'); write(ctx, source, value.dump());
        rejects([&] { (void)dt::ConfigurationService(ctx, config).readV1(source); }, "CONFIG_IMPORT_PROFILE_HASH");
    }
    void catalogPublicationLocksCurrentSlot() {
        QTemporaryDir temp(pattern()); aimer::TrackingConfig config; const auto ctx = context(temp.path(), "release");
        const auto saved = commit(ctx, config); bool attempted = false;
        dt::ConfigurationService service(ctx, config, [&](std::string_view phase, QSaveFile *) {
            if (phase != "catalog_opened") return;
            attempted = true;
            rejects([&] { (void)dt::SettingsStore(ctx, config).commit(saved.settings.profile, saved.settings.values_json,
                saved.document_sha256); }, "STORE_SETTINGS_BUSY");
        });
        service.recordCommitted(saved); QVERIFY(attempted);
        QCOMPARE(dt::SettingsStore(ctx, config).inspect().current->document_sha256, saved.document_sha256);
        const auto next = context(temp.path(), "release", "next");
        QVERIFY(dt::ConfigurationService(next, config).initialize().current);
    }
    void releaseInheritanceAndRollbackAreIsolated() {
        QTemporaryDir temp(pattern()); aimer::TrackingConfig config; const auto old = context(temp.path(), "release", "old-release");
        const auto saved = commit(old, config); dt::ConfigurationService(old, config).recordCommitted(saved);
        write(old, old.data_root / "cache/marker", "cache"); write(old, old.data_root / "state/marker", "active");
        write(old, old.data_root / "benchmarks/marker", "result");
        const auto priorHash = rt::sha256File(old.data_root / "settings.json");
        const auto settingsReadOnly = CreateFileW(rt::detail::windowsApiPath(old.data_root / "settings.json").c_str(),
            GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        const auto profileReadOnly = CreateFileW(rt::detail::windowsApiPath(old.data_root / rt::pathFromUtf8(saved.settings.profile.relative_profile_path)).c_str(),
            GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        const auto readOnlyGuard = qScopeGuard([settingsReadOnly, profileReadOnly] {
            CloseHandle(settingsReadOnly); CloseHandle(profileReadOnly);
        });
        QVERIFY(settingsReadOnly != INVALID_HANDLE_VALUE && profileReadOnly != INVALID_HANDLE_VALUE);
        const auto next = context(temp.path(), "release", "new-release");
        const auto inherited = dt::ConfigurationService(next, config).initialize();
        QVERIFY(inherited.current); QVERIFY(inherited.notice.empty());
        QCOMPARE(inherited.current->settings.values_json, saved.settings.values_json);
        QCOMPARE(inherited.current->settings.profile, saved.settings.profile);
        QCOMPARE(dt::ProfileService(next, config).load(inherited.current->settings.profile).parameters,
            dt::ProfileService(old, config).load(saved.settings.profile).parameters);
        for (const auto *folder : {"cache", "state", "benchmarks", "logs", "history"})
            QVERIFY(!QFile::exists(dt::storage::name(next.data_root / folder)));
        QCOMPARE(rt::sha256File(old.data_root / "settings.json"), priorHash);
        const auto catalog = next.data_root.parent_path().parent_path() / "catalog.json";
        const auto catalogHash = rt::sha256File(catalog);
        const auto rollback = dt::ConfigurationService(old, config).initialize(); QVERIFY(rollback.current);
        QCOMPARE(rollback.current->document_sha256, saved.document_sha256);
        QCOMPARE(rt::sha256File(catalog), catalogHash);
        auto changed = Json::parse(inherited.current->settings.values_json); changed["target"] = "t";
        const auto newSaved = dt::SettingsStore(next, config).commit(inherited.current->settings.profile, changed.dump(), inherited.current->document_sha256);
        dt::ConfigurationService(next, config).recordCommitted(newSaved);
        QCOMPARE(rt::sha256File(old.data_root / "settings.json"), priorHash);
        QCOMPARE(dt::ConfigurationService(old, config).initialize().current->settings.values_json, saved.settings.values_json);
    }
    void priorHotkeyDefinitionsInheritanceKeepSourceIdentity_data() {
        QTest::addColumn<QString>("definition");
        QTest::newRow("four-hotkey") << QStringLiteral("cc2f6e78197d8e0e0e1ebf9bb7de485f5c862eb3bcb52524fe2538947ce7c805");
        QTest::newRow("five-hotkey") << QStringLiteral("30f7ba7480163880a47dfbfa5a226b0a82b225225af8c6fd6787e80fbb99fb4e");
        QTest::newRow("v211-published") << QStringLiteral("00a75252e584d6597bb6d083b2f744caa3d0bfba7257d6c43c9c4133b9c74809");
        QTest::newRow("v211-source") << QStringLiteral("619b183229b4c4a68b49be8312ae8ad7ab0ad55daaa70404d09038fdbb52ac63");
    }
    void priorHotkeyDefinitionsInheritanceKeepSourceIdentity() {
        QFETCH(QString, definition);
        QTemporaryDir temp(pattern()); QVERIFY(temp.isValid()); aimer::TrackingConfig config;
        const auto old = context(temp.path(), "release", "old-definition"); const auto saved = commit(old, config);
        auto document = Json::parse(dt::SettingsStore(old, config).encode(saved.settings));
        document["data_contract"]["settings_definition_sha256"] = definition.toStdString();
        const bool fourHotkey = definition.startsWith("cc2f6e");
        if (fourHotkey) document["values"].erase("hotkey_head_body_adaptive");
        else document["values"]["hotkey_head_body_adaptive"] = "Alt+C";
        document["values"].erase("hotkey_key_tracking_toggle");
        const bool oldActions = fourHotkey || definition.startsWith("30f7ba");
        if (oldActions)
            for (const auto *key : {"hotkey_voice_enabled", "key_tracking_enabled", "hotkey_tracking_trigger"})
                document["values"].erase(key);
        const auto file = old.data_root / "settings.json"; write(old, file, document.dump());
        const auto sourceHash = rt::sha256File(file);
        const auto loaded = dt::ConfigurationService(old, config).initialize(); QVERIFY(loaded.current);
        QCOMPARE(loaded.current->document_sha256, sourceHash); QCOMPARE(rt::sha256File(file), sourceHash);
        const auto next = context(temp.path(), "release", "new-definition");
        const auto inherited = dt::ConfigurationService(next, config).initialize(); QVERIFY(inherited.current);
        auto expected = document["values"];
        if (fourHotkey) expected["hotkey_head_body_adaptive"] = "none";
        if (oldActions) {
            expected["hotkey_voice_enabled"] = false; expected["key_tracking_enabled"] = false;
            expected["hotkey_tracking_trigger"] = "none";
        }
        expected["hotkey_key_tracking_toggle"] = "none";
        QCOMPARE(Json::parse(loaded.current->settings.values_json), expected);
        QCOMPARE(Json::parse(inherited.current->settings.values_json), expected);
        QCOMPARE(dt::ProfileService(next, config).load(inherited.current->settings.profile).parameters,
            dt::ProfileService(old, config).load(saved.settings.profile).parameters);
        QVERIFY(old.data_root != next.data_root);
        const auto targetDocument = rt::detail::objectFromFile(next.data_root / "settings.json");
        QCOMPARE(targetDocument.at("data_contract"), Json::parse(dt::dataContractsJson(dt::SettingsStore::contracts(config))));
        QCOMPARE(rt::sha256File(file), sourceHash);
        QCOMPARE(rt::sha256File(old.data_root / rt::pathFromUtf8(saved.settings.profile.relative_profile_path)),
            saved.settings.profile.document_sha256);
        auto catalog = rt::detail::objectFromFile(old.data_root.parent_path().parent_path() / "catalog.json");
        QCOMPARE(catalog.at("releases").at("old-definition").at("data_contract"), document.at("data_contract"));
    }
    void legacyManifestInheritancePreservesRollback_data() {
        QTest::addColumn<bool>("priorDefinition");
        QTest::newRow("five-hotkey-definition") << false;
        QTest::newRow("four-hotkey-definition") << true;
    }
    void legacyManifestInheritancePreservesRollback() {
        QFETCH(bool, priorDefinition);
        QTemporaryDir temp(pattern()); QVERIFY(temp.isValid()); aimer::TrackingConfig config;
        const auto old = context(temp.path(), "release", "legacy");
        const auto document = legacySlot(old, config, priorDefinition);
        const auto sourceHash = rt::sha256File(old.data_root / "settings.json");
        const auto oldSettings = dt::SettingsStore(old, config).decodeForInheritance(document.dump());
        rejects([&] { (void)dt::SettingsStore(old, config).decode(document.dump()); }, "SETTINGS_CONTRACT");
        const auto profilePath = old.data_root / rt::pathFromUtf8(oldSettings.profile.relative_profile_path);
        const auto sourceProfile = aimer::ProfileCodec::decodeCompatible(dt::storage::read(old, profilePath).toStdString(), config);
        const auto next = context(temp.path(), "release", "current");
        const auto inherited = dt::ConfigurationService(next, config).initialize(); QVERIFY(inherited.current);
        QCOMPARE(inherited.current->settings.values_json, oldSettings.values_json);
        const auto converted = dt::ProfileService(next, config).load(inherited.current->settings.profile);
        QCOMPARE(converted.parameters.size(), std::size_t{133});
        for (const auto &[name, value] : sourceProfile.parameters) QCOMPARE(converted.parameters.at(name), value);
        QCOMPARE(converted.parameters.at("control.x_enabled"), aimer::TrackingParameterValue{true});
        QCOMPARE(converted.parameters.at("control.y_enabled"), aimer::TrackingParameterValue{true});
        QCOMPARE(converted.parameters.at("control.x_tracking_ratio"), aimer::TrackingParameterValue{1.0});
        QCOMPARE(converted.parameters.at("control.y_tracking_ratio"), aimer::TrackingParameterValue{1.0});
        const auto again = dt::ConfigurationService(next, config).initialize(); QVERIFY(again.current);
        QCOMPARE(again.current->document_sha256, inherited.current->document_sha256);
        QCOMPARE(rt::sha256File(old.data_root / "settings.json"), sourceHash);
        QCOMPARE(rt::sha256File(profilePath), oldSettings.profile.document_sha256);
        auto values = Json::parse(again.current->settings.values_json); values["target"] = "t";
        const auto saved = dt::SettingsStore(next, config).commit(again.current->settings.profile,
            values.dump(), again.current->document_sha256);
        dt::ConfigurationService(next, config).recordCommitted(saved);
        QCOMPARE(dt::SettingsStore(old, config).decodeForInheritance(dt::storage::read(old, old.data_root / "settings.json").toStdString()).values_json,
            oldSettings.values_json);
        QCOMPARE(rt::sha256File(old.data_root / "settings.json"), sourceHash);
        QCOMPARE(rt::sha256File(profilePath), oldSettings.profile.document_sha256);
    }
    void legacyManifestInheritanceFailureAndIndexedHistory() {
        QTemporaryDir temp(pattern()); QVERIFY(temp.isValid()); aimer::TrackingConfig config;
        const auto old = context(temp.path(), "release", "legacy");
        const auto document = legacySlot(old, config, true);
        const auto indexedHash = rt::sha256File(old.data_root / "settings.json");
        write(old, old.data_root / "history" / (indexedHash + ".settings.json"), document.dump());
        auto newer = document; newer["values"]["target"] = "t"; newer["commit_sequence"] = std::uint64_t{8};
        write(old, old.data_root / "settings.json", newer.dump());
        const auto sourceHash = rt::sha256File(old.data_root / "settings.json");
        const auto next = context(temp.path(), "release", "current");
        dt::ConfigurationService broken(next, config, [](std::string_view phase, QSaveFile *) {
            if (phase == "settings_written") throw std::runtime_error("INJECTED_LEGACY_FAILURE");
        });
        rejects([&] { (void)broken.initialize(); }, "INJECTED_LEGACY_FAILURE");
        QVERIFY(!dt::SettingsStore(next, config).inspect().current);
        const auto inherited = dt::ConfigurationService(next, config).initialize(); QVERIFY(inherited.current);
        QCOMPARE(inherited.current->settings.values_json,
            dt::SettingsStore(old, config).decodeForInheritance(document.dump()).values_json);
        QCOMPARE(rt::sha256File(old.data_root / "settings.json"), sourceHash);
        QCOMPARE(rt::sha256File(old.data_root / "history" / (indexedHash + ".settings.json")), indexedHash);
    }
    void legacyManifestInheritanceRejectsInvalidSource_data() {
        QTest::addColumn<QString>("kind");
        for (const auto *kind : {"definition", "manifest", "profile-contract", "canonical", "profile-raw", "values"})
            QTest::newRow(kind) << QString::fromLatin1(kind);
    }
    void legacyManifestInheritanceRejectsInvalidSource() {
        QFETCH(QString, kind);
        QTemporaryDir temp(pattern()); QVERIFY(temp.isValid()); aimer::TrackingConfig config;
        const auto old = context(temp.path(), "release", "legacy");
        auto document = legacySlot(old, config, true);
        if (kind == "definition") document["data_contract"]["settings_definition_sha256"] = std::string(64, '0');
        if (kind == "manifest") document["data_contract"]["parameters_manifest_sha256"] = std::string(64, '0');
        if (kind == "profile-contract") document["profile"]["manifest_sha256"] = config.snapshot()->manifestSha256();
        if (kind == "canonical") document["profile"]["profile_sha256"] = std::string(64, '0');
        if (kind == "values") document["values"]["game_sensitivity"] = -1.0;
        if (kind == "profile-raw") {
            const auto file = old.data_root / rt::pathFromUtf8(document["profile"]["relative_profile_path"].get<std::string>());
            write(old, file, dt::storage::read(old, file).toStdString() + " ");
        }
        write(old, old.data_root / "settings.json", document.dump());
        auto catalogContext = old; catalogContext.data_root = old.data_root.parent_path().parent_path();
        const auto catalogFile = catalogContext.data_root / "catalog.json";
        auto catalog = rt::detail::objectFromFile(catalogFile);
        catalog["releases"]["legacy"]["settings_document_sha256"] = rt::sha256Text(document.dump());
        catalog["releases"]["legacy"]["data_contract"] = document["data_contract"];
        write(catalogContext, catalogFile, catalog.dump());
        const auto sourceHash = rt::sha256File(old.data_root / "settings.json");
        const auto next = context(temp.path(), "release", "current");
        const auto rejected = dt::ConfigurationService(next, config).initialize();
        QVERIFY(!rejected.current); QVERIFY(!rejected.notice.empty());
        QVERIFY(!dt::SettingsStore(next, config).inspect().current);
        QCOMPARE(rt::sha256File(old.data_root / "settings.json"), sourceHash);
    }
    void inheritanceFailurePreservesSourceAndRetries() {
        QTemporaryDir temp(pattern()); aimer::TrackingConfig config; const auto old = context(temp.path(), "release", "source");
        const auto saved = commit(old, config); dt::ConfigurationService(old, config).recordCommitted(saved);
        const auto next = context(temp.path(), "release", "destination"); const auto before = rt::sha256File(old.data_root / "settings.json");
        dt::ConfigurationService broken(next, config, [](std::string_view phase, QSaveFile *) {
            if (phase == "settings_written") throw std::runtime_error("INJECTED_TARGET_FAILURE");
        });
        rejects([&] { (void)broken.initialize(); }, "INJECTED_TARGET_FAILURE");
        QVERIFY(!dt::SettingsStore(next, config).inspect().current);
        QCOMPARE(rt::sha256File(old.data_root / "settings.json"), before);
        const auto retried = dt::ConfigurationService(next, config).initialize(); QVERIFY(retried.current);
        QCOMPARE(rt::sha256File(old.data_root / "settings.json"), before);
    }
    void interruptedIndexUpdateUsesOnlyIndexedCommittedHistory() {
        QTemporaryDir temp(pattern()); aimer::TrackingConfig config; const auto old = context(temp.path(), "release", "source");
        const auto indexed = commit(old, config); dt::ConfigurationService(old, config).recordCommitted(indexed);
        auto values = Json::parse(indexed.settings.values_json); values["target"] = "t";
        const auto current = dt::SettingsStore(old, config).commit(indexed.settings.profile, values.dump(), indexed.document_sha256);
        const auto next = context(temp.path(), "release", "next");
        const auto inherited = dt::ConfigurationService(next, config).initialize(); QVERIFY(inherited.current);
        QCOMPARE(inherited.current->settings.values_json, indexed.settings.values_json);
        QVERIFY(inherited.current->settings.values_json != current.settings.values_json);
        QCOMPARE(rt::sha256File(old.data_root / "settings.json"), current.document_sha256);
        QCOMPARE(rt::sha256File(old.data_root / "history" / (indexed.document_sha256 + ".settings.json")), indexed.document_sha256);
    }
    void damagedIndexOrReferenceDisclosesDefaults() {
        QTemporaryDir temp(pattern()); aimer::TrackingConfig config; const auto old = context(temp.path(), "release", "source");
        const auto saved = commit(old, config); dt::ConfigurationService(old, config).recordCommitted(saved);
        const auto next = context(temp.path(), "release", "destination");
        write(old, old.data_root / "settings.json", "{}");
        const auto failed = dt::ConfigurationService(next, config).initialize();
        QVERIFY(!failed.current); QCOMPARE(failed.notice, std::string("CONFIG_INHERIT_SETTINGS_HASH"));
        QVERIFY(!dt::SettingsStore(next, config).inspect().current);
        // Own-slot damage is a recovery error, never a fallback to another release.
        rejects([&] { (void)dt::ConfigurationService(old, config).initialize(); }, "DATA_FIELDS");
    }
    void catalogFailureKeepsCommittedSettingsAndRepairs() {
        QTemporaryDir temp(pattern()); aimer::TrackingConfig config; const auto ctx = context(temp.path(), "release");
        const auto saved = commit(ctx, config);
        dt::ConfigurationService failed(ctx, config, [](std::string_view phase, QSaveFile *) {
            if (phase == "catalog_written") throw std::runtime_error("INJECTED_CATALOG_FAILURE");
        });
        const auto result = failed.initialize(); QVERIFY(result.current); QCOMPARE(result.notice, std::string("INJECTED_CATALOG_FAILURE"));
        QCOMPARE(result.current->document_sha256, saved.document_sha256);
        QVERIFY(dt::ConfigurationService(ctx, config).initialize().notice.empty());
    }
    void approvedContractMigrationIsOnceOnlyAndRecoverable() {
        QTemporaryDir temp(pattern()); aimer::TrackingConfig config; const auto ctx = context(temp.path()); const auto saved = commit(ctx, config);
        const auto file = ctx.data_root / "settings.json";
        auto source = dt::SettingsStore::contracts(config); source.settings_definition_sha256 = rt::sha256Text("approved-prior-definition");
        auto document = rt::detail::objectFromFile(file); document["data_contract"] = Json::parse(dt::dataContractsJson(source));
        write(ctx, file, document.dump()); const auto before = rt::sha256File(file);
        const auto validate = [&ctx, &config, &source](std::string_view bytes, const dt::DataContracts &contract) {
            if (dt::dataCompatibilityId(contract) != dt::dataCompatibilityId(source)) throw std::runtime_error("SOURCE_CONTRACT");
            auto doc = rt::detail::objectFromJson(bytes); doc["data_contract"] = Json::parse(dt::dataContractsJson(dt::SettingsStore::contracts(config)));
            const auto checked = dt::SettingsStore(ctx, config).decode(doc.dump()); (void)dt::ProfileService(ctx, config).load(checked.profile);
        };
        dt::ConfigurationService service(ctx, config);
        rejects([&] { (void)service.initialize(); }, "SETTINGS_CONTRACT");
        rejects([&] { (void)service.migrateDev(source, {{"/values/game_sensitivity", "false"}}, validate); }, "SETTINGS_TYPE");
        QCOMPARE(rt::sha256File(file), before);
        const auto held = CreateFileW(rt::detail::windowsApiPath(file).c_str(), GENERIC_READ,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        QVERIFY(held != INVALID_HANDLE_VALUE);
        {
            const auto heldGuard = qScopeGuard([held] { CloseHandle(held); });
            rejects([&] { (void)service.migrateDev(source, {{"/values/window/width", "1200"}}, validate); }, "DATA_WRITE_COMMIT");
            QCOMPARE(rt::sha256File(file), before);
            QCOMPARE(rt::sha256File(ctx.data_root / "history" / (before + ".settings.json")), before);
        }
        QVERIFY(service.migrateDev(source, {{"/values/window/width", "1200"}}, validate));
        const auto after = rt::sha256File(file);
        QVERIFY(!service.migrateDev(source, {{"/values/window/width", "1200"}}, validate));
        QCOMPARE(rt::sha256File(file), after);
        QCOMPARE(rt::sha256File(ctx.data_root / "history" / (before + ".settings.json")), before);
        const auto loaded = service.initialize(); QVERIFY(loaded.current);
        QCOMPARE(loaded.current->settings.profile, saved.settings.profile);
        QCOMPARE(Json::parse(loaded.current->settings.values_json).at("window").at("width").get<int>(), 1200);
    }
};
QTEST_GUILESS_MAIN(ConfigurationServiceTests)
#include "ConfigurationServiceTests.moc"
