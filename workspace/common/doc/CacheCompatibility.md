# Cache compatibility

`CacheCompatibility.hpp` supplies the Core cache identity and an exclusive writable cache lease. It belongs to `aime::runtime` and links `aime_runtime`, Windows CNG and COM. It has no Qt, Python or GPU dependency. Core supplies measured hardware/library identities and adopted build inputs before acquiring a lease.

## Identity functions

| Signature | Behavior |
| --- | --- |
| `std::string modelSemanticsId(std::string_view modelContractJson)` | Parses the bounded model contract and hashes tensor names/types/shapes, adapter, coordinate semantics, flags and class remapping. Model location, label and model byte SHA are excluded; bytes have their own descriptor field. |
| `std::string inferenceSourceId(const fs::path &workspaceRoot)` | Hashes the twenty files declared in `InferenceSources.inc` under an explicit workspace. This is a build/maintenance function; release consumers use their adopted fingerprint rather than reading developer source. |
| `std::string canonicalCacheDescriptor(std::string_view descriptorJson)` | Validates the exact descriptor fields and returns compact JSON with sorted object keys. |
| `std::string cacheCompatibilityId(std::string_view descriptorJson)` | Returns lowercase SHA-256 of the canonical descriptor. |

The inference source set contains the declaration itself, `Core.manifest`, `OnnxDetector.cpp/.hpp`, `CudaTensorPipeline.cu/.hpp`, `Detector.cpp/.hpp`, `EndToEndTopK300Adapter.cpp/.hpp`, `ModelContract.cpp/.hpp`, `CacheCompatibility.cpp/.hpp`, `CoreHardwareIdentity.cpp/.hpp`, `CoreRuntime.cpp/.hpp`, `JsonSupport.hpp` and `WindowsPath.hpp`. The Core manifest enables the process UTF-8 code page and long paths for vendor path APIs. Pure tracking, desktop and worker sources are outside this set. Compiler options remain a separate descriptor input.

## Descriptor contract

The schema identifier is `aime.v2.cache-descriptor.v1`. Unknown fields, duplicate JSON keys, non-object input, depth above 32 and documents above 1 MiB are rejected. Hashes are nonzero lowercase SHA-256. Identity strings are nonempty, bounded to 256 bytes and reject unknown/unverified/null sentinels.

| Field | Type and meaning |
| --- | --- |
| `schema` | Fixed descriptor identifier |
| `runtime_id` | `r2`; the label complements actual library hashes |
| `model_sha256` | SHA-256 of adopted ONNX bytes |
| `model_semantics_sha256` | Result of `modelSemanticsId` |
| `inference_cache_abi` | Explicit inference initialization/preprocessing/cache ABI identifier |
| `inference_source_id` | Adopted inference source fingerprint |
| `compiler_options` | Exact strings: `cxx_standard`, `cuda_standard`, `cuda_architectures`, `cxx_flags`, `cuda_flags`, `toolchain_id`; the last is a SHA-256 |
| `libraries` | Required actual identities: onnxruntime, rtx_ep, tensorrt, cuda_runtime, opencv. Additional supported identities: ort_shared, cublas, cublas_lt, nvrtc, nvrtc_builtins, nvjitlink, onnxparser, tensorrt_plugins, nvml. Every included role has `version` and actual file `sha256`; unavailable optional roles are omitted, and the resulting set is part of the identity |
| `gpu` | Nonzero canonical `GPU-<uuid>`, unsigned `compute_major` 1–99 and `compute_minor` 0–99 |
| `driver` | Version string, unsigned positive API version within uint32 and actual driver file SHA-256 |
| `options` | Exact strings listed below; actual inference settings, excluding cache paths and opaque stream handles |

Options are `device_id`, `nv_max_workspace_size`, `nv_weight_streaming_budget` as unsigned decimal uint64 strings; `has_user_compute_stream`, `enable_cuda_graph`, `memory_pattern`, `cpu_ep_fallback` as `0` or `1`; `execution_mode` as `sequential` or `parallel`; `graph_optimization` as `disabled`, `basic`, `extended` or `all`.

