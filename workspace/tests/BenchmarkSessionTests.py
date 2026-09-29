from __future__ import annotations

import importlib.util
import json
import os
import sys
import tempfile
import threading
import time
import uuid
from pathlib import Path

PROJECT_ROOT = Path(__file__).resolve().parents[2]


ROOT = Path(__file__).resolve().parents[1]
MODULE_PATH = ROOT / "tools" / "BenchmarkSession.py"
sys.path.insert(0, str(MODULE_PATH.parent))
SPEC = importlib.util.spec_from_file_location("benchmark_session", MODULE_PATH)
if SPEC is None or SPEC.loader is None:
    raise RuntimeError(f"cannot load {MODULE_PATH}")
SESSION = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = SESSION
SPEC.loader.exec_module(SESSION)


def wait_until(predicate, timeout: float = 2.0) -> None:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if predicate():
            return
        time.sleep(0.01)
    raise AssertionError("condition was not satisfied before timeout")


def unique_mutex() -> str:
    return rf"Local\AIMeV123BenchmarkSessionTest-{uuid.uuid4()}"


def main() -> None:
    assert SESSION.SESSION_PATH == (
        Path(str(PROJECT_ROOT / "build/dev/v1.23/data"))
        / "benchmark-session.json")
    assert SESSION.COMMAND_PATH.name == "benchmark-command.json"
    assert SESSION.PROCESS_LOG_PATH.name == "benchmark-process.log"
    assert SESSION.PANEL_AUTHORIZATION_PATH.name == (
        "benchmark-panel-authorization.json")
    assert SESSION.SESSION_UPDATE_INTERVAL_SEC == 0.5
    assert SESSION.AIM_REGION_COUNT_KEYS == (
        "body_frame_count", "head_fallback_frame_count",
        "aim_region_switch_count", "ambiguous_pair_count",
    )

    def expect_session_error(callback, expected: str) -> None:
        try:
            callback()
        except SESSION.BenchmarkSessionError as exc:
            assert expected in str(exc), str(exc)
            return
        raise AssertionError(f"expected BenchmarkSessionError containing {expected!r}")

    with tempfile.TemporaryDirectory() as temporary_dir:
        data_dir = Path(temporary_dir)
        session_id = str(uuid.uuid4())
        active_payload = {
            "schema": SESSION.SESSION_SCHEMA,
            "session_id": session_id,
            "owner": "control_panel",
            "pid": os.getpid(),
            "state": "warmup",
            "configuration": {"scenario": "walking"},
            "counts": {},
            "timing": {},
            "distance_counts": {},
            "result": {},
        }
        SESSION.write_json_atomic(
            data_dir / SESSION.SESSION_PATH.name, active_payload)
        loaded = SESSION.load_session_snapshot(data_dir=data_dir)
        assert loaded is not None
        assert loaded["session_id"] == session_id
        assert loaded["pid"] == os.getpid()
        authorization = SESSION.write_panel_authorization(
            session_id, data_dir=data_dir)
        loaded_authorization = SESSION.load_panel_authorization(
            data_dir=data_dir)
        assert loaded_authorization == authorization
        assert SESSION.panel_authorization_matches(
            loaded, loaded_authorization)
        assert not SESSION.panel_authorization_matches(
            dict(loaded, owner="external"), loaded_authorization)
        assert not SESSION.panel_authorization_matches(
            loaded,
            dict(loaded_authorization, session_id=str(uuid.uuid4())),
        )

        expect_session_error(
            lambda: SESSION.validate_session_snapshot(
                dict(active_payload, schema="wrong"),
                pid_checker=lambda _pid: True),
            "schema",
        )
        expect_session_error(
            lambda: SESSION.validate_session_snapshot(
                dict(active_payload, session_id="not-a-uuid"),
                pid_checker=lambda _pid: True),
            "UUID",
        )
        expect_session_error(
            lambda: SESSION.validate_session_snapshot(
                dict(active_payload, owner="unknown"),
                pid_checker=lambda _pid: True),
            "owner",
        )
        expect_session_error(
            lambda: SESSION.validate_session_snapshot(
                dict(active_payload, pid=0),
                pid_checker=lambda _pid: True),
            "positive",
        )
        expect_session_error(
            lambda: SESSION.validate_session_snapshot(
                active_payload, pid_checker=lambda _pid: False),
            "not running",
        )
        expect_session_error(
            lambda: SESSION.validate_session_snapshot(
                dict(active_payload, counts={"body_frame_count": -1}),
                pid_checker=lambda _pid: True),
            "body_frame_count",
        )
        expect_session_error(
            lambda: SESSION.validate_session_snapshot(
                dict(active_payload, result={
                    "aim_region": {"ambiguous_pair_count": True},
                }),
                pid_checker=lambda _pid: True),
            "ambiguous_pair_count",
        )
        terminal = SESSION.validate_session_snapshot(
            dict(active_payload, state="complete", pid=2_147_483_647),
            pid_checker=lambda _pid: False,
        )
        assert terminal["state"] == "complete"

        (data_dir / SESSION.SESSION_PATH.name).write_text(
            "{broken", encoding="utf-8")
        expect_session_error(
            lambda: SESSION.load_session_snapshot(data_dir=data_dir),
            "JSON",
        )
        (data_dir / SESSION.PANEL_AUTHORIZATION_PATH.name).write_text(
            "[]", encoding="utf-8")
        expect_session_error(
            lambda: SESSION.load_panel_authorization(data_dir=data_dir),
            "JSON object",
        )

    with tempfile.TemporaryDirectory() as temporary_dir:
        data_dir = Path(temporary_dir)
        runtime = SESSION.BenchmarkSessionRuntime(
            owner="control_panel",
            run_dir=Path(str(PROJECT_ROOT / "build/dev/v1.23/benchmarks/synthetic")),
            data_dir=data_dir,
            mutex_name=unique_mutex(),
            update_interval_sec=0.5,
            configuration={
                "scenario": "walking",
            },
            total_duration_sec=60.0,
        )
        runtime.start()
        starting = SESSION.read_json_object(runtime.session_path)
        assert starting is not None
        assert starting["schema"] == SESSION.SESSION_SCHEMA
        assert starting["session_id"] == runtime.session_id
        assert starting["state"] == "starting"
        assert starting["owner"] == "control_panel"
        assert starting["pid"] == os.getpid()
        assert starting["configuration"] == {
            "scenario": "walking",
        }
        assert starting["timing"] == {
            "total_duration_sec": 60.0,
            "elapsed_sec": 0.0,
            "remaining_sec": 60.0,
        }
        assert starting["distance_counts"] == {
            "far": 0, "medium": 0, "near": 0,
        }
        assert starting["mouse_left_state"] == "unknown"

        runtime.update(
            "warmup", progress=0.1,
            counts={
                "tracking_trace_count": 7,
                "body_frame_count": 4,
                "head_fallback_frame_count": 2,
                "aim_region_switch_count": 1,
                "ambiguous_pair_count": 3,
            },
            elapsed_sec=12.5,
            distance_counts={"far": 2, "medium": 3, "near": 4},
            mouse_left_state="pressed",
            force=True,
        )
        warmup = SESSION.read_json_object(runtime.session_path)
        assert warmup is not None
        assert warmup["state"] == "warmup"
        assert warmup["progress"] == 0.1
        assert warmup["counts"]["tracking_trace_count"] == 7
        assert warmup["counts"]["body_frame_count"] == 4
        assert warmup["counts"]["head_fallback_frame_count"] == 2
        assert warmup["counts"]["aim_region_switch_count"] == 1
        assert warmup["counts"]["ambiguous_pair_count"] == 3
        assert warmup["timing"] == {
            "total_duration_sec": 60.0,
            "elapsed_sec": 12.5,
            "remaining_sec": 47.5,
        }
        assert warmup["distance_counts"] == {
            "far": 2, "medium": 3, "near": 4,
        }
        assert warmup["mouse_left_state"] == "pressed"
        first_sequence = int(warmup["update_sequence"])
        wait_until(lambda: int((
            SESSION.read_json_object(runtime.session_path) or {}
        ).get("update_sequence", 0)) > first_sequence, timeout=1.5)

        try:
            second = SESSION.BenchmarkSessionRuntime(
                owner="external",
                data_dir=data_dir,
                mutex_name=runtime._mutex.name,
            )
            second.start()
        except SESSION.BenchmarkSessionError as exc:
            assert "already active" in str(exc)
        else:
            raise AssertionError("two active Benchmark sessions must fail")

        try:
            SESSION.request_stop(
                str(uuid.uuid4()), data_dir=data_dir)
        except SESSION.BenchmarkSessionError as exc:
            assert "UUID does not match" in str(exc)
        else:
            raise AssertionError("mismatched stop UUID must fail")

        command = SESSION.request_stop(
            runtime.session_id, data_dir=data_dir)
        assert command["session_id"] == runtime.session_id
        wait_until(lambda: runtime.stop_requested)
        stopped_snapshot = runtime.snapshot()
        assert stopped_snapshot["stop_requested"] is True
        assert stopped_snapshot["stop_reason"] == "panel_stop_requested"
        accepted_command_id = stopped_snapshot["last_command_id"]

        SESSION.write_json_atomic(runtime.command_path, command)
        time.sleep(0.2)
        assert runtime.snapshot()["last_command_id"] == accepted_command_id
        assert runtime.snapshot()["ignored_command_count"] == 0

        runtime.finish(
            "interrupted",
            result={
                "end_reason": "panel_stop_requested",
                "aim_region": {
                    "tracking_body_frame_count": 4,
                    "tracking_head_fallback_frame_count": 2,
                    "acquisition_body_frame_count": 4,
                    "acquisition_head_fallback_frame_count": 2,
                    "aim_region_switch_count": 1,
                    "ambiguous_pair_count": 3,
                    "ambiguous_pair_frame_count": 2,
                },
            })
        terminal = SESSION.read_json_object(runtime.session_path)
        assert terminal is not None
        assert terminal["state"] == "interrupted"
        assert terminal["result"]["end_reason"] == "panel_stop_requested"
        assert terminal["result"]["aim_region"][
            "tracking_body_frame_count"] == 4
        assert terminal["timing"]["elapsed_sec"] == 12.5
        assert terminal["distance_counts"]["near"] == 4
        assert terminal["mouse_left_state"] == "pressed"
        assert not list(data_dir.glob("*.tmp.*"))

    with tempfile.TemporaryDirectory() as temporary_dir:
        data_dir = Path(temporary_dir)
        external = SESSION.BenchmarkSessionRuntime(
            owner="external",
            data_dir=data_dir,
            mutex_name=unique_mutex(),
            update_interval_sec=0.05,
        )
        external.start()
        try:
            SESSION.request_stop(external.session_id, data_dir=data_dir)
        except SESSION.BenchmarkSessionError as exc:
            assert "read-only" in str(exc)
        else:
            raise AssertionError("external session must be read-only")

        ignored_command = {
            "schema": SESSION.COMMAND_SCHEMA,
            "command": "stop",
            "command_id": str(uuid.uuid4()),
            "session_id": external.session_id,
            "created_epoch_ms": int(time.time() * 1000.0),
        }
        SESSION.write_json_atomic(external.command_path, ignored_command)
        wait_until(
            lambda: external.snapshot()["ignored_command_count"] == 1)
        assert external.stop_requested is False
        external.finish("complete")

    with tempfile.TemporaryDirectory() as temporary_dir:
        data_dir = Path(temporary_dir)
        stale_session_id = str(uuid.uuid4())
        SESSION.write_json_atomic(data_dir / SESSION.SESSION_PATH.name, {
            "schema": SESSION.SESSION_SCHEMA,
            "session_id": stale_session_id,
            "owner": "external",
            "pid": 2_147_483_647,
            "state": "recording",
        })
        stale_command = {
            "schema": SESSION.COMMAND_SCHEMA,
            "command": "stop",
            "command_id": str(uuid.uuid4()),
            "session_id": stale_session_id,
            "created_epoch_ms": 1,
        }
        SESSION.write_json_atomic(
            data_dir / SESSION.COMMAND_PATH.name, stale_command)
        recovered = SESSION.BenchmarkSessionRuntime(
            owner="control_panel",
            data_dir=data_dir,
            mutex_name=unique_mutex(),
            update_interval_sec=0.05,
        )
        recovered.start()
        wait_until(
            lambda: recovered.snapshot()["ignored_command_count"] == 1)
        recovered_snapshot = recovered.snapshot()
        assert recovered_snapshot["stale_session_recovered"] is True
        assert recovered.stop_requested is False
        recovered.finish("failed", error="synthetic failure")
        assert (SESSION.read_json_object(recovered.session_path) or {})[
            "error"] == "synthetic failure"

    with tempfile.TemporaryDirectory() as temporary_dir:
        data_dir = Path(temporary_dir)
        path = data_dir / "atomic.json"
        failures: list[str] = []
        stop_reader = threading.Event()

        def reader() -> None:
            while not stop_reader.is_set():
                if path.exists():
                    try:
                        payload = json.loads(path.read_text(encoding="utf-8"))
                        if not isinstance(payload.get("value"), int):
                            failures.append("invalid payload")
                    except OSError:
                        pass
                    except json.JSONDecodeError as exc:
                        failures.append(str(exc))
                time.sleep(0.001)

        reader_thread = threading.Thread(target=reader)
        reader_thread.start()
        try:
            for value in range(200):
                SESSION.write_json_atomic(path, {"value": value})
        finally:
            stop_reader.set()
            reader_thread.join(timeout=1.0)
        assert not failures, failures
        assert (SESSION.read_json_object(path) or {})["value"] == 199
        assert not list(data_dir.glob("*.tmp.*"))

    for failure_name, failure in (
        ("disk_write", OSError("synthetic disk write failure")),
        ("atomic_replace", PermissionError(
            "synthetic atomic replace failure")),
    ):
        with tempfile.TemporaryDirectory() as temporary_dir:
            data_dir = Path(temporary_dir) / "failed"
            mutex_name = unique_mutex()
            write_count = [0]

            def fail_after_initial_publish(path, payload, *, error=failure):
                write_count[0] += 1
                if write_count[0] > 1:
                    raise error
                SESSION.write_json_atomic(path, payload)

            failing_runtime = SESSION.BenchmarkSessionRuntime(
                owner="control_panel",
                data_dir=data_dir,
                mutex_name=mutex_name,
                update_interval_sec=0.05,
                atomic_writer=fail_after_initial_publish,
            )
            failing_runtime.start()
            wait_until(lambda: failing_runtime.stop_requested)
            failed_snapshot = failing_runtime.snapshot()
            assert failed_snapshot["stop_reason"] == (
                "benchmark_session_publish_error")
            assert failure_name in (
                "disk_write", "atomic_replace")
            assert str(failure) in failing_runtime.publisher_error
            assert str(failure) in failed_snapshot["publisher_error"]
            try:
                failing_runtime.finish(
                    "failed",
                    result={"end_reason": (
                        "benchmark_session_publish_error")},
                    error=failing_runtime.publisher_error,
                )
            except SESSION.BenchmarkSessionError as exc:
                assert "publish failed" in str(exc)
            else:
                raise AssertionError(
                    "terminal publish failure must be visible to the caller")

            recovery = SESSION.BenchmarkSessionRuntime(
                owner="external",
                data_dir=Path(temporary_dir) / "recovery",
                mutex_name=mutex_name,
                update_interval_sec=0.05,
            )
            recovery.start()
            recovery.finish("complete")


if __name__ == "__main__":
    main()
