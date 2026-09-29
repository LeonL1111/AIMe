"""Static contract checks for V1.23 model preparation and reporting tools."""

from __future__ import annotations

import ast
import json
from pathlib import Path

PROJECT_ROOT = Path(__file__).resolve().parents[2]


ROOT = Path(__file__).resolve().parents[1]
PREPARE_PATH = ROOT / "tools" / "PrepareTensorRtxModel.py"
BENCHMARK_PATH = ROOT / "tools" / "AIMeBenchmark.py"
RUNTIME_CONTRACT_PATH = ROOT / "tools" / "V123RuntimeContract.py"
DETECTOR_PATH = ROOT / "src" / "detector" / "OnnxDetector.cpp"
CONTRACT_PATH = ROOT / "MODEL_CONTRACT.json"
CATALOG_PATH = Path(str(PROJECT_ROOT / "shared/models/tensorrt-rtx/MODEL_CATALOG.md"))


def require(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def assignment_value(source: str, name: str):
    tree = ast.parse(source)
    for statement in tree.body:
        if isinstance(statement, ast.Assign):
            if any(isinstance(target, ast.Name) and target.id == name
                   for target in statement.targets):
                return ast.literal_eval(statement.value)
    raise AssertionError(f"missing assignment {name}")


def main() -> int:
    contract = json.loads(CONTRACT_PATH.read_text(encoding="utf-8"))
    require(contract["input"]["shape"] == [1, 3, 320, 320],
            "V1.21 input contract must be native 320")
    require(contract["output"]["shape"] == [1, 300, 6],
            "V1.21 output contract must be TopK300")

    prepare = PREPARE_PATH.read_text(encoding="utf-8")
    require("[1, 3, 640, 640]" not in prepare and "[1, 8, 8400]" not in prepare,
            "model preparation tool must not retain the legacy contract")
    for required in (
        "DEFAULT_CONTRACT_PATH", "load_contract", "contract[\"input\"]",
        "contract[\"output\"]", "EXPECTED_ADAPTER",
        "EXPECTED_OUTPUT_FIELDS", "EXPECTED_CLASS_REMAP",
        "contract_sha256", "external_nms", "legacy_8400_decoder",
    ):
        require(required in prepare,
                f"model preparation tool must validate {required}")

    runtime_contract = RUNTIME_CONTRACT_PATH.read_text(encoding="utf-8")
    active_gpu_mode = assignment_value(runtime_contract, "ACTIVE_GPU_MODE")
    require(active_gpu_mode == "tensorrt-rtx-end-to-end-topk-300",
            "runtime contract must publish the V1.21 TopK300 GPU mode")

    benchmark = BENCHMARK_PATH.read_text(encoding="utf-8")
    stages = assignment_value(benchmark, "PERFORMANCE_STAGE_FIELDS")
    postprocess = [stage for stage in stages if stage[2] == "postprocess_ms"]
    require(postprocess == [(
        "cpu_topk_decode", "CPU End-to-End TopK decode", "postprocess_ms")],
        "Benchmark postprocess stage must describe the fixed adapter accurately")
    require("CPU class-wise NMS" not in benchmark,
            "Benchmark must not report external CPU NMS")
    require("ACTIVE_GPU_MODE" in benchmark,
            "Benchmark must import the shared active GPU mode contract")
    require("tensorrt-rtx-fp16" not in benchmark,
            "Benchmark must not retain the legacy active GPU mode")

    detector = DETECTOR_PATH.read_text(encoding="utf-8")
    require(detector.count(f'activeGpuMode = "{active_gpu_mode}";') == 2,
            "Detector and reset metrics must publish the shared GPU mode value")

    catalog = CATALOG_PATH.read_text(encoding="utf-8")
    require("V1.21 唯一固定运行模型；V1.20 不使用" in catalog,
            "shared catalog must identify the V1.21 fixed model")
    require("320 延迟实验候选，未注册为 V1.20 Profile" not in catalog,
            "shared catalog must not retain the superseded 320 role")
    require("EndToEndTopK300" in catalog and "[1,0,3,2]" in catalog,
            "shared catalog must record adapter and class remap")
    print("Toolchain consistency tests passed.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
