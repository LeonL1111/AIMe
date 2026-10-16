# AnalysisPackageReader

`aime::desktop::AnalysisPackageReader` reads current Benchmark and existing v1.23 analysis ZIPs through frozen minizip-ng 4.0.10. Supported layouts validate the original Profile with `aimer::ProfileCodec`. It is synchronous, has no QObject affinity, and runs on a caller's file worker. It creates no extracted files and launches no Python process.

## Public API

| API | Contract |
| --- | --- |
| `isZip(path)` | Opens a validated absolute regular file read-only and asks the native ZIP parser to recognize it; valid ZIPs need no specific extension. |
| `read(path, config, cancelled = {})` | Returns original package/Profile bytes, decoded Profile and verified member metadata only after complete validation. |
| `dispatch(schema)` | Separates `LegacyV123` from independent `Benchmark` package schemas; unknown schemas fail explicitly. |

`AnalysisPackage` contains `format`, original `package_document`/`profile_document`, optional decoded `profile`, verified `members` and optional typed Benchmark `result`. Unsupported majors have no decoded Profile. Each `VerifiedPackageMember` contains exact normalized UTF-8 `path`, lowercase SHA-256 and actual expanded `size`. Known metadata/definitions/results are retained under the JSON limit; CSV and other payloads pass through a fixed 64 KiB buffer into SHA-256 and CRC validation.

The config is borrowed for the synchronous call and must outlive it. Cancellation is a synchronous predicate, not retained. It must not access GUI objects from a file worker. The reader checks it during metadata, compressed input and expanded output. Exceptions from an input callback are captured at the C ABI boundary and rethrown in C++ after the library call.

## Format dispatch

The legacy-format branch requires schema `aimer.v1.23.analysis-package.v1`, version
`v1.23`, the current or explicitly pinned legacy parameter-manifest SHA and
package.json `files`. File paths/hashes and optional nonnegative integer sizes
must match every regular ZIP member exactly; package.json cannot list itself.
The embedded Profile must have the same original manifest identity as the
package. Original Profile schema, value types, ranges, read-only/derived values,
timestamp and canonical hash remain controlled by `ProfileCodec::decodeCompatible`.
Unknown manifests and mixed current/legacy identities are rejected.

`aime.benchmark.analysis-package` dispatches four independent family versions and definition pins. Published 1.0.0 requires the fixed 19-member role/schema map, run artifact references, six CSV sidecars, samples/metrics definitions, source/collection/terminal-state agreement and original Profile raw/canonical/manifest SHA. Supported minor extensions retain fields and generic new metrics; optional CSV streams require declared data roles, a samples definition, matching collection fields and a hash-verified sidecar. Unknown extra files remain rejected.

An unknown major receives generic safe member/path/hash validation and an unsupported result with safe source fields. Its future body and Profile layout are not parsed as current schemas. ProfileService explicitly returns `PACKAGE_PROFILE_UNSUPPORTED` for such packages; old v1.23 Profile extraction remains supported.

Known Benchmark packages may embed the approved legacy 129-value Profile.
Member hashes and `source` raw/canonical/manifest hashes are checked against the
original bytes and identity, never a converted Profile. Results, verdicts and
metric definitions remain unchanged. Read-only extraction returns the original
Profile document; explicit application conversion is a separate caller action.

Legacy run/performance interpretation is optional and bounded. Invalid or oversized historical result JSON records a visible `result.read_error` after complete member integrity checks; it does not invalidate an independently verified old Profile. Versioned results use [BenchmarkResultReader](BenchmarkResultReader.md); imported definition expressions are never executed.

## Resource and integrity limits

| Limit | Value |
| --- | --- |
| Retained JSON | 1 MiB per document |
| ZIP members, including directory entries | 128 |
| Expanded regular member | 2 GiB |
| Total declared expanded regular members | 4 GiB |
| Compression ratio for members over 1 MiB | 250 |
| Input/output polling buffer | At most 64 KiB |
| LZMA dictionary | At most 64 MiB, checked before decoder allocation |

The low-level read-only minizip interface reads central records incrementally. It does not invoke the high-level reader's automatic compressed-central-directory expansion, split-volume discovery, extraction or repair. Metadata limits are checked before reading payloads; streamed expanded size, actual decoder-consumed compressed size, independent zlib CRC and SHA-256 are all checked. The independent CRC prevents the library's partial-input close path from silently skipping verification.

Store, Deflate, BZip2, ZIP-LZMA and Zstandard method 93 use A05's frozen static backends. ZIP64 central/local records are supported. The decoder memory limit adds a bounded guard to the original output/ratio limits; ordinary Python ZIP-LZMA fixtures remain compatible. Zstandard retains its frozen backend's bounded default window policy.

Names use strict UTF-8 when ZIP bit 11 is set and Windows' CP437 decoder otherwise. Absolute paths, colons, backslashes, embedded NUL, empty/dot/parent components, duplicate names and Unicode case aliases fail. Uppercase expansion plus case folding conservatively detects multi-character aliases. Unix links, encrypted entries, unsupported methods and split-volume members fail explicitly. Directory entries must have zero expanded size and are excluded from the file manifest.

An exclusive read-sharing Windows handle protects the selected regular file throughout decoding; the input stream reads that same verified handle without reopening its path. Write/delete sharing, reparse points and hardlink ambiguity are rejected. Every codec/stream/handle is released during normal return, cancellation or failure. Metadata and declared sizes never cause multi-GiB allocations.

## ProfileService integration

`ProfileService::readImport` accepts either a validated ZIP or bounded original Profile JSON. It returns `ImportedProfileDocument` with exact `document` bytes and decoded `profile`. Reading leaves source files and current Settings unchanged. The caller can use the existing `prepare` and confirmation/Settings pipeline to adopt it; this API does not silently apply Core parameters.

## Verification

`AnalysisPackageFixtures.py` generates deterministic build-tree fixtures and cross-checks positive documents against the original Python oracle. `AnalysisPackageReaderTests` covers all five compression methods, both ZIP64 forms, Unicode/CP437, original byte publication, source-name normalization, paths, duplicates, links, encryption, unsupported methods, declared/actual sizes, JSON limits, ratio, damaged records, CRC/hash, decoder memory and cancellation during long empty Deflate input. B02 writer-generated packages cover current/minor/new-stream/opaque-major/definition/sidecar/role cases. Cancel/error iterations check native handle cleanup. Fixture generation is a CTest fixture dependency and uses the locked isolated Python solely for tests.

Optional `AIME_B03_REAL_PACKAGES` selects an existing isolated worker benchmark directory for `realWorkerPackageReadback`; it verifies complete/interrupted/failed packages and unchanged source digests without starting Core.
