# Required Notice: Copyright (c) 2026 AIMe
# Full license: PolyForm Noncommercial License 1.0.0
# Complete license text located at repository root LICENSE file
# https://polyformproject.org/licenses/noncommercial/1.0.0

from __future__ import annotations

import argparse
import hashlib
import json
import math
import os
import re
import stat
import uuid
import zipfile
from dataclasses import dataclass
from datetime import datetime, timezone
from pathlib import Path, PurePosixPath
from typing import Any, Callable, Mapping

from V123RuntimeContract import TRACKING_PARAMETERS_SHA256

# Data format version is independent of the test build version in AIMe.json.
VERSION_ID = "v1.23"


PROFILE_SCHEMA = "aimer.v1.23.tracking-profile.v1"
ANALYSIS_PACKAGE_SCHEMA = "aimer.v1.23.analysis-package.v1"
V122_VERSION_ID = "v1.22"
V122_MANIFEST_SCHEMA = "aimer.v1.22.tracking-parameters.v1"
V122_PROFILE_SCHEMA = "aimer.v1.22.tracking-profile.v1"
V122_TRACKING_PARAMETERS_SHA256 = (
    "23BCA8F40CCAC71F1EC61CAC53CE8C1C8A01CE70C650097C81B32C64139DC037"
)
V123_ADAPTIVE_PARAMETER = "selection.body_first_head_fallback_enabled"
V21_AXIS_DEFAULTS = {
    "control.x_enabled": True,
    "control.y_enabled": True,
    "control.x_tracking_ratio": 1.0,
    "control.y_tracking_ratio": 1.0,
}
PROFILE_MEMBER_NAME = "parameter_profile.json"
PACKAGE_MANIFEST_NAME = "package.json"
MAX_JSON_BYTES = 1_048_576
MAX_ARCHIVE_MEMBERS = 128
MAX_ARCHIVE_MEMBER_BYTES = 2 * 1024 * 1024 * 1024
MAX_ARCHIVE_TOTAL_BYTES = 4 * 1024 * 1024 * 1024
MAX_COMPRESSION_RATIO = 250.0
SHA256_PATTERN = re.compile(r"[0-9A-Fa-f]{64}\Z")

TrackingValue = bool | int | float
RuntimeRequest = Callable[
    [dict[str, Any], float], tuple[dict[str, Any] | None, str | None]
]


class TrackingProfileError(ValueError):
    def __init__(self, code: str, message: str) -> None:
        super().__init__(message)
        self.code = code


@dataclass(frozen=True)
class TrackingParameterManifest:
    path: Path
    sha256: str
    definitions: tuple[dict[str, Any], ...]
    constraints: tuple[dict[str, Any], ...]
    names: tuple[str, ...]
    derived_parameters: frozenset[str]


@dataclass(frozen=True)
class ValidatedTrackingProfile:
    schema: str
    version: str
    manifest_sha256: str
    profile_sha256: str
    created_at: str
    parameters: dict[str, TrackingValue]
    source_name: str

    def document(self) -> dict[str, Any]:
        return {
            "schema": self.schema,
            "version": self.version,
            "manifest_sha256": self.manifest_sha256,
            "profile_sha256": self.profile_sha256,
            "created_at": self.created_at,
            "parameters": dict(self.parameters),
        }

    def encoded(self) -> bytes:
        return encode_json_document(self.document())


@dataclass(frozen=True)
class RuntimeProfileApplyResult:
    before: dict[str, Any]
    response: dict[str, Any]
    runtime_changed: bool


