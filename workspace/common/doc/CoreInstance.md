# Core instance and control protocol

`aime::runtime::CoreInstance` owns one hardware Core instance in the current Windows user/login session. The caller supplies a RuntimeContext validated for the actual Core consumer, its compiled component ID and compiled capture capability JSON. It has no Qt or GPU dependency and links the existing Windows security/CNG/runtime layer.

| API | Contract |
| --- | --- |
| `CoreInstance(RuntimeContext context, std::string_view adoptedCoreComponentId, std::string_view captureCapabilitiesJson)` | Verifies the executable path/hash and compiled Core component ID before acquiring `Local\AIMe2.Core.<SID SHA prefix>.hardware`. Creates a fresh private credentials file and publishes `initializing`. An existing hardware mutex or credentials file causes an explicit rejection without replacing another instance's credentials. |
| `~CoreInstance()` | Publishes `exited`, preserves a previously published failure, scrubs the in-memory credential and releases the owned hardware mutex. Persistence/cleanup failure produces a fixed diagnostic. |
| `void publish(std::string_view stage, unsigned short port = 0, std::string_view errorCode = {})` | Atomically publishes `initializing`, `self-test`, `ready`, `failed` or `exited`. Ready requires an actual nonzero port other than 47639; other stages require zero. Updates the in-memory snapshot only after file commit succeeds. |
| `std::string identityJson() const` | Returns a coherent public snapshot without credentials. Includes actual PID/creation FILETIME/image, component and model/parameter identities, namespace/mode, endpoint and capture capabilities. |
| `AuthorizedRequest authorize(std::string_view request) const` | Strictly parses at most 64 KiB, verifies protocol/instance/token/request ID, and removes only those four routing fields. Duplicate keys, malformed UTF-8/JSON, depth above 32 and invalid field types are rejected. |
| `std::string response(std::string_view requestId, std::string_view payload, std::size_t maximumBytes = 1024 * 1024) const` | Preserves JSON integer/float types, adds protocol/instance/request correlation and LF, and enforces the final byte limit. The limit cannot exceed 8 MiB. Credentials are excluded. |
| `void verifyCoreIdentityJson(std::string_view identity, const RuntimeContext &expected)` | Requires ready identity, compatible namespace/runtime/model/parameter/Core and a real live process with matching creation FILETIME and image. Dev accepts a changed GUI/worker or aggregate build ID; candidate/release requires the complete frozen component/build set. |

`AuthorizedRequest` contains `std::string request_id` and `std::string payload_json`. Request IDs are 1–64 ASCII letters/digits, hyphen, underscore or period. `controlProtocolSchema` is `aime.v2.control.v1`. Copy construction/assignment are deleted.

Construct and destroy on the same owning thread because Windows mutex ownership is thread-specific. Publish/snapshot operations are serialized; authorization reads immutable context/credential state. Stop and join the control server and all input/GPU work before destroying the instance. The caller must not overlap destruction with any method.

The private state hierarchy and credential file allow only the current user and SYSTEM. The credential uses 32 CSPRNG bytes, encoded as 43 unpadded Base64URL characters. It is read through the private file, never command-line arguments or public instance/status output. This protects routing and cross-user file access; callers running as the same Windows user remain authorized to read that user's credentials.

Production ControlServer construction requires this instance and an initially paused RuntimeState. Every v2 request authenticates before the original business command parser. `get_identity` is read-only; other commands wait for ready. Interactive responses are limited to 1 MiB and trace responses to 8 MiB. Deterministic original business tests use a private friend factory and preserve their original payloads.

Core adopts its component ID from `GeneratedCoreIdentity.hpp`, generated from the same LF metadata bytes used for the post-link component record. Capture schema/version/definition SHA come from the frozen B01 registry. `--control-smoke` exposes the real GPU Core protocol without input initialization in dev/test; its public capability reports that execution mode. Normal ready publication follows input and worker creation.

## Usage example

```cpp
#include "CoreInstance.hpp"

void publishFailure(aime::runtime::CoreInstance &instance) {
    instance.publish("failed", 0, "CORE_INITIALIZATION_FAILED");
}
```
