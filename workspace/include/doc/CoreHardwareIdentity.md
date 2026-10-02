# CoreHardwareIdentity

`CoreHardwareIdentity.hpp` defines `aime::core::queryCoreHardware` and its value result. Core startup uses the native NVML C API to obtain device-zero identity before setting up inference. The implementation loads the installed Windows driver modules with `LOAD_LIBRARY_SEARCH_SYSTEM32`, binds typed functions from the pinned NVML header and balances NVML initialization/shutdown. It has no Qt, Go or CUDA runtime link dependency.

## Result members

| Member | Type | Meaning |
| --- | --- | --- |
| `gpu_uuid` | `std::string` | Nonzero canonical `GPU-` UUID with lowercase hexadecimal digits |
| `compute_major` | `unsigned` | Measured compute capability major, 1–99 |
| `compute_minor` | `unsigned` | Measured compute capability minor, 0–99 |
| `driver_version` | `std::string` | NVML-reported installed driver version |
| `driver_api_version` | `unsigned` | Actual CUDA driver API version from `nvmlSystemGetCudaDriverVersion_v2` |
| `nvml_version` | `std::string` | Loaded NVML API implementation version |
| `driver_sha256` | `std::string` | SHA-256 of a sorted object mapping driver module filename/parent labels to actual file digests |
| `driver_modules` | `std::vector<runtime::LoadedSystemModuleIdentity>` | Actual loaded nvml/nvcuda/nvcuda64/hybrid driver files and their SHA-256 values |

## CoreHardwareIdentity queryCoreHardware()

Returns a fully populated identity or throws a `CORE_*`/`CTX_*` exception. Device zero is selected with `nvmlDeviceGetHandleByIndex_v2`; missing hardware, unsupported APIs, invalid outputs or unverifiable module origins fail explicitly. The subsequent CUDA initialization must confirm the same selected UUID before using this cache identity.

The function retrieves the real CUDA version from the shared driver API; it does not use NVML's older fallback-version query. It does not allocate inference tensors or launch CUDA kernels. It reads loaded system module files through the protected read-only identity API, which supports official Windows hardlinks. Process module enumeration is capped at 4096 entries. UUID/version buffers are fixed and NUL termination is verified.

Modules are borrowed only during enumeration and converted to file/digest values. The function owns its temporary driver-library references and NVML session. Source callbacks remain valid while their module references are alive. Cleanup releases the session and references on normal/exception paths; a shutdown failure emits a fixed diagnostic. Returned values own their strings and vectors and contain no live GPU handles.

## Build and verification

The SDK declaration header is NVML 12.9.40 from NVIDIA's `go-nvml` tag `v0.12.9-0`, commit `a80fd0d112d561866cfd67fe79bbc43e303d2b25`. Core CMake verifies its SHA-256 from `shared/toolchain.lock.json` and uses an explicit include directory. The header is build-only; the Go bindings are not part of the application. Windows CNG, process-module APIs and the installed NVIDIA driver supply runtime capabilities.

`CoreHardwareProbe` is a manual native diagnostic target. It prints a JSON identity and returns zero on success; it is separate from CPU-only CTest registration. It performs read-only hardware queries and records no credentials.

## Usage example

```cpp
#include "CoreHardwareIdentity.hpp"
#include <string>

std::string selectedGpuUuid() {
    return aime::core::queryCoreHardware().gpu_uuid;
}
```

## NVIDIA header notice

Copyright 1993–2025 NVIDIA Corporation. The source header grants a nonexclusive, royalty-free license for individual and commercial software and requires this disclaimer and government notice in user documentation and internal code comments.

NVIDIA MAKES NO REPRESENTATION ABOUT THE SUITABILITY OF THIS SOURCE CODE FOR ANY PURPOSE. IT IS PROVIDED "AS IS" WITHOUT EXPRESS OR IMPLIED WARRANTY OF ANY KIND. NVIDIA DISCLAIMS ALL WARRANTIES WITH REGARD TO THIS SOURCE CODE, INCLUDING ALL IMPLIED WARRANTIES OF MERCHANTABILITY, NONINFRINGEMENT, AND FITNESS FOR A PARTICULAR PURPOSE. IN NO EVENT SHALL NVIDIA BE LIABLE FOR ANY SPECIAL, INDIRECT, INCIDENTAL, OR CONSEQUENTIAL DAMAGES, OR ANY DAMAGES WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOURCE CODE.

U.S. Government End Users. This source code is a "commercial item" as that term is defined at 48 C.F.R. 2.101 (OCT 1995), consisting of "commercial computer software" and "commercial computer software documentation" as such terms are used in 48 C.F.R. 12.212 (SEPT 1995) and is provided to the U.S. Government only as a commercial end item. Consistent with 48 C.F.R.12.212 and 48 C.F.R. 227.7202-1 through 227.7202-4 (JUNE 1995), all U.S. Government End Users acquire the source code with only those rights set forth herein.
