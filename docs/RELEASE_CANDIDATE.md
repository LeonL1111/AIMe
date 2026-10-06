# AIMe v2.0 release candidate

The maintenance entry point forms a new unsigned internal candidate with independent inputs, build tree and staging directory:

```powershell
& D:/AIMe2.0/shared/runtime/r2/python/python.exe -I -B -X utf8 D:/AIMe2.0/tools/aime.py release-candidate --candidate-id candidate-example
```

The optional ID defaults to a UUID-based name. Existing candidate directories fail rather than being reused. The checkout workflow lock permits one maintenance writer. Development commands retain their incremental build and development data behavior.

R01 verifies the locked toolchain and native dependencies, copies project inputs and lock-selected runtime/model bytes into `build/release-inputs/<id>`, verifies the unchanged strict runtime inventory there, and validates all Benchmark families. Generated source bytecode is omitted and counted; unknown runtime additions fail. The independent full-release configure freezes the component input fingerprints, build snapshot and release identity before compilation.

R02 builds desktop and Core using the locked preset environment into `build/full-release/<id>`. Frozen file digests and adopted component identities are checked. R03 installs the two executables into a fresh `build/staging/<id>/AIMe-v2.0-win-x64` tree. No development object files or active payloads are reused.

Before freezing inputs, the candidate validates the published development certificate/SPKI pins against the exact CurrentUser/My CNG identity. Explicit `signing-identity --initialize-signing-identity` initializes or reuses the non-exportable RSA 3072 identity; ordinary development builds do not create keys. R03 validates both first-party PE resources (x64, version, filename, subsystem, asInvoker manifest and embedded icon bytes). Resource source files are adopted component inputs. Public policy, CER, identity and explanation are frozen and collected under `licenses/signing`; `release.json` records the policy ID and public pins. A32 applies actual signatures and timestamp verification.

R04 starts from the Core PE normal/delay imports and the compiled inference library map plus Input library. It closes dependencies using original locked suppliers and the legal release CRT. R05 uses the locked `windeployqt` with `--release --no-compiler-runtime --no-patchqt --translations zh_CN`, verifies original Qt bytes and writes adjacent `qt.conf`. System/API-set and NVIDIA driver libraries remain host prerequisites.

R06 collects the complete private CPython, declared frozen worker, model, contracts, defaults and original licenses. A second dependency closure covers every deployed EXE/DLL/PYD. All candidate members are checked, including bytecode, with supplier hashes and component/schema identities preserved. Public provenance contains versions, source URLs, license locations and supplier hashes. Build records and local tool paths stay under `build/verification/<id>`.

`release.json` identifies the unsigned internal payload. `candidate-state.json` records `payload-ready` with next step R07 only after R01–R06 succeed. Failed candidates retain their failure evidence. Runtime verification, ZIP creation and signing are subsequent release stages.

The ordinary application entry is `AIMe.exe`. It restricts Qt plugin overrides before `QApplication`, validates neighboring `release.json`, reserves a new release instance and writes its paused context under the Windows LocalAppData release slot. Controlled checks pass an explicit independent test context instead. Core libraries reside beside `core/AIMeCore.exe`; Benchmark Python resides under `runtime/benchmark/python`, and the worker uses `tools/benchmark/payload`.

The explicit `internal-zip --candidate-id <id>` action requires a fresh `payload-ready` candidate. It runs R07, checks the unchanged full inventory, forms a ZIP64/DEFLATED archive with one root and an unsigned internal SHA256SUMS.json, validates every member, then extracts into a new Chinese/space path. Actual GUI, Core and worker checks run with SDK environment variables removed and an ACL-enforced read-only program directory. Ordinary EXE startup also verifies the independent LocalAppData release context.

Existing native preview and Benchmark workflow harnesses run from separate test-only copies. Those copies adopt explicit synthetic desktop identities and a test Qt DLL; they are never included in the archive. The Benchmark check completes a recording, closes/reopens the GUI, loads the native report and confirms saved configuration. Each test uses an independent data domain, preserves the payload inventory and cleans up its exact authenticated processes.

Only a successful extracted runtime check permits a copy to `dist/internal/<id>`. `INTERNAL_CANDIDATE.json` beside the ZIP records the actual archive SHA-256 and `unsigned-internal-candidate` state. Failures retain private evidence and do not create a distributable candidate. This internal checksum and ZIP precede the first-party signing stages; a final signed release regenerates the payload hashes and archive after signing and its own validation.

The explicit `sign-candidate --candidate-id <id>` action reruns R07 for a fresh payload-ready candidate and copies its complete inventory to `build/staging/<id>/signed/AIMe-v2.0-win-x64`. The unsigned tree retains its original bytes and metadata. Only the policy's two first-party executable paths are signed, using the frozen SDK SignTool digest and pinned CurrentUser/My identity. Each file has at most three attempts with a 90-second process timeout; failed attempt files and logs remain under `build/verification/<id>/signing`.

Verification combines Windows Authenticode digest validation with the certificate/SPKI pins, SHA256 CMS signature, RFC3161 signature/message imprint/validity and a trusted TSA chain. Only success or the specific self-signed untrusted-root Windows result is accepted at this preliminary stage. Missing signatures, bad digests, wrong certificates and missing/failed timestamps are rejected. Every supplier and other payload byte is compared against the unsigned inventory.

The signed tree records actual signed executable hashes in the existing component entries and identifies itself as `signed-development-candidate`. Input component IDs, build/release IDs and public pins remain stable. Static artifact hashes are finalized before the final R10 inventory; dynamic signature checks and environment observations stay outside the package. Actual signed GUI/Core/worker checks must pass with these hashes.

Successful R08 records `signed-awaiting-dual-environment` and next step R09. It does not publish a ZIP. R09 still requires the actual signed candidate to be verified in the isolated controlled-trust account/VM and the ordinary clean environment, with traceable trust restoration. `SignatureTrustLab.ps1` defaults to rejecting interactive trust tests before creating an account; root-store tests require a deliberately attended independent environment. Developer and machine trust stores are not modified by `sign-candidate`.

`SignatureTests.py SignaturePolicyTests` runs automatic orchestration and safety regression through CTest. Explicit `--signed-fixture <actual-signed-PE> --evidence <fresh-directory>` additionally exercises real unsigned, corrupted-digest, supplier-certificate, missing-timestamp and failed-timestamp PE fixtures; this fixture run does not replace R09's complete-candidate environment gate.
