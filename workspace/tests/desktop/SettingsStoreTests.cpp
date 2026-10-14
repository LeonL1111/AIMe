/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "SettingsStore.hpp"
#include "JsonSupport.hpp"
#include "WindowsPath.hpp"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QTemporaryDir>
#include <QtTest>
#include <windows.h>
#include <cmath>
#include <limits>

namespace dt = aime::desktop;
namespace rt = aime::runtime;
using rt::detail::Json;
namespace {
rt::RuntimeContext context(const QString &root) {
    rt::RuntimeContext value;
    value.mode = "test";
    value.settings_schema = std::string(dt::desktopSettingsSchema);
    value.data_root = rt::fs::path(root.toStdWString()) / L"数据 空格";
    value.package_root = rt::fs::path(root.toStdWString()) / "package";
    dt::storage::directory(value, value.data_root);
    return value;
}
std::string templateBytes() {
    QFile file(QString::fromUtf8(AIME_PROFILE_TEMPLATE));
    if (!file.open(QIODevice::ReadOnly)) throw std::runtime_error("FIXTURE_READ");
    return file.readAll().toStdString();
}
std::string secondBytes() {
    auto json = Json::parse(templateBytes());
    json["created_at"] = "2026-10-03T00:00:00Z";
    return json.dump(2) + "\n";
}
template<class F> void rejects(F operation, std::string_view prefix) {
    bool rejected = false;
    try { operation(); }
    catch (const std::runtime_error &error) {
        rejected = true;
        QVERIFY2(std::string_view(error.what()).starts_with(prefix), error.what());
    }
    QVERIFY2(rejected, "Invalid operation accepted");
}
dt::CommittedSettings initial(const rt::RuntimeContext &ctx, const aimer::TrackingConfig &config) {
    const auto reference = dt::ProfileService(ctx, config).prepare(templateBytes());
    return dt::SettingsStore(ctx, config).commit(reference, dt::SettingsStore::defaultValues(), "");
}
QString tempPattern() { return QCoreApplication::applicationDirPath() + "/a17-XXXXXX"; }
}
class SettingsStoreTests final : public QObject {
    Q_OBJECT
private slots:
    void hashesAndImmutableBytes();
    void strictSettingsAndDefaultCompatibility();
    void priorDefinitionsKeepBytesAndAddDefaults_data();
    void priorDefinitionsKeepBytesAndAddDefaults();
    void v211DefinitionPreservesPreferences_data();
    void v211DefinitionPreservesPreferences();
    void committedHistoryAndOrphans();
    void corruptionAndExplicitRestore();
    void optimisticConflictAndOwnership();
    void permissionAndWriteFailures();
    void exportSavedIdentityAndBoundaries();
    void exportSavedFailuresAndCompetingPublishers();
    void exportTermination_data();
    void exportTermination();
    void firstCommitTermination_data();
    void firstCommitTermination();
    void malformedProfileRecovery();
    void historyLimitsKeepCurrent();
    void historyAccessFailureKeepsCurrent();
    void terminationAtEveryWritePoint_data();
    void terminationAtEveryWritePoint();
};
void SettingsStoreTests::hashesAndImmutableBytes() {
    QTemporaryDir temporary(tempPattern()); QVERIFY(temporary.isValid());
    const auto ctx = context(temporary.path()); aimer::TrackingConfig config;
    dt::ProfileService profiles(ctx, config);
    const auto first = profiles.prepare(templateBytes());
    const auto equivalent = profiles.prepare(Json::parse(templateBytes()).dump());
    QCOMPARE(first.profile_sha256, equivalent.profile_sha256);
    QCOMPARE(first.manifest_sha256, equivalent.manifest_sha256);
    QVERIFY(first.document_sha256 != equivalent.document_sha256);
    QCOMPARE(profiles.prepare(templateBytes()), first);
    const auto file = ctx.data_root / rt::pathFromUtf8(first.relative_profile_path);
    dt::storage::atomicWrite(ctx, file, QByteArrayLiteral("corrupt"), "fixture");
    rejects([&] { (void)profiles.prepare(templateBytes()); }, "STORE_IMMUTABLE_CHANGED");
    QCOMPARE(dt::storage::read(ctx, file), QByteArrayLiteral("corrupt"));
    rejects([&] { (void)profiles.load(first); }, "STORE_PROFILE_RAW_HASH");
    auto bad = equivalent; bad.relative_profile_path = "../" + bad.relative_profile_path;
    rejects([&] { (void)profiles.load(bad); }, "STORE_PROFILE_REFERENCE");
    bad = equivalent; bad.profile_sha256 = std::string(64, 'A');
    rejects([&] { (void)profiles.load(bad); }, "STORE_PROFILE_HASH");
}
void SettingsStoreTests::strictSettingsAndDefaultCompatibility() {
    QTemporaryDir temporary(tempPattern()); const auto ctx = context(temporary.path()); aimer::TrackingConfig config;
    dt::SettingsStore store(ctx, config);
    const auto saved = initial(ctx, config);
    const auto document = store.encode(saved.settings);
    QCOMPARE(store.decode(document).profile, saved.settings.profile);
    QFile file(QString::fromUtf8(AIME_SETTINGS_TEMPLATE));
    if (!file.open(QIODevice::ReadOnly)) QFAIL("Settings template open failed");
    QCOMPARE(Json::parse(dt::SettingsStore::defaultValues()), Json::parse(file.readAll().toStdString()).at("values"));
    const auto defaults = Json::parse(saved.settings.values_json);
    QCOMPARE(defaults.at("hotkey_voice_enabled"), Json(false));
    QCOMPARE(defaults.at("key_tracking_enabled"), Json(false));
    QCOMPARE(defaults.at("hotkey_tracking_trigger"), Json("none"));
    QCOMPARE(defaults.at("hotkey_key_tracking_toggle"), Json("none"));
    auto json = Json::parse(document);
    const auto invalid = [&](const Json &value, std::string_view code) {
        rejects([&] { (void)store.decode(value.dump()); }, code);
    };
    auto changed = json; changed["token"] = "secret"; invalid(changed, "DATA_FIELDS");
    changed = json; changed["values"]["core_pid"] = 123; invalid(changed, "DATA_FIELDS");
    changed = json; changed["values"]["tracking_strength"] = 1.6; invalid(changed, "SETTINGS_RANGE");
    changed = json; changed["values"]["window"]["width"] = 0; invalid(changed, "SETTINGS_WINDOW");
    changed = json; changed["values"]["hotkey_pause"] = "F"; invalid(changed, "SETTINGS_HOTKEY");
    changed = json; changed["values"]["hotkey_pause"] = "Alt+F4"; invalid(changed, "SETTINGS_HOTKEY");
    for (const auto *binding : {"Mouse1", "Ctrl+Mouse2"}) {
        auto primary = json;
        primary["values"]["hotkey_tracking_trigger"] = binding;
        primary["values"]["key_tracking_enabled"] = true;
        QCOMPARE(Json::parse(store.decode(primary.dump()).values_json), primary["values"]);
        for (const auto *field : {"hotkey_pause", "hotkey_resume", "hotkey_ct_head", "hotkey_t_head", "hotkey_head_body_adaptive", "hotkey_key_tracking_toggle"}) {
            changed = json; changed["values"][field] = binding; invalid(changed, "SETTINGS_HOTKEY");
        }
    }
    changed = json; changed["values"]["hotkey_pause"] = "Ctrl+A";
    changed["values"]["hotkey_resume"] = "Shift+A"; invalid(changed, "SETTINGS_HOTKEY_CONFLICT");
    for (const auto *key : {"hotkey_voice_enabled", "key_tracking_enabled", "hotkey_tracking_trigger", "hotkey_key_tracking_toggle"}) {
        changed = json; changed["values"].erase(key); invalid(changed, "DATA_FIELDS");
        for (const auto &wrong : {Json(nullptr), Json(1), Json::array(), Json::object()}) {
            changed = json; changed["values"][key] = wrong; invalid(changed, "SETTINGS_TYPE");
        }
    }
    for (const auto *key : {"hotkey_voice_enabled", "key_tracking_enabled"}) {
        changed = json; changed["values"][key] = "false"; invalid(changed, "SETTINGS_TYPE");
    }
    changed = json; changed["values"]["hotkey_tracking_trigger"] = false; invalid(changed, "SETTINGS_TYPE");
    changed = json; changed["values"]["hotkey_key_tracking_toggle"] = false; invalid(changed, "SETTINGS_TYPE");
    auto missingToggle = defaults; missingToggle.erase("hotkey_key_tracking_toggle");
    rejects([&] { (void)dt::SettingsStore::validateValues(missingToggle.dump()); }, "DATA_FIELDS");
    for (const auto *field : {"hotkey_pause", "hotkey_resume", "hotkey_ct_head", "hotkey_t_head",
            "hotkey_head_body_adaptive", "hotkey_tracking_trigger"}) {
        changed = json; changed["values"][field] = "Ctrl+F8";
        changed["values"]["hotkey_key_tracking_toggle"] = "Shift+F8";
        invalid(changed, "SETTINGS_HOTKEY_CONFLICT");
    }
    for (const auto *binding : {"A", "Alt+F4", "Ctrl+Alt+Delete"}) {
        changed = json; changed["values"]["hotkey_key_tracking_toggle"] = binding;
        invalid(changed, "SETTINGS_HOTKEY");
    }
    changed = json; changed["values"]["hotkey_key_tracking_toggle"] = "Ctrl+Mouse5";
    QCOMPARE(Json::parse(store.decode(changed.dump()).values_json), changed["values"]);
    const auto toggleSaved = store.commit(saved.settings.profile, changed["values"].dump(), saved.document_sha256);
    QCOMPARE(Json::parse(store.inspect().current->settings.values_json), changed["values"]);
    QCOMPARE(Json::parse(store.encode(toggleSaved.settings))["values"], changed["values"]);
    changed = json; changed["values"]["hotkey_tracking_trigger"] = "A"; invalid(changed, "SETTINGS_HOTKEY");
    changed = json; changed["values"]["hotkey_tracking_trigger"] = "Ctrl+Alt+Delete"; invalid(changed, "SETTINGS_HOTKEY");
    changed = json; changed["values"]["hotkey_head_body_adaptive"] = "Alt+C";
    changed["values"]["hotkey_tracking_trigger"] = "Ctrl+C"; invalid(changed, "SETTINGS_HOTKEY_CONFLICT");
    changed = json; changed["values"]["key_tracking_enabled"] = true; invalid(changed, "SETTINGS_HOTKEY");
    changed = json; changed["values"]["hotkey_voice_enabled"] = true;
    changed["values"]["key_tracking_enabled"] = true; changed["values"]["hotkey_tracking_trigger"] = "Ctrl+Mouse5";
    QCOMPARE(store.decode(changed.dump()).values_json, changed["values"].dump());
    changed = json; changed["commit_sequence"] = -1; invalid(changed, "SETTINGS_SEQUENCE");
    changed = json; changed["data_contract"]["settings_definition_sha256"] = std::string(64, 'a');
    invalid(changed, "SETTINGS_CONTRACT");
    rejects([&] { (void)store.decode("{\"schema\":1,\"schema\":2}"); }, "SETTINGS_JSON_DUPLICATE");
    rejects([&] { (void)store.decode(std::string(1024 * 1024 + 1, ' ')); }, "SETTINGS_JSON_SIZE");
    changed = json; changed["values"]["game_sensitivity"] = "1.0"; invalid(changed, "SETTINGS_TYPE");
    changed = json; changed["values"]["game_sensitivity"] = 1e100; invalid(changed, "SETTINGS_RANGE");
    changed = json; changed["values"]["game_sensitivity"] = static_cast<double>((std::numeric_limits<float>::max)());
    QCOMPARE(store.decode(changed.dump()).values_json, changed["values"].dump());
    changed["values"]["game_sensitivity"] = std::nextafter(static_cast<double>((std::numeric_limits<float>::max)()),
        (std::numeric_limits<double>::max)());
    invalid(changed, "SETTINGS_RANGE");
    changed = json; changed["values"]["benchmark_draft"]["duration_minutes"] = "";
    QCOMPARE(store.decode(changed.dump()).values_json, changed["values"].dump());
    changed = json; changed["commit_sequence"] = (std::numeric_limits<std::uint64_t>::max)();
    QCOMPARE(store.decode(changed.dump()).commit_sequence, (std::numeric_limits<std::uint64_t>::max)());
}
void SettingsStoreTests::priorDefinitionsKeepBytesAndAddDefaults_data() {
    QTest::addColumn<QString>("definition");
    QTest::newRow("four-hotkey") << QStringLiteral("cc2f6e78197d8e0e0e1ebf9bb7de485f5c862eb3bcb52524fe2538947ce7c805");
    QTest::newRow("five-hotkey") << QStringLiteral("30f7ba7480163880a47dfbfa5a226b0a82b225225af8c6fd6787e80fbb99fb4e");
}
void SettingsStoreTests::priorDefinitionsKeepBytesAndAddDefaults() {
    QFETCH(QString, definition);
    QTemporaryDir temporary(tempPattern()); QVERIFY(temporary.isValid());
    const auto ctx = context(temporary.path()); aimer::TrackingConfig config; dt::SettingsStore store(ctx, config);
    const auto saved = initial(ctx, config);
    auto old = Json::parse(store.encode(saved.settings));
    old["data_contract"]["settings_definition_sha256"] = definition.toStdString();
    const bool fourHotkey = definition.startsWith("cc2f6e");
    if (fourHotkey) old["values"].erase("hotkey_head_body_adaptive");
    else old["values"]["hotkey_head_body_adaptive"] = "Alt+C";
    for (const auto *key : {"hotkey_voice_enabled", "key_tracking_enabled", "hotkey_tracking_trigger", "hotkey_key_tracking_toggle"}) old["values"].erase(key);
    QVERIFY(dt::SettingsStore::canReadContracts(old["data_contract"].dump(), config));
    const auto bytes = QByteArray::fromStdString(old.dump(2) + "\n");
    const auto file = ctx.data_root / "settings.json";
    dt::storage::atomicWrite(ctx, file, bytes, "fixture");
    const auto before = rt::sha256File(file); const auto loaded = store.inspect();
    QVERIFY(loaded.current); QCOMPARE(loaded.current->document_sha256, before);
    auto values = Json::parse(loaded.current->settings.values_json);
    auto expected = old["values"];
    if (fourHotkey) expected["hotkey_head_body_adaptive"] = "none";
    expected["hotkey_voice_enabled"] = false; expected["key_tracking_enabled"] = false;
    expected["hotkey_tracking_trigger"] = "none";
    expected["hotkey_key_tracking_toggle"] = "none";
    QCOMPARE(values, expected);
    QCOMPARE(dt::storage::read(ctx, file), bytes);
    auto malformed = old;
    if (fourHotkey) {
        malformed["values"]["hotkey_head_body_adaptive"] = "F12";
        rejects([&] { (void)store.decode(malformed.dump()); }, "SETTINGS_CONTRACT");
    }
    for (const auto *key : {"hotkey_voice_enabled", "key_tracking_enabled", "hotkey_tracking_trigger", "hotkey_key_tracking_toggle"}) {
        malformed = old; malformed["values"][key] = expected[key];
        rejects([&] { (void)store.decode(malformed.dump()); }, "SETTINGS_CONTRACT");
    }
    malformed = old; malformed["values"]["unexpected"] = false;
    rejects([&] { (void)store.decode(malformed.dump()); }, "DATA_FIELDS");
    malformed = old; malformed["values"]["game_sensitivity"] = "1";
    rejects([&] { (void)store.decode(malformed.dump()); }, "SETTINGS_TYPE");
    malformed = old; malformed["values"] = Json::array();
    rejects([&] { (void)store.decode(malformed.dump()); }, "SETTINGS_JSON_OBJECT");
    malformed = old; malformed["data_contract"]["settings_definition_sha256"] = std::string(64, 'a');
    QVERIFY(!dt::SettingsStore::canReadContracts(malformed["data_contract"].dump(), config));
    rejects([&] { (void)store.decode(malformed.dump()); }, "SETTINGS_CONTRACT");
    values["hotkey_head_body_adaptive"] = "F12";
    values["hotkey_voice_enabled"] = true; values["key_tracking_enabled"] = true;
    values["hotkey_tracking_trigger"] = "Ctrl+Mouse2";
    const auto next = store.commit(loaded.current->settings.profile, values.dump(), before);
    QCOMPARE(Json::parse(next.settings.values_json), values);
    QCOMPARE(dt::storage::read(ctx, ctx.data_root / "history" / (before + ".settings.json")), bytes);
    rejects([&] { (void)store.commit(next.settings.profile, expected.dump(), before); }, "STORE_SETTINGS_CHANGED");
    const auto restored = store.restore(before, next.document_sha256);
    QCOMPARE(restored.document_sha256, before);
    QCOMPARE(Json::parse(restored.settings.values_json), expected);
    QCOMPARE(dt::storage::read(ctx, file), bytes);
    QCOMPARE(store.inspect().current->settings.values_json, restored.settings.values_json);
    const auto restoredNew = store.restore(next.document_sha256, before);
    QCOMPARE(restoredNew.settings.values_json, next.settings.values_json);
    QCOMPARE(store.inspect().current->settings.values_json, next.settings.values_json);
}
void SettingsStoreTests::v211DefinitionPreservesPreferences_data() {
    QTest::addColumn<QString>("definition");
    QTest::newRow("v211-published") << QStringLiteral("00a75252e584d6597bb6d083b2f744caa3d0bfba7257d6c43c9c4133b9c74809");
    QTest::newRow("v211-source") << QStringLiteral("619b183229b4c4a68b49be8312ae8ad7ab0ad55daaa70404d09038fdbb52ac63");
}
void SettingsStoreTests::v211DefinitionPreservesPreferences() {
    QFETCH(QString, definition);
    QTemporaryDir temporary(tempPattern()); QVERIFY(temporary.isValid());
    const auto ctx = context(temporary.path()); aimer::TrackingConfig config; dt::SettingsStore store(ctx, config);
    const auto saved = initial(ctx, config);
    auto old = Json::parse(store.encode(saved.settings));
    old["data_contract"]["settings_definition_sha256"] = definition.toStdString();
    auto &values = old["values"];
    values.erase("hotkey_key_tracking_toggle");
    values["hotkey_pause"] = "F8"; values["hotkey_resume"] = "F9";
    values["hotkey_ct_head"] = "F10"; values["hotkey_t_head"] = "F11";
    values["hotkey_head_body_adaptive"] = "Alt+C";
    values["hotkey_voice_enabled"] = true; values["key_tracking_enabled"] = true;
    values["hotkey_tracking_trigger"] = "Ctrl+Mouse2";
    const auto bytes = QByteArray::fromStdString(old.dump(2) + "\n");
    const auto file = ctx.data_root / "settings.json";
    dt::storage::atomicWrite(ctx, file, bytes, "fixture");
    const auto profileFile = ctx.data_root / rt::pathFromUtf8(saved.settings.profile.relative_profile_path);
    const auto profileBytes = dt::storage::read(ctx, profileFile);
    auto expected = values; expected["hotkey_key_tracking_toggle"] = "none";
    QVERIFY(dt::SettingsStore::canReadContracts(old["data_contract"].dump(), config));
    const auto decoded = store.decode(bytes.toStdString());
    QCOMPARE(Json::parse(decoded.values_json), expected); QCOMPARE(decoded.profile, saved.settings.profile);
    QCOMPARE(store.decodeForInheritance(bytes.toStdString()).values_json, decoded.values_json);
    QCOMPARE(store.inspect().current->document_sha256, rt::sha256Text(bytes.toStdString()));
    QCOMPARE(dt::storage::read(ctx, file), bytes); QCOMPARE(dt::storage::read(ctx, profileFile), profileBytes);
    for (const auto *field : {"hotkey_voice_enabled", "key_tracking_enabled", "hotkey_tracking_trigger", "hotkey_head_body_adaptive"}) {
        auto malformed = old; malformed["values"].erase(field);
        rejects([&] { (void)store.decode(malformed.dump()); }, "DATA_FIELDS");
    }
    auto malformed = old; malformed["values"]["hotkey_key_tracking_toggle"] = "none";
    rejects([&] { (void)store.decode(malformed.dump()); }, "SETTINGS_CONTRACT");
    malformed = old; malformed["values"]["hotkey_voice_enabled"] = "true";
    rejects([&] { (void)store.decode(malformed.dump()); }, "SETTINGS_TYPE");
    QCOMPARE(Json::parse(store.encode(decoded))["data_contract"]["settings_definition_sha256"],
        Json(AIME_SETTINGS_DEFINITION_SHA256));
    QCOMPARE(dt::storage::read(ctx, file), bytes); QCOMPARE(dt::storage::read(ctx, profileFile), profileBytes);
}
void SettingsStoreTests::committedHistoryAndOrphans() {
    QTemporaryDir temporary(tempPattern()); const auto ctx = context(temporary.path()); aimer::TrackingConfig config;
    dt::SettingsStore store(ctx, config); const auto first = initial(ctx, config);
    const auto orphan = dt::ProfileService(ctx, config).prepare(secondBytes());
    auto state = store.inspect(); QVERIFY(state.current.has_value()); QVERIFY(state.history.empty());
    QCOMPARE(state.current->settings.profile, first.settings.profile);
    const auto second = store.commit(orphan, dt::SettingsStore::defaultValues(), first.document_sha256);
    QCOMPARE(second.settings.commit_sequence, std::uint64_t(2));
    state = store.inspect(); QCOMPARE(state.history.size(), std::size_t(1));
    QCOMPARE(state.history.front().document_sha256, first.document_sha256);
    // Existing immutable history is byte-checked before any new Settings replacement.
    dt::storage::atomicWrite(ctx, ctx.data_root / "history" / (second.document_sha256 + ".settings.json"),
        QByteArrayLiteral("damaged history"), "fixture");
    rejects([&] { (void)store.commit(first.settings.profile, dt::SettingsStore::defaultValues(), second.document_sha256); },
        "STORE_IMMUTABLE_CHANGED");
    QCOMPARE(store.inspect().current->document_sha256, second.document_sha256);
}
void SettingsStoreTests::corruptionAndExplicitRestore() {
    QTemporaryDir temporary(tempPattern()); const auto ctx = context(temporary.path()); aimer::TrackingConfig config;
    dt::SettingsStore store(ctx, config); const auto first = initial(ctx, config);
    const auto secondRef = dt::ProfileService(ctx, config).prepare(secondBytes());
    const auto second = store.commit(secondRef, dt::SettingsStore::defaultValues(), first.document_sha256);
    dt::storage::atomicWrite(ctx, ctx.data_root / "settings.json", QByteArrayLiteral("broken"), "fixture");
    const auto brokenHash = rt::sha256Text("broken");
    auto state = store.inspect(); QVERIFY(!state.current); QVERIFY(!state.current_error.empty());
    QCOMPARE(state.history.size(), std::size_t(1));
    QCOMPARE(store.restore(first.document_sha256, brokenHash).document_sha256, first.document_sha256);
    QVERIFY(QFile::exists(dt::storage::name(ctx.data_root / "history" / (brokenHash + ".invalid-settings.json"))));
    QCOMPARE(store.inspect().current->settings.profile, first.settings.profile);
    // An orphan never becomes a restoration candidate when current and history are unusable.
    dt::storage::atomicWrite(ctx, ctx.data_root / rt::pathFromUtf8(first.settings.profile.relative_profile_path),
        QByteArrayLiteral("damaged profile"), "fixture");
    state = store.inspect(); QVERIFY(!state.current); QVERIFY(state.history.empty()); QVERIFY(!state.rejected_history.empty());
    QVERIFY(QFile::exists(dt::storage::name(ctx.data_root / rt::pathFromUtf8(secondRef.relative_profile_path))));
    rejects([&] { (void)store.restore(first.document_sha256, first.document_sha256); }, "STORE_PROFILE_RAW_HASH");
    // Old/incompatible snapshots are reported, not silently reinterpreted under the new contract.
    auto old = Json::parse(store.encode(first.settings)); old["schema"] = "aime.old.settings";
    const auto oldText = old.dump(); const auto oldHash = rt::sha256Text(oldText);
    dt::storage::atomicWrite(ctx, ctx.data_root / "history" / (oldHash + ".settings.json"), QByteArray::fromStdString(oldText), "fixture");
    QVERIFY(store.inspect().history.empty());
    rejects([&] { (void)store.restore(oldHash, first.document_sha256); }, "SETTINGS_CONTRACT");
    (void)second;
}
void SettingsStoreTests::optimisticConflictAndOwnership() {
    QTemporaryDir temporary(tempPattern()); const auto ctx = context(temporary.path()); aimer::TrackingConfig config;
    dt::SettingsStore store(ctx, config); const auto first = initial(ctx, config);
    rejects([&] { (void)store.commit(first.settings.profile, dt::SettingsStore::defaultValues(), ""); }, "STORE_SETTINGS_CHANGED");
    rejects([&] { (void)store.commit(first.settings.profile, dt::SettingsStore::defaultValues(), std::string(64, '0')); },
        "STORE_SETTINGS_CHANGED");
    { dt::storage::SettingsOwner owner(ctx);
        rejects([&] { (void)store.commit(first.settings.profile, dt::SettingsStore::defaultValues(), first.document_sha256); },
            "STORE_SETTINGS_BUSY");
    }
    QCOMPARE(store.inspect().current->document_sha256, first.document_sha256);
    auto forbidden = ctx; forbidden.data_root = ctx.package_root;
    rejects([&] { (void)dt::ProfileService(forbidden, config).prepare(templateBytes()); }, "CTX_WRITE_BOUNDARY");
}
void SettingsStoreTests::permissionAndWriteFailures() {
    QTemporaryDir temporary(tempPattern()); const auto ctx = context(temporary.path()); aimer::TrackingConfig config;
    const auto first = initial(ctx, config); dt::SettingsStore store(ctx, config);
    const auto file = ctx.data_root / "settings.json";
    // A real Windows handle permits reading but denies replacement: QSaveFile commit must fail.
    const auto handle = CreateFileW(rt::detail::windowsApiPath(file).c_str(), GENERIC_READ,
        FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    QVERIFY(handle != INVALID_HANDLE_VALUE);
    rejects([&] { (void)store.commit(first.settings.profile, dt::SettingsStore::defaultValues(), first.document_sha256); },
        "STORE_WRITE");
    CloseHandle(handle);
    QCOMPARE(store.inspect().current->document_sha256, first.document_sha256);
    // Inject disk/write failure after bytes reach QSaveFile's private temporary file.
    dt::SettingsStore failure(ctx, config, [](std::string_view stage, QSaveFile *file) {
        if (stage == "settings_partial") file->cancelWriting();
    });
    rejects([&] { (void)failure.commit(first.settings.profile, dt::SettingsStore::defaultValues(), first.document_sha256); },
        "STORE_WRITE");
    QCOMPARE(store.inspect().current->document_sha256, first.document_sha256);
    QVERIFY(store.commit(first.settings.profile, dt::SettingsStore::defaultValues(), first.document_sha256).settings.commit_sequence == 2);
}
void SettingsStoreTests::exportSavedIdentityAndBoundaries() {
    QTemporaryDir temporary(tempPattern()); QVERIFY(temporary.isValid());
    auto ctx = context(temporary.path()); aimer::TrackingConfig config;
    const auto root = rt::fs::path(temporary.path().toStdWString());
    const auto destination = root / L"已保存 参数.json";
    dt::ProfileService profiles(ctx, config);
    rejects([&] { (void)profiles.exportSaved(destination); }, "PROFILE_EXPORT_NO_SAVED");
    QVERIFY(!QFile::exists(dt::storage::name(destination)));
    const auto first = initial(ctx, config);
    const auto orphan = profiles.prepare(secondBytes());
    QVERIFY(orphan != first.settings.profile);
    QCOMPARE(profiles.exportSaved(destination), first.settings.profile);
    QFile exported(dt::storage::name(destination));
    if (!exported.open(QIODevice::ReadOnly)) QFAIL("Exported Profile open failed");
    QCOMPARE(exported.readAll(), QByteArray::fromStdString(templateBytes()));
    exported.close();
    const auto imported = profiles.readImport(destination);
    QCOMPARE(imported.profile.profileSha256, first.settings.profile.profile_sha256);
    QCOMPARE(imported.profile.manifestSha256, first.settings.profile.manifest_sha256);
    QCOMPARE(rt::sha256Text(imported.document), first.settings.profile.document_sha256);
    QCOMPARE(profiles.exportSaved(destination), first.settings.profile);
    ctx.state_root = root / "state"; ctx.logs_root = root / "logs";
    ctx.benchmark_root = root / "benchmark"; ctx.cache_root = root / "cache";
    ctx.temp_root = root / "temp"; ctx.runtime_root = root / "runtime";
    ctx.model_file = root / "models" / "model.onnx"; ctx.contracts_dir = root / "contracts";
    ctx.protected_roots.push_back(root / "frozen");
    for (const auto &protectedRoot : {ctx.package_root, ctx.data_root, ctx.state_root,
            ctx.logs_root, ctx.benchmark_root, ctx.cache_root, ctx.temp_root, ctx.runtime_root,
            ctx.model_file.parent_path(), ctx.contracts_dir, ctx.protected_roots.back()})
        rejects([&] { (void)dt::ProfileService(ctx, config).exportSaved(protectedRoot / "export.json"); },
            "CTX_PROTECTED_ROOT");
    QCOMPARE(dt::SettingsStore(ctx, config).inspect().current->document_sha256, first.document_sha256);
    const auto source = ctx.data_root / rt::pathFromUtf8(first.settings.profile.relative_profile_path);
    dt::storage::atomicWrite(ctx, source, QByteArrayLiteral("corrupt"), "fixture");
    rejects([&] { (void)profiles.exportSaved(root / "invalid.json"); }, "PROFILE_EXPORT_SAVED_INVALID");
    QVERIFY(!QFile::exists(dt::storage::name(root / "invalid.json")));
}
void SettingsStoreTests::exportSavedFailuresAndCompetingPublishers() {
    QTemporaryDir temporary(tempPattern()); QVERIFY(temporary.isValid());
    const auto ctx = context(temporary.path()); aimer::TrackingConfig config;
    const auto first = initial(ctx, config);
    const auto root = rt::fs::path(temporary.path().toStdWString());
    const auto destination = root / "export.json";
    auto output = ctx; output.data_root = root;
    const auto check = [&] {
        QCOMPARE(dt::SettingsStore(ctx, config).inspect().current->document_sha256, first.document_sha256);
        QVERIFY(QDir(temporary.path()).entryList({".pending-*"}, QDir::Files | QDir::Hidden).isEmpty());
    };
    { dt::storage::SettingsOwner owner(ctx);
        rejects([&] { (void)dt::ProfileService(ctx, config).exportSaved(destination); }, "STORE_SETTINGS_BUSY");
    }
    for (const auto *phase : {"opened", "partial", "written", "committed"}) {
        const auto stage = std::string("profile_export_") + phase;
        dt::ProfileService failure(ctx, config, [stage](std::string_view actual, QSaveFile *) {
            if (actual == stage) throw std::runtime_error("INJECTED_EXPORT_FAILURE");
        });
        rejects([&] { (void)failure.exportSaved(destination); }, "INJECTED_EXPORT_FAILURE");
        QVERIFY(!QFile::exists(dt::storage::name(destination)));
        check();
    }
    dt::ProfileService same(ctx, config, [&](std::string_view stage, QSaveFile *) {
        if (stage == "profile_export_committed")
            QCOMPARE(dt::ProfileService(ctx, config).exportSaved(destination), first.settings.profile);
    });
    QCOMPARE(same.exportSaved(destination), first.settings.profile);
    check();
    const auto competing = root / "competing.json";
    dt::ProfileService different(ctx, config, [&](std::string_view stage, QSaveFile *) {
        if (stage == "profile_export_committed")
            dt::storage::atomicWrite(output, competing, QByteArrayLiteral("other bytes"), "fixture");
    });
    rejects([&] { (void)different.exportSaved(competing); }, "STORE_IMMUTABLE_CHANGED");
    QCOMPARE(dt::storage::read(output, competing), QByteArrayLiteral("other bytes"));
    rejects([&] { (void)dt::ProfileService(ctx, config).exportSaved(competing); }, "STORE_IMMUTABLE_CHANGED");
    const auto linked = root / "linked.json";
    QVERIFY(CreateHardLinkW(rt::detail::windowsApiPath(linked).c_str(),
        rt::detail::windowsApiPath(competing).c_str(), nullptr));
    rejects([&] { (void)dt::ProfileService(ctx, config).exportSaved(linked); }, "CTX_HARDLINK");
    QVERIFY(QFile::remove(dt::storage::name(linked)));
    dt::ProfileService cancelled(ctx, config, [](std::string_view stage, QSaveFile *file) {
        if (stage == "profile_export_partial") file->cancelWriting();
    });
    rejects([&] { (void)cancelled.exportSaved(root / "cancelled.json"); }, "STORE_WRITE");
    QVERIFY(!QFile::exists(dt::storage::name(root / "cancelled.json")));
    const auto source = ctx.data_root / rt::pathFromUtf8(first.settings.profile.relative_profile_path);
    QCOMPARE(dt::storage::read(ctx, source), QByteArray::fromStdString(templateBytes()));
    check();
    const auto snapshot = root / "snapshot.json";
    dt::SettingsStore store(ctx, config);
    const auto second = dt::ProfileService(ctx, config).prepare(secondBytes());
    dt::ProfileService laterSave(ctx, config, [&](std::string_view stage, QSaveFile *) {
        if (stage == "profile_export_opened")
            (void)store.commit(second, dt::SettingsStore::defaultValues(), first.document_sha256);
    });
    QCOMPARE(laterSave.exportSaved(snapshot), first.settings.profile);
    QCOMPARE(dt::ProfileService(ctx, config).readImport(snapshot).document, templateBytes());
    QCOMPARE(store.inspect().current->settings.profile, second);
}
void SettingsStoreTests::exportTermination_data() {
    QTest::addColumn<QString>("stage");
    for (const auto *phase : {"opened", "partial", "written", "committed", "published"}) {
        const auto stage = QStringLiteral("profile_export_") + QString::fromLatin1(phase);
        QTest::newRow(stage.toUtf8().constData()) << stage;
    }
}
void SettingsStoreTests::exportTermination() {
    QFETCH(QString, stage);
    QTemporaryDir temporary(tempPattern()); QVERIFY(temporary.isValid());
    const auto ctx = context(temporary.path()); aimer::TrackingConfig config;
    const auto first = initial(ctx, config);
    QProcess child;
    child.start(QCoreApplication::applicationFilePath(), {"--crash-writer", temporary.path(), stage,
        QString::fromStdString(first.document_sha256)});
    QVERIFY(child.waitForStarted(5000)); QVERIFY(child.waitForFinished(15000));
    QCOMPARE(child.exitCode(), 73);
    QCOMPARE(dt::SettingsStore(ctx, config).inspect().current->document_sha256, first.document_sha256);
    const auto destination = rt::fs::path(temporary.path().toStdWString()) / "export.json";
    QCOMPARE(QFile::exists(dt::storage::name(destination)), stage == "profile_export_published");
    QCOMPARE(dt::ProfileService(ctx, config).exportSaved(destination), first.settings.profile);
    QCOMPARE(dt::ProfileService(ctx, config).readImport(destination).document, templateBytes());
}
void SettingsStoreTests::firstCommitTermination_data() {
    QTest::addColumn<QString>("stage");
    for (const auto *kind : {"profile", "settings"}) {
        for (const auto *phase : {"opened", "partial", "written", "committed", "published"}) {
            if (std::string_view(kind) == "settings" && std::string_view(phase) == "published") continue;
            const auto stage = QString::fromLatin1(kind) + '_' + QString::fromLatin1(phase);
            QTest::newRow(stage.toUtf8().constData()) << stage;
        }
    }
}
void SettingsStoreTests::malformedProfileRecovery() {
    QTemporaryDir temporary(tempPattern()); const auto ctx = context(temporary.path()); aimer::TrackingConfig config;
    dt::SettingsStore store(ctx, config); const auto first = initial(ctx, config);
    const auto second = store.commit(first.settings.profile, dt::SettingsStore::defaultValues(), first.document_sha256);
    auto badProfile = Json::parse(templateBytes()); badProfile["schema"] = "invalid.profile";
    const auto text = badProfile.dump(); const auto digest = rt::sha256Text(text);
    auto bad = second.settings;
    bad.profile.relative_profile_path = "profiles/" + digest + ".json";
    bad.profile.document_sha256 = digest;
    dt::storage::atomicWrite(ctx, ctx.data_root / rt::pathFromUtf8(bad.profile.relative_profile_path),
        QByteArray::fromStdString(text), "fixture");
    const auto badSettings = store.encode(bad);
    dt::storage::atomicWrite(ctx, ctx.data_root / "settings.json", QByteArray::fromStdString(badSettings), "fixture");
    const auto state = store.inspect(); QVERIFY(!state.current); QVERIFY(!state.current_error.empty());
    QCOMPARE(state.history.size(), std::size_t(1));
    QCOMPARE(store.restore(first.document_sha256, rt::sha256Text(badSettings)).document_sha256, first.document_sha256);
    QVERIFY(store.inspect().current.has_value());
}
void SettingsStoreTests::historyLimitsKeepCurrent() {
    QTemporaryDir temporary(tempPattern()); const auto ctx = context(temporary.path()); aimer::TrackingConfig config;
    dt::SettingsStore store(ctx, config); const auto first = initial(ctx, config);
    dt::storage::directory(ctx, ctx.data_root / "history");
    for (std::uint64_t index = 1; index <= 1025; ++index) {
        auto settings = first.settings; settings.commit_sequence = index;
        const auto text = store.encode(settings); const auto hash = rt::sha256Text(text);
        dt::storage::atomicWrite(ctx, ctx.data_root / "history" / (hash + ".settings.json"), QByteArray::fromStdString(text), "fixture");
    }
    auto state = store.inspect(); QVERIFY(state.current); QCOMPARE(state.current->document_sha256, first.document_sha256);
    QCOMPARE(state.history_error, std::string("STORE_HISTORY_LIMIT")); QVERIFY(state.history.empty());
    // Independent aggregate-size case with legal JSON whitespace, still under each file's 1 MiB bound.
    QTemporaryDir largeTemporary(tempPattern()); const auto largeCtx = context(largeTemporary.path());
    dt::SettingsStore largeStore(largeCtx, config); const auto largeFirst = initial(largeCtx, config);
    dt::storage::directory(largeCtx, largeCtx.data_root / "history");
    for (std::uint64_t index = 1; index <= 17; ++index) {
        auto settings = largeFirst.settings; settings.commit_sequence = index;
        auto text = largeStore.encode(settings); text.append(1024 * 1024 - text.size(), ' ');
        const auto hash = rt::sha256Text(text);
        dt::storage::atomicWrite(largeCtx, largeCtx.data_root / "history" / (hash + ".settings.json"), QByteArray::fromStdString(text), "fixture");
    }
    state = largeStore.inspect(); QVERIFY(state.current); QCOMPARE(state.current->document_sha256, largeFirst.document_sha256);
    QCOMPARE(state.history_error, std::string("STORE_HISTORY_SIZE")); QVERIFY(state.history.empty());
}
void SettingsStoreTests::historyAccessFailureKeepsCurrent() {
    QTemporaryDir temporary(tempPattern()); const auto ctx = context(temporary.path()); aimer::TrackingConfig config;
    dt::SettingsStore store(ctx, config); const auto first = initial(ctx, config);
    dt::storage::directory(ctx, ctx.data_root / "history");
    const auto handle = CreateFileW(rt::detail::windowsApiPath(ctx.data_root / "history").c_str(), FILE_LIST_DIRECTORY,
        0, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    QVERIFY(handle != INVALID_HANDLE_VALUE);
    const auto state = store.inspect();
    CloseHandle(handle);
    QVERIFY(state.current); QCOMPARE(state.current->document_sha256, first.document_sha256);
    QCOMPARE(state.history_error, std::string("STORE_HISTORY_READ"));
    QVERIFY(state.history.empty());
}
void SettingsStoreTests::firstCommitTermination() {
    QFETCH(QString, stage);
    QTemporaryDir temporary(tempPattern()); const auto ctx = context(temporary.path()); aimer::TrackingConfig config;
    QProcess child;
    child.start(QCoreApplication::applicationFilePath(), {"--crash-writer", temporary.path(), stage, ""});
    QVERIFY(child.waitForStarted(5000)); QVERIFY(child.waitForFinished(15000));
    QCOMPARE(child.exitCode(), 73);
    dt::SettingsStore store(ctx, config); const auto state = store.inspect();
    QVERIFY(state.history.empty()); QVERIFY(state.current_error.empty());
    QCOMPARE(state.current.has_value(), stage == "settings_committed");
    if (state.current) QCOMPARE(state.current->settings.commit_sequence, std::uint64_t(1));
    const auto profile = dt::ProfileService(ctx, config).prepare(secondBytes());
    const auto retried = store.commit(profile, dt::SettingsStore::defaultValues(), state.current ? state.current->document_sha256 : "");
    QCOMPARE(retried.settings.commit_sequence, state.current ? std::uint64_t(2) : std::uint64_t(1));
}
void SettingsStoreTests::terminationAtEveryWritePoint_data() {
    QTest::addColumn<QString>("stage");
    for (const auto *kind : {"profile", "history", "settings"}) {
        for (const auto *phase : {"opened", "partial", "written", "committed", "published"}) {
            if (std::string_view(kind) == "settings" && std::string_view(phase) == "published") continue;
            const auto stage = QString::fromLatin1(kind) + '_' + QString::fromLatin1(phase);
            QTest::newRow(stage.toUtf8().constData()) << stage;
        }
    }
}
void SettingsStoreTests::terminationAtEveryWritePoint() {
    QFETCH(QString, stage);
    QTemporaryDir temporary(tempPattern()); const auto ctx = context(temporary.path()); aimer::TrackingConfig config;
    const auto first = initial(ctx, config);
    QProcess child;
    child.start(QCoreApplication::applicationFilePath(), {"--crash-writer", temporary.path(), stage,
        QString::fromStdString(first.document_sha256)});
    QVERIFY(child.waitForStarted(5000)); QVERIFY(child.waitForFinished(15000));
    QCOMPARE(child.exitCode(), 73);
    dt::SettingsStore store(ctx, config); const auto state = store.inspect();
    QVERIFY2(state.current.has_value(), state.current_error.c_str());
    if (stage == "settings_committed") {
        QCOMPARE(state.current->settings.commit_sequence, std::uint64_t(2));
        QVERIFY(state.current->settings.profile != first.settings.profile);
    } else QCOMPARE(state.current->document_sha256, first.document_sha256);
    // Both before and after a killed writer, the owner handle is released by Windows.
    const auto retried = store.commit(first.settings.profile, dt::SettingsStore::defaultValues(), state.current->document_sha256);
    QVERIFY(retried.settings.commit_sequence > state.current->settings.commit_sequence);
}
int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    const auto arguments = app.arguments();
    if (arguments.size() == 5 && arguments.at(1) == "--crash-writer") {
        try {
            const auto ctx = context(arguments.at(2)); aimer::TrackingConfig config;
            const auto stage = arguments.at(3).toStdString();
            const auto observer = [&](std::string_view actual, QSaveFile *) {
                if (actual == stage) TerminateProcess(GetCurrentProcess(), 73);
            };
            if (stage.starts_with("profile_export_")) {
                (void)dt::ProfileService(ctx, config, observer).exportSaved(
                    rt::fs::path(arguments.at(2).toStdWString()) / "export.json");
                return 74;
            }
            const auto profile = dt::ProfileService(ctx, config, observer).prepare(secondBytes());
            (void)dt::SettingsStore(ctx, config, observer).commit(profile, dt::SettingsStore::defaultValues(),
                arguments.at(4).toStdString());
            return 74;
        } catch (const std::runtime_error &) { return 75; }
    }
    SettingsStoreTests tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "SettingsStoreTests.moc"
