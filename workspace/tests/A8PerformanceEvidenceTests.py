"""Check the recorded A8 complete-chain performance evidence."""

import json
from pathlib import Path


EVIDENCE = Path(__file__).resolve().parent / "fixtures" / "A8HistoricalSummary.json"


def require(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def main() -> int:
    evidence = json.loads(EVIDENCE.read_text(encoding="utf-8"))
    measurement = evidence["measurement"]
    require(measurement["preview_enabled"] is False, "A8 evidence must be preview-off")
    require(measurement["pass"] is True, "A8 complete-chain delta must pass")
    require(float(measurement["delta_ms"]) <= 0.5, "A8 delta exceeds the 0.5 ms gate")
    require(measurement["data_sufficiency"] == "diagnostic_only_no_visible_target",
            "A8 evidence must not claim tracking-quality validity")
    require(evidence["baseline"]["measurement_rows"] >= 8,
            "A7 baseline must contain complete-chain samples")
    require(evidence["candidate"]["measurement_rows"] >= 8,
            "A8 candidate must contain complete-chain samples")
    print("A8 performance evidence tests passed.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
