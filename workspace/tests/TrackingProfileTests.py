from __future__ import annotations

import copy
import json
import os
import runpy
import sys
import tempfile
import zipfile
from dataclasses import replace
from pathlib import Path

PROJECT_ROOT = Path(__file__).resolve().parents[2]
from typing import Any
from unittest.mock import patch


SOURCE_ROOT = Path(__file__).resolve().parents[1]
TOOLS_DIR = SOURCE_ROOT / "tools"
sys.path.insert(0, str(TOOLS_DIR))
sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.dont_write_bytecode = True

import TrackingProfile as profile
from AnalysisPackageFixtures import create_analysis_package_fixtures


EXPECTED_DEFAULT_PROFILE_SHA256 = (
    "776303AEDD06E3659D5C36BF9427742AE30B93AB483F3D3A8C64EC4BB0188D0E"
)
VERSION_ROOT = PROJECT_ROOT / "build" / "test-fixtures"
PARAMETER_PACKAGE_ROOT = VERSION_ROOT / "parameter-packages"
MAIN_PACKAGE_PATH = (
    PARAMETER_PACKAGE_ROOT / "AIMe-v1.23-report-main-22.analysis.zip"
)
MEASUREMENT_PACKAGE_PATH = (
    PARAMETER_PACKAGE_ROOT /
    "AIMe-v1.23-report-main-22-plus-measurement-3.analysis.zip"
)
V122_MANIFEST_PATH = Path(
    str(PROJECT_ROOT / "workspace/tests/fixtures/v1.22/TRACKING_PARAMETERS.json")
)
V122_ACTIVE_PROFILE_PATH = Path(
    str(PROJECT_ROOT / "workspace/tests/fixtures/v1.22/AIMeTrackingProfile.json")
)
EXPECTED_MAIN_CHANGES = frozenset({
    "confidence.high",
    "motion.observer_maneuver_innovation",
    "control.normal_bandwidth_base",
    "control.normal_bandwidth_center_coefficient",
    "fire.bandwidth_base",
    "fire.bandwidth_center_coefficient",
    "fire.damping_base",
    "fire.damping_center_coefficient",
    "observer.maneuver_spectral_density",
    "observer.maneuver_confidence_cap",
    "observer.direction_change_confidence_cap",
    "observer.direction_change_speed",
    "observer.maneuver_duration",
    "observer.confidence_recovery",
    "prediction.actuation_delay",
    "prediction.maximum_horizon",
    "control.normal_damping_base",
    "control.normal_damping_center_coefficient",
    "gmc.velocity_full_residual",
    "gmc.velocity_zero_residual",
    "control.cs2_jacobian_calibration_x",
    "control.cs2_jacobian_calibration_y",
})
EXPECTED_MEASUREMENT_CHANGES = frozenset({
    "observer.measurement_scale_max",
    "observer.measurement_std_x_base",
    "observer.measurement_std_y_base",
})


