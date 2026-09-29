"""Build isolated V1.23 analysis-package fixtures for regression tests."""

from __future__ import annotations

import copy
import zipfile
from pathlib import Path

import TrackingProfile as profile


MAIN_OVERRIDES: dict[str, float] = {
    "confidence.high": 0.55,
    "motion.observer_maneuver_innovation": 2.5,
    "control.normal_bandwidth_base": 62.0,
    "control.normal_bandwidth_center_coefficient": 3.0,
    "fire.bandwidth_base": 68.0,
    "fire.bandwidth_center_coefficient": 2.0,
    "fire.damping_base": 0.93,
    "fire.damping_center_coefficient": 0.02,
    "observer.maneuver_spectral_density": 48_000_000.0,
    "observer.maneuver_confidence_cap": 0.4,
    "observer.direction_change_confidence_cap": 0.0,
    "observer.direction_change_speed": 40.0,
    "observer.maneuver_duration": 60.0,
    "observer.confidence_recovery": 30.0,
    "prediction.actuation_delay": 24.0,
    "prediction.maximum_horizon": 36.0,
    "control.normal_damping_base": 0.88,
    "control.normal_damping_center_coefficient": 0.02,
    "gmc.velocity_full_residual": 0.25,
    "gmc.velocity_zero_residual": 0.5,
    "control.cs2_jacobian_calibration_x": 1.0,
    "control.cs2_jacobian_calibration_y": 0.94,
}

MEASUREMENT_OVERRIDES: dict[str, float] = {
    "observer.measurement_scale_max": 1.0,
    "observer.measurement_std_x_base": 0.5,
    "observer.measurement_std_y_base": 0.3,
}


def _write_analysis_zip(
    path: Path,
    profile_document: dict[str, object],
    manifest: profile.TrackingParameterManifest,
) -> None:
    profile_bytes = profile.encode_json_document(profile_document)
    package = {
        "schema": profile.ANALYSIS_PACKAGE_SCHEMA,
        "version": profile.VERSION_ID,
        "manifest_sha256": manifest.sha256,
        "files": [
            {
                "path": profile.PROFILE_MEMBER_NAME,
                "sha256": profile.sha256_bytes(profile_bytes),
                "size": len(profile_bytes),
            }
        ],
    }
    with zipfile.ZipFile(path, "w", compression=zipfile.ZIP_DEFLATED) as archive:
        archive.writestr(
            profile.PACKAGE_MANIFEST_NAME,
            profile.encode_json_document(package),
        )
        archive.writestr(profile.PROFILE_MEMBER_NAME, profile_bytes)


def create_analysis_package_fixtures(
    directory: Path,
    manifest: profile.TrackingParameterManifest,
) -> tuple[Path, Path]:
    """Create current-schema fixtures without copying a prior-version ZIP."""
    directory.mkdir(parents=True, exist_ok=True)
    default = profile.build_default_tracking_profile(
        manifest, created_at="2026-08-09T00:00:00+08:00"
    ).document()
    main = copy.deepcopy(default)
    for name, value in MAIN_OVERRIDES.items():
        if name not in main["parameters"]:
            raise AssertionError(f"fixture parameter is missing: {name}")
        if main["parameters"][name] == value:
            raise AssertionError(f"fixture override does not change its default: {name}")
        main["parameters"][name] = value
    main["profile_sha256"] = profile.tracking_profile_sha256(
        main["parameters"], manifest
    )

    measurement = copy.deepcopy(main)
    for name, value in MEASUREMENT_OVERRIDES.items():
        if measurement["parameters"][name] == value:
            raise AssertionError(f"measurement override does not change main: {name}")
        measurement["parameters"][name] = value
    measurement["profile_sha256"] = profile.tracking_profile_sha256(
        measurement["parameters"], manifest
    )

    main_path = directory / "AIMe-v1.23-test-main-22.analysis.zip"
    measurement_path = directory / "AIMe-v1.23-test-main-22-plus-3.analysis.zip"
    _write_analysis_zip(main_path, main, manifest)
    _write_analysis_zip(measurement_path, measurement, manifest)
    return main_path, measurement_path
