# ProfileCodec

## Overview

`aimer::ProfileCodec` decodes, validates, hashes, and encodes the existing AIMe tracking-profile business format. It is part of `aime_config`, uses `TrackingConfig` as the sole source of the current 133 parameter definitions and validation rules, and does not depend on Qt, GPU libraries, or Python at runtime.

The stored profile schema and version remain `aimer.v1.23.tracking-profile.v1` and `v1.23`. Application build/runtime identity is tracked separately.

## Dependencies

| Dependency | Purpose |
| --- | --- |
| `TrackingConfig` | Generated parameter order, exact variant types, ranges, read-only and cross-field constraints, canonical profile hash |
| Frozen `nlohmann/json` | Strict JSON parsing and typed value encoding |
| Windows BCrypt through `aime_config` | SHA-256 used by the existing tracking configuration canonicalizer |

## Public data

| Member | Type | Meaning |
| --- | --- | --- |
| `TrackingProfile::schema` | `std::string` | Business profile schema identifier |
| `TrackingProfile::version` | `std::string` | Business profile format version |
| `TrackingProfile::manifestSha256` | `std::string` | Exact parameter manifest identity |
| `TrackingProfile::profileSha256` | `std::string` | Canonical ordered parameter-value SHA-256 |
| `TrackingProfile::createdAt` | `std::string` | Original timezone-qualified ISO 8601 timestamp |
| `TrackingProfile::sourceName` | `std::string` | Bounded caller-provided source label; it is not a serialized field |
| `TrackingProfile::parameters` | `TrackingConfig::Values` | Typed boolean, signed 64-bit integer, and binary64 parameter values |

## API

### `ProfileCodec::decodeParameters(document, config)`

Decodes the complete parameter object of an authenticated Core snapshot using the same strict parser, current 133-name coverage, types, ranges, read-only and cross-field rules as stored profiles. The caller separately checks route, revision, manifest SHA and canonical profile SHA.

### `ProfileCodec::decode(document, config, sourceName)`

Validates a bounded UTF-8 JSON object with exactly the six business fields. It rejects duplicate keys, unknown or missing parameters, wrong JSON number types, non-finite floats, int64 overflow, invalid ranges, read-only changes, failed derived constraints, wrong schema/version/manifest identity, bad timestamps, and canonical hash mismatches. The returned profile hash is normalized to uppercase.

### `ProfileCodec::encode(profile, config)`

Revalidates the typed values and both identities, emits parameters in the generated manifest order, preserves integer and float JSON types, and writes the canonical uppercase hash. No revision, current runtime state, source label, or GUI build identity enters the document.

### `ProfileCodec::defaults(config, createdAt)`

Creates a validated typed profile from the existing generated defaults and caller-supplied timestamp. The generated default canonical SHA remains checked by `TrackingConfig`.

## Errors and limits

Invalid inputs throw `std::invalid_argument` with a stable `PROFILE_` category; low-level JSON or OS diagnostic text is not copied into user-facing output. Documents are limited to 1 MiB and nesting depth 32. Timestamp input must include an explicit `Z` or numeric UTC offset.

## Validation evidence

`ProfileCodecTests` consumes the current 133-parameter default template and `tests/fixtures/v2.1/profile_vectors.json`. The exact canonical text preserves the frozen A01 129-parameter prefix and appends only the four approved axis defaults. Native and Python tests check current identities, positive/negative vectors, round trips, types, timestamp and hash failures, read-only values, duplicate keys, payload bounds, and int64 edges. Frozen A01 files retain their original identities; applying an old Profile requires explicit conversion.