def require(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def expect_error(code: str, callback: Any, message: str) -> None:
    try:
        callback()
    except profile.TrackingProfileError as exc:
        require(exc.code == code, f"{message}: expected {code}, got {exc.code}")
        return
    raise AssertionError(message)


def changed_profile_document(
    manifest: profile.TrackingParameterManifest,
) -> dict[str, Any]:
    document = profile.build_default_tracking_profile(
        manifest, created_at="2026-08-07T12:00:00Z"
    ).document()
    document["parameters"]["association.low_max_cost"] = 0.56
    document["profile_sha256"] = profile.tracking_profile_sha256(
        document["parameters"], manifest
    )
    return document


def write_json(path: Path, document: Any) -> None:
    path.write_bytes(profile.encode_json_document(document))


def write_analysis_zip(
    path: Path,
    profile_document: dict[str, Any],
    manifest: profile.TrackingParameterManifest,
    *,
    mutate_package: Any = None,
    extra_members: dict[str, bytes] | None = None,
) -> None:
    members = {
        profile.PROFILE_MEMBER_NAME: profile.encode_json_document(profile_document),
        **(extra_members or {}),
    }
    package = {
        "schema": profile.ANALYSIS_PACKAGE_SCHEMA,
        "version": profile.VERSION_ID,
        "manifest_sha256": manifest.sha256,
        "files": [
            {
                "path": name,
                "sha256": profile.sha256_bytes(data),
                "size": len(data),
            }
            for name, data in members.items()
        ],
    }
    if mutate_package is not None:
        mutate_package(package)
    with zipfile.ZipFile(path, "w", compression=zipfile.ZIP_DEFLATED) as archive:
        archive.writestr(
            profile.PACKAGE_MANIFEST_NAME,
            profile.encode_json_document(package),
        )
        for name, data in members.items():
            archive.writestr(name, data)


class FakeRuntime:
    def __init__(self, manifest: profile.TrackingParameterManifest) -> None:
        default = profile.build_default_tracking_profile(
            manifest, created_at="2026-08-07T12:00:00Z"
        )
        self.manifest = manifest
        self.parameters = dict(default.parameters)
        self.profile_sha256 = default.profile_sha256
        self.definitions = {
            str(definition["name"]): definition
            for definition in manifest.definitions
        }
        self.revision = 1
        self.locked = False
        self.reject_apply = False
        self.commands: list[dict[str, Any]] = []

    def snapshot(self) -> dict[str, Any]:
        return {
            "ok": True,
            "revision": self.revision,
            "manifest_sha256": self.manifest.sha256,
            "profile_sha256": self.profile_sha256,
            "changed_parameters": [],
            "reset_scope": [],
            "errors": [],
            "locked": self.locked,
            "lock": {"session_id": "test"} if self.locked else None,
            "parameters": dict(self.parameters),
        }

    def request(
        self,
        payload: dict[str, Any],
        timeout: float,
    ) -> tuple[dict[str, Any] | None, str | None]:
        require(timeout > 0.0, "runtime request timeout must be positive")
        self.commands.append(copy.deepcopy(payload))
        command = payload.get("command")
        if command == "get_tracking_parameters":
            return self.snapshot(), None
        if command != "apply_tracking_parameters":
            return None, f"unexpected command: {command}"
        if self.locked:
            response = self.snapshot()
            response.update(
                ok=False,
                errors=[{"code": "locked"}],
                message="tracking parameters are locked",
            )
            response.pop("parameters", None)
            return response, None
        if self.reject_apply:
            response = self.snapshot()
            response.update(
                ok=False,
                errors=[{"code": "synthetic_rejection"}],
                message="synthetic rejection",
            )
            response.pop("parameters", None)
            return response, None
        if payload.get("base_revision") != self.revision:
            response = self.snapshot()
            response.update(ok=False, errors=[{"code": "revision_conflict"}])
            response.pop("parameters", None)
            return response, None
        parameters = payload.get("parameters")
        changed_parameters = [
            name for name in self.manifest.names
            if self.parameters[name] != parameters[name]
        ]
        reset_scope = sorted({
            str(self.definitions[name]["reset_scope"])
            for name in changed_parameters
            if self.definitions[name]["reset_scope"] != "none"
        })
        calculated = profile.tracking_profile_sha256(parameters, self.manifest)
        self.parameters = copy.deepcopy(parameters)
        self.profile_sha256 = calculated
        self.revision += 1
        response = self.snapshot()
        response.pop("parameters", None)
        response["changed_parameters"] = changed_parameters
        response["reset_scope"] = reset_scope
        return response, None


def main() -> int:
    global MAIN_PACKAGE_PATH, MEASUREMENT_PACKAGE_PATH
    manifest = profile.load_tracking_manifest(
        SOURCE_ROOT / "TRACKING_PARAMETERS.json"
    )
    require(profile.load_tracking_manifest(manifest.path, expected_sha256=manifest.sha256.lower()).sha256 == manifest.sha256,
            "explicit trusted manifest hash must remain strict and normalized")
    expect_error("invalid_hash", lambda: profile.load_tracking_manifest(manifest.path, expected_sha256=""),
                 "missing trusted hash must be rejected")
    expect_error("manifest_file_hash_mismatch",
                 lambda: profile.load_tracking_manifest(manifest.path, expected_sha256="A" * 64),
                 "an unrelated trusted hash must not accept the local manifest")
    alternate = replace(manifest, sha256="A" * 64)
    alternate_profile = profile.build_default_tracking_profile(alternate, created_at="2026-10-10T00:00:00Z")
    alternate_runtime = FakeRuntime(alternate)
    require(not profile.apply_tracking_profile_to_runtime(alternate_runtime.request, alternate_profile, source="test").runtime_changed,
            "runtime snapshot must bind to the validated profile manifest")
    mismatch_runtime = FakeRuntime(manifest)
    expect_error("runtime_manifest_mismatch",
                 lambda: profile.apply_tracking_profile_to_runtime(mismatch_runtime.request, alternate_profile, source="test"),
                 "a mismatched runtime manifest must reject before apply")
    require([command["command"] for command in mismatch_runtime.commands] == ["get_tracking_parameters"],
            "manifest rejection must not dispatch an apply request")
    require(len(manifest.definitions) == 133, "manifest must contain 133 parameters")
    import AIMePaths
    with patch.object(AIMePaths, "RUNTIME_CONTEXT", {
        "build_snapshot": {"contracts": {"parameters": "a" * 64}}
    }, create=True):
        declared = runpy.run_path(str(TOOLS_DIR / "V123RuntimeContract.py"))
    require(declared["TRACKING_PARAMETERS_SHA256"] == "A" * 64,
            "worker manifest pin must come from validated RuntimeContext, not source defaults")
    expect_error("manifest_file_hash_mismatch",
                 lambda: profile.load_tracking_manifest(manifest.path,
                     expected_sha256=declared["TRACKING_PARAMETERS_SHA256"]),
                 "worker context identity mismatch must fail closed")
    golden = json.loads((SOURCE_ROOT / "tests/fixtures/v2.1/profile_vectors.json").read_text(encoding="utf-8"))
    require(manifest.sha256 == golden["manifest_sha256"],
            "current manifest must match the independently pinned golden")
    current_default = profile.build_default_tracking_profile(manifest, created_at="2026-10-01T00:00:00Z")
    frozen_path = PROJECT_ROOT / "docs/baseline/fixtures/TRACKING_PARAMETERS.json"
    frozen_manifest = profile.load_tracking_manifest(frozen_path,
        expected_sha256="5F9DFC1FDAE53F8DA073ED9B4B7656CA457BE9BCDA08DD12BDE97BEC802794CC")
    frozen_profile = profile.load_tracking_profile(PROJECT_ROOT / "docs/baseline/fixtures/default_profile.json", frozen_manifest)
    require(frozen_profile.profile_sha256 == "916FBB4BFEE8D67D4E8200EC69919D447938B25C344977B61C602A132DB7F65A",
            "frozen default identity must be preserved")
    canonical = "".join(f"{definition['name']}={profile._canonical_value(definition, current_default.parameters[definition['name']])}\n"
                        for definition in manifest.definitions)
    require(canonical == (PROJECT_ROOT / "docs/baseline/fixtures/default_profile.canonical.txt").read_text(encoding="utf-8")
            + golden["canonical_suffix"], "new canonical must only append the four axis defaults")
    frozen_vectors = json.loads((PROJECT_ROOT / "docs/baseline/fixtures/profile_vectors.json").read_text(encoding="utf-8"))
    for vector in frozen_vectors["positive"]:
        require(profile.validate_tracking_profile_document(vector["input"], frozen_manifest).profile_sha256
                == vector["expected_profile_sha256"], "frozen positive golden changed")
    for vector in frozen_vectors["negative"]:
        expect_error(vector["expected_error_code"],
                     lambda vector=vector: profile.validate_tracking_profile_document(vector["input"], frozen_manifest),
                     "frozen rejection golden changed")
    for kind in ("positive", "negative"):
        for vector in golden[kind]:
            document = copy.deepcopy(current_default.document())
            document["parameters"].update(vector.get("changes", {}))
            for name in vector.get("remove", []):
                del document["parameters"][name]
            if kind == "positive":
                document["profile_sha256"] = vector["expected_profile_sha256"]
                require(profile.validate_tracking_profile_document(document, manifest).profile_sha256
                        == vector["expected_profile_sha256"], "current positive golden changed")
            else:
                expect_error(vector["expected_error_code"],
                             lambda document=document: profile.validate_tracking_profile_document(document, manifest),
                             "current rejection golden changed")
    for name in ("control.x_tracking_ratio", "control.y_tracking_ratio"):
        for value in (float("nan"), float("inf"), -float("inf")):
            document = copy.deepcopy(current_default.document())
            document["parameters"][name] = value
            expect_error("non_finite_value",
                         lambda document=document: profile.validate_tracking_profile_document(document, manifest),
                         "axis ratios must reject non-finite values")

    bundled_path = SOURCE_ROOT / "AIMeTrackingProfile.json"
    bundled = profile.load_tracking_profile(bundled_path, manifest)
    require(
        bundled.profile_sha256 == EXPECTED_DEFAULT_PROFILE_SHA256,
        "bundled default profile hash must match the C++ generated contract",
    )
    require(
        bundled.parameters["gmc.max_rotation"] == 2.0
        and type(bundled.parameters["gmc.max_rotation"]) is float,
        "floating parameters must remain JSON floats even for integral defaults",
    )
    for name, expected in {
        "observer.measurement_box_height_reference": 64.0,
        "observer.measurement_box_height_floor": 16.0,
        "observer.measurement_scale_min": 1.0,
        "observer.measurement_scale_max": 2.0,
        "observer.measurement_std_x_base": 1.5,
        "observer.measurement_std_y_base": 1.0,
        "control.bandwidth_min": 20.0,
        "control.bandwidth_max": 70.0,
    }.items():
        require(
            bundled.parameters[name] == expected
            and type(bundled.parameters[name]) is float,
            f"A14 profile value must retain an exact JSON float token: {name}",
        )
    require(
        profile.build_default_tracking_profile(
            manifest, created_at="2026-08-07T12:00:00Z"
        ).profile_sha256
        == EXPECTED_DEFAULT_PROFILE_SHA256,
        "default profile generation must be deterministic",
    )

    with tempfile.TemporaryDirectory(prefix="aimer-a6-profile-") as raw_temp:
        temp_root = Path(raw_temp)
        MAIN_PACKAGE_PATH, MEASUREMENT_PACKAGE_PATH = (
            create_analysis_package_fixtures(
                temp_root / "analysis-packages", manifest
            )
        )
        v122_manifest = profile.load_v122_tracking_manifest(V122_MANIFEST_PATH)
        v122_profile = profile.load_v122_tracking_profile(
            V122_ACTIVE_PROFILE_PATH, v122_manifest
        )
        migrated = profile.migrate_v122_tracking_profile(
            V122_ACTIVE_PROFILE_PATH,
            V122_MANIFEST_PATH,
            manifest,
            created_at="2026-08-09T00:00:00+08:00",
        )
        require(
            len(v122_profile.parameters) == 128
            and len(migrated.parameters) == 133
            and all(
                migrated.parameters[name] == value
                for name, value in v122_profile.parameters.items()
            )
            and migrated.parameters[
                "selection.body_first_head_fallback_enabled"
            ] is False
            and migrated.parameters["control.body_anchor_offset_ratio"] == 0.22,
            "V1.22 active profile must migrate losslessly with approved defaults",
        )
        require(
            migrated.profile_sha256
            == "58F2576E30E4B4947A7EB47950E54F31770E3675D97FCFF6706D93DA05A3122D",
            "migrated active profile SHA-256 is stale",
        )
        default_parameters = profile.build_default_tracking_profile(
            manifest, created_at="2026-08-09T00:00:00+08:00"
        ).parameters
        require(
            {
                name for name in manifest.names
                if migrated.parameters[name] != default_parameters[name]
            } == EXPECTED_MAIN_CHANGES,
            "V1.22 active profile migration must preserve exactly its 22 edits",
        )

        old_document = json.loads(
            V122_ACTIVE_PROFILE_PATH.read_text(encoding="utf-8")
        )
        invalid_migrations: tuple[
            tuple[str, str, Any], ...
        ] = (
            (
                "missing_parameter",
                "missing",
                lambda document: document["parameters"].pop("confidence.high"),
            ),
            (
                "out_of_range",
                "out-of-range",
                lambda document: document["parameters"].__setitem__(
                    "confidence.high", 2.0
                ),
            ),
            (
                "type_mismatch",
                "wrong-type",
                lambda document: document["parameters"].__setitem__(
                    "confidence.high", 1
                ),
            ),
            (
                "profile_hash_mismatch",
                "wrong-profile-sha",
                lambda document: document.__setitem__(
                    "profile_sha256", "F" * 64
                ),
            ),
            (
                "manifest_hash_mismatch",
                "wrong-manifest-sha",
                lambda document: document.__setitem__(
                    "manifest_sha256", "F" * 64
                ),
            ),
        )
        for expected_code, stem, mutate in invalid_migrations:
            invalid_document = copy.deepcopy(old_document)
            mutate(invalid_document)
            invalid_path = temp_root / f"v122-{stem}.json"
            write_json(invalid_path, invalid_document)
            expect_error(
                expected_code,
                lambda path=invalid_path: profile.migrate_v122_tracking_profile(
                    path, V122_MANIFEST_PATH, manifest
                ),
                f"V1.22 migration must reject {stem}",
            )
        expect_error(
            "profile_unreadable",
            lambda: profile.migrate_v122_tracking_profile(
                temp_root / "missing-v122-profile.json",
                V122_MANIFEST_PATH,
                manifest,
            ),
            "V1.22 migration must reject a missing profile",
        )
        valid_document = changed_profile_document(manifest)
        valid_json = temp_root / "valid.json"
        write_json(valid_json, valid_document)
        loaded_json = profile.load_tracking_profile(valid_json, manifest)
        require(
            loaded_json.profile_sha256 == valid_document["profile_sha256"],
            "normal JSON profile must validate",
        )

        malformed = temp_root / "malformed.json"
        malformed.write_text("{broken", encoding="utf-8")
        expect_error(
            "invalid_json",
            lambda: profile.load_tracking_profile(malformed, manifest),
            "malformed JSON must be rejected",
        )

        duplicate = temp_root / "duplicate.json"
        duplicate.write_text(
            '{"schema":"a","schema":"b"}', encoding="utf-8"
        )
        expect_error(
            "duplicate_field",
            lambda: profile.load_tracking_profile(duplicate, manifest),
            "duplicate JSON fields must be rejected",
        )

        old_version = copy.deepcopy(valid_document)
        old_version["version"] = "v1.21"
        old_version_path = temp_root / "old-version.json"
        write_json(old_version_path, old_version)
        expect_error(
            "version_mismatch",
            lambda: profile.load_tracking_profile(old_version_path, manifest),
            "old-version profile must be rejected",
        )

        wrong_manifest = copy.deepcopy(valid_document)
        wrong_manifest["manifest_sha256"] = "0" * 64
        wrong_manifest_path = temp_root / "wrong-manifest.json"
        write_json(wrong_manifest_path, wrong_manifest)
        expect_error(
            "manifest_hash_mismatch",
            lambda: profile.load_tracking_profile(wrong_manifest_path, manifest),
            "manifest hash mismatch must be rejected",
        )

        wrong_hash = copy.deepcopy(valid_document)
        wrong_hash["parameters"]["association.low_max_cost"] = 0.57
        wrong_hash_path = temp_root / "wrong-hash.json"
        write_json(wrong_hash_path, wrong_hash)
        expect_error(
            "profile_hash_mismatch",
            lambda: profile.load_tracking_profile(wrong_hash_path, manifest),
            "profile hash mismatch must be rejected",
        )

        out_of_range = copy.deepcopy(valid_document)
        out_of_range["parameters"]["association.low_max_cost"] = 21.0
        out_of_range["profile_sha256"] = profile.tracking_profile_sha256(
            out_of_range["parameters"], manifest
        )
        out_of_range_path = temp_root / "out-of-range.json"
        write_json(out_of_range_path, out_of_range)
        expect_error(
            "out_of_range",
            lambda: profile.load_tracking_profile(out_of_range_path, manifest),
            "out-of-range profile must be rejected",
        )

        wrong_type = copy.deepcopy(valid_document)
        wrong_type["parameters"]["confidence.decode"] = 1
        wrong_type_path = temp_root / "wrong-type.json"
        write_json(wrong_type_path, wrong_type)
        expect_error(
            "type_mismatch",
            lambda: profile.load_tracking_profile(wrong_type_path, manifest),
            "integer token for a floating parameter must be rejected",
        )

        constraint_error = copy.deepcopy(valid_document)
        constraint_error["parameters"]["confidence.decode"] = 0.7
        constraint_error["profile_sha256"] = profile.tracking_profile_sha256(
            constraint_error["parameters"], manifest
        )
        constraint_path = temp_root / "constraint.json"
        write_json(constraint_path, constraint_error)
        expect_error(
            "constraint_violation",
            lambda: profile.load_tracking_profile(constraint_path, manifest),
            "cross-field constraint failure must be rejected",
        )

        unknown_parameter = copy.deepcopy(valid_document)
        unknown_parameter["parameters"]["unknown.parameter"] = 1.0
        unknown_path = temp_root / "unknown.json"
        write_json(unknown_path, unknown_parameter)
        expect_error(
            "unknown_parameter",
            lambda: profile.load_tracking_profile(unknown_path, manifest),
            "unknown parameter must be rejected",
        )

        valid_zip = temp_root / "valid-analysis.zip"
        write_analysis_zip(valid_zip, valid_document, manifest)
        loaded_zip = profile.load_tracking_profile(valid_zip, manifest)
        require(
            loaded_zip.profile_sha256 == valid_document["profile_sha256"],
            "normal analysis ZIP must import its parameter profile",
        )
        legacy_zip = temp_root / "legacy-120-analysis.zip"
        write_analysis_zip(
            legacy_zip,
            valid_document,
            manifest,
            mutate_package=lambda package: package.update(
                manifest_sha256=(
                    "0277C91F3E12EEA0F35F40CC162DA5A4CE1C5FFF667D994A22753BB0EF711AE0"
                )
            ),
        )
        expect_error(
            "package_manifest_hash_mismatch",
            lambda: profile.load_tracking_profile(legacy_zip, manifest),
            "legacy 120-parameter analysis ZIP must be rejected without migration",
        )
        streaming_zip = temp_root / "streaming-analysis.zip"
        write_analysis_zip(
            streaming_zip,
            valid_document,
            manifest,
            extra_members={"metrics.csv": os.urandom(2 * 1024 * 1024)},
        )
        original_zip_read = zipfile.ZipFile.read

        def package_only_read(
            archive: zipfile.ZipFile, member: Any, *args: Any, **kwargs: Any,
        ) -> bytes:
            name = member.filename if isinstance(member, zipfile.ZipInfo) else member
            require(
                name == profile.PACKAGE_MANIFEST_NAME,
                f"bulk analysis member must be streamed, not read wholly: {name}",
            )
            return original_zip_read(archive, member, *args, **kwargs)

        with patch.object(zipfile.ZipFile, "read", package_only_read):
            streamed_profile = profile.load_tracking_profile(
                streaming_zip, manifest)
        require(
            streamed_profile.profile_sha256 == valid_document["profile_sha256"],
            "analysis import must stream hash bulk members and retain only JSON",
        )
        require(
            profile.MAX_ARCHIVE_MEMBER_BYTES >= 2 * 1024 * 1024 * 1024
            and profile.MAX_ARCHIVE_TOTAL_BYTES >= 4 * 1024 * 1024 * 1024,
            "analysis import bounds must accommodate a full 30-minute trace package",
        )

        unsafe_zip = temp_root / "unsafe.zip"
        write_analysis_zip(
            unsafe_zip,
            valid_document,
            manifest,
            extra_members={"../escape.txt": b"escape"},
        )
        expect_error(
            "unsafe_archive_path",
            lambda: profile.load_tracking_profile(unsafe_zip, manifest),
            "ZIP path traversal must be rejected before extraction",
        )

        bad_package_hash = temp_root / "bad-package-hash.zip"

        def corrupt_first_hash(package: dict[str, Any]) -> None:
            package["files"][0]["sha256"] = "F" * 64

        write_analysis_zip(
            bad_package_hash,
            valid_document,
            manifest,
            mutate_package=corrupt_first_hash,
        )
        expect_error(
            "package_file_hash_mismatch",
            lambda: profile.load_tracking_profile(bad_package_hash, manifest),
            "analysis package member hash mismatch must be rejected",
        )

        require(
            MAIN_PACKAGE_PATH.is_file() and MEASUREMENT_PACKAGE_PATH.is_file(),
            "A15 analysis packages must exist for A16 transaction validation",
        )
        default_package_profile = profile.build_default_tracking_profile(
            manifest, created_at="2026-08-08T12:00:00+08:00"
        )
        main_package_profile = profile.load_tracking_profile(
            MAIN_PACKAGE_PATH, manifest
        )
        measurement_package_profile = profile.load_tracking_profile(
            MEASUREMENT_PACKAGE_PATH, manifest
        )
        main_changes = {
            name for name in manifest.names
            if default_package_profile.parameters[name]
            != main_package_profile.parameters[name]
        }
        measurement_changes = {
            name for name in manifest.names
            if main_package_profile.parameters[name]
            != measurement_package_profile.parameters[name]
        }
        require(
            main_changes == EXPECTED_MAIN_CHANGES,
            "the main A15 package must declare exactly its approved 22 changes",
        )
        require(
            measurement_changes == EXPECTED_MEASUREMENT_CHANGES,
            "the measurement candidate must differ from the main package by exactly three parameters",
        )

        package_runtime = FakeRuntime(manifest)
        package_active = temp_root / "package-data" / "AIMeTrackingProfile.json"
        package_settings = temp_root / "package-data" / "settings.json"
        package_settings_document = {
            "target": "ct_head",
            "benchmark_draft": {"scenario": "A16 保留场景"},
        }
        main_import = profile.import_tracking_profile_transaction(
            package_runtime.request,
            MAIN_PACKAGE_PATH,
            manifest=manifest,
            active_profile_path=package_active,
            settings_path=package_settings,
            settings_document=package_settings_document,
        )
        main_persisted = profile.load_tracking_profile(package_active, manifest)
        main_settings = json.loads(package_settings.read_text(encoding="utf-8"))
        expected_main_reset_scope = sorted({
            str(definition["reset_scope"])
            for definition in manifest.definitions
            if definition["name"] in EXPECTED_MAIN_CHANGES
            and definition["reset_scope"] != "none"
        })
        require(
            main_import.runtime_changed
            and package_runtime.revision == 2
            and set(main_import.runtime_response["changed_parameters"])
            == EXPECTED_MAIN_CHANGES
            and main_import.runtime_response["reset_scope"]
            == expected_main_reset_scope,
            "default-to-main import must advance one revision and report only the approved 22 changes",
        )
        require(
            package_runtime.parameters == main_package_profile.parameters
            and package_runtime.profile_sha256
            == main_package_profile.profile_sha256
            == main_persisted.profile_sha256
            == main_settings["tracking_profile_sha256"]
            == main_import.settings["tracking_profile_sha256"],
            "main import runtime, active profile and settings SHA-256 must agree",
        )
        require(
            main_settings["benchmark_draft"]["scenario"] == "A16 保留场景",
            "main import must preserve unrelated settings",
        )

        measurement_import = profile.import_tracking_profile_transaction(
            package_runtime.request,
            MEASUREMENT_PACKAGE_PATH,
            manifest=manifest,
            active_profile_path=package_active,
            settings_path=package_settings,
            settings_document=main_import.settings,
        )
        measurement_persisted = profile.load_tracking_profile(
            package_active, manifest
        )
        measurement_settings = json.loads(
            package_settings.read_text(encoding="utf-8")
        )
        require(
            measurement_import.runtime_changed
            and package_runtime.revision == 3
            and set(measurement_import.runtime_response["changed_parameters"])
            == EXPECTED_MEASUREMENT_CHANGES
            and measurement_import.runtime_response["reset_scope"]
            == ["observer"],
            "main-to-measurement import must advance one revision and reset only the observer scope",
        )
        require(
            package_runtime.parameters == measurement_package_profile.parameters
            and package_runtime.profile_sha256
            == measurement_package_profile.profile_sha256
            == measurement_persisted.profile_sha256
            == measurement_settings["tracking_profile_sha256"]
            == measurement_import.settings["tracking_profile_sha256"],
            "measurement import runtime, active profile and settings SHA-256 must agree",
        )

        def transaction_state(
            runtime: FakeRuntime, active_path: Path, settings_file: Path,
        ) -> tuple[int, str, dict[str, Any], bytes, bytes]:
            return (
                runtime.revision,
                runtime.profile_sha256,
                copy.deepcopy(runtime.parameters),
                active_path.read_bytes(),
                settings_file.read_bytes(),
            )

        def initialized_failure_state(
            label: str,
        ) -> tuple[FakeRuntime, Path, Path, tuple[int, str, dict[str, Any], bytes, bytes]]:
            runtime = FakeRuntime(manifest)
            active_path = temp_root / f"{label}-profile.json"
            settings_file = temp_root / f"{label}-settings.json"
            active_path.write_bytes(b"old-profile")
            settings_file.write_bytes(b"old-settings")
            return (
                runtime,
                active_path,
                settings_file,
                transaction_state(runtime, active_path, settings_file),
            )

        package_locked_runtime, package_locked_profile, package_locked_settings, locked_before = (
            initialized_failure_state("package-locked")
        )
        package_locked_runtime.locked = True
        locked_before = transaction_state(
            package_locked_runtime, package_locked_profile, package_locked_settings
        )
        expect_error(
            "runtime_locked",
            lambda: profile.import_tracking_profile_transaction(
                package_locked_runtime.request,
                MAIN_PACKAGE_PATH,
                manifest=manifest,
                active_profile_path=package_locked_profile,
                settings_path=package_locked_settings,
                settings_document=package_settings_document,
            ),
            "Benchmark lock must reject the real main package",
        )
        require(
            transaction_state(
                package_locked_runtime,
                package_locked_profile,
                package_locked_settings,
            ) == locked_before,
            "Benchmark lock failure must preserve revision, runtime parameters and files",
        )

        conflict_runtime, conflict_profile, conflict_settings, conflict_before = (
            initialized_failure_state("package-conflict")
        )

        def revision_conflict_request(
            payload: dict[str, Any], timeout: float,
        ) -> tuple[dict[str, Any] | None, str | None]:
            if payload.get("command") == "apply_tracking_parameters":
                response = conflict_runtime.snapshot()
                response.update(
                    ok=False,
                    errors=[{"code": "revision_conflict"}],
                    message="synthetic revision conflict",
                )
                response.pop("parameters", None)
                return response, None
            return conflict_runtime.request(payload, timeout)

        expect_error(
            "runtime_rejected",
            lambda: profile.import_tracking_profile_transaction(
                revision_conflict_request,
                MAIN_PACKAGE_PATH,
                manifest=manifest,
                active_profile_path=conflict_profile,
                settings_path=conflict_settings,
                settings_document=package_settings_document,
            ),
            "revision conflict must reject the real main package",
        )
        require(
            transaction_state(
                conflict_runtime, conflict_profile, conflict_settings
            ) == conflict_before,
            "revision conflict must preserve revision, runtime parameters and files",
        )

        package_rejected_runtime, package_rejected_profile, package_rejected_settings, rejected_before = (
            initialized_failure_state("package-rejected")
        )
        package_rejected_runtime.reject_apply = True
        expect_error(
            "runtime_rejected",
            lambda: profile.import_tracking_profile_transaction(
                package_rejected_runtime.request,
                MAIN_PACKAGE_PATH,
                manifest=manifest,
                active_profile_path=package_rejected_profile,
                settings_path=package_rejected_settings,
                settings_document=package_settings_document,
            ),
            "runtime rejection must reject the real main package",
        )
        require(
            transaction_state(
                package_rejected_runtime,
                package_rejected_profile,
                package_rejected_settings,
            ) == rejected_before,
            "runtime rejection must preserve revision, runtime parameters and files",
        )

        stage_runtime, stage_profile, stage_settings, stage_before = (
            initialized_failure_state("package-stage-failure")
        )
        original_stage = profile._stage_bytes

        def fail_settings_stage(path: Path, data: bytes) -> Path:
            if Path(path) == stage_settings:
                raise OSError("synthetic settings staging failure")
            return original_stage(path, data)

        with patch.object(profile, "_stage_bytes", side_effect=fail_settings_stage):
            expect_error(
                "persistence_prepare_failed",
                lambda: profile.import_tracking_profile_transaction(
                    stage_runtime.request,
                    MAIN_PACKAGE_PATH,
                    manifest=manifest,
                    active_profile_path=stage_profile,
                    settings_path=stage_settings,
                    settings_document=package_settings_document,
                ),
                "staging failure must abort the real main package before runtime apply",
            )
        require(
            transaction_state(stage_runtime, stage_profile, stage_settings)
            == stage_before
            and not stage_runtime.commands,
            "staging failure must preserve files and leave the runtime untouched",
        )

        active_profile = temp_root / "data" / "AIMeTrackingProfile.json"
        settings_path = temp_root / "data" / "settings.json"
        settings_document = {
            "target": "ct_head",
            "benchmark_draft": {"scenario": "保留的场景"},
        }
        runtime = FakeRuntime(manifest)
        imported = profile.import_tracking_profile_transaction(
            runtime.request,
            valid_json,
            manifest=manifest,
            active_profile_path=active_profile,
            settings_path=settings_path,
            settings_document=settings_document,
            profile_name="测试参数",
        )
        require(imported.runtime_changed, "normal import must update the runtime")
        require(
            runtime.profile_sha256 == valid_document["profile_sha256"],
            "normal import must atomically apply the profile",
        )
        persisted_profile = profile.load_tracking_profile(active_profile, manifest)
        persisted_settings = json.loads(settings_path.read_text(encoding="utf-8"))
        require(
            persisted_profile.profile_sha256 == runtime.profile_sha256,
            "persisted profile must match the runtime",
        )
        require(
            persisted_settings["tracking_profile_sha256"] == runtime.profile_sha256
            and persisted_settings["tracking_profile_name"] == "测试参数"
            and persisted_settings["benchmark_draft"]["scenario"] == "保留的场景",
            "successful import must preserve settings and store profile metadata",
        )
        restored = profile.apply_tracking_profile_to_runtime(
            runtime.request,
            persisted_profile,
            source="panel-restart",
        )
        require(
            not restored.runtime_changed,
            "panel restart must accept an already-restored profile without revision churn",
        )

        locked_runtime = FakeRuntime(manifest)
        locked_runtime.locked = True
        locked_profile = temp_root / "locked-profile.json"
        locked_settings = temp_root / "locked-settings.json"
        locked_profile.write_bytes(b"old-profile")
        locked_settings.write_bytes(b"old-settings")
        expect_error(
            "runtime_locked",
            lambda: profile.import_tracking_profile_transaction(
                locked_runtime.request,
                valid_json,
                manifest=manifest,
                active_profile_path=locked_profile,
                settings_path=locked_settings,
                settings_document=settings_document,
            ),
            "Benchmark lock must reject import",
        )
        require(
            locked_profile.read_bytes() == b"old-profile"
            and locked_settings.read_bytes() == b"old-settings",
            "lock rejection must preserve both files",
        )

        rejected_runtime = FakeRuntime(manifest)
        rejected_runtime.reject_apply = True
        rejected_profile = temp_root / "rejected-profile.json"
        rejected_settings = temp_root / "rejected-settings.json"
        rejected_profile.write_bytes(b"old-profile")
        rejected_settings.write_bytes(b"old-settings")
        expect_error(
            "runtime_rejected",
            lambda: profile.import_tracking_profile_transaction(
                rejected_runtime.request,
                valid_json,
                manifest=manifest,
                active_profile_path=rejected_profile,
                settings_path=rejected_settings,
                settings_document=settings_document,
            ),
            "runtime rejection must abort import",
        )
        require(
            rejected_runtime.revision == 1
            and rejected_profile.read_bytes() == b"old-profile"
            and rejected_settings.read_bytes() == b"old-settings",
            "runtime rejection must preserve runtime and files",
        )

        rollback_runtime = FakeRuntime(manifest)
        rollback_profile = temp_root / "rollback-profile.json"
        rollback_settings = temp_root / "rollback-settings.json"
        rollback_profile.write_bytes(b"old-profile")
        rollback_settings.write_bytes(b"old-settings")
        original_replace = os.replace
        failed_settings_replace = False

        def fail_settings_once(source: Any, destination: Any) -> None:
            nonlocal failed_settings_replace
            if (
                Path(destination) == rollback_settings
                and not failed_settings_replace
            ):
                failed_settings_replace = True
                raise OSError("synthetic settings replace failure")
            original_replace(source, destination)

        with patch.object(profile.os, "replace", side_effect=fail_settings_once):
            expect_error(
                "persistence_failed",
                lambda: profile.import_tracking_profile_transaction(
                    rollback_runtime.request,
                    valid_json,
                    manifest=manifest,
                    active_profile_path=rollback_profile,
                    settings_path=rollback_settings,
                    settings_document=settings_document,
                ),
                "persistence failure must be reported",
            )
        require(
            rollback_runtime.revision == 3
            and rollback_runtime.profile_sha256 == EXPECTED_DEFAULT_PROFILE_SHA256,
            "persistence failure must roll runtime back to the previous profile",
        )
        require(
            rollback_profile.read_bytes() == b"old-profile"
            and rollback_settings.read_bytes() == b"old-settings",
            "persistence failure must roll both files back",
        )
        require(
            not list(temp_root.rglob("*.tmp")),
            "profile transactions must not leave temporary files",
        )

    print("Tracking profile tests passed.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
