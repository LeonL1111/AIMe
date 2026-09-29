"""Deterministic production CLI boundary checks for V1.23."""

from __future__ import annotations

import argparse
import json
import os
import socket
import subprocess
import sys
from pathlib import Path

PROJECT_ROOT = Path(__file__).resolve().parents[2]


SOURCE_ROOT = Path(__file__).resolve().parents[1]
CONTRACT_PATH = SOURCE_ROOT / "MODEL_CONTRACT.json"
sys.path.insert(0, str(SOURCE_ROOT / "tools"))
from AIMePaths import runtime_environment
TEST_PORT = 47649


def require(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def port_is_listening(port: int) -> bool:
    try:
        with socket.create_connection(("127.0.0.1", port), timeout=0.15):
            return True
    except OSError:
        return False


def run_case(executable: Path, model: Path, *extra: str) -> subprocess.CompletedProcess[str]:
    environment = runtime_environment(dict(os.environ))
    environment.pop("AIME_TRT_RTX_MODEL", None)
    environment.pop("AIME_TRT_RTX_CACHE", None)
    environment["PATH"] = os.pathsep.join([
        str(executable.parent), str(PROJECT_ROOT / "shared/runtime/r1"), environment.get("PATH", "")
    ])
    command = [
        str(executable), "--name", "cs2", "--target", "ct_head",
        "--model", str(model), "--control-port", str(TEST_PORT),
        "--aim-mapping", "adaptive_resolution", *extra,
    ]
    return subprocess.run(
        command, cwd=executable.parent, env=environment,
        capture_output=True, text=True, encoding="utf-8", errors="replace",
        timeout=20.0, check=False,
    )


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", required=True, type=Path)
    args = parser.parse_args()
    executable = args.exe.resolve()
    contract = json.loads(CONTRACT_PATH.read_text(encoding="utf-8"))
    model = PROJECT_ROOT / contract["model_path"]
    require(executable.is_file(), f"missing test executable: {executable}")
    require(model.is_file(), f"missing fixed model: {model}")
    require(not port_is_listening(TEST_PORT),
            f"test port {TEST_PORT} must be free before CLI checks")

    for rejected_game in ("valorant", "ssjj"):
        result = run_case(executable, model, "--name", rejected_game)
        combined = result.stdout + result.stderr
        require(result.returncode != 0,
                f"{rejected_game} must be rejected")
        require("only supports cs2" in combined,
                f"{rejected_game} must report the fixed CS2 contract")
        require(not port_is_listening(TEST_PORT),
                f"{rejected_game} rejection must occur before port startup")

    mapping = run_case(executable, model, "--aim-mapping", "author_640")
    combined = mapping.stdout + mapping.stderr
    require(mapping.returncode != 0, "author_640 must be rejected")
    require("must be adaptive_resolution" in combined,
            "author_640 must report the fixed mapping contract")
    require(not port_is_listening(TEST_PORT),
            "author_640 rejection must occur before port startup")

    accepted = run_case(executable, model, "--output-index", "1")
    combined = accepted.stdout + accepted.stderr
    require(accepted.returncode != 0,
            "the deliberate output-index failure must remain non-zero")
    require("--output-index must be 0" in combined,
            "cs2/adaptive_resolution must parse before the deliberate boundary failure")
    require("only supports cs2" not in combined and
            "must be adaptive_resolution" not in combined,
            "the fixed production values must be accepted by CLI validation")
    require(not port_is_listening(TEST_PORT),
            "the deliberate boundary failure must occur before port startup")

    print("Runtime CLI contract tests passed.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
