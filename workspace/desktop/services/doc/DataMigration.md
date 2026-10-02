# DataMigration

`DataMigration.hpp` provides functions in `aime::desktop` for preserving committed Settings across compatible development builds and committing explicit contract migrations. `DataMigration.cpp` is compiled with the desktop. It uses Qt Core, RuntimeContext path protection, the frozen nlohmann/json parser, Windows exclusive file ownership and QSaveFile. It has no QObject inheritance, signals, GUI widgets or Python dependency.

## Types

| Type/member | C++ type | Meaning |
| --- | --- | --- |
| `DataContracts::settings_schema` | `std::string` | Active Settings schema identifier |
| `DataContracts::settings_definition_sha256` | `std::string` | SHA-256 of the adopted Settings definition |
| `DataContracts::profile_schema` | `std::string` | Profile document schema identifier |
| `DataContracts::parameters_manifest_sha256` | `std::string` | SHA-256 of the adopted parameter manifest |
| `SettingsFieldUpdate::json_pointer` | `std::string` | RFC 6901 pointer to an affected field |
| `SettingsFieldUpdate::value_json` | `std::string` | JSON value for add/replace; empty for remove |
| `SettingsFieldUpdate::operation` | `std::string` | RFC 6902 `replace` (default), `add` or `remove` |
| `CommittedSettingsValidator` | `std::function<void(std::string_view, const DataContracts &)>` | Required Settings/Profile validator; throws on failure |

Schema identifiers are nonempty, contain no NUL and are at most 128 bytes. Digests are nonzero lowercase SHA-256. Build, runtime instance, GUI and worker identities are absent from this data compatibility tuple.

## Functions

#### std::string dataContractsJson(const DataContracts &contracts)

Returns the validated compact contract object, with sorted keys. Store this object as `data_contract` in committed Settings. This metadata describes data formats, independently of a run's build snapshot.

#### std::string dataCompatibilityId(const DataContracts &contracts)

Returns lowercase SHA-256 of `dataContractsJson`. The function has no filesystem effects.

#### bool migrateCommittedSettings(const runtime::RuntimeContext &context, const DataContracts &source, const DataContracts &target, const std::vector<SettingsFieldUpdate> &updates, const CommittedSettingsValidator &validate)

Opens only `context.data_root/settings.json`. The root and file must already exist as committed data; initial creation belongs to SettingsStore. The target Settings schema must equal the context schema. An exclusive `settings-owner.lock` protects the transaction. Other Settings writers must use the same lock.

If the committed `data_contract` already equals target, validates the document/Profile and returns false without rewriting or creating history. Otherwise it requires an exact declared source tuple, validates the source, applies only the explicit add/replace/remove operations, replaces schema and contract metadata, and validates the target. Contract metadata and schema cannot be edited through field updates. Duplicate pointers, unsupported operations and invalid pointers are rejected. At most 256 operations and 1 MiB of aggregate values are accepted; JSON also has a 1 MiB limit and depth limit of 32.

The validator verifies Settings fields and referenced Profile bytes, canonical parameter SHA, manifest SHA and constraints for each supplied contract. It must be side-effect-free. A17/A19 codecs and approved adapters supply these checks and field updates; the function does not infer transformations for unknown contracts or reset settings on failure.

Before commit, the exact old Settings bytes are saved as immutable `history/<old_sha256>.settings.json`; an existing backup must match. QSaveFile direct-write fallback is disabled for backup and commit. The current Settings SHA is rechecked before commit. The active Settings file is the single mutable commit point and embeds the target contract, making the next invocation idempotent. Returns true only after commit succeeds.

Errors are explicit `DATA_*` or RuntimeContext exceptions; validator exceptions propagate. Validation failure preserves active Settings. Failed final commit retains both active Settings and its backup and can be retried. This function does not restore history, choose orphan Profiles, create defaults or change the Core's paused state. The caller keeps startup paused on error.

## Ownership and concurrency

Arguments are borrowed for the call; JSON values and file objects are local. The Windows owner handle is released by RAII on every return/exception. Concurrent transactions on the same data root fail with `DATA_SETTINGS_BUSY`; independent roots are separate. A validator and its captured objects must obey their own thread-safety rules. Execute file transactions away from interactive GUI callbacks when latency matters.

## Validation

`DataMigrationTests` uses fresh native RuntimeContext fixtures, an immutable synthetic copy of the frozen default Profile, and the existing TrackingConfig validation/canonical hashing. It checks changed fields, backups, once-only commit, compatible build reuse, explicit source mismatch, invalid Profile, denied file replacement, retry, add/remove operations and dev/test/release separation. It reads no real user Settings.

## Usage example

```cpp
#include "DataMigration.hpp"

bool commitApprovedMigration(const aime::runtime::RuntimeContext &context,
                             const aime::desktop::DataContracts &source,
                             const aime::desktop::DataContracts &target,
                             const std::vector<aime::desktop::SettingsFieldUpdate> &changes,
                             const aime::desktop::CommittedSettingsValidator &validator) {
    return aime::desktop::migrateCommittedSettings(context, source, target, changes, validator);
}
```
