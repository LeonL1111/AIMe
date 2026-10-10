# ConfigurationService

`aime::desktop::ConfigurationService` handles compatible configuration reuse, explicit v1 import, and committed configuration inheritance between release slots. It uses Qt Core, existing strict JSON/Profile codecs, Windows owner locks and A17 atomic publication. It has no QObject, Core command or Python dependency.

Explicit v1 reading accepts current or the pinned legacy 129-value Profile through
`decodeCompatible`. The old Settings reference must match the original canonical
hash before returning unchanged Profile bytes. Reading does not substitute a
converted identity, rewrite source Settings/Profile, apply to Core or publish
current Settings. Conversion belongs to the explicitly authorized application
transaction.

## Types and ownership

| Type | Fields | Meaning |
| --- | --- | --- |
| `ImportedConfiguration` | `profile_document`, `values_json` | Validated original Profile bytes and current preferences; reading creates no committed configuration |
| `ConfigurationLoad` | optional `current`, `notice` | Validated current/inherited Settings and an explicit inheritance or index diagnostic |

The service owns RuntimeContext and the optional fault observer and borrows a TrackingConfig that outlives its synchronous calls. Coordinator worker jobs construct their own configuration and service. File methods never access GUI objects.

## Public API

| Method | Contract |
| --- | --- |
| Constructor `(context, config, observer = {})` | Binds one validated data domain and parameter contract |
| `initialize() const` | Reuses valid dev/test bytes; release first use can copy a compatible catalog-selected committed configuration |
| `readV1(settingsFile) const` | Reads only selected old Settings and its named Profile; returns original Profile bytes and validated preferences |
| `migrateDev(source, updates, sourceValidator) const` | Commits an approved exact-source contract adapter through DataMigration and current codecs; returns whether migration occurred |
| `recordCommitted(settings) const` | Publishes only the exact current release Settings SHA; dev/test calls have no effect |

## Development migration

Build, GUI, Core, worker and instance identities are absent from data compatibility. Compatible documents are reused byte for byte. Unknown/damaged own-slot contracts throw and keep startup paused.

The known four-hotkey Settings definition is readable through SettingsStore's exact contract whitelist. Its missing adaptive binding becomes `none` in memory. Catalog entries retain the original raw document contract and SHA; inheritance verifies both against the source bytes before copying. Reading leaves the source slot unchanged, and an explicit save publishes the current definition in the destination slot.

Compiled adapters declare the exact prior DataContracts, explicit affected JSON field operations and a side-effect-free validator for all old Settings fields and referenced Profile bytes/hashes/constraints. The transformed document is checked by current SettingsStore/ProfileService. This adapter supports Settings changes with compatible Profile and parameter contracts; a different Profile contract needs its own codec adapter. No migration is inferred for an unknown source.

DataMigration holds the slot lock, preserves exact committed history, validates before the single QSaveFile replacement, and embeds the target contract. Failed replacement retains active Settings and its backup; retry is safe and later same-target calls validate without rewriting.

## Explicit v1 import

The selected input is a dictionary without v2 schema/contract. Only original PanelSettings keys are adopted: target, sensitivity, strength, four hotkeys, Profile path/SHA/name and known Benchmark draft fields. The pause-toggle alias is accepted when the pause key is absent. Unknown runtime/PID/port fields are ignored. Missing fields use original defaults; present fields require native type/range/hotkey validation.

Profile path and canonical SHA must occur together. A usable absolute path is read directly. An unavailable absolute path, including a removed drive, permits only the same filename beside selected Settings. Relative paths stay in that directory; there is no scan. RuntimeContext rejects traversal, device paths, reparse points and hardlink ambiguity. Inputs remain read-only, including under the protected v1 root. Original ProfileCodec and exact canonical SHA validate the Profile before adoption. Without an active reference, original default parameters are generated.

The Widgets action requires connected writable Core and settled editors. The file worker reads the selection; intervening editor/instance/revision changes reject it. The coordinator then confirms complete CAS and basic settings, preserves original Profile bytes in an immutable target file, and commits current-slot Settings. Selected old files are never written.

## Release inheritance and rollback

`AIMe2/catalog.json` is derived above the validated `releases/<release_id>` root. A private catalog context uses only fixed catalog/owner-lock filenames. Bounded slot IDs and entries contain exact committed Settings SHA and DataContracts, with a 128-release and 1 MiB limit; source absolute paths and runtime identity are absent.

First use of a missing slot verifies the indexed compatible source Settings and Profile raw/canonical/manifest hashes. Only Profile and preferences are copied into an independent Settings commit. Cache, history, logs, results, credentials, PID/ports, leases and active sessions stay in their own slots.

The pinned legacy 129-value manifest is accepted only through
`SettingsStore::decodeForInheritance`, with either known Settings definition.
The original source contract, indexed Settings SHA and Profile reference remain
the validation inputs. `decodeCompatible` validates unchanged Profile bytes;
`convertForApplication` supplies the four default axis values and a current
identity only in the destination. Compatible current Profiles retain their
original bytes. Existing destination Settings always take precedence; own-slot
recovery and dev/test migration do not gain the legacy manifest whitelist.

If a Settings commit preceded its catalog update, the exact indexed SHA may select its immutable committed history snapshot. The service never scans history for a substitute or selects a newer unindexed document; the selected bytes and original Profile reference must still validate.

Invalid/incompatible sources yield defaults with a retained reason. Own-slot corruption and target write failure throw and hold startup paused. An existing old slot wins on rollback; compatible restart/rollback reads do not rewrite catalog or old Settings. Saving changes only the active slot.

Publication locks the current slot before the catalog and holds both through SHA recheck and atomic index publication. An index failure preserves successfully committed Settings and displays a repairable notice; later initialization/save can repair it. The inheritance-default reason remains visible after startup save.

## Errors and verification

Errors use stable `CONFIG_*` or existing codec/storage/path/DataMigration codes. External JSON is bounded and rejects duplicate keys/deep nesting. Production uses no fault observer. ConfigurationServiceTests cover reuse, import rejection and relocation, removed-drive fallback, read-only inheritance/rollback, ownership, target/index failure and migration retry. ProfileCoordinatorTests cover CAS-before-save import and retained startup notices.

```cpp
#include "ConfigurationService.hpp"

aime::desktop::ConfigurationLoad loadConfiguration(
    const aime::runtime::RuntimeContext &context,
    const aimer::TrackingConfig &config) {
    return aime::desktop::ConfigurationService(context, config).initialize();
}
```