Build IDs, GUI/worker identities, full Profile hashes and control values are absent from the descriptor. A changed model, driver, relevant library, tensor contract, source, ABI or inference option produces a different slot. Hashing a descriptor proves identity equality; Core still verifies that its inputs describe the actual adopted implementation and loaded environment.

## CacheLease API and ownership

| Public API | Behavior |
| --- | --- |
| `static CacheLease acquire(const RuntimeContext &context, std::string_view descriptorJson, bool verifiedBuildInputs, bool allowVerifiedTestSeed = false)` | Requires verified build inputs and a dev/test/release context; validates and locks `cache_root/<id>/owner.lock`. Selects a verified initialized generation or a new instance generation. Test slots must be fresh unless an explicitly prepared isolated seed is allowed. Seed mode is rejected outside test. |
| `~CacheLease()` | Releases the exclusive Windows handle; does not mark initialization successful or delete cache artifacts. |
| `CacheLease(CacheLease &&other) noexcept` | Transfers the handle and paths. The moved-from object owns no handle. |
| `CacheLease &operator=(CacheLease &&other) noexcept` | Closes the previous handle and transfers ownership. Self-assignment is safe. |
| `const std::string &compatibilityId() const noexcept` | Returns the selected descriptor SHA-256. |
| `const fs::path &rtxRoot() const noexcept` | Returns the generation's `rtx` directory. |
| `const fs::path &cudaJitRoot() const noexcept` | Returns the generation's `cuda-jit` directory. |
| `bool canReuse() const noexcept` | Reports whether acquisition selected a previously successful generation. It remains false for a newly initialized generation in the current lease. |
| `void markInitialized()` | Requires an owned lease and at least one nonempty TensorRT artifact; atomically records successful initialization and TensorRT file count. Call after successful inference and session close, when the vendor has flushed its model cache. CUDA JIT entries are bounded/path-checked but managed by the driver. |
| `void markFailed()` | Records unsuccessful initialization and clears reuse eligibility. |

Copy construction and assignment are deleted. A moved-from lease's mutation methods reject `CACHE_LEASE_CLOSED`. Returned references remain valid while their lease is alive and unmoved. Independent leases use OS exclusion; callers serialize access to one lease object.

## Persistence and boundaries

The slot contains `descriptor.json`, `status.json`, `owner.lock` and `generations/<instance_uuid>/{rtx,cuda-jit}`. Descriptor and status schema identifiers are `aime.v2.cache-record.v1` and `aime.v2.cache-status.v1`. Status contains compatibility ID, initialized flag, generation UUID and nonempty TensorRT artifact count. Acquisition clears the successful status before handing out writable paths, so interruption cannot certify the in-progress initialization. TensorRT may serialize its model cache when the session closes; CUDA may update its own index during driver cleanup. Successful finalization records TensorRT files after that session flush while the lease remains held.

A previous failed generation is retained for diagnosis while the next fresh instance selects a new directory. Missing/corrupted records, changed artifact counts, unsafe paths and lock failures stop acquisition with an explicit error. Enumeration is bounded to 4096 entries and depth 16 per cache directory. Artifact counting establishes the recorded file set size; it does not decode vendor cache formats or prove an actual cache hit. Core validates cache consumption during initialization.

All directories and metadata writes pass RuntimeContext protection checks. Ordinary Unicode paths are preserved externally; native Windows calls use internal extended-length paths. Metadata uses exclusive temporary creation, flush and atomic replacement. Cache paths remain under the context's cache base, so equal IDs do not cross test/release/dev data roots. No parent or permanent environment variables are changed; Core startup separately passes `CUDA_CACHE_PATH` to its child environment.

## Usage example

```cpp
#include "CacheCompatibility.hpp"
#include <string_view>

aime::runtime::CacheLease openCache(const aime::runtime::RuntimeContext &context,
                                   std::string_view measuredDescriptor) {
    return aime::runtime::CacheLease::acquire(context, measuredDescriptor, true);
}
```
