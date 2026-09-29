"""Run the final fixed-model v1.23 GPU startup/contract/shutdown smoke test."""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import socket
import subprocess
import time
import sys
import importlib.util
from importlib.machinery import SourceFileLoader
from pathlib import Path


PORT = 0


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for chunk in iter(lambda: handle.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest().upper()


def request(command: str, timeout: float = 0.8) -> dict:
    payload = (json.dumps({"command": command}, separators=(",", ":")) + "\n").encode()
    with socket.create_connection(("127.0.0.1", PORT), timeout=timeout) as sock:
        sock.settimeout(timeout)
        sock.sendall(payload)
        chunks = []
        while True:
            part = sock.recv(8192)
            if not part:
                break
            chunks.append(part)
            if b"\n" in part:
                break
    return json.loads(b"".join(chunks).split(b"\n", 1)[0].decode())


def wait_status(timeout_sec: float) -> dict:
    deadline = time.monotonic() + timeout_sec
    while time.monotonic() < deadline:
        try:
            status = request("get_status")
            if status.get("ok"):
                return status
        except (OSError, ValueError, json.JSONDecodeError):
            pass
        time.sleep(0.1)
    raise RuntimeError("control port did not become ready")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--tool-dir", type=Path, default=Path(__file__).resolve().parents[1] / "tools")
    args = parser.parse_args()
    sys.path.insert(0, str(args.tool_dir))
    from AIMePaths import EXECUTABLE as EXE, VERSION_ROOT
    from V123RuntimeContract import MODEL_PATH as MODEL, MODEL_SHA256, build_fixed_runtime_env, validate_runtime_status
    global PORT
    with socket.socket() as reservation:
        reservation.bind(("127.0.0.1", 0))
        PORT = reservation.getsockname()[1]
    args.output.mkdir(parents=True, exist_ok=True)
    if not EXE.is_file() or not MODEL.is_file():
        raise SystemExit("final executable or fixed model is missing")
    if sha256(MODEL) != MODEL_SHA256:
        raise SystemExit("fixed model SHA-256 mismatch")

    env = build_fixed_runtime_env(dict(os.environ))
    VERSION_ROOT.mkdir(parents=True, exist_ok=True)
    stdout_path = args.output / "stdout.log"
    stderr_path = args.output / "stderr.log"
    with stdout_path.open("w", encoding="utf-8") as stdout, stderr_path.open("w", encoding="utf-8") as stderr:
        process = subprocess.Popen(
            [str(EXE), "-n", "cs2", "-t", "ct_head", "-s", "1.0", "--tracking-strength", "1.0", "-m", str(MODEL), "--control-port", str(PORT), "--capture-mode", "primary-center"],
            cwd=VERSION_ROOT,
            env=env,
            stdout=stdout,
            stderr=stderr,
            text=True,
        )
        try:
            status = wait_status(120.0)
            time.sleep(2.0)
            status = request("get_status")
            (args.output / "status.json").write_text(json.dumps(status, indent=2) + "\n", encoding="utf-8")
            validate_runtime_status(status)
            required = {
                "model_id": "cs2-v26m-320-mixed",
                "model_adapter": "EndToEndTopK300",
                "model_input_shape": [1, 3, 320, 320],
                "model_output_shape": [1, 300, 6],
                "model_class_remap": [1, 0, 3, 2],
                "model_external_nms": False,
                "model_legacy_8400_decoder": False,
            }
            mismatches = {key: {"expected": value, "actual": status.get(key)} for key, value in required.items() if status.get(key) != value}
            if mismatches:
                raise RuntimeError(f"runtime contract mismatch: {mismatches}")
            panel_path = args.tool_dir / "AIMeControlPanel.pyw"
            loader = SourceFileLoader("aime_smoke_panel", str(panel_path))
            spec = importlib.util.spec_from_loader(loader.name, loader)
            module = importlib.util.module_from_spec(spec)
            sys.modules[spec.name] = module
            loader.exec_module(module)
            module.CONTROL_PORT = PORT
            module.ControlClient.__init__.__defaults__ = (PORT,)
            panel = module.AIMeControlPanel()
            panel_state = {}
            def finish_panel():
                nonlocal status
                status = request("get_status")
                panel_state.update(connected=panel.connected, title=panel.root.title(),
                                   size=[panel.root.winfo_width(), panel.root.winfo_height()])
                request("pause")
                panel.on_close()
            panel.root.after(8000, finish_panel)
            panel.root.after(14000, panel.force_close)
            panel.root.mainloop()
            panel_connected = panel_state.get("connected", False)
            panel_size = panel_state.get("size", [])
            if not panel_connected or "AIMe" not in panel_state.get("title", ""):
                raise RuntimeError("panel failed to render or connect to its runtime")
            validate_runtime_status(status)
            if int(status.get("infer_total_sample_count", 0)) <= 0:
                raise RuntimeError("no completed inference samples")
            process.wait(timeout=10)
            shutdown = {"ok": process.returncode == 0, "via": "panel_close"}
            (args.output / "shutdown.json").write_text(json.dumps(shutdown, indent=2) + "\n", encoding="utf-8")
        finally:
            if process.poll() is None:
                try:
                    request("shutdown")
                except (OSError, ValueError):
                    pass
            try:
                process.wait(timeout=10.0)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait(timeout=5.0)
    deadline = time.monotonic() + 5.0
    port_released = False
    while time.monotonic() < deadline:
        try:
            with socket.create_connection(("127.0.0.1", PORT), timeout=0.2):
                pass
        except OSError:
            port_released = True
            break
        time.sleep(0.1)
    result = {
        "exe_sha256": sha256(EXE),
        "model_sha256": sha256(MODEL),
        "panel_connected": panel_connected,
        "panel_size": panel_size,
        "exit_code": process.returncode,
        "infer_samples": int(status.get("infer_total_sample_count", 0)),
        "model_id": status.get("model_id"),
        "model_adapter": status.get("model_adapter"),
        "input_shape": status.get("model_input_shape"),
        "output_shape": status.get("model_output_shape"),
        "class_remap": status.get("model_class_remap"),
        "external_nms": status.get("model_external_nms"),
        "self_test": status.get("gpu_mode_self_test_passed"),
        "shutdown_ok": bool(shutdown.get("ok")),
        "port_released": port_released,
    }
    (args.output / "result.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    if result["exit_code"] != 0 or not result["self_test"] or not result["shutdown_ok"] or not result["port_released"]:
        raise SystemExit(f"final GPU smoke failed: {result}")
    print(f"Final GPU smoke passed: {result['infer_samples']} samples, exit={result['exit_code']}, port_released=true")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
