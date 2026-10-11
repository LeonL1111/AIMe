# BenchmarkResultReader

## Class overview and dependencies

`aime::desktop::BenchmarkResultReader` is the native, file-independent Benchmark result adapter. AnalysisPackageReader and BenchmarkResultsView use it to display recorded metrics without recomputing them. It uses Qt Core, the shared bounded JsonSupport parser and SHA-256 helpers; it owns no QObject and starts no process.

## Public API

| Method | Contract |
| --- | --- |
| `references(std::string_view document)` | Reads the four independent family references; validates schema IDs, SemVer and definition digests. Exact published 1.0.0 references must match compiled B01 bundle pins. |
| `read(std::string_view run, std::string_view metricsDefinition = {}, std::string_view legacyPerformance = {})` | Returns owned original documents and typed values after supported-layout validation. Optional imported definitions remain data. |
| `unsupportedPackage(std::string_view package)` | Produces an unsupported-major DTO containing safe source fields and family references, without interpreting result or Profile layouts. The archive caller must first validate member integrity. |
| `numberText(const BenchmarkNumber &value)` | Returns an exact JSON numeric representation, preserving signed and unsigned 64-bit integers. |

## Result data

| Member | Meaning |
| --- | --- |
| `read_state` | Current format, legacy format, unversioned data or unsupported major; independent of the application's version. |
| `definition_verified`, `definition_identity` | Explicit definition recognition. This is not a claim that different runs are comparable. |
| `versions` | Family → schema, version, definition SHA and recognized flag. Historical unversioned results have no manufactured family versions. |
| `run_document`, `metrics_definition_document` | Owned original JSON bytes, including optional extension fields. |
| `source_document`, `state`, `verdicts_document` | Safe source fields and recorded terminal state/verdicts. No new pass/fail decision is calculated. |
| `read_error` | Explicit optional legacy-result interpretation error; archive integrity and Profile extraction remain independently checked. |
| `metrics` | Generic metric IDs, optional `int64_t`/`uint64_t`/`double`, original status/unit, optional valid sample count and original definition JSON. |
| `profile_document` | Original Profile bytes attached by the report file worker only after package/Profile identity validation. Standalone result JSON does not establish a package Profile; the reader leaves this field empty. |

## Validation and compatibility

JSON is limited to 1 MiB and depth 32, with duplicate keys and non-finite values rejected. Metrics are limited to 4096 and IDs to 256 bytes, including composed legacy paths. Booleans are not numeric values; counts are nonnegative integers. Recorded zero, null and negative legacy sentinels remain distinct.

Supported result major 1 retains optional fields and new metric names. Published 1.0.0 validates required recorded fields, collection shape, artifact metadata, original verdict enum, status/value relationship, source identities, evaluation canonical text/SHA and catalog units. Known metrics-definition bytes must match the frozen file pin. Unrecognized compatible minor definitions remain `definition_unverified`; formula text is never evaluated. Unknown majors return safe source and unsupported status without current-body parsing.

Legacy performance JSON and run metrics are read-only. A legacy verdict object is retained as recorded data without granting a definition identity or recalculating its decision. Only the exact A01 trusted synthetic performance digest grants `aime.legacy.v1.23.benchmark.a01`; app version, file name, schema or columns do not grant a metrics version. Trusted synthetic data does not prove real hardware provenance.

## Ownership and thread safety

Calls have no shared mutable state. Inputs are borrowed for the call; returned strings and containers own their data. Parsing failures throw explicit exceptions. File I/O and model updates belong to the caller's respective worker and GUI threads.

## Usage example

```cpp
#include "BenchmarkResultReader.hpp"
#include <stdexcept>
#include <string>

std::string inspectRun(std::string_view originalJson) {
    const auto report = aime::desktop::BenchmarkResultReader::read(originalJson);
    if (report.metrics.empty() || !report.metrics.front().value) return "unavailable";
    return aime::desktop::BenchmarkResultReader::numberText(*report.metrics.front().value);
}
```
