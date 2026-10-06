# RuntimeContext

`void writeRuntimeJson(const RuntimeContext &context, const fs::path &file, std::string_view document)` reuses the bounded strict JSON parser and existing runtime atomic writer. The destination must be writable under that context. It writes an exclusive temporary file, flushes it and atomically replaces the destination; errors are explicit. It inherits the destination directory's security policy, which CoreInstance establishes before writing private state.

## Overview

`RuntimeContext.hpp` defines the Windows path and identity contract shared by desktop, Core and maintenance consumers. `loadRuntimeContext` reads an explicit launch document and adjacent payload manifest, validates component bytes and derives the permitted data paths. It does not create directories, load settings, start processes or initialize inference.

## Namespaces and types

All declarations belong to `aime::runtime`; `fs` aliases `std::filesystem`.

| Type | Role |
| --- | --- |
| `LoadOptions` | Trusted caller inputs, separate from the launch document |
| `ComponentIdentity` | Adopted input identity and actual artifact identity |
| `RuntimeContext` | Validated value snapshot; keep immutable after loading |

### LoadOptions members

| Member | Type | Meaning |
| --- | --- | --- |
| `consumer_file` | `fs::path` | Absolute file of the current consumer; production EXEs use `currentExecutable()` |
| `consumer` | `std::string` | Manifest record key: `desktop` by default, `core` or `benchmark` |
| `developer_root` | `fs::path` | Explicit dev/test root with matching `AIMe.json`; required in those modes |
| `local_app_data_override` | `fs::path` | Isolated release fixture injection; production leaves empty |
| `protected_roots` | `std::vector<fs::path>` | Forbidden write/context roots; default `D:/AIMe`. A missing volume is skipped, while access errors fail |

### ComponentIdentity members

| Member | Type | Meaning |
| --- | --- | --- |
| `component_id` | `std::string` | Lowercase SHA-256 of adopted build/execution inputs |
| `artifact_sha256` | `std::string` | Lowercase SHA-256 of the actual recorded file |
| `file` | `fs::path` | Validated absolute payload file |

### RuntimeContext members

| Member | Type | Meaning |
| --- | --- | --- |
| `mode` | `std::string` | `dev`, `test` or `release` |
| `artifact_origin` | `std::string` | `dev` or frozen `candidate` |
| `application_id`, `app_version`, `runtime_id` | `std::string` | Compiled application/version/runtime identity |
| `workspace_id` | `std::string` | Non-nil workspace UUID |
| `dev_channel`, `test_run_id`, `release_id` | `std::string` | Mode-specific identities; JSON null becomes empty string |
| `build_id` | `std::string` | SHA-256 of canonical build snapshot |
| `namespace_id` | `std::string` | Stable dev workspace/channel, isolated test run, or release `default` |
| `instance_id` | `std::string` | Non-nil UUID of the current instance |
| `cache_policy` | `std::string` | `dev-compatible`, `isolated-test` or `release-isolated` |
| `settings_schema` | `std::string` | `aime.v2.desktop-settings.v1` |
| `launch_parameters_json` | `std::string` | Parsed parameter object serialized as JSON; inline credential keys are rejected |
| `components` | `std::map<std::string, ComponentIdentity>` | Present, validated manifest component records |
| `package_root`, `manifest_file` | `fs::path` | Read-only payload root and its explicit manifest |
| `core_exe`, `runtime_root`, `model_file`, `contracts_dir` | `fs::path` | Validated program/resource locations |
| `data_root` | `fs::path` | Mode-derived writable data root |
| `state_root` | `fs::path` | `data_root/state/instances/<instance_id>` |
| `logs_root`, `benchmark_root` | `fs::path` | Data-domain logs and Benchmark bases |
| `cache_root` | `fs::path` | Restricted cache base; Core selects a compatibility child after validation |
| `temp_root` | `fs::path` | Instance-isolated temporary base |
| `credentials_file` | `fs::path` | Separate instance-private `credentials.json` location |
| `protected_roots` | `std::vector<fs::path>` | Caller protection policy retained for later write checks |
| `start_paused` | `bool` | Required true; default true |

## Functions

#### `fs::path pathFromUtf8(std::string_view value)`

Converts strict UTF-8 to Windows UTF-16. Rejects empty strings, embedded NUL, invalid encoding and input exceeding 32,760 bytes. Does not validate path containment.

#### `std::string pathToUtf8(const fs::path &value)`

Converts strict UTF-16 to UTF-8; rejects empty, invalid, NUL-containing or oversized input.

#### `fs::path currentExecutable()`

Gets the current module path through `GetModuleFileNameW` and validates it.

#### `fs::path localAppData()`

Resolves `FOLDERID_LocalAppData` through the Windows Known Folder API and validates the returned path. The allocated buffer has exception-safe ownership. No directory is created.

#### `fs::path checkedAbsolutePath(const fs::path &value)`

Requires an absolute ordinary Windows path. Rejects device namespaces, traversal, reserved device names, invalid/trailing characters, reparse-point ancestors and files with multiple hard links. Resolves the existing ancestor using a Windows file handle, including short-name expansion, then appends validated missing components. Missing data directories are allowed.

#### `bool isWithin(const fs::path &value, const fs::path &root)`

