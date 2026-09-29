# Required Notice: Copyright (c) 2026 AIMe
# Full license: PolyForm Noncommercial License 1.0.0
# Complete license text located at repository root LICENSE file
# https://polyformproject.org/licenses/noncommercial/1.0.0

from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
from typing import Any

import onnx
import onnxconverter_common
from onnx import TensorProto
from onnxconverter_common import float16


DEFAULT_CONTRACT_PATH = Path(__file__).resolve().parents[1] / "MODEL_CONTRACT.json"
EXPECTED_ADAPTER = "EndToEndTopK300"
EXPECTED_OUTPUT_FIELDS = ["x1", "y1", "x2", "y2", "confidence", "class_id"]
EXPECTED_CLASS_REMAP = [1, 0, 3, 2]


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for chunk in iter(lambda: handle.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest().upper()


def tensor_shape(value_info: Any) -> list[int]:
    return [int(dimension.dim_value) for dimension in value_info.type.tensor_type.shape.dim]


def load_contract(path: Path) -> dict[str, Any]:
    contract = json.loads(path.read_text(encoding="utf-8"))
    expected = {
        "adapter": EXPECTED_ADAPTER,
        "end_to_end": True,
        "external_nms": False,
        "legacy_8400_decoder": False,
        "coordinate_space": "model_320_px_xyxy",
        "class_remap_to_aimer": EXPECTED_CLASS_REMAP,
    }
    mismatches = [
        f"{key}: expected {value!r}, got {contract.get(key)!r}"
        for key, value in expected.items() if contract.get(key) != value
    ]
    if contract.get("output", {}).get("fields") != EXPECTED_OUTPUT_FIELDS:
        mismatches.append(
            "output.fields must be " + repr(EXPECTED_OUTPUT_FIELDS))
    if mismatches:
        raise RuntimeError("invalid V1.21 model contract: " + "; ".join(mismatches))
    return contract


def validate_contract(
        model: onnx.ModelProto, label: str, contract: dict[str, Any]) -> None:
    if len(model.graph.input) != 1 or len(model.graph.output) != 1:
        raise RuntimeError(f"{label} must have exactly one input and one output")

    model_input = model.graph.input[0]
    model_output = model.graph.output[0]
    expected_input = contract["input"]
    expected_output = contract["output"]
    if model_input.name != expected_input["name"]:
        raise RuntimeError(
            f"{label} input name must be {expected_input['name']}, got {model_input.name}")
    if model_output.name != expected_output["name"]:
        raise RuntimeError(
            f"{label} output name must be {expected_output['name']}, got {model_output.name}")
    if tensor_shape(model_input) != expected_input["shape"]:
        raise RuntimeError(
            f"{label} input shape must be {expected_input['shape']}, got {tensor_shape(model_input)}"
        )
    if tensor_shape(model_output) != expected_output["shape"]:
        raise RuntimeError(
            f"{label} output shape must be {expected_output['shape']}, got {tensor_shape(model_output)}"
        )
    if model_input.type.tensor_type.elem_type != TensorProto.FLOAT:
        raise RuntimeError(f"{label} public input must remain FLOAT")
    if model_output.type.tensor_type.elem_type != TensorProto.FLOAT:
        raise RuntimeError(f"{label} public output must remain FLOAT")


def deduplicate_value_info(model: onnx.ModelProto) -> int:
    """Keep the converted type when the converter repeats inferred metadata."""
    seen: set[str] = set()
    unique = []
    removed = 0
    for value_info in model.graph.value_info:
        if value_info.name in seen:
            removed += 1
            continue
        seen.add(value_info.name)
        unique.append(value_info)
    del model.graph.value_info[:]
    model.graph.value_info.extend(unique)
    return removed


def write_json_atomic(path: Path, value: dict[str, Any]) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary = path.with_suffix(path.suffix + ".tmp")
    temporary.write_text(
        json.dumps(value, ensure_ascii=False, indent=2) + "\n",
        encoding="utf-8",
        newline="\n",
    )
    os.replace(temporary, path)


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Generate AIMe's TensorRT RTX FP16 model while preserving FP32 I/O."
    )
    parser.add_argument("--source", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--metadata", required=True, type=Path)
    parser.add_argument("--contract", type=Path, default=DEFAULT_CONTRACT_PATH)
    args = parser.parse_args()

    source = args.source.resolve()
    output = args.output.resolve()
    metadata = args.metadata.resolve()
    contract_path = args.contract.resolve()
    contract = load_contract(contract_path)
    if not source.is_file():
        raise FileNotFoundError(f"source model does not exist: {source}")
    if source == output:
        raise RuntimeError("FP16 output must not overwrite the original FP32 model")

    source_hash_before = sha256_file(source)
    source_model = onnx.load(source, load_external_data=True)
    onnx.checker.check_model(source_model)
    validate_contract(source_model, "source model", contract)

    converted = float16.convert_float_to_float16(
        source_model,
        keep_io_types=True,
        disable_shape_infer=False,
    )
    duplicate_value_info_removed = deduplicate_value_info(converted)
    onnx.checker.check_model(converted)
    validate_contract(converted, "FP16 model", contract)

    float16_initializers = sum(
        1 for initializer in converted.graph.initializer
        if initializer.data_type == TensorProto.FLOAT16
    )
    if float16_initializers == 0:
        raise RuntimeError("conversion produced no FLOAT16 initializers")

    output.parent.mkdir(parents=True, exist_ok=True)
    temporary_output = output.with_suffix(output.suffix + ".tmp")
    onnx.save_model(converted, temporary_output)
    os.replace(temporary_output, output)

    source_hash_after = sha256_file(source)
    if source_hash_after != source_hash_before:
        raise RuntimeError("source model changed while the FP16 model was generated")

    output_hash = sha256_file(output)
    write_json_atomic(
        metadata,
        {
            "format": "AIMe TensorRT RTX FP16 model metadata v1",
            "contract": str(contract_path),
            "contract_sha256": sha256_file(contract_path),
            "adapter": contract["adapter"],
            "end_to_end": contract["end_to_end"],
            "external_nms": contract["external_nms"],
            "legacy_8400_decoder": contract["legacy_8400_decoder"],
            "source_model": str(source),
            "source_sha256": source_hash_before,
            "output_model": str(output),
            "output_sha256": output_hash,
            "input_name": converted.graph.input[0].name,
            "input_shape": contract["input"]["shape"],
            "input_type": "float32",
            "output_name": converted.graph.output[0].name,
            "output_shape": contract["output"]["shape"],
            "output_type": "float32",
            "output_fields": contract["output"]["fields"],
            "class_remap_to_aimer": contract["class_remap_to_aimer"],
            "float16_initializer_count": float16_initializers,
            "duplicate_value_info_removed": duplicate_value_info_removed,
            "onnx_version": onnx.__version__,
            "onnxconverter_common_version": onnxconverter_common.__version__,
        },
    )

    print(f"source_sha256={source_hash_before}")
    print(f"fp16_sha256={output_hash}")
    print(f"fp16_initializers={float16_initializers}")
    print(f"output={output}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
