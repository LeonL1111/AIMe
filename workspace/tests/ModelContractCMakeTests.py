import json
import os
import shutil
import subprocess
import tempfile
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
VALIDATOR = ROOT / "cmake" / "ValidateModelContract.cmake"
CONTRACT = ROOT / "MODEL_CONTRACT.json"
TRACKING_PARAMETERS = ROOT / "TRACKING_PARAMETERS.json"
CMAKE = (
    os.environ.get("AIME_CMAKE_COMMAND")
    or shutil.which("cmake")
    or r"D:\deps\vcpkg\downloads\tools\cmake-4.3.3-windows\cmake-4.3.3-windows-x86_64\bin\cmake.exe"
)


def run(contract: Path, output: Path,
        tracking_parameters: Path = TRACKING_PARAMETERS) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        [
            CMAKE,
            f"-DCONTRACT_FILE={contract}",
            f"-DTRACKING_PARAMETERS_FILE={tracking_parameters}",
            f"-DOUTPUT_FILE={output}",
            "-P",
            str(VALIDATOR),
        ],
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        check=False,
    )


def require_failure(result: subprocess.CompletedProcess[str], label: str) -> None:
    if result.returncode == 0:
        raise AssertionError(f"{label} unexpectedly passed")


def main() -> None:
    if not CMAKE or not Path(CMAKE).is_file():
        raise RuntimeError("cmake executable was not found")
    source = json.loads(CONTRACT.read_text(encoding="utf-8"))
    with tempfile.TemporaryDirectory(prefix="aimer-v121-contract-") as raw_temp:
        temp = Path(raw_temp)
        valid_result = run(CONTRACT, temp / "valid.hpp")
        if valid_result.returncode != 0:
            raise AssertionError(valid_result.stdout)
        generated = (temp / "valid.hpp").read_text(encoding="utf-8")
        expected_parameters_sha = __import__("hashlib").sha256(
            TRACKING_PARAMETERS.read_bytes()).hexdigest().upper()
        if expected_parameters_sha not in generated:
            raise AssertionError("generated contract must contain parameter manifest SHA-256")

        require_failure(run(temp / "missing.json", temp / "missing.hpp"), "missing contract")
        require_failure(
            run(CONTRACT, temp / "missing-parameters.hpp", temp / "missing-parameters.json"),
            "missing tracking parameters",
        )
        corrupt = temp / "corrupt.json"
        corrupt.write_text("{not-json", encoding="utf-8")
        require_failure(run(corrupt, temp / "corrupt.hpp"), "corrupt contract")

        mutations = {
            "input_name": lambda data: data["input"].update(name="wrong"),
            "input_shape": lambda data: data["input"].update(shape=[1, 3, 640, 640]),
            "output_name": lambda data: data["output"].update(name="wrong"),
            "output_shape": lambda data: data["output"].update(shape=[1, 6, 300]),
            "class_remap": lambda data: data.update(class_remap_to_aimer=[0, 1, 2, 3]),
            "sha256": lambda data: data.update(model_sha256="0" * 64),
            "external_nms": lambda data: data.update(external_nms=True),
            "legacy_decoder": lambda data: data.update(legacy_8400_decoder=True),
        }
        for label, mutate in mutations.items():
            data = json.loads(json.dumps(source))
            mutate(data)
            path = temp / f"{label}.json"
            path.write_text(json.dumps(data), encoding="utf-8")
            require_failure(run(path, temp / f"{label}.hpp"), label)

    print("ModelContractCMakeTests passed")


if __name__ == "__main__":
    main()
