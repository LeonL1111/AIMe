# SettingsStore

`aime::desktop::SettingsStore` manages the desktop's single mutable configuration commit point, `settings.json`. Profile preparation is separate, allowing the operation coordinator to confirm Core CAS before committing the new Settings reference. The file layer performs no Core commands or automatic resume.

## Dependencies and contract

The service links Qt Core, `aime_runtime`, `aime_config` and `DataMigration`. The native validator implements [DesktopSettings.schema.json](../../../contracts/DesktopSettings.schema.json). CMake embeds its SHA-256 in the data contract. The readable definitions are the current schema, previous four/five-action schemas, and the verified v2.1.1 delivered/source schemas; all other contract fields must still match. Older four/five-action documents receive the preferences introduced after their definition. A v2.1.1 document preserves voice, key-tracking mode, trigger and all existing action values, adding only an unbound `hotkey_key_tracking_toggle`. Fields that did not exist in the declared old definition are rejected. Source bytes and catalog identity remain unchanged; explicit commits write the current definition and preserve previous bytes in immutable history. Unknown definitions require explicit migration. The contract includes the original Profile schema and frozen parameter manifest identity; build IDs do not select a new data slot.

Settings hold only validated user preferences and a Profile reference. Target, finite sensitivity within Core's float range, strength, canonical hotkeys, Benchmark draft strings and window dimensions are checked. Hotkeys retain the original main-key conflict and reserved-combination rules. Incomplete Benchmark strings remain valid drafts; session launch validation belongs to the Benchmark coordinator. Unknown fields, runtime identity, credentials, duplicate JSON keys, invalid types, oversized/deep documents and incompatible contracts are rejected.

`decodeForInheritance(document)` is a read-only cross-slot source validator. It
also accepts the pinned legacy 129-value manifest with either known Settings
definition, validates the unchanged source contract and preferences, and requires
the Profile reference manifest to match that contract. It does not convert or
publish documents. Own-slot `decode` and recovery retain the current manifest
boundary; ConfigurationService verifies the source Profile bytes and performs
conversion only when publishing a new slot.

## Public API

| API | Behavior |
| --- | --- |
| `SettingsStore(RuntimeContext context, const TrackingConfig &config, WriteObserver observer = {})` | Copies the validated context and borrows config. Requires the desktop Settings schema. The observer is an optional synchronous test seam. |
| `static DataContracts contracts(const TrackingConfig &config)` | Returns the Settings definition, Profile schema and manifest identities used by the existing migration layer. |
| `static bool canReadContracts(std::string_view contract, const TrackingConfig &config)` | Requires exact current identities, allowing only the known previous Settings definition hash. |
| `static std::string defaultValues()` | Returns the original known PanelSettings defaults represented in the v2 template. |
| `static std::string validateValues(std::string_view values)` | Validates and returns the complete canonical preference object using the same native rules as decode/commit. |
| `DesktopSettings decode(std::string_view document) const` | Validates the complete contract and typed preferences. Files referenced by the result are verified by `inspect`, `commit` and `restore`. |
| `std::string encode(const DesktopSettings &settings) const` | Validates and emits UTF-8/LF Settings with a positive exact uint64 commit sequence. |
| `SettingsRecovery inspect() const` | Verifies current Settings and immutable history candidates. Returns independent current/history diagnostics; never scans Profiles for a replacement. |
| `CommittedSettings commit(const ProfileReference &profile, std::string_view values, std::string_view expectedDocumentSha256) const` | Verifies the new Profile, acquires the Settings owner lock, compares the previous raw hash, archives the validated old Settings and atomically replaces the active document. Empty expected hash means no active Settings may exist. |
| `CommittedSettings restore(std::string_view historyDocumentSha256, std::string_view expectedCurrentDocumentSha256) const` | Explicitly selects a hash-validated compatible old snapshot, checks its Profile and replaces current Settings atomically under the same lock. Damaged current bytes are preserved separately as `*.invalid-settings.json`. |

## Returned data

| Type / field | Meaning |
| --- | --- |
| `DesktopSettings.commit_sequence` | Exact uint64 commit order, independent of Core revision; never sent as a runtime CAS revision. |
| `DesktopSettings.profile` | Raw/canonical/manifest-separated `ProfileReference`. |
| `DesktopSettings.values_json` | Strictly validated user preferences. |
| `CommittedSettings.settings / document_sha256` | Validated document and its lowercase raw Settings SHA. |
| `SettingsRecovery.current` | Optional verified active Settings. Absence with an empty error means first use. |
| `SettingsRecovery.history` | Verified compatible committed old snapshots, newest commit sequence first, raw hash as deterministic tie-breaker. |
| `SettingsRecovery.current_error` | Current Settings/Profile validation error. |
| `SettingsRecovery.rejected_history` | File names and validation reasons for unusable snapshots. |
| `SettingsRecovery.history_error` | History discovery limit error; current remains available, and partial candidate lists are discarded. |

## Commit and recovery

The owner lock shares `settings-owner.lock` with `DataMigration`. Conflicting participating writers fail explicitly; expected-document comparison also rejects stale requests. History uses `<raw SHA>.settings.json`, preserves bytes and never overwrites an existing name. Current Profile constraints must pass before archiving it. A corrupt current file requires explicit restoration rather than normal commit.

`QSaveFile` always has direct write fallback disabled. Commit success is reported after the single active Settings replacement succeeds. Before that point, failures and process termination retain the previous active reference. A prepared but uncommitted Profile remains an orphan and is never selected by recovery. Restoration preserves damaged current bytes outside history candidates. Old incompatible contracts remain rejected until an explicit migration handles them.

History discovery is streaming and limited to 1024 candidates and 16 MiB of inspected bytes, with a 1 MiB document limit. The store does not delete old snapshots. Limit diagnostics do not invalidate a usable current configuration. An explicit known snapshot can still be verified with `restore` without a full history scan.

Instances own no GUI objects. The borrowed config must outlive the store. File operations are synchronous; callers should avoid blocking the GUI on large recovery scans. Independent commits serialize through the Windows owner handle. Observer callbacks execute synchronously and must not recursively invoke operations on the same store.

Ordinary process termination is covered by tests at open, partial write, complete write, private-file commit, immutable publication and active Settings commit boundaries. Write-failure injection and Windows replacement-denial tests preserve the active file. This does not establish sudden-power-loss durability or exercise physical exhaustion of the host volume. [Qt documents QSaveFile's commit and fallback behavior](https://doc.qt.io/qt-6.11/qsavefile.html).

## Example

```cpp
#include "SettingsStore.hpp"
void saveFirstConfiguration(const aime::runtime::RuntimeContext &context,
                            const aimer::TrackingConfig &config,
                            std::string_view profileDocument) {
    aime::desktop::ProfileService profiles(context, config);
    aime::desktop::SettingsStore settings(context, config);
    const auto profile = profiles.prepare(profileDocument);
    const auto committed = settings.commit(profile, settings.defaultValues(), "");
    (void)committed;
}
```
