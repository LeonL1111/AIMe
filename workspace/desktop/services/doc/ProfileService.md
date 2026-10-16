# ProfileService

`aime::desktop::ProfileService` prepares and validates immutable tracking Profile files under the validated RuntimeContext data root. It links Qt Core, `aime_runtime`, `aime_config` and frozen minizip for native archive import; it uses the original `ProfileCodec` schema and version with the current 133 parameter constraints and canonical hash. Ordinary Profile operations require no Python process.

## Public API

| API | Behavior |
| --- | --- |
| `ProfileService(RuntimeContext context, const TrackingConfig &config, WriteObserver observer = {})` | Copies the context and borrows the parameter definitions; the config must outlive the service. Production leaves the observer empty. |
| `ProfileReference prepare(std::string_view document) const` | Validates the original UTF-8 document, preserves its exact bytes, publishes an immutable file and reads it back. Returns the reference for a later Settings commit. |
| `TrackingProfile load(const ProfileReference &reference) const` | Validates the restricted relative path, raw document SHA, native codec, canonical parameter SHA and manifest SHA. |
| `ImportedProfileDocument readImport(path, cancelled = {}) const` | Reads bounded JSON or a fully verified native analysis ZIP, preserves original Profile bytes and current or pinned legacy identity for read-only preview. |
| `ProfileReference exportSaved(path) const` | Validates and snapshots the Profile referenced by the successfully committed current Settings, then atomically publishes its original bytes to the selected external file. Returns the saved identity. |
| `static void validateReference(const ProfileReference &reference)` | Requires `profiles/<lowercase raw SHA>.json` and exact hash representations before filesystem access. |

## ProfileReference

| Field | Type | Meaning |
| --- | --- | --- |
| `relative_profile_path` | `std::string` | Data-root-relative immutable file name, with no absolute path or parent traversal. |
| `document_sha256` | `std::string` | Lowercase SHA-256 of the original UTF-8 document bytes. Whitespace and timestamp changes affect this identity. |
| `profile_sha256` | `std::string` | Uppercase original canonical parameter SHA; equivalent parameters can share this identity across different documents. |
| `manifest_sha256` | `std::string` | Uppercase frozen parameter definition identity. |

## Publication and lifecycle

Imported documents contain `document` and `profile`. ZIP detection uses the native parser, independent of extension; a malformed `.zip` reports an archive error. JSON and ZIP source names both use ProfileCodec normalization. Cancellation is polled before/after validation and at bounded file reads. See [AnalysisPackageReader](AnalysisPackageReader.md) for format dispatch, integrity limits and cancellation ownership. Read-only import alone creates no Settings or immutable Profile files.

`readImport` uses `ProfileCodec::decodeCompatible`: the approved legacy 129-value
manifest remains an original identity view, not a current Profile. `prepare` and
`load` retain strict current-contract validation. Applying or publishing legacy
values requires the caller to explicitly use `convertForApplication` and encode
the resulting complete current Profile; this service does not automatically
convert, apply to Core, or commit Settings.

The service uses `QSaveFile` with direct write fallback disabled to write a unique adjacent pending file. A Windows rename without replacement publishes the final immutable name. Existing final files are compared byte for byte and never overwritten. A competing publisher must have identical bytes. Failed or interrupted pending files are outside recovery discovery.

Instances are plain C++ objects with no QObject affinity. Independent callers may prepare the same Profile concurrently; final publication is protected by the no-replacement rename. Callers must keep borrowed definitions alive and avoid mutating them concurrently. File and codec validation failures use `std::runtime_error` with the original error code. Preparing a Profile alone neither commits Settings nor applies parameters to Core.

`exportSaved` does not export orphan preparations, drafts or current Core values.
It requires a valid current Settings commit and checks the referenced raw,
canonical and manifest hashes under `SettingsOwner`; the lock is released after
the original bytes are captured. A later save does not change that snapshot.
The destination must be outside the package, active data/state/log/Benchmark/
cache/temp roots, Runtime, models, contracts and configured protected roots.
Path validation rejects reparse points and hard links. An existing identical
destination is accepted; different bytes and competing different publishers
are rejected without replacement. Normal write failures remove this operation's
pending file; process termination can leave an adjacent pending file that is
never treated as a published Profile. No Settings, Core or saved Profile bytes
are changed. Missing and invalid saved commits report
`PROFILE_EXPORT_NO_SAVED` and `PROFILE_EXPORT_SAVED_INVALID`; ownership and
storage failures retain their original error codes.

## Example

```cpp
#include "ProfileService.hpp"
void prepareProfile(const aime::runtime::RuntimeContext &context,
                    const aimer::TrackingConfig &config,
                    std::string_view document) {
    aime::desktop::ProfileService profiles(context, config);
    const auto reference = profiles.prepare(document);
    const auto verified = profiles.load(reference);
    (void)verified;
}
```