@dataclass(frozen=True)
class TrackingProfileImportResult:
    profile: ValidatedTrackingProfile
    runtime_response: dict[str, Any]
    settings: dict[str, Any]
    runtime_changed: bool


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest().upper()


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for chunk in iter(lambda: handle.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest().upper()


def encode_json_document(document: Any) -> bytes:
    try:
        text = json.dumps(
            document,
            ensure_ascii=False,
            indent=2,
            allow_nan=False,
        )
    except (TypeError, ValueError) as exc:
        raise TrackingProfileError(
            "json_not_serializable", f"JSON document cannot be serialized: {exc}"
        ) from exc
    return (text + "\n").encode("utf-8")


def _reject_duplicate_pairs(pairs: list[tuple[str, Any]]) -> dict[str, Any]:
    result: dict[str, Any] = {}
    for key, value in pairs:
        if key in result:
            raise TrackingProfileError(
                "duplicate_field", f"JSON contains duplicate field: {key}"
            )
        result[key] = value
    return result


def parse_json_bytes(
    data: bytes,
    label: str,
    *,
    maximum_bytes: int = MAX_JSON_BYTES,
) -> Any:
    if len(data) > maximum_bytes:
        raise TrackingProfileError(
            "json_too_large", f"{label} exceeds {maximum_bytes} bytes"
        )
    try:
        text = data.decode("utf-8")
    except UnicodeDecodeError as exc:
        raise TrackingProfileError(
            "invalid_utf8", f"{label} is not valid UTF-8: {exc}"
        ) from exc

    def reject_constant(value: str) -> Any:
        raise TrackingProfileError(
            "invalid_number", f"{label} contains invalid number: {value}"
        )

    try:
        return json.loads(
            text,
            object_pairs_hook=_reject_duplicate_pairs,
            parse_constant=reject_constant,
        )
    except TrackingProfileError:
        raise
    except (json.JSONDecodeError, ValueError, OverflowError) as exc:
        raise TrackingProfileError(
            "invalid_json", f"{label} is not valid JSON: {exc}"
        ) from exc


def resolve_tracking_manifest_path(anchor: Path | None = None) -> Path:
    roots = []
    if anchor is not None:
        roots.extend((anchor, anchor.parent))
    module_dir = Path(__file__).resolve().parent
    roots.extend((module_dir, module_dir.parent))
    seen: set[str] = set()
    for root in roots:
        candidate = (root / "TRACKING_PARAMETERS.json").resolve()
        key = os.path.normcase(str(candidate))
        if key in seen:
            continue
        seen.add(key)
        if candidate.is_file():
            return candidate
    raise FileNotFoundError("TRACKING_PARAMETERS.json was not found")


def _load_tracking_manifest_contract(
    manifest_path: Path,
    *,
    expected_sha256: str,
    expected_schema: str,
    expected_version: str,
) -> TrackingParameterManifest:
    manifest_path = manifest_path.resolve()
    try:
        data = manifest_path.read_bytes()
    except OSError as exc:
        raise TrackingProfileError(
            "manifest_unreadable", f"tracking manifest cannot be read: {exc}"
        ) from exc
    actual_sha256 = sha256_bytes(data)
    if actual_sha256 != expected_sha256:
        raise TrackingProfileError(
            "manifest_file_hash_mismatch",
            f"tracking manifest file SHA-256 does not match the {expected_version} contract",
        )
    document = parse_json_bytes(data, "tracking manifest")
    if not isinstance(document, dict):
        raise TrackingProfileError(
            "manifest_invalid", "tracking manifest must be a JSON object"
        )
    if document.get("schema") != expected_schema:
        raise TrackingProfileError(
            "manifest_schema_mismatch", "tracking manifest schema is incompatible"
        )
    if document.get("version") != expected_version:
        raise TrackingProfileError(
            "manifest_version_mismatch", "tracking manifest version is incompatible"
        )
    definitions_value = document.get("parameter_entries")
    constraints_value = document.get("cross_field_constraints")
    if not isinstance(definitions_value, list) or not isinstance(
        constraints_value, list
    ):
        raise TrackingProfileError(
            "manifest_invalid", "tracking manifest definitions are missing"
        )
    definitions = tuple(
        item for item in definitions_value if isinstance(item, dict)
    )
    constraints = tuple(
        item for item in constraints_value if isinstance(item, dict)
    )
    if len(definitions) != len(definitions_value) or len(constraints) != len(
        constraints_value
    ):
        raise TrackingProfileError(
            "manifest_invalid", "tracking manifest entries must be JSON objects"
        )
    names = tuple(str(item.get("name", "")) for item in definitions)
    if not names or any(not name for name in names) or len(set(names)) != len(names):
        raise TrackingProfileError(
            "manifest_invalid", "tracking manifest parameter names are invalid"
        )
    derived = frozenset(
        str(constraint.get("parameters", [""])[0])
        for constraint in constraints
        if constraint.get("type") == "derived_equals"
        and isinstance(constraint.get("parameters"), list)
        and constraint["parameters"]
    )
    return TrackingParameterManifest(
        path=manifest_path,
        sha256=actual_sha256,
        definitions=definitions,
        constraints=constraints,
        names=names,
        derived_parameters=derived,
    )


def load_tracking_manifest(
    path: Path | None = None, *, expected_sha256: str = TRACKING_PARAMETERS_SHA256
) -> TrackingParameterManifest:
    return _load_tracking_manifest_contract(
        path or resolve_tracking_manifest_path(),
        expected_sha256=_normalized_sha256(expected_sha256, "expected manifest_sha256"),
        expected_schema="aimer.v1.23.tracking-parameters.v1",
        expected_version=VERSION_ID,
    )


def load_v122_tracking_manifest(path: Path) -> TrackingParameterManifest:
    return _load_tracking_manifest_contract(
        path,
        expected_sha256=V122_TRACKING_PARAMETERS_SHA256,
        expected_schema=V122_MANIFEST_SCHEMA,
        expected_version=V122_VERSION_ID,
    )


def _normalized_default(definition: Mapping[str, Any]) -> TrackingValue:
    parameter_type = definition.get("type")
    value = definition.get("default")
    if parameter_type == "boolean":
        if type(value) is not bool:
            raise TrackingProfileError(
                "manifest_invalid", "boolean tracking default has the wrong type"
            )
        return value
    if parameter_type == "integer":
        if type(value) is not int:
            raise TrackingProfileError(
                "manifest_invalid", "integer tracking default has the wrong type"
            )
        return value
    if parameter_type == "float":
        if type(value) not in (int, float):
            raise TrackingProfileError(
                "manifest_invalid", "floating tracking default has the wrong type"
            )
        result = float(value)
        if not math.isfinite(result):
            raise TrackingProfileError(
                "manifest_invalid", "floating tracking default must be finite"
            )
        return result
    raise TrackingProfileError(
        "manifest_invalid", f"unsupported tracking parameter type: {parameter_type}"
    )


def _default_text(definition: Mapping[str, Any]) -> str:
    parameter_type = definition["type"]
    value = definition["default"]
    if parameter_type == "boolean":
        return "true" if value else "false"
    if parameter_type == "integer":
        return str(value)
    if type(value) is int:
        return str(value)
    if float(value).is_integer():
        return f"{float(value):.1f}"
    return format(float(value), ".17g")


def _canonical_value(
    definition: Mapping[str, Any], value: TrackingValue
) -> str:
    if value == _normalized_default(definition):
        return _default_text(definition)
    parameter_type = definition["type"]
    if parameter_type == "boolean":
        return "true" if value else "false"
    if parameter_type == "integer":
        return str(value)
    return format(float(value), ".17g")


def tracking_profile_sha256(
    parameters: Mapping[str, TrackingValue],
    manifest: TrackingParameterManifest,
) -> str:
    lines: list[str] = []
    for definition in manifest.definitions:
        name = str(definition["name"])
        if name not in parameters:
            raise TrackingProfileError(
                "missing_parameter", f"tracking profile is missing parameter: {name}"
            )
        lines.append(f"{name}={_canonical_value(definition, parameters[name])}\n")
    return sha256_bytes("".join(lines).encode("utf-8"))


def _validate_parameter_values(
    parameters: Any,
    manifest: TrackingParameterManifest,
) -> dict[str, TrackingValue]:
    if not isinstance(parameters, dict):
        raise TrackingProfileError(
            "parameters_not_object", "tracking profile parameters must be an object"
        )
    actual_names = set(parameters)
    expected_names = set(manifest.names)
    unknown = sorted(actual_names - expected_names)
    missing = sorted(expected_names - actual_names)
    if unknown:
        raise TrackingProfileError(
            "unknown_parameter", f"unknown tracking parameter: {unknown[0]}"
        )
    if missing:
        raise TrackingProfileError(
            "missing_parameter", f"missing tracking parameter: {missing[0]}"
        )

    validated: dict[str, TrackingValue] = {}
    for definition in manifest.definitions:
        name = str(definition["name"])
        value = parameters[name]
        parameter_type = definition.get("type")
        if parameter_type == "boolean":
            valid_type = type(value) is bool
        elif parameter_type == "integer":
            valid_type = type(value) is int
        elif parameter_type == "float":
            valid_type = type(value) is float
        else:
            valid_type = False
        if not valid_type:
            raise TrackingProfileError(
                "type_mismatch", f"tracking parameter has the wrong type: {name}"
            )
        if parameter_type == "float" and not math.isfinite(value):
            raise TrackingProfileError(
                "non_finite_value", f"tracking parameter must be finite: {name}"
            )
        if parameter_type != "boolean":
            minimum = definition.get("min")
            maximum = definition.get("max")
            if (minimum is not None and value < minimum) or (
                maximum is not None and value > maximum
            ):
                raise TrackingProfileError(
                    "out_of_range", f"tracking parameter is outside its range: {name}"
                )
        if (
            bool(definition.get("read_only"))
            and name not in manifest.derived_parameters
            and value != _normalized_default(definition)
        ):
            raise TrackingProfileError(
                "read_only_changed", f"read-only tracking parameter changed: {name}"
            )
        validated[name] = value

    tolerance = 1.0e-9
    for constraint in manifest.constraints:
        constraint_id = str(constraint.get("id", ""))
        constraint_type = str(constraint.get("type", ""))
        names = constraint.get("parameters")
        if not isinstance(names, list) or any(name not in validated for name in names):
            raise TrackingProfileError(
                "manifest_invalid", f"tracking constraint is invalid: {constraint_id}"
            )
        operands = [float(validated[name]) for name in names]
        expected = constraint.get("value")
        if constraint_type == "ordered":
            satisfied = all(
                left <= right for left, right in zip(operands, operands[1:])
            )
        elif constraint_type == "sum_equals":
            satisfied = isinstance(expected, (int, float)) and abs(
                sum(operands) - float(expected)
            ) <= tolerance
        elif constraint_type == "less_equal":
            satisfied = len(operands) == 2 and operands[0] <= operands[1]
        elif constraint_type == "derived_equals":
            satisfied = len(operands) == 3 and abs(
                operands[0] - operands[1] * operands[1] * operands[2]
            ) <= tolerance
        elif constraint_type == "greater_equal":
            satisfied = (
                len(operands) == 1
                and isinstance(expected, (int, float))
                and operands[0] >= float(expected)
            )
        else:
            raise TrackingProfileError(
                "manifest_invalid",
                f"unsupported tracking constraint: {constraint_type}",
            )
        if not satisfied:
            raise TrackingProfileError(
                "constraint_violation", f"tracking constraint failed: {constraint_id}"
            )
    return validated


def _validated_timestamp(value: Any) -> str:
    if not isinstance(value, str) or not value or len(value) > 64:
        raise TrackingProfileError(
            "invalid_created_at", "tracking profile created_at is invalid"
        )
    normalized = value[:-1] + "+00:00" if value.endswith("Z") else value
    try:
        parsed = datetime.fromisoformat(normalized)
    except ValueError as exc:
        raise TrackingProfileError(
            "invalid_created_at", "tracking profile created_at is not ISO 8601"
        ) from exc
    if parsed.tzinfo is None or parsed.utcoffset() is None:
        raise TrackingProfileError(
            "invalid_created_at", "tracking profile created_at requires a time zone"
        )
    return value


def _normalized_sha256(value: Any, field_name: str) -> str:
    if not isinstance(value, str) or not SHA256_PATTERN.fullmatch(value):
        raise TrackingProfileError(
            "invalid_hash", f"{field_name} must be a 64-character SHA-256"
        )
    return value.upper()


def validate_tracking_profile_document(
    document: Any,
    manifest: TrackingParameterManifest,
    *,
    source_name: str = "AIMeTrackingProfile",
) -> ValidatedTrackingProfile:
    if not isinstance(document, dict):
        raise TrackingProfileError(
            "profile_not_object", "tracking profile must be a JSON object"
        )
    required = {
        "schema",
        "version",
        "manifest_sha256",
        "profile_sha256",
        "created_at",
        "parameters",
    }
    unknown = sorted(set(document) - required)
    missing = sorted(required - set(document))
    if unknown:
        raise TrackingProfileError(
            "unknown_profile_field", f"unknown tracking profile field: {unknown[0]}"
        )
    if missing:
        raise TrackingProfileError(
            "missing_profile_field", f"missing tracking profile field: {missing[0]}"
        )
    if document["schema"] != PROFILE_SCHEMA:
        raise TrackingProfileError(
            "schema_mismatch", "tracking profile schema is incompatible"
        )
    if document["version"] != VERSION_ID:
        raise TrackingProfileError(
            "version_mismatch", "tracking profile version is incompatible"
        )
    manifest_sha256 = _normalized_sha256(
        document["manifest_sha256"], "manifest_sha256"
    )
    if manifest_sha256 != manifest.sha256:
        raise TrackingProfileError(
            "manifest_hash_mismatch", "tracking profile manifest SHA-256 mismatches"
        )
    parameters = _validate_parameter_values(document["parameters"], manifest)
    calculated_profile_sha256 = tracking_profile_sha256(parameters, manifest)
    supplied_profile_sha256 = _normalized_sha256(
        document["profile_sha256"], "profile_sha256"
    )
    if supplied_profile_sha256 != calculated_profile_sha256:
        raise TrackingProfileError(
            "profile_hash_mismatch", "tracking profile SHA-256 mismatches its values"
        )
    created_at = _validated_timestamp(document["created_at"])
    clean_source_name = str(source_name or "AIMeTrackingProfile").strip()
    if not clean_source_name:
        clean_source_name = "AIMeTrackingProfile"
    return ValidatedTrackingProfile(
        schema=PROFILE_SCHEMA,
        version=VERSION_ID,
        manifest_sha256=manifest_sha256,
        profile_sha256=supplied_profile_sha256,
        created_at=created_at,
        parameters=parameters,
        source_name=clean_source_name[:128],
    )


def build_default_tracking_profile(
    manifest: TrackingParameterManifest,
    *,
    created_at: str | None = None,
) -> ValidatedTrackingProfile:
    parameters = {
        str(definition["name"]): _normalized_default(definition)
        for definition in manifest.definitions
    }
    timestamp = created_at or datetime.now(timezone.utc).isoformat(
        timespec="seconds"
    ).replace("+00:00", "Z")
    document = {
        "schema": PROFILE_SCHEMA,
        "version": VERSION_ID,
        "manifest_sha256": manifest.sha256,
        "profile_sha256": tracking_profile_sha256(parameters, manifest),
        "created_at": timestamp,
        "parameters": parameters,
    }
    return validate_tracking_profile_document(
        document, manifest, source_name="AIMeTrackingProfile"
    )


def validate_v122_tracking_profile_document(
    document: Any,
    manifest: TrackingParameterManifest,
    *,
    source_name: str = "AIMeTrackingProfile",
) -> ValidatedTrackingProfile:
    if not isinstance(document, dict):
        raise TrackingProfileError(
            "profile_not_object", "V1.22 tracking profile must be a JSON object"
        )
    required = {
        "schema", "version", "manifest_sha256", "profile_sha256",
        "created_at", "parameters",
    }
    unknown = sorted(set(document) - required)
    missing = sorted(required - set(document))
    if unknown:
        raise TrackingProfileError(
            "unknown_profile_field", f"unknown V1.22 profile field: {unknown[0]}"
        )
    if missing:
        raise TrackingProfileError(
            "missing_profile_field", f"missing V1.22 profile field: {missing[0]}"
        )
    if document["schema"] != V122_PROFILE_SCHEMA:
        raise TrackingProfileError(
            "schema_mismatch", "V1.22 tracking profile schema is incompatible"
        )
    if document["version"] != V122_VERSION_ID:
        raise TrackingProfileError(
            "version_mismatch", "V1.22 tracking profile version is incompatible"
        )
    manifest_sha256 = _normalized_sha256(
        document["manifest_sha256"], "manifest_sha256"
    )
    if manifest_sha256 != manifest.sha256:
        raise TrackingProfileError(
            "manifest_hash_mismatch", "V1.22 profile manifest SHA-256 mismatches"
        )
    parameters = _validate_parameter_values(document["parameters"], manifest)
    calculated_sha256 = tracking_profile_sha256(parameters, manifest)
    supplied_sha256 = _normalized_sha256(
        document["profile_sha256"], "profile_sha256"
    )
    if supplied_sha256 != calculated_sha256:
        raise TrackingProfileError(
            "profile_hash_mismatch", "V1.22 profile SHA-256 mismatches its values"
        )
    created_at = _validated_timestamp(document["created_at"])
    clean_source_name = str(source_name or "AIMeTrackingProfile").strip()
    if not clean_source_name:
        clean_source_name = "AIMeTrackingProfile"
    return ValidatedTrackingProfile(
        schema=V122_PROFILE_SCHEMA,
        version=V122_VERSION_ID,
        manifest_sha256=manifest_sha256,
        profile_sha256=supplied_sha256,
        created_at=created_at,
        parameters=parameters,
        source_name=clean_source_name[:128],
    )


def load_v122_tracking_profile(
    profile_path: Path,
    manifest: TrackingParameterManifest,
) -> ValidatedTrackingProfile:
    try:
        data = profile_path.read_bytes()
    except OSError as exc:
        raise TrackingProfileError(
            "profile_unreadable", f"V1.22 tracking profile cannot be read: {exc}"
        ) from exc
    document = parse_json_bytes(data, profile_path.name)
    return validate_v122_tracking_profile_document(
        document, manifest, source_name=profile_path.stem
    )


def migrate_v122_tracking_profile(
    profile_path: Path,
    manifest_path: Path,
    v123_manifest: TrackingParameterManifest,
    *,
    created_at: str | None = None,
) -> ValidatedTrackingProfile:
    v122_manifest = load_v122_tracking_manifest(manifest_path)
    v122_profile = load_v122_tracking_profile(profile_path, v122_manifest)
    if len(v122_manifest.names) != 128:
        raise TrackingProfileError(
            "migration_manifest_mismatch",
            "V1.22 migration requires exactly 128 source parameters",
        )
    additions: dict[str, TrackingValue] = {V123_ADAPTIVE_PARAMETER: False}
    if len(v123_manifest.names) == 133:
        additions.update(V21_AXIS_DEFAULTS)
    carried_names = tuple(name for name in v123_manifest.names if name not in additions)
    if (carried_names != v122_manifest.names
            or set(v123_manifest.names) != set(v122_manifest.names) | set(additions)):
        raise TrackingProfileError(
            "migration_manifest_mismatch",
            "Target manifest is not an approved V1.22 migration contract",
        )
    parameters = dict(v122_profile.parameters)
    parameters.update(additions)
    timestamp = created_at or datetime.now(timezone.utc).isoformat(
        timespec="seconds"
    ).replace("+00:00", "Z")
    document = {
        "schema": PROFILE_SCHEMA,
        "version": VERSION_ID,
        "manifest_sha256": v123_manifest.sha256,
        "profile_sha256": tracking_profile_sha256(parameters, v123_manifest),
        "created_at": timestamp,
        "parameters": parameters,
    }
    return validate_tracking_profile_document(
        document,
        v123_manifest,
        source_name=f"{v122_profile.source_name}-v1.23-migration",
    )


def _safe_archive_member_name(raw_name: str) -> str:
    if not raw_name or "\\" in raw_name or "\x00" in raw_name:
        raise TrackingProfileError(
            "unsafe_archive_path", f"unsafe ZIP member path: {raw_name!r}"
        )
    directory = raw_name.endswith("/")
    candidate = raw_name[:-1] if directory else raw_name
    path = PurePosixPath(candidate)
    if (
        not candidate
        or path.is_absolute()
        or any(part in ("", ".", "..") for part in path.parts)
        or any(":" in part for part in path.parts)
        or re.match(r"^[A-Za-z]:", candidate)
    ):
        raise TrackingProfileError(
            "unsafe_archive_path", f"unsafe ZIP member path: {raw_name!r}"
        )
    return path.as_posix() + ("/" if directory else "")


def _validated_zip_infos(
    archive: zipfile.ZipFile,
) -> dict[str, zipfile.ZipInfo]:
    infos = archive.infolist()
    if len(infos) > MAX_ARCHIVE_MEMBERS:
        raise TrackingProfileError(
            "zip_too_many_members", "analysis ZIP contains too many members"
        )
    total_size = 0
    seen: set[str] = set()
    members: dict[str, zipfile.ZipInfo] = {}
    for info in infos:
        name = _safe_archive_member_name(info.filename)
        collision_key = name.casefold()
        if collision_key in seen:
            raise TrackingProfileError(
                "duplicate_archive_member", f"duplicate ZIP member: {name}"
            )
        seen.add(collision_key)
        mode = (info.external_attr >> 16) & 0xFFFF
        if stat.S_IFMT(mode) == stat.S_IFLNK:
            raise TrackingProfileError(
                "unsafe_archive_member", f"ZIP symbolic link is forbidden: {name}"
            )
        if info.flag_bits & 0x1:
            raise TrackingProfileError(
                "encrypted_archive_member", f"encrypted ZIP member is forbidden: {name}"
            )
        if name.endswith("/"):
            continue
        if info.file_size > MAX_ARCHIVE_MEMBER_BYTES:
            raise TrackingProfileError(
                "zip_member_too_large", f"ZIP member is too large: {name}"
            )
        total_size += info.file_size
        if total_size > MAX_ARCHIVE_TOTAL_BYTES:
            raise TrackingProfileError(
                "zip_too_large", "analysis ZIP expands beyond its size limit"
            )
        if (
            info.file_size > 1024 * 1024
            and info.file_size / max(1, info.compress_size)
            > MAX_COMPRESSION_RATIO
        ):
            raise TrackingProfileError(
                "zip_compression_ratio", f"ZIP member ratio is unsafe: {name}"
            )
        members[name] = info
    return members


def _read_small_zip_member(
    archive: zipfile.ZipFile,
    info: zipfile.ZipInfo,
    label: str,
) -> bytes:
    if info.file_size > MAX_JSON_BYTES:
        raise TrackingProfileError(
            "json_too_large", f"{label} exceeds {MAX_JSON_BYTES} bytes"
        )
    try:
        data = archive.read(info)
    except (OSError, RuntimeError, zipfile.BadZipFile, EOFError) as exc:
        raise TrackingProfileError(
            "zip_member_unreadable", f"ZIP member cannot be read: {label}"
        ) from exc
    if len(data) != info.file_size:
        raise TrackingProfileError(
            "zip_member_size_mismatch", f"ZIP member size mismatches: {label}"
        )
    return data


def _analysis_package_entries(
    package_data: bytes,
    manifest: TrackingParameterManifest,
) -> dict[str, tuple[str, int | None]]:
    package = parse_json_bytes(package_data, "package.json")
    if not isinstance(package, dict):
        raise TrackingProfileError(
            "package_manifest_invalid", "package.json must be an object"
        )
    if package.get("schema") != ANALYSIS_PACKAGE_SCHEMA:
        raise TrackingProfileError(
            "package_schema_mismatch", "analysis package schema is incompatible"
        )
    if package.get("version") != VERSION_ID:
        raise TrackingProfileError(
            "package_version_mismatch", "analysis package version is incompatible"
        )
    package_manifest_sha256 = _normalized_sha256(
        package.get("manifest_sha256"), "package manifest_sha256"
    )
    if package_manifest_sha256 != manifest.sha256:
        raise TrackingProfileError(
            "package_manifest_hash_mismatch",
            "analysis package tracking manifest SHA-256 mismatches",
        )
    file_entries = package.get("files")
    if not isinstance(file_entries, list):
        raise TrackingProfileError(
            "package_file_manifest_invalid", "package.json files must be an array"
        )
    expected: dict[str, tuple[str, int | None]] = {}
    for entry in file_entries:
        if not isinstance(entry, dict) or set(entry) - {"path", "sha256", "size"}:
            raise TrackingProfileError(
                "package_file_manifest_invalid", "package file entry is invalid"
            )
        name = _safe_archive_member_name(str(entry.get("path", "")))
        if name.endswith("/") or name == PACKAGE_MANIFEST_NAME:
            raise TrackingProfileError(
                "package_file_manifest_invalid", f"invalid package file path: {name}"
            )
        key = name.casefold()
        if key in (existing.casefold() for existing in expected):
            raise TrackingProfileError(
                "package_file_manifest_duplicate", f"duplicate package file: {name}"
            )
        expected_sha256 = _normalized_sha256(
            entry.get("sha256"), f"SHA-256 for {name}"
        )
        size = entry.get("size")
        if size is not None and (type(size) is not int or size < 0):
            raise TrackingProfileError(
                "package_file_manifest_invalid", f"invalid package file size: {name}"
            )
        expected[name] = (expected_sha256, size)
    return expected


def _read_validated_analysis_profile(
    path: Path,
    manifest: TrackingParameterManifest,
) -> bytes:
    try:
        archive = zipfile.ZipFile(path, "r")
    except (OSError, zipfile.BadZipFile) as exc:
        raise TrackingProfileError(
            "zip_unreadable", f"analysis ZIP cannot be read: {exc}"
        ) from exc
    with archive:
        members = _validated_zip_infos(archive)
        package_info = members.get(PACKAGE_MANIFEST_NAME)
        if package_info is None:
            raise TrackingProfileError(
                "package_manifest_missing", "analysis ZIP is missing package.json"
            )
        expected = _analysis_package_entries(
            _read_small_zip_member(
                archive, package_info, PACKAGE_MANIFEST_NAME
            ),
            manifest,
        )
        actual_names = set(members) - {PACKAGE_MANIFEST_NAME}
        if set(expected) != actual_names:
            raise TrackingProfileError(
                "package_file_set_mismatch",
                "package.json file list does not match the ZIP members",
            )
        profile_data: bytes | None = None
        for name, (expected_sha256, expected_size) in expected.items():
            info = members[name]
            if expected_size is not None and info.file_size != expected_size:
                raise TrackingProfileError(
                    "package_file_size_mismatch",
                    f"package file size mismatches: {name}",
                )
            digest = hashlib.sha256()
            size = 0
            retained = bytearray() if name == PROFILE_MEMBER_NAME else None
            try:
                with archive.open(info, "r") as handle:
                    while True:
                        chunk = handle.read(1024 * 1024)
                        if not chunk:
                            break
                        size += len(chunk)
                        if size > info.file_size:
                            raise TrackingProfileError(
                                "zip_member_size_mismatch",
                                f"ZIP member size mismatches: {name}",
                            )
                        digest.update(chunk)
                        if retained is not None:
                            if len(retained) + len(chunk) > MAX_JSON_BYTES:
                                raise TrackingProfileError(
                                    "json_too_large",
                                    f"{PROFILE_MEMBER_NAME} exceeds "
                                    f"{MAX_JSON_BYTES} bytes",
                                )
                            retained.extend(chunk)
            except TrackingProfileError:
                raise
            except (OSError, RuntimeError, zipfile.BadZipFile, EOFError) as exc:
                raise TrackingProfileError(
                    "zip_member_unreadable",
                    f"ZIP member cannot be read: {name}",
                ) from exc
            if size != info.file_size:
                raise TrackingProfileError(
                    "zip_member_size_mismatch",
                    f"ZIP member size mismatches: {name}",
                )
            if digest.hexdigest().upper() != expected_sha256:
                raise TrackingProfileError(
                    "package_file_hash_mismatch",
                    f"package file SHA-256 mismatches: {name}",
                )
            if retained is not None:
                profile_data = bytes(retained)
        if profile_data is None:
            raise TrackingProfileError(
                "profile_member_missing",
                f"analysis ZIP is missing {PROFILE_MEMBER_NAME}",
            )
        return profile_data


def load_tracking_profile(
    path: Path,
    manifest: TrackingParameterManifest | None = None,
) -> ValidatedTrackingProfile:
    source_path = path.resolve()
    active_manifest = manifest or load_tracking_manifest()
    try:
        is_zip = zipfile.is_zipfile(source_path)
    except OSError as exc:
        raise TrackingProfileError(
            "profile_unreadable", f"tracking profile cannot be read: {exc}"
        ) from exc
    if is_zip:
        document = parse_json_bytes(
            _read_validated_analysis_profile(source_path, active_manifest),
            PROFILE_MEMBER_NAME,
        )
        source_name = source_path.stem
    else:
        if source_path.suffix.casefold() == ".zip":
            raise TrackingProfileError(
                "zip_unreadable", "analysis ZIP has an invalid ZIP structure"
            )
        try:
            data = source_path.read_bytes()
        except OSError as exc:
            raise TrackingProfileError(
                "profile_unreadable", f"tracking profile cannot be read: {exc}"
            ) from exc
        document = parse_json_bytes(data, source_path.name)
        source_name = source_path.stem
    return validate_tracking_profile_document(
        document, active_manifest, source_name=source_name
    )


def _stage_bytes(path: Path, data: bytes) -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary = path.with_name(
        f".{path.name}.{os.getpid()}.{uuid.uuid4().hex}.tmp"
    )
    try:
        with temporary.open("xb") as handle:
            handle.write(data)
            handle.flush()
            os.fsync(handle.fileno())
    except BaseException:
        try:
            temporary.unlink()
        except OSError:
            pass
        raise
    return temporary


def atomic_write_bytes(path: Path, data: bytes) -> None:
    temporary = _stage_bytes(path, data)
    try:
        os.replace(temporary, path)
    finally:
        try:
            temporary.unlink()
        except OSError:
            pass


def atomic_write_text(path: Path, text: str) -> None:
    atomic_write_bytes(path, text.encode("utf-8"))


def _runtime_response(
    request: RuntimeRequest,
    payload: dict[str, Any],
    *,
    timeout: float,
) -> dict[str, Any]:
    response, error = request(payload, timeout)
    if error:
        raise TrackingProfileError(
            "runtime_transport_error", f"tracking runtime request failed: {error}"
        )
    if not isinstance(response, dict):
        raise TrackingProfileError(
            "runtime_invalid_response", "tracking runtime returned no JSON object"
        )
    return response


def _validate_runtime_snapshot(response: Mapping[str, Any], expected_sha256: str) -> None:
    if response.get("ok") is not True:
        raise TrackingProfileError(
            "runtime_rejected", "tracking runtime rejected the snapshot request"
        )
    if response.get("manifest_sha256") != expected_sha256:
        raise TrackingProfileError(
            "runtime_manifest_mismatch",
            "tracking runtime manifest SHA-256 is incompatible",
        )
    revision = response.get("revision")
    if type(revision) is not int or revision < 1:
        raise TrackingProfileError(
            "runtime_invalid_response", "tracking runtime revision is invalid"
        )
    if not isinstance(response.get("parameters"), dict):
        raise TrackingProfileError(
            "runtime_invalid_response", "tracking runtime parameter snapshot is missing"
        )
    _normalized_sha256(response.get("profile_sha256"), "runtime profile_sha256")


def _rollback_runtime(
    request: RuntimeRequest,
    before: Mapping[str, Any],
) -> None:
    current = _runtime_response(
        request, {"command": "get_tracking_parameters"}, timeout=1.5
    )
    if current.get("profile_sha256") == before.get("profile_sha256"):
        return
    revision = current.get("revision")
    if type(revision) is not int:
        raise TrackingProfileError(
            "rollback_failed", "runtime rollback could not read the current revision"
        )
    response = _runtime_response(
        request,
        {
            "command": "apply_tracking_parameters",
            "base_revision": revision,
            "parameters": before["parameters"],
            "source": "panel-profile-rollback",
        },
        timeout=2.0,
    )
    if not response.get("ok") or response.get("profile_sha256") != before.get(
        "profile_sha256"
    ):
        raise TrackingProfileError(
            "rollback_failed", "runtime rollback rejected the previous parameter snapshot"
        )


def apply_tracking_profile_to_runtime(
    request: RuntimeRequest,
    profile: ValidatedTrackingProfile,
    *,
    source: str,
) -> RuntimeProfileApplyResult:
    if not source or len(source.encode("utf-8")) > 64:
        raise TrackingProfileError(
            "invalid_source", "tracking profile source must contain at most 64 bytes"
        )
    before = _runtime_response(
        request, {"command": "get_tracking_parameters"}, timeout=1.5
    )
    _validate_runtime_snapshot(before, profile.manifest_sha256)
    if before.get("locked"):
        raise TrackingProfileError(
            "runtime_locked", "Benchmark has locked tracking parameters"
        )
    if before.get("profile_sha256") == profile.profile_sha256:
        return RuntimeProfileApplyResult(before, before, False)
    response = _runtime_response(
        request,
        {
            "command": "apply_tracking_parameters",
            "base_revision": before["revision"],
            "parameters": profile.parameters,
            "source": source,
        },
        timeout=2.0,
    )
    if not response.get("ok"):
        errors = response.get("errors")
        raise TrackingProfileError(
            "runtime_rejected",
            f"tracking runtime rejected the profile: {errors or response.get('message')}",
        )
    if (
        response.get("manifest_sha256") != profile.manifest_sha256
        or response.get("profile_sha256") != profile.profile_sha256
    ):
        try:
            _rollback_runtime(request, before)
        except TrackingProfileError as rollback_error:
            raise TrackingProfileError(
                "runtime_result_mismatch",
                "runtime applied an unexpected profile and rollback failed: "
                f"{rollback_error}",
            ) from rollback_error
        raise TrackingProfileError(
            "runtime_result_mismatch", "runtime returned an unexpected profile hash"
        )
    return RuntimeProfileApplyResult(before, response, True)


def _file_snapshot(path: Path) -> bytes | None:
    try:
        return path.read_bytes()
    except FileNotFoundError:
        return None


def _restore_file(path: Path, snapshot: bytes | None) -> None:
    if snapshot is None:
        try:
            path.unlink()
        except FileNotFoundError:
            pass
    else:
        atomic_write_bytes(path, snapshot)


def persist_tracking_profile_settings_transaction(
    profile: ValidatedTrackingProfile,
    *,
    active_profile_path: Path,
    settings_path: Path,
    settings_document: Mapping[str, Any],
    profile_name: str,
) -> dict[str, Any]:
    clean_name = str(profile_name).strip()
    if not clean_name or len(clean_name) > 128 or any(
        ord(character) < 32 for character in clean_name
    ):
        raise TrackingProfileError(
            "invalid_profile_name", "tracking profile name is invalid"
        )
    next_settings = dict(settings_document)
    next_settings.update(
        {
            "tracking_profile_path": str(active_profile_path.resolve()),
            "tracking_profile_sha256": profile.profile_sha256,
            "tracking_profile_name": clean_name,
        }
    )
    try:
        profile_bytes = profile.encoded()
        settings_bytes = encode_json_document(next_settings)
        old_profile = _file_snapshot(active_profile_path)
        old_settings = _file_snapshot(settings_path)
        staged_profile = _stage_bytes(active_profile_path, profile_bytes)
        try:
            staged_settings = _stage_bytes(settings_path, settings_bytes)
        except BaseException:
            try:
                staged_profile.unlink()
            except OSError:
                pass
            raise
    except TrackingProfileError:
        raise
    except (OSError, ValueError) as exc:
        raise TrackingProfileError(
            "persistence_prepare_failed",
            f"tracking profile persistence could not be prepared: {exc}",
        ) from exc

    replaced_profile = False
    replaced_settings = False
    try:
        os.replace(staged_profile, active_profile_path)
        replaced_profile = True
        os.replace(staged_settings, settings_path)
        replaced_settings = True
    except BaseException as exc:
        rollback_error: BaseException | None = None
        try:
            if replaced_settings:
                _restore_file(settings_path, old_settings)
            if replaced_profile:
                _restore_file(active_profile_path, old_profile)
        except BaseException as current_rollback_error:
            rollback_error = current_rollback_error
        if rollback_error is not None:
            raise TrackingProfileError(
                "transaction_rollback_failed",
                "profile/settings transaction failed and rollback was incomplete: "
                f"write={exc}; rollback={rollback_error}",
            ) from exc
        if isinstance(exc, TrackingProfileError):
            raise
        raise TrackingProfileError(
            "persistence_failed",
            f"profile/settings transaction failed: {exc}",
        ) from exc
    finally:
        for temporary in (staged_profile, staged_settings):
            try:
                temporary.unlink()
            except OSError:
                pass
    return next_settings


def import_tracking_profile_transaction(
    request: RuntimeRequest,
    source_path: Path,
    *,
    manifest: TrackingParameterManifest,
    active_profile_path: Path,
    settings_path: Path,
    settings_document: Mapping[str, Any],
    profile_name: str | None = None,
) -> TrackingProfileImportResult:
    profile = load_tracking_profile(source_path, manifest)
    clean_name = str(profile_name or profile.source_name).strip()
    if not clean_name or len(clean_name) > 128 or any(
        ord(character) < 32 for character in clean_name
    ):
        raise TrackingProfileError(
            "invalid_profile_name", "tracking profile name is invalid"
        )

    next_settings = dict(settings_document)
    next_settings.update(
        {
            "tracking_profile_path": str(active_profile_path.resolve()),
            "tracking_profile_sha256": profile.profile_sha256,
            "tracking_profile_name": clean_name,
        }
    )
    profile_bytes = profile.encoded()
    settings_bytes = encode_json_document(next_settings)
    try:
        old_profile = _file_snapshot(active_profile_path)
        old_settings = _file_snapshot(settings_path)
        staged_profile = _stage_bytes(active_profile_path, profile_bytes)
        try:
            staged_settings = _stage_bytes(settings_path, settings_bytes)
        except BaseException:
            try:
                staged_profile.unlink()
            except OSError:
                pass
            raise
    except TrackingProfileError:
        raise
    except (OSError, ValueError) as exc:
        raise TrackingProfileError(
            "persistence_prepare_failed",
            f"tracking profile persistence could not be prepared: {exc}",
        ) from exc
    except BaseException:
        try:
            staged_profile.unlink()
        except (OSError, UnboundLocalError):
            pass
        raise

    apply_result: RuntimeProfileApplyResult | None = None
    replaced_profile = False
    replaced_settings = False
    try:
        apply_result = apply_tracking_profile_to_runtime(
            request, profile, source="panel-profile-import"
        )
        os.replace(staged_profile, active_profile_path)
        replaced_profile = True
        os.replace(staged_settings, settings_path)
        replaced_settings = True
    except BaseException as exc:
        persistence_error: BaseException | None = None
        try:
            if replaced_settings:
                _restore_file(settings_path, old_settings)
            if replaced_profile:
                _restore_file(active_profile_path, old_profile)
        except BaseException as restore_error:
            persistence_error = restore_error
        rollback_error: BaseException | None = None
        if apply_result is not None and apply_result.runtime_changed:
            try:
                _rollback_runtime(request, apply_result.before)
            except BaseException as current_rollback_error:
                rollback_error = current_rollback_error
        if persistence_error is not None or rollback_error is not None:
            raise TrackingProfileError(
                "transaction_rollback_failed",
                "tracking profile transaction failed and rollback was incomplete: "
                f"write={exc}; file_rollback={persistence_error}; "
                f"runtime_rollback={rollback_error}",
            ) from exc
        if isinstance(exc, TrackingProfileError):
            raise
        raise TrackingProfileError(
            "persistence_failed", f"tracking profile persistence failed: {exc}"
        ) from exc
    finally:
        for temporary in (staged_profile, staged_settings):
            try:
                temporary.unlink()
            except OSError:
                pass

    assert apply_result is not None
    return TrackingProfileImportResult(
        profile=profile,
        runtime_response=apply_result.response,
        settings=next_settings,
        runtime_changed=apply_result.runtime_changed,
    )


def _parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="AIMe v1.23 tracking profile tool")
    parser.add_argument("--write-default", type=Path)
    parser.add_argument("--validate", type=Path)
    parser.add_argument("--manifest", type=Path)
    return parser.parse_args()


def main() -> int:
    args = _parse_args()
    if bool(args.write_default) == bool(args.validate):
        raise SystemExit("specify exactly one of --write-default or --validate")
    manifest = load_tracking_manifest(args.manifest)
    if args.write_default:
        profile = build_default_tracking_profile(manifest)
        atomic_write_bytes(args.write_default, profile.encoded())
        print(profile.profile_sha256)
        return 0
    profile = load_tracking_profile(args.validate, manifest)
    print(profile.profile_sha256)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