Validates both paths and compares canonical Windows paths using ordinal case-insensitive comparison at component boundaries. Equal paths count as contained. Invalid paths throw rather than return false.

#### `void requireUnprotectedPath(const fs::path &value, const std::vector<fs::path> &protectedRoots)`

Validates the value and rejects containment in a protected root. An absent protection volume cannot contain the validated value and is skipped; other volume errors terminate validation.

#### `void requireWritablePath(const RuntimeContext &context, const fs::path &value)`

Requires a validated context. Rejects protected roots and any path outside `data_root` or inside `package_root`. This checks policy at call time; file writers remain responsible for safe, atomic file operations.

#### `std::string sha256Text(std::string_view value)`

Computes lowercase SHA-256 through Windows CNG; accepts at most 64 MiB.

#### `std::string sha256File(const fs::path &file, std::uint64_t maximumBytes = 64 * 1024 * 1024)`

Validates an ordinary file path and computes SHA-256 with a fixed 64 KiB buffer. The default limit is 64 MiB; an explicit positive limit up to 2 GiB supports adopted inference DLLs. The read handle denies concurrent writes/deletion, rejects reparse/hardlink files and checks exact byte count. Limit, open, size, read and CNG failures throw explicit `CTX_*` errors. No whole-file allocation is performed.

#### `LoadedSystemModuleIdentity identifyLoadedSystemModule(void *moduleHandle, std::uint64_t maximumBytes = 2ULL * 1024 * 1024 * 1024)`

Identifies an already loaded Windows module. `LoadedSystemModuleIdentity::file` is its canonical absolute path; `sha256` is its actual file digest. The borrowed non-null handle must resolve beneath the Windows system directory obtained from `GetSystemDirectoryW`. The read-only hash supports official system DLL hardlinks such as NVIDIA loader files and uses the bounded streaming implementation. It rejects reparse points and modules outside that directory. Ordinary context paths, file hashes and write protection retain their hardlink rejection. The caller keeps the module loaded for the duration of the call; the function neither loads nor unloads it.

| Member | Type | Meaning |
| --- | --- | --- |
| `LoadedSystemModuleIdentity::file` | `fs::path` | Canonical module file beneath the Windows system directory |
| `LoadedSystemModuleIdentity::sha256` | `std::string` | Lowercase SHA-256 of the actual module file bytes |

#### `RuntimeContext loadRuntimeContext(const fs::path &contextFile, const LoadOptions &options)`

Reads UTF-8 JSON up to 1 MiB with depth capped at 32 and duplicate keys rejected. Checks schemas, identities, snapshot digest, mode-specific null fields, component artifact hashes, consumer file binding, workspace ownership, resource existence and all derived paths. Candidate records require all three components. The launch file must reside inside this instance's state directory. Failures throw exceptions with `CTX_*` diagnostic codes; no legacy discovery or fallback occurs.

## Release context and Core paths

#### `RuntimeContext createReleaseRuntimeContext(const LoadOptions &options, const std::string &instanceId)`

Creates the ordinary desktop launch context from `release.json` beside `options.consumer_file`. The caller supplies a fresh nonzero lowercase UUID. All identities, component bytes and derived paths pass the same validator as explicit launch documents before data creation. The instance directory is reserved atomically; reuse fails with `CTX_INSTANCE_EXISTS`. The context is written under the release's Windows Known Folder data slot and starts paused. Tests can inject `local_app_data_override`; production uses `localAppData()`.

#### `fs::path coreRuntimeRoot(const RuntimeContext &context)`

Returns the checked directory containing `core_exe` for candidate artifacts, or the frozen r2 runtime directory for development artifacts. Private Benchmark Python remains in `context.runtime_root`.

#### `fs::path coreRuntimeFile(const RuntimeContext &context, std::string_view supplierRelativePath)`

Validates every relative supplier path component and returns its checked runtime file. Candidate DLLs use the supplier filename in the Core directory; development retains the locked r2 subdirectories. Absolute paths, traversal, device names and protected roots fail explicitly. Supplier names, bytes and inference/cache identity semantics are preserved.

## Dependencies, ownership and concurrency

The C++20 static target `aime_runtime` uses the frozen nlohmann/json header, `BuildInfo`, Windows CNG (`Bcrypt`), Known Folders (`Shell32`) and COM allocation (`Ole32`). It has no Qt, Python or GPU dependency. Handles and OS buffers use RAII. Calls are synchronous; independent immutable contexts can be read concurrently, but callers must synchronize any mutation of the public value object. Path validation is not a filesystem lock.

## Usage example

```cpp
#include "RuntimeContext.hpp"
#include <exception>
#include <iostream>

int main() {
    try {
        aime::runtime::LoadOptions options;
        options.consumer_file = aime::runtime::currentExecutable();
        options.developer_root = L"D:/AIMe2.0";
        const auto context = aime::runtime::loadRuntimeContext(
            L"D:/AIMe2.0/build/dev-data/525b0007-4d61-4d41-a1be-debb1493699c/default/state/instances/664f3615-3589-4b6c-9a17-8369ffba7d36/launch-context.json",
            options);
        aime::runtime::requireWritablePath(context, context.data_root / "settings.json");
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
```

The supplied document and manifest must describe this actual consumer and existing payload. Fixture UUIDs in the example illustrate the required layout; instance producers generate a fresh UUID.
