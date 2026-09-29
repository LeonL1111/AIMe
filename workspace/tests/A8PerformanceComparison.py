"""Compare complete-chain frame publication latency before and after A8 preview code."""

from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path


THRESHOLD_MS = 0.5


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for chunk in iter(lambda: handle.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest().upper()


def load(path: Path) -> dict:
    return json.loads(path.read_text(encoding="utf-8"))


def extract(path: Path) -> dict:
    data = load(path)
    stage = data["stages"]["frame_to_publish"]
    return {
        "telemetry_sha256": sha256(path),
        "measurement_rows": int(data["measurement"]["row_count"]),
        "infer_window_count": int(data["runtime_windows"]["infer_total_sample_count"]["count"]),
        "frame_to_publish_p95_last_ms": float(stage["rolling_p95_ms"]["last"]),
        "frame_to_publish_p95_peak_ms": float(stage["rolling_p95_ms"]["max"]),
        "frame_to_publish_p99_peak_ms": float(stage["rolling_p99_ms"]["max"]),
        "dxgi_drop_delta": float(data["counters"]["dxgi_accumulated_drop_delta"]),
        "gpu_invariants_passed": bool(data["health"]["gpu_invariants_passed"]),
    }


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--baseline", type=Path, required=True)
    parser.add_argument("--candidate", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    BASELINE, CURRENT = args.baseline, args.candidate
    BASELINE_RUN, CURRENT_RUN = BASELINE.parent / "run.json", CURRENT.parent / "run.json"

    before = extract(BASELINE)
    after = extract(CURRENT)
    delta = after["frame_to_publish_p95_last_ms"] - before["frame_to_publish_p95_last_ms"]
    result = {
        "schema": "aimer.v1.21.a8-preview-off-performance-comparison.v1",
        "measurement": {
            "baseline": "A7 complete-chain GPU benchmark before A8 preview implementation",
            "candidate": "A8 complete-chain GPU benchmark with preview disabled",
            "preview_enabled": False,
            "metric": "frame_to_publish_ms rolling P95 last window",
            "threshold_delta_ms": THRESHOLD_MS,
            "delta_ms": round(delta, 6),
            "pass": delta <= THRESHOLD_MS,
            "data_sufficiency": "diagnostic_only_no_visible_target",
        },
        "baseline": {"telemetry_path": str(BASELINE), **before},
        "candidate": {"telemetry_path": str(CURRENT), **after},
        "run_metadata": {
            "baseline_run": load(BASELINE_RUN),
            "candidate_run": load(CURRENT_RUN),
        },
    }
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(result, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    if not result["measurement"]["pass"]:
        raise SystemExit(f"A8 frame_to_publish delta exceeds {THRESHOLD_MS} ms: {delta:.6f} ms")
    print(f"A8 complete-chain preview-off comparison passed: delta={delta:.6f} ms")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
