"""Paths shared by the panel, benchmark and launchers; independent of cwd."""
from __future__ import annotations

import json
import os
import re
from pathlib import Path


def project_root(start: Path) -> Path:
    for parent in (start, *start.parents):
        if (parent / "AIMe.json").is_file():
            return parent
    raise FileNotFoundError(f"AIMe.json not found above {start}")


ROOT = project_root(Path(__file__).resolve().parent)
PROJECT = json.loads((ROOT / "AIMe.json").read_text(encoding="utf-8"))
_version_root = next(
    (parent for parent in Path(__file__).resolve().parents
     if (parent / "VERSION.json").is_file()), None)
_metadata = (json.loads((_version_root / "VERSION.json").read_text(encoding="utf-8"))
             if _version_root is not None else PROJECT)
VERSION_ID = _metadata["version"]
RUNTIME_ID = _metadata["runtime"]
if not re.fullmatch(r"v[0-9]+(?:\.[0-9]+)*(?:-[A-Za-z0-9.-]+)?", VERSION_ID):
    raise ValueError("Invalid AIMe version identifier")
if not re.fullmatch(r"r[0-9]+", RUNTIME_ID):
    raise ValueError("Invalid AIMe runtime identifier")
VERSION_ROOT = _version_root or ROOT / "build" / "dev" / VERSION_ID
DATA_DIR = VERSION_ROOT / "data"
BENCHMARK_ROOT = VERSION_ROOT / "benchmarks"
RUNTIME_ROOT = ROOT / "shared" / "runtime" / RUNTIME_ID
MODEL_ROOT = ROOT / "shared" / "models"
EXECUTABLE = (VERSION_ROOT / "app" / "AIMe.exe" if _version_root is not None
              else ROOT / "build" / "bin" / "Release" / "AIMe.exe")
CONTRACT_DIR = (Path(__file__).resolve().parent if _version_root is not None
                else ROOT / "workspace")


def runtime_environment(base: dict[str, str]) -> dict[str, str]:
    env = dict(base)
    env.update({
        "AIME_ROOT": str(ROOT), "AIME_VERSION": VERSION_ID,
        "AIME_VERSION_ROOT": str(VERSION_ROOT),
        "AIME_EXE": str(EXECUTABLE), "AIME_SHARED_ROOT": str(RUNTIME_ROOT),
        "AIME_TRT_RTX_ROOT": str(RUNTIME_ROOT),
        "AIME_ORT_ROOT": str(RUNTIME_ROOT / "onnxruntime-win-x64-1.25.1"),
        "AIME_TRT_RTX_EP_ROOT": str(RUNTIME_ROOT / "TensorRT-RTX-EP-ABI-v0.3.0-cu12"),
        "AIME_CUDA_ROOT": str(RUNTIME_ROOT / "CUDA 12.9"),
        "PYTHONDONTWRITEBYTECODE": "1",
    })
    directories = [RUNTIME_ROOT / "opencv" / "bin", RUNTIME_ROOT,
                   RUNTIME_ROOT / "onnxruntime-win-x64-1.25.1" / "lib",
                   RUNTIME_ROOT / "TensorRT-RTX-EP-ABI-v0.3.0-cu12",
                   RUNTIME_ROOT / "CUDA 12.9" / "bin"]
    env["PATH"] = os.pathsep.join([*(str(p) for p in directories), env.get("PATH", "")])
    return env
