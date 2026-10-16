from __future__ import annotations

import hashlib
import json
import os
from pathlib import Path
from typing import Any, Mapping


from AIMePaths import (ROOT, VERSION_ID, DATA_DIR, RUNTIME_ROOT, CONTRACT_DIR,
                       runtime_environment)
import AIMePaths
MODEL_ID = "cs2-v26m-320-mixed"
MODEL_ADAPTER = "EndToEndTopK300"
ACTIVE_GPU_MODE = "tensorrt-rtx-end-to-end-topk-300"
MODEL_PATH = getattr(AIMePaths, 'MODEL_FILE', None)
if MODEL_PATH is None:
    MODEL_PATH = ROOT / json.loads((CONTRACT_DIR / "MODEL_CONTRACT.json").read_text(encoding="utf-8"))["model_path"]
MODEL_SHA256 = "7FFCBB6137AD9993832C58A58046ED32949EE3BEB1E29F5D48BA8CED11D593EF"
MODEL_CONTRACT_SHA256 = hashlib.sha256((CONTRACT_DIR / "MODEL_CONTRACT.json").read_bytes()).hexdigest().upper()
SOURCE_TRACKING_PARAMETERS_SHA256 = "6248340617B1D876BDBE7A223F5C9AFADCF705DA0F37DB59BE1C3CB30F5B8A12"
# WorkerContext installs only the validated RuntimeContext before importing consumers.
TRACKING_PARAMETERS_SHA256 = (
    AIMePaths.RUNTIME_CONTEXT["build_snapshot"]["contracts"]["parameters"].upper()
    if hasattr(AIMePaths, "RUNTIME_CONTEXT") else SOURCE_TRACKING_PARAMETERS_SHA256
)
RUNTIME_CACHE_PATH = getattr(AIMePaths, 'RUNTIME_CACHE_PATH',
    getattr(AIMePaths, 'CACHE_ROOT', DATA_DIR) / "tensorrt-rtx" / "runtime-cache" / MODEL_SHA256)
OPENCV_RUNTIME_BIN = getattr(AIMePaths, 'OPENCV_RUNTIME_BIN', RUNTIME_ROOT / "opencv" / "bin")

MODEL_INPUT_NAME = "images"
MODEL_INPUT_DTYPE = "FLOAT"
MODEL_INPUT_SHAPE = [1, 3, 320, 320]
MODEL_OUTPUT_NAME = "output0"
MODEL_OUTPUT_DTYPE = "FLOAT"
MODEL_OUTPUT_SHAPE = [1, 300, 6]
MODEL_OUTPUT_FIELDS = ["x1", "y1", "x2", "y2", "confidence", "class_id"]
MODEL_CLASS_REMAP = [1, 0, 3, 2]
MODEL_COORDINATE_SPACE = "model_320_px_xyxy"


def _normalized_path(path: str | os.PathLike[str]) -> str:
    return os.path.normcase(os.path.abspath(os.path.normpath(os.fspath(path))))


def paths_equal(left: str | os.PathLike[str], right: str | os.PathLike[str]) -> bool:
    return _normalized_path(left) == _normalized_path(right)


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for chunk in iter(lambda: handle.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest().upper()


def validate_fixed_model_file(path: Path = MODEL_PATH) -> None:
    if not paths_equal(path, MODEL_PATH):
        raise ValueError(f"v1.23 only accepts the fixed model path: {MODEL_PATH}")
    if not MODEL_PATH.is_file():
        raise FileNotFoundError(f"fixed v1.23 model is missing: {MODEL_PATH}")
    actual_sha256 = sha256_file(MODEL_PATH)
    if actual_sha256 != MODEL_SHA256:
        raise ValueError(
            f"fixed v1.23 model SHA-256 mismatch: expected {MODEL_SHA256}, "
            f"got {actual_sha256}"
        )


def build_fixed_runtime_env(base: Mapping[str, str]) -> dict[str, str]:
    env = dict(base)
    version_override = str(env.get("AIME_VERSION", "")).strip()
    if version_override and version_override.casefold() != VERSION_ID.casefold():
        raise ValueError(
            f"AIME_VERSION must be {VERSION_ID}, got {version_override}"
        )
    model_override = str(env.get("AIME_TRT_RTX_MODEL", "")).strip()
    if model_override and not paths_equal(model_override, MODEL_PATH):
        raise ValueError(
            f"AIME_TRT_RTX_MODEL must match the fixed v1.23 model: {MODEL_PATH}"
        )
    cache_override = str(env.get("AIME_TRT_RTX_CACHE", "")).strip()
    if cache_override and not paths_equal(cache_override, RUNTIME_CACHE_PATH):
        raise ValueError(
            "AIME_TRT_RTX_CACHE must use the full model SHA-256 directory: "
            f"{RUNTIME_CACHE_PATH}"
        )
    env = runtime_environment(env)
    env["AIME_VERSION"] = VERSION_ID
    env["AIME_TRT_RTX_MODEL"] = str(MODEL_PATH)
    env["AIME_TRT_RTX_CACHE"] = str(RUNTIME_CACHE_PATH)
    existing_path = env.get("PATH", "")
    path_entries = [entry for entry in existing_path.split(os.pathsep) if entry]
    normalized_entries = {_normalized_path(entry) for entry in path_entries}
    if _normalized_path(OPENCV_RUNTIME_BIN) not in normalized_entries:
        env["PATH"] = os.pathsep.join([str(OPENCV_RUNTIME_BIN), *path_entries])
    return env


def validate_runtime_status(status: Mapping[str, Any]) -> None:
    expected_scalars: dict[str, Any] = {
        "model_id": MODEL_ID,
        "model_sha256": MODEL_SHA256,
        "model_adapter": MODEL_ADAPTER,
        "model_contract_sha256": MODEL_CONTRACT_SHA256,
        "model_input_name": MODEL_INPUT_NAME,
        "model_input_dtype": MODEL_INPUT_DTYPE,
        "model_output_name": MODEL_OUTPUT_NAME,
        "model_output_dtype": MODEL_OUTPUT_DTYPE,
        "model_coordinate_space": MODEL_COORDINATE_SPACE,
        "model_end_to_end": True,
        "model_external_nms": False,
        "model_legacy_8400_decoder": False,
        "tracking_parameters_sha256": TRACKING_PARAMETERS_SHA256,
    }
    mismatches = [
        f"{key}: expected {expected!r}, got {status.get(key)!r}"
        for key, expected in expected_scalars.items()
        if status.get(key) != expected
    ]
    expected_lists = {
        "model_input_shape": MODEL_INPUT_SHAPE,
        "model_output_shape": MODEL_OUTPUT_SHAPE,
        "model_output_fields": MODEL_OUTPUT_FIELDS,
        "model_class_remap": MODEL_CLASS_REMAP,
    }
    mismatches.extend(
        f"{key}: expected {expected!r}, got {status.get(key)!r}"
        for key, expected in expected_lists.items()
        if status.get(key) != expected
    )
    if not paths_equal(str(status.get("model_path", "")), MODEL_PATH):
        mismatches.append(
            f"model_path: expected {MODEL_PATH}, got {status.get('model_path')!r}"
        )
    if not paths_equal(
        str(status.get("model_runtime_cache_path", "")), RUNTIME_CACHE_PATH
    ):
        mismatches.append(
            "model_runtime_cache_path: expected "
            f"{RUNTIME_CACHE_PATH}, got {status.get('model_runtime_cache_path')!r}"
        )
    if mismatches:
        raise ValueError("v1.23 runtime model contract mismatch: " + "; ".join(mismatches))
