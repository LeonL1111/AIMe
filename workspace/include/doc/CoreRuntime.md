# CoreRuntime

`aime::core::CoreRuntime` owns process startup resources for a validated Core RuntimeContext. It checks the fixed model bytes and tensor contract, measures the real hardware/driver and inference libraries, selects the compatible cache generation, configures this Core process's environment and loads adopted DLL bytes. It has no Qt dependency.

## API

| Signature | Behavior |
| --- | --- |
| `explicit CoreRuntime(runtime::RuntimeContext context)` | Takes a value copy of a context previously returned by `loadRuntimeContext` with consumer `core`. Performs startup checks and acquires an exclusive cache lease. Throws explicit `CORE_*`, `CACHE_*` or `CTX_*` errors on failure. |
| `~CoreRuntime()` | Releases DLL directory cookies, owned module references and any cache lease not transferred to the detector. |
| `const runtime::RuntimeContext &context() const noexcept` | Returns the immutable owned context. |
| `runtime::CacheLease takeCacheLease()` | Transfers the selected lease once; further calls throw `CORE_CACHE_ALREADY_TAKEN`. |
| `const std::string &descriptorJson() const noexcept` | Returns the canonical measured cache descriptor. |

Copy construction and assignment are deleted. The object is scope-bound and stays alive until the detector and every borrowed vendor API object have been destroyed. Startup and lease transfer are synchronous and must not overlap with destruction. Returned references have the object's lifetime.

## Adopted inputs and DLL ownership

`common/InferenceSources.inc` is the shared declaration used by native maintenance hashing and `GenerateInferenceInputs.cmake`. The generator freezes source SHA, the model contract, eight expected r2 DLL hashes, relevant compiler/SDK identity and the static CUDA runtime library digest into `GeneratedInferenceInputs.hpp`. Runtime uses the adopted header, independently of editable workspace files. Tracking, UI, worker and aggregate build identity are absent from the inference source set.

Library bytes must match the frozen r2 lock. PE file versions are measured when available; a DLL without version resources records its actual SHA identifier. Hardware is measured through CoreHardwareIdentity before inference initialization. Core checks CUDA device zero against that UUID, compute capability and real driver API version before returning.

DLL search is restricted to System32 and explicit r2 directories. Each vendor DLL is loaded by absolute path, and its actual module origin must equal that path. Startup uses delay-loaded ORT/OpenCV imports so context can be validated before their use. Module references and directory cookies use RAII, including construction failures.

`resources/Core.manifest` enables the process UTF-8 active code page and long paths. This allows vendor narrow path APIs to consume the same Unicode model/cache paths without changing the Windows system locale. The manifest belongs to both the adopted inference fingerprint and the Core component provenance.

`CUDA_CACHE_PATH` is set to the leased generation's `cuda-jit` directory before CUDA device initialization. `TEMP`/`TMP` use the validated instance directory. These operations affect only this Core process. Changed CUDA cache/forced-JIT modes are rejected explicitly; the original inference compiler and execution settings remain adopted inputs.

## Inference lifetime

The caller transfers the lease to OnnxDetector, which uses the context model and `rtx` directory. The detector runs the original correctness self-test. It closes the session before committing successful cache status because the vendor model cache is flushed on close. The explicit inference smoke path finalizes cache before reporting success, and initializes no mouse, Raw Input or control server.

## Usage example

```cpp
#include "CoreRuntime.hpp"
#include "detector/OnnxDetector.hpp"
#include <utility>

void smokeInference(aime::runtime::RuntimeContext context) {
    aime::core::CoreRuntime runtime(std::move(context));
    OnnxDetector detector(runtime.context(), runtime.takeCacheLease());
    detector.finalizeCache();
}
```
