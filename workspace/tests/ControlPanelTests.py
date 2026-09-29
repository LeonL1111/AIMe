"""Deterministic checks for the fixed-model v1.23 control panel."""

from __future__ import annotations

import copy
import importlib.util
import json
import os
import subprocess
import sys
import tempfile
import time
import traceback
import uuid
from pathlib import Path

PROJECT_ROOT = Path(__file__).resolve().parents[2]
from types import SimpleNamespace
from unittest.mock import patch


SOURCE_ROOT = Path(__file__).resolve().parents[1]
PANEL_PATH = SOURCE_ROOT / "tools" / "AIMeControlPanel.pyw"
VERSION_ROOT = PROJECT_ROOT / "build" / "test-fixtures"
PARAMETER_PACKAGE_ROOT = VERSION_ROOT / "parameter-packages"
MAIN_PACKAGE_PATH = (
    PARAMETER_PACKAGE_ROOT / "AIMe-v1.23-report-main-22.analysis.zip"
)
MEASUREMENT_PACKAGE_PATH = (
    PARAMETER_PACKAGE_ROOT /
    "AIMe-v1.23-report-main-22-plus-measurement-3.analysis.zip"
)
VALIDATION_ROOT = Path(os.environ.get(
    "AIME_V123_VALIDATION_ROOT", str(PROJECT_ROOT / "build/validation")))
sys.dont_write_bytecode = True
sys.path.insert(0, str(PANEL_PATH.parent))

import V123RuntimeContract as runtime_contract
from AnalysisPackageFixtures import create_analysis_package_fixtures


def require(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def load_panel_module():
    spec = importlib.util.spec_from_file_location("aimer_control_panel", PANEL_PATH)
    require(spec is not None and spec.loader is not None,
            "control panel module must be loadable")
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    fixtures = SOURCE_ROOT / "tests/fixtures/v1.22"
    module.V122_SETTINGS_PATH = fixtures / "settings.json"
    module.V122_ACTIVE_PROFILE_PATH = fixtures / "AIMeTrackingProfile.json"
    module.initialize_v123_settings.__kwdefaults__.update(
        v122_settings_path=module.V122_SETTINGS_PATH,
        v122_profile_path=module.V122_ACTIVE_PROFILE_PATH)
    return module


def run_a13_mainloop_child(duration_ms: int) -> int:
    panel = load_panel_module()
    VALIDATION_ROOT.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(
        prefix="aimer-v123-a13-mainloop-", dir=VALIDATION_ROOT,
    ) as temp:
        temp_root = Path(temp)
        executable = temp_root / "AIMe.exe"
        executable.write_bytes(b"test")
        runtime_paths = panel.RuntimePaths(
            tool_dir=PANEL_PATH.parent,
            root_dir=temp_root,
            shared_dir=Path(str(PROJECT_ROOT / "shared/runtime/r1")),
            executable=executable,
            version_id="v1.23-a13-test",
            data_dir=temp_root / "data",
        )
        with (
            patch.object(panel, "resolve_paths", return_value=runtime_paths),
            patch.object(panel.AIMeControlPanel, "attach_or_start",
                         lambda _self: None),
            patch.object(panel.AIMeControlPanel, "poll_status",
                         lambda _self: None),
            patch.object(panel.AIMeControlPanel, "poll_tracking_parameters",
                         lambda _self: None),
            patch.object(panel.AIMeControlPanel, "poll_benchmark_session",
                         lambda _self: None),
            patch.object(panel.AIMeControlPanel, "drain_queue",
                         lambda _self: None),
        ):
            application = panel.AIMeControlPanel()

        application.root.withdraw()
        default_profile = panel.build_default_tracking_profile(
            application.tracking_manifest)

        class FakeTrackingClient:
            revision = 12
            locked = False
            parameters = dict(default_profile.parameters)

            def snapshot(self) -> dict[str, object]:
                profile = panel.tracking_profile_from_parameters(
                    application.tracking_manifest,
                    self.parameters,
                    source_name="A13 fake runtime",
                )
                return {
                    "ok": True,
                    "revision": self.revision,
                    "manifest_sha256": application.tracking_manifest.sha256,
                    "profile_sha256": profile.profile_sha256,
                    "parameters": dict(self.parameters),
                    "locked": self.locked,
                    "lock": ({"session_id": "a13-fake-lock"}
                             if self.locked else None),
                }

        fake_client = FakeTrackingClient()
        application.client = fake_client
        application.connected = True
        application.tracking_edits.load_runtime_response(
            fake_client.snapshot(), preserve_pending=False)
        application.tracking_selected_module = "detection"
        application.refresh_tracking_parameter_table()
        application.update_buttons()

        counters = {
            "heartbeat": 0,
            "commit": 0,
            "full_refresh": 0,
            "row_update": 0,
            "set_parameter": 0,
            "parameter_events": 0,
            "module_events": 0,
            "focus_restore": 0,
        }
        errors: list[str] = []
        state: dict[str, object] = {"scenario_complete": False}
        started = time.monotonic()

        original_commit = application.commit_tracking_editor
        original_refresh = application.refresh_tracking_parameter_table
        original_row_update = application.update_tracking_parameter_row
        original_set_parameter = application.tracking_edits.set_parameter_text
        original_parameter_handler = application.on_tracking_parameter_selected
        original_module_handler = application.on_tracking_module_selected
        original_focus_set = application.tracking_editor_entry.focus_set

        def counted_commit(*args, **kwargs):
            counters["commit"] += 1
            return original_commit(*args, **kwargs)

        def counted_refresh(*args, **kwargs):
            counters["full_refresh"] += 1
            return original_refresh(*args, **kwargs)

        def counted_row_update(*args, **kwargs):
            counters["row_update"] += 1
            return original_row_update(*args, **kwargs)

        def counted_set_parameter(*args, **kwargs):
            counters["set_parameter"] += 1
            return original_set_parameter(*args, **kwargs)

        def counted_parameter_handler(event=None):
            counters["parameter_events"] += 1
            return original_parameter_handler(event)

        def counted_module_handler(event=None):
            counters["module_events"] += 1
            return original_module_handler(event)

        def counted_focus_set(*args, **kwargs):
            counters["focus_restore"] += 1
            return original_focus_set(*args, **kwargs)

        application.commit_tracking_editor = counted_commit
        application.refresh_tracking_parameter_table = counted_refresh
        application.update_tracking_parameter_row = counted_row_update
        application.tracking_edits.set_parameter_text = counted_set_parameter
        application.tracking_editor_entry.focus_set = counted_focus_set
        application.tracking_parameter_tree.bind(
            "<<TreeviewSelect>>", counted_parameter_handler)
        application.tracking_module_tree.bind(
            "<<TreeviewSelect>>", counted_module_handler)

        def fail_callback(exc_type, exc_value, exc_traceback) -> None:
            errors.append("".join(traceback.format_exception(
                exc_type, exc_value, exc_traceback)))
            application.root.after_idle(application.root.destroy)

        application.root.report_callback_exception = fail_callback

        def checked(callback):
            def invoke() -> None:
                try:
                    callback()
                except BaseException:
                    errors.append(traceback.format_exc())
                    application.root.after_idle(application.root.destroy)
            return invoke

        def heartbeat() -> None:
            counters["heartbeat"] += 1
            application.root.after(25, heartbeat)

        parameter_a = "confidence.decode"
        parameter_b = "confidence.shadow_low"
        parameter_c = "confidence.low"

        def select_parameter(name: str) -> None:
            application.tracking_parameter_tree.selection_set(name)
            application.tracking_parameter_tree.event_generate(
                "<<TreeviewSelect>>", when="tail")

        def select_module(name: str) -> None:
            application.tracking_module_tree.selection_set(name)
            application.tracking_module_tree.event_generate(
                "<<TreeviewSelect>>", when="tail")

        def begin_scenario() -> None:
            for key in counters:
                if key != "heartbeat":
                    counters[key] = 0
            application.tracking_selected_parameter = parameter_a
            application.select_tracking_parameter_programmatically(parameter_a)
            application.load_tracking_editor()
            application.tracking_operation_text.set("A13 基线提示")
            application.tracking_editor_value_var.set("0.2500")
            set_before = counters["set_parameter"]
            refresh_before = counters["full_refresh"]
            prompt_before = application.tracking_operation_text.get()
            require(application.commit_tracking_editor(silent=True),
                    "semantic no-op must be accepted")
            require(counters["set_parameter"] == set_before and
                    counters["full_refresh"] == refresh_before and
                    application.tracking_edits.pending_count == 0 and
                    application.tracking_operation_text.get() == prompt_before,
                    "1 and 1.0 style-equivalent input must not stage, refresh or replace status")
            state["same_commit_before"] = counters["commit"]
            select_parameter(parameter_a)
            application.root.after(100, checked(verify_same_selection))

        def verify_same_selection() -> None:
            require(counters["commit"] == state["same_commit_before"],
                    "A to A selection must not commit")
            state["valid_commit_before"] = counters["commit"]
            state["valid_refresh_before"] = counters["full_refresh"]
            application.tracking_editor_value_var.set("0.24")
            select_parameter(parameter_b)
            application.root.after(100, checked(verify_valid_switch))

        def verify_valid_switch() -> None:
            require(counters["commit"] == state["valid_commit_before"] + 1 and
                    counters["full_refresh"] == state["valid_refresh_before"],
                    "valid A to B switch must commit exactly once without full refresh")
            require(application.tracking_selected_parameter == parameter_b and
                    application.tracking_edits.pending_names == {parameter_a},
                    "valid A to B switch must load B and stage only A")
            require(application.tracking_parameter_tree.set(
                parameter_a, "status") == "待应用",
                "valid edit must update only the edited row status")
            state["invalid_commit_before"] = counters["commit"]
            state["invalid_refresh_before"] = counters["full_refresh"]
            state["invalid_focus_before"] = counters["focus_restore"]
            application.tracking_editor_value_var.set("invalid-number")
            select_parameter(parameter_c)
            application.root.after(100, checked(verify_invalid_parameter_switch))

        def verify_invalid_parameter_switch() -> None:
            require(counters["commit"] == state["invalid_commit_before"] + 1 and
                    counters["full_refresh"] == state["invalid_refresh_before"],
                    "invalid A to B switch must fail once without full refresh")
            require(application.tracking_selected_parameter == parameter_b and
                    application.tracking_parameter_tree.selection() == (parameter_b,),
                    "invalid parameter switch must restore the old selection")
            require(application.tracking_editor_value_var.get() == "invalid-number" and
                    parameter_b in application.tracking_edits.invalid_values and
                    "参数错误" in application.tracking_operation_text.get(),
                    "invalid parameter text and its error must remain visible")
            require(counters["focus_restore"] > state["invalid_focus_before"],
                    "invalid parameter switch must return focus to the editor")
            application.tracking_editor_value_var.set("0.25")
            require(application.commit_tracking_editor(silent=True),
                    "correcting an invalid draft to its semantic value must succeed")
            application.tracking_editor_value_var.set("still-invalid")
            state["module_refresh_before"] = counters["full_refresh"]
            state["module_focus_before"] = counters["focus_restore"]
            select_module("association")
            application.root.after(100, checked(verify_invalid_module_switch))

        def verify_invalid_module_switch() -> None:
            require(application.tracking_selected_module == "detection" and
                    application.tracking_module_tree.selection() == ("detection",),
                    "invalid draft must restore the old module selection")
            require(counters["full_refresh"] == state["module_refresh_before"] and
                    application.tracking_editor_value_var.get() == "still-invalid" and
                    counters["focus_restore"] > state["module_focus_before"],
                    "invalid module switch must preserve text/focus without table rebuild")
            application.tracking_editor_value_var.set("0.25")
            require(application.commit_tracking_editor(silent=True),
                    "module test draft must be correctable")
            state["valid_module_refresh_before"] = counters["full_refresh"]
            select_module("association")
            application.root.after(100, checked(verify_valid_module_switch))

        def verify_valid_module_switch() -> None:
            require(application.tracking_selected_module == "association" and
                    counters["full_refresh"] == state["valid_module_refresh_before"] + 1,
                    "valid module switch must perform one allowed full refresh")
            select_module("fixed_contract")
            application.root.after(100, checked(verify_read_only_and_lock))

        def verify_read_only_and_lock() -> None:
            selected = application.tracking_selected_parameter
            definition = application.tracking_edits.definitions_by_name[selected]
            require(application.tracking_selected_module == "fixed_contract" and
                    bool(definition.get("read_only")) and
                    str(application.tracking_editor_entry.cget("state")) == "readonly",
                    "fixed-contract parameters must remain read-only")
            set_before = counters["set_parameter"]
            require(application.commit_tracking_editor(silent=True) and
                    counters["set_parameter"] == set_before,
                    "read-only parameter selection must never stage a value")
            fake_client.locked = True
            application.tracking_edits.load_runtime_response(
                fake_client.snapshot(), preserve_pending=True)
            application.update_buttons()
            require(all(str(button.cget("state")) == "disabled"
                        for button in application.tracking_action_buttons),
                    "Benchmark/runtime lock must keep all tracking actions disabled")
            select_module("detection")
            application.root.after(100, checked(verify_locked_navigation))

        def verify_locked_navigation() -> None:
            require(application.tracking_selected_module == "detection",
                    "locked read-only browsing must still allow module navigation")
            select_parameter(parameter_b)
            application.root.after(100, checked(finish_scenario))

        def finish_scenario() -> None:
            require(application.tracking_selected_parameter == parameter_b,
                    "locked semantic no-op must allow parameter navigation")
            fake_client.locked = False
            application.tracking_edits.load_runtime_response(
                fake_client.snapshot(), preserve_pending=True)
            refresh_before = counters["full_refresh"]
            application.cancel_tracking_changes()
            require(application.tracking_edits.pending_count == 0 and
                    counters["full_refresh"] == refresh_before + 1,
                    "cancel must retain its single allowed full refresh")
            require(counters["full_refresh"] <= 5 and
                    counters["commit"] <= 12 and
                    counters["parameter_events"] <= 20 and
                    counters["module_events"] <= 12,
                    "selection/commit/refresh event counts must remain bounded: " +
                    json.dumps(counters, sort_keys=True))
            state["scenario_complete"] = True

        def finish_mainloop() -> None:
            elapsed = time.monotonic() - started
            try:
                require(not errors, errors[0] if errors else "")
                require(state["scenario_complete"],
                        "A13 mainloop scenario did not complete")
                require(elapsed >= 5.0 and counters["heartbeat"] >= 100,
                        "root.after heartbeat must prove a live mainloop for at least five seconds")
            except BaseException:
                errors.append(traceback.format_exc())
            application.root.destroy()

        application.root.after(25, heartbeat)
        application.root.after(150, checked(begin_scenario))
        application.root.after(duration_ms, finish_mainloop)
        application.root.mainloop()
        if errors:
            raise AssertionError("A13 real Tk mainloop failed:\n" + "\n".join(errors))
        print("A13_MAINLOOP_PASS " + json.dumps(counters, sort_keys=True))
        return 0


def run_a16_actual_backend_probe(port: int, duration_ms: int) -> int:
    panel = load_panel_module()
    VALIDATION_ROOT.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(
        prefix="aimer-v123-a16-actual-ui-", dir=VALIDATION_ROOT,
    ) as temp:
        temp_root = Path(temp)
        executable = Path(
            str(PROJECT_ROOT / "build/bin/Release/AIMe.exe")
        )
        runtime_paths = panel.RuntimePaths(
            tool_dir=PANEL_PATH.parent,
            root_dir=executable.parent,
            shared_dir=Path(str(PROJECT_ROOT / "shared/runtime/r1")),
            executable=executable,
            version_id="v1.23-a16-actual-backend",
            data_dir=temp_root / "data",
        )
        with (
            patch.object(panel, "resolve_paths", return_value=runtime_paths),
            patch.object(panel.AIMeControlPanel, "attach_or_start",
                         lambda _self: None),
            patch.object(panel.AIMeControlPanel, "poll_status",
                         lambda _self: None),
            patch.object(panel.AIMeControlPanel, "poll_tracking_parameters",
                         lambda _self: None),
            patch.object(panel.AIMeControlPanel, "poll_benchmark_session",
                         lambda _self: None),
            patch.object(panel.AIMeControlPanel, "drain_queue",
                         lambda _self: None),
        ):
            application = panel.AIMeControlPanel()

        application.root.withdraw()
        application.client = panel.ControlClient(port)
        counters = {"heartbeat": 0, "status": 0, "tracking": 0}
        errors: list[str] = []
        started = time.monotonic()

        def fail(message: str) -> None:
            errors.append(message)
            application.root.after_idle(application.root.destroy)

        def heartbeat() -> None:
            counters["heartbeat"] += 1
            application.root.after(25, heartbeat)

        def poll_actual_backend() -> None:
            try:
                status, status_error = application.client.request(
                    "get_status", timeout=0.8)
                require(status_error is None and isinstance(status, dict),
                        f"actual backend status request failed: {status_error}")
                panel.validate_runtime_status(status)
                application.apply_status(status)
                counters["status"] += 1

                snapshot, snapshot_error = application.client.request(
                    "get_tracking_parameters", timeout=0.8)
                require(snapshot_error is None and isinstance(snapshot, dict),
                        f"actual backend tracking request failed: {snapshot_error}")
                application.tracking_edits.load_runtime_response(
                    snapshot, preserve_pending=True)
                application.update_tracking_parameter_status()
                require(len(snapshot.get("parameters", {})) == 129,
                        "actual backend tracking snapshot must contain 129 parameters")
                counters["tracking"] += 1
            except BaseException:
                fail(traceback.format_exc())
                return
            application.root.after(250, poll_actual_backend)

        def finish_probe() -> None:
            elapsed = time.monotonic() - started
            try:
                require(not errors, errors[0] if errors else "")
                require(elapsed >= 20.0 and counters["heartbeat"] >= 400,
                        "actual-backend UI mainloop must remain responsive for 20 seconds")
                require(counters["status"] >= 50 and counters["tracking"] >= 50,
                        "actual-backend UI must sustain normal status and tracking polling")
                require(application.connected and
                        application.connection_text.get() == "已连接",
                        "actual-backend UI must remain connected")
                require(application.tracking_edits.runtime_revision >= 1,
                        "actual-backend UI must display a valid tracking revision")
            except BaseException:
                errors.append(traceback.format_exc())
            application.root.destroy()

        application.root.report_callback_exception = (
            lambda exc_type, exc_value, exc_traceback:
            fail("".join(traceback.format_exception(
                exc_type, exc_value, exc_traceback)))
        )
        application.root.after(25, heartbeat)
        application.root.after(100, poll_actual_backend)
        application.root.after(duration_ms, finish_probe)
        application.root.mainloop()
        if errors:
            raise AssertionError(
                "A16 actual-backend UI probe failed:\n" + "\n".join(errors)
            )
        print("A16_ACTUAL_UI_PASS " + json.dumps(counters, sort_keys=True))
        return 0


def run_a8_visual_probe(duration_ms: int) -> int:
    panel = load_panel_module()
    VALIDATION_ROOT.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(
        prefix="aimer-v123-a8-visual-", dir=VALIDATION_ROOT,
    ) as temp:
        temp_root = Path(temp)
        executable = temp_root / "AIMe.exe"
        executable.write_bytes(b"test")
        runtime_paths = panel.RuntimePaths(
            tool_dir=PANEL_PATH.parent,
            root_dir=temp_root,
            shared_dir=Path(str(PROJECT_ROOT / "shared/runtime/r1")),
            executable=executable,
            version_id="v1.23 A8 视觉验收",
            data_dir=temp_root / "data",
        )
        with (
            patch.object(panel, "resolve_paths", return_value=runtime_paths),
            patch.object(panel.AIMeControlPanel, "attach_or_start",
                         lambda _self: None),
            patch.object(panel.AIMeControlPanel, "poll_status",
                         lambda _self: None),
            patch.object(panel.AIMeControlPanel, "poll_tracking_parameters",
                         lambda _self: None),
            patch.object(panel.AIMeControlPanel, "poll_benchmark_session",
                         lambda _self: None),
            patch.object(panel.AIMeControlPanel, "drain_queue",
                         lambda _self: None),
        ):
            application = panel.AIMeControlPanel()

        parameters = dict(panel.build_default_tracking_profile(
            application.tracking_manifest).parameters)
        parameters[panel.HEAD_BODY_ADAPTIVE_PARAMETER] = True
        parameters[panel.BODY_ANCHOR_OFFSET_PARAMETER] = 0.22
        profile = panel.tracking_profile_from_parameters(
            application.tracking_manifest,
            parameters,
            source_name="A8 视觉验收",
        )
        application.connected = True
        application.tracking_edits.load_runtime_response({
            "ok": True,
            "revision": 23,
            "manifest_sha256": application.tracking_manifest.sha256,
            "profile_sha256": profile.profile_sha256,
            "parameters": parameters,
            "locked": False,
            "lock": None,
        }, preserve_pending=False)
        application.sync_other_features_from_tracking_snapshot(force=True)
        application.apply_status({
            "running": True,
            "paused": False,
            "tracking_trace_recording": False,
            "target": "ct_head",
            "driver": "A8 FakeRuntime",
            "uptime": 23,
            "game_sensitivity": 1.0,
            "tracking_strength": 1.0,
            "conf_threshold": 0.60,
            "nms_threshold": 0.0,
            "active_aim_region": "body",
            "selected_class_id": 0,
            "body_class_id": 0,
            "head_class_id": 1,
            "head_body_adaptive_enabled": True,
            "candidate_count": 1,
            "lock_state": "locked",
            "track_id": 23,
        })
        application.root.title("AIMe 控制面板 · v1.23 A8 视觉验收")
        application.root.geometry("1120x860+120+80")
        application.notebook.select(0)
        application.root.deiconify()
        application.root.lift()
        application.root.attributes("-topmost", True)
        application.root.after(
            750, lambda: application.root.attributes("-topmost", False))
        application.root.after(duration_ms, application.root.destroy)
        application.root.mainloop()
        return 0


def main() -> int:
    global MAIN_PACKAGE_PATH, MEASUREMENT_PACKAGE_PATH
    panel = load_panel_module()
    VALIDATION_ROOT.mkdir(parents=True, exist_ok=True)
    child_environment = dict(os.environ)
    child_environment["PYTHONDONTWRITEBYTECODE"] = "1"
    child_environment["AIME_V123_VALIDATION_ROOT"] = str(VALIDATION_ROOT)
    try:
        child = subprocess.run(
            [sys.executable, str(Path(__file__).resolve()),
             "--a13-mainloop-child"],
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=10.0,
            check=False,
            env=child_environment,
        )
    except subprocess.TimeoutExpired as exc:
        raise AssertionError(
            "A13 real Tk child exceeded the 10 second hard timeout") from exc
    require(child.returncode == 0 and "A13_MAINLOOP_PASS" in child.stdout,
            "A13 real Tk child failed:\n" + child.stdout + child.stderr)

    def expect_value_error(callback, message: str) -> None:
        try:
            callback()
        except ValueError:
            return
        raise AssertionError(message)

    require(
        tuple((field, label, command) for field, label, command
              in panel.HOTKEY_FIELDS) == (
            ("hotkey_pause", "暂停", "set_hotkey_pause"),
            ("hotkey_resume", "恢复", "set_hotkey_resume"),
            ("hotkey_ct_head", "ct_head", "set_hotkey_ct_head"),
            ("hotkey_t_head", "t_head", "set_hotkey_t_head"),
        ),
        "panel must expose four independent hotkey actions")

    migrated = panel.panel_settings_from_dict({
        "hotkey_pause_toggle": "Mouse5",
        "hotkey_ct_head": "Alt+C",
        "hotkey_t_head": "Alt+V",
    })
    require(migrated.hotkey_pause == "Mouse5",
            "legacy pause toggle must migrate to pause")
    require(migrated.hotkey_resume == panel.HOTKEY_NONE,
            "legacy settings must leave resume unbound")
    require(not hasattr(migrated, "hotkey_pause_toggle"),
            "saved settings schema must remove the legacy toggle field")
    require(not hasattr(panel.panel_settings_from_dict({"backend": "cpu"}),
                        "backend"),
            "legacy backend setting must be ignored by the v1.18 schema")
    legacy_settings = panel.panel_settings_from_dict({
        "model": "legacy.onnx", "model_profile_id": "legacy",
        "capture_crop_size": 640, "external_nms": True,
        "conf_threshold": 0.2, "nms_threshold": 0.9,
    })
    require(not any(hasattr(legacy_settings, field) for field in (
        "model", "model_profile_id", "capture_crop_size", "external_nms",
        "conf_threshold", "nms_threshold")),
        "legacy model, 640, confidence and NMS settings must be ignored")
    persisted_settings = panel.panel_settings_from_dict({
        "tracking_profile_path": str(PROJECT_ROOT / "build/dev/v1.23/data/AIMeTrackingProfile.json"),
        "tracking_profile_sha256": "a" * 64,
        "tracking_profile_name": "远距离参数",
        "benchmark_draft": {
            "scenario": "自定义中文场景",
            "target": "T Head",
            "duration_minutes": "7",
            "map_name": "de_dust2",
            "weapon": "AK-47",
            "distance_m": "42.5",
            "game_fps_cap": "240",
            "resolution": "2048x1536",
            "msaa": "4x",
            "fsr_profile": "关闭",
        },
    })
    require(
        persisted_settings.tracking_profile_sha256 == "A" * 64
        and persisted_settings.tracking_profile_name == "远距离参数",
        "settings must retain normalized tracking profile metadata")
    require(
        persisted_settings.benchmark_draft["scenario"] == "自定义中文场景"
        and persisted_settings.benchmark_draft["duration_minutes"] == "7",
        "settings must retain every Benchmark draft field")
    invalid_payload, invalid_payload_error = panel.ControlClient().request_payload({
        "command": "apply_tracking_parameters", "value": float("nan")})
    require(invalid_payload is None and "无法序列化" in invalid_payload_error,
            "control client must reject non-finite JSON before transport")
    oversized_payload, oversized_payload_error = panel.ControlClient().request_payload({
        "command": "apply_tracking_parameters", "value": "x" * 65536})
    require(oversized_payload is None and "超过大小限制" in oversized_payload_error,
            "control client must enforce the runtime request limit")

    tracking_manifest = panel.load_tracking_manifest(
        panel.resolve_tracking_manifest_path(SOURCE_ROOT))
    v122_settings_before = panel.V122_SETTINGS_PATH.read_bytes()
    v122_profile_before = panel.V122_ACTIVE_PROFILE_PATH.read_bytes()
    with tempfile.TemporaryDirectory(prefix="aimer-v123-migration-") as raw_temp:
        migration_root = Path(raw_temp)
        success_root = migration_root / "success"
        success = panel.initialize_v123_settings(
            settings_path=success_root / "settings.json",
            active_profile_path=success_root / "AIMeTrackingProfile.json",
            v123_manifest=tracking_manifest,
        )
        migrated_profile = panel.load_tracking_profile(
            success_root / "AIMeTrackingProfile.json", tracking_manifest
        )
        old_manifest = panel.load_v122_tracking_manifest(
            panel.V122_TRACKING_MANIFEST_PATH
        )
        old_profile = panel.load_v122_tracking_profile(
            panel.V122_ACTIVE_PROFILE_PATH, old_manifest
        )
        require(
            success.migrated and not success.used_default_fallback
            and not success.error
            and success.settings.target == "ct_head"
            and success.settings.game_sensitivity == 1.0
            and success.settings.tracking_strength == 1.0
            and success.settings.hotkey_pause == "Mouse4"
            and success.settings.hotkey_resume == "Mouse5"
            and success.settings.hotkey_ct_head == "Alt+X"
            and success.settings.hotkey_t_head == "Alt+C"
            and success.settings.tracking_profile_name.endswith("（V1.23迁移）")
            and migrated_profile.profile_sha256
            == "2EBC159C0EF6625C1ED3734391E3A5BC571768D3A132E9F650FD438FCDBA6DC7"
            and len(migrated_profile.parameters) == 129
            and migrated_profile.parameters[
                "selection.body_first_head_fallback_enabled"
            ] is False
            and all(
                migrated_profile.parameters[name] == value
                for name, value in old_profile.parameters.items()
            ),
            "first startup must losslessly migrate the current V1.22 settings/profile",
        )
        persisted_success = json.loads(
            (success_root / "settings.json").read_text(encoding="utf-8")
        )
        require(
            "selection.body_first_head_fallback_enabled" not in persisted_success
            and "control.body_anchor_offset_ratio" not in persisted_success,
            "settings.json must not duplicate tracking configuration truth",
        )
        success_settings_bytes = (success_root / "settings.json").read_bytes()
        success_profile_bytes = (
            success_root / "AIMeTrackingProfile.json"
        ).read_bytes()
        repeated = panel.initialize_v123_settings(
            settings_path=success_root / "settings.json",
            active_profile_path=success_root / "AIMeTrackingProfile.json",
            v123_manifest=tracking_manifest,
            v122_settings_path=migration_root / "must-not-be-read-settings.json",
            v122_profile_path=migration_root / "must-not-be-read-profile.json",
            v122_manifest_path=migration_root / "must-not-be-read-manifest.json",
        )
        require(
            not repeated.migrated and not repeated.used_default_fallback
            and not repeated.error
            and (success_root / "settings.json").read_bytes()
            == success_settings_bytes
            and (success_root / "AIMeTrackingProfile.json").read_bytes()
            == success_profile_bytes,
            "existing V1.23 settings must suppress every repeat migration",
        )

        source_settings = json.loads(
            panel.V122_SETTINGS_PATH.read_text(encoding="utf-8")
        )
        source_profile = json.loads(
            panel.V122_ACTIVE_PROFILE_PATH.read_text(encoding="utf-8")
        )
        invalid_cases: tuple[tuple[str, Any], ...] = (
            ("missing", None),
            (
                "incomplete",
                lambda document: document["parameters"].pop("confidence.high"),
            ),
            (
                "out-of-range",
                lambda document: document["parameters"].__setitem__(
                    "confidence.high", 2.0
                ),
            ),
            (
                "wrong-sha",
                lambda document: document.__setitem__(
                    "profile_sha256", "F" * 64
                ),
            ),
        )
        for case_name, mutate in invalid_cases:
            case_root = migration_root / case_name
            source_root = case_root / "v122-source"
            destination_root = case_root / "v123-destination"
            source_root.mkdir(parents=True)
            candidate_profile = source_root / "AIMeTrackingProfile.json"
            candidate_settings = source_root / "settings.json"
            if mutate is not None:
                profile_document = copy.deepcopy(source_profile)
                mutate(profile_document)
                candidate_profile.write_text(
                    json.dumps(
                        profile_document, ensure_ascii=False, indent=2,
                        allow_nan=False,
                    ) + "\n",
                    encoding="utf-8",
                    newline="\n",
                )
            settings_document = copy.deepcopy(source_settings)
            settings_document["tracking_profile_path"] = str(candidate_profile)
            candidate_settings.write_text(
                json.dumps(
                    settings_document, ensure_ascii=False, indent=2,
                    allow_nan=False,
                ) + "\n",
                encoding="utf-8",
                newline="\n",
            )
            failed = panel.initialize_v123_settings(
                settings_path=destination_root / "settings.json",
                active_profile_path=(
                    destination_root / "AIMeTrackingProfile.json"
                ),
                v123_manifest=tracking_manifest,
                v122_settings_path=candidate_settings,
                v122_profile_path=candidate_profile,
                v122_manifest_path=panel.V122_TRACKING_MANIFEST_PATH,
            )
            fallback_profile = panel.load_tracking_profile(
                destination_root / "AIMeTrackingProfile.json",
                tracking_manifest,
            )
            require(
                not failed.migrated and failed.used_default_fallback
                and bool(failed.error)
                and (destination_root / "settings.json").is_file()
                and fallback_profile.profile_sha256
                == panel.build_default_tracking_profile(
                    tracking_manifest
                ).profile_sha256
                and not list(destination_root.glob(".*.tmp")),
                f"{case_name} V1.22 profile must produce one complete default pair",
            )

        persistence_root = migration_root / "persistence-failure"
        with patch.object(
            panel,
            "persist_tracking_profile_settings_transaction",
            side_effect=panel.TrackingProfileError(
                "synthetic_write_failure", "synthetic write failure"
            ),
        ):
            persistence_failure = panel.initialize_v123_settings(
                settings_path=persistence_root / "settings.json",
                active_profile_path=(
                    persistence_root / "AIMeTrackingProfile.json"
                ),
                v123_manifest=tracking_manifest,
            )
        require(
            persistence_failure.used_default_fallback
            and bool(persistence_failure.error)
            and not (persistence_root / "settings.json").exists()
            and not (persistence_root / "AIMeTrackingProfile.json").exists(),
            "failed migration/default persistence must leave no partial file",
        )
    require(
        panel.V122_SETTINGS_PATH.read_bytes() == v122_settings_before
        and panel.V122_ACTIVE_PROFILE_PATH.read_bytes() == v122_profile_before,
        "migration tests must not modify V1.22 settings or active profile",
    )
    tracking_model = panel.TrackingParameterEditModel(tracking_manifest)
    require(len(panel.TRACKING_MODULES) == 11 and
            len([module for module, _label in panel.TRACKING_MODULES
                 if module != "fixed_contract"]) == 10,
            "tracking diagnostics must expose ten editable modules and one fixed contract")
    require(len(tracking_model.definitions_by_name) == 129,
            "tracking model must initialize the complete parameter manifest")
    require(
        len([definition for definition in tracking_manifest.definitions
             if panel.tracking_effective_module(definition) == "fixed_contract"])
        == 14,
        "all read-only parameters must be grouped under the fixed contract")
    for name, label in {
        "observer.measurement_box_height_reference": "测量框高参考值",
        "observer.measurement_box_height_floor": "测量框高下限",
        "observer.measurement_scale_min": "测量噪声尺度下限",
        "observer.measurement_scale_max": "测量噪声尺度上限",
        "observer.measurement_std_x_base": "X轴基础测量标准差",
        "observer.measurement_std_y_base": "Y轴基础测量标准差",
    }.items():
        definition = tracking_model.definitions_by_name[name]
        require(
            definition["label_zh"] == label
            and not definition["read_only"]
            and panel.tracking_effective_module(definition) == "observer",
            f"{name} must be an editable observer parameter")
    for name in ("control.bandwidth_min", "control.bandwidth_max"):
        definition = tracking_model.definitions_by_name[name]
        require(
            definition["read_only"]
            and not definition["hot_reload"]
            and panel.tracking_effective_module(definition) == "fixed_contract",
            f"{name} must be exposed under the fixed-contract read-only group")
    default_tracking_profile = panel.build_default_tracking_profile(
        tracking_manifest)
    runtime_parameter_response = {
        "ok": True,
        "revision": 12,
        "manifest_sha256": tracking_manifest.sha256,
        "profile_sha256": default_tracking_profile.profile_sha256,
        "parameters": dict(default_tracking_profile.parameters),
        "locked": False,
        "lock": None,
    }
    tracking_model.load_runtime_response(runtime_parameter_response)
    tracking_model.set_parameter_text("association.low_max_cost", "0.56")
    require(tracking_model.pending_count == 1 and
            tracking_model.status_text("association.low_max_cost") == "待应用",
            "parameter edits must remain local drafts until Apply")
    updated_parameters = dict(default_tracking_profile.parameters)
    updated_parameters["association.identity_margin"] = 0.09
    updated_profile = panel.tracking_profile_from_parameters(
        tracking_manifest, updated_parameters, source_name="轮询")
    tracking_model.load_runtime_response({
        **runtime_parameter_response,
        "revision": 13,
        "profile_sha256": updated_profile.profile_sha256,
        "parameters": updated_parameters,
    })
    require(
        tracking_model.draft_parameters["association.low_max_cost"] == 0.56
        and tracking_model.draft_parameters["association.identity_margin"] == 0.09,
        "runtime polling must merge untouched values without overwriting a draft")
    try:
        tracking_model.set_parameter_text("association.low_max_cost", "nan")
    except ValueError:
        pass
    else:
        raise AssertionError("non-finite tracking drafts must be rejected")
    require(tracking_model.status_text("association.low_max_cost") == "错误",
            "invalid tracking drafts must remain visibly marked")
    tracking_model.cancel()
    tracking_model.set_parameter_text("gmc.grid_size", "5")
    tracking_model.set_parameter_text("gmc.features_per_cell", "6")
    require(tracking_model.draft_parameters["gmc.max_features"] == 150,
            "derived GMC capacity must update with its source fields")
    module_reset = tracking_model.parameters_for_reset("association")
    require(module_reset["association.low_max_cost"] ==
            default_tracking_profile.parameters["association.low_max_cost"] and
            module_reset["gmc.grid_size"] == 5,
            "current-module reset must leave other module drafts untouched")
    tracking_model.load_runtime_response({
        **runtime_parameter_response,
        "revision": 14,
    }, preserve_pending=False)
    tracking_model.load_runtime_response({
        **runtime_parameter_response,
        "revision": 15,
        "locked": True,
        "lock": {"session_id": "benchmark-session"},
    })
    require(tracking_model.locked and
            tracking_model.lock["session_id"] == "benchmark-session",
            "runtime lock state must be visible to the diagnostics model")

    normalized = panel.validate_hotkey_set({
        "hotkey_pause": "Mouse5",
        "hotkey_resume": "Ctrl+F9",
        "hotkey_ct_head": "Alt+C",
        "hotkey_t_head": "Alt+V",
    })
    require(normalized["hotkey_resume"] == "Ctrl+F9",
            "four-action hotkeys must normalize independently")
    try:
        panel.validate_hotkey_set({
            "hotkey_pause": "Ctrl+F8",
            "hotkey_resume": "Alt+F8",
            "hotkey_ct_head": "none",
            "hotkey_t_head": "none",
        })
    except ValueError:
        pass
    else:
        raise AssertionError("four actions must reject a shared main key")

    require(panel.select_poll_interval_ms(False, "normal") == 1000,
            "visible panel polling must be 1000 ms")
    require(panel.select_poll_interval_ms(False, "iconic") == 5000,
            "minimized panel polling must be 5000 ms")
    require(panel.select_poll_interval_ms(True, "normal") == 10000,
            "Benchmark-safe polling must be 10000 ms")
    require(panel.BENCHMARK_SESSION_POLL_INTERVAL_MS == 500,
            "Benchmark session projection must refresh every 500 ms")

    expected_preview_commands = {
        "enabled": "set_preview_enabled",
        "show_detections": "set_preview_show_detections",
        "show_active_track": "set_preview_show_active_track",
        "show_raw_aim": "set_preview_show_raw_aim",
        "show_estimated_aim": "set_preview_show_estimated_aim",
        "show_predicted_aim": "set_preview_show_predicted_aim",
        "show_acquisition_range": "set_preview_show_acquisition_range",
        "show_performance": "set_preview_show_performance",
        "show_benchmark_timestamp": "set_preview_show_benchmark_timestamp",
    }
    require(panel.PREVIEW_COMMANDS == expected_preview_commands,
            "preview options must map to the runtime command contract")
    for option, command in expected_preview_commands.items():
        require(panel.preview_command_for(option) == command,
                f"preview option {option} must resolve to {command}")
    try:
        panel.preview_command_for("unknown")
    except KeyError:
        pass
    else:
        raise AssertionError("unknown preview options must be rejected")
    for state, label in {
        "disabled": "已关闭",
        "opening": "正在打开",
        "waiting_frame": "等待首帧",
        "rendering": "正在渲染",
        "error": "错误",
    }.items():
        telemetry = panel.format_preview_telemetry({
            "preview_enabled": state not in {"disabled", "error"},
            "preview_state": state,
            "preview_error": "synthetic preview failure" if state == "error" else "",
        })
        require(f"状态 {label}" in telemetry,
                f"preview lifecycle {state} must have a localized label")
        if state == "error":
            require("synthetic preview failure" in telemetry,
                    "preview_error must remain visible in preview telemetry")

    edit = panel.NumericEditState(1.0, 0.5, 1.5)
    edit.begin_edit()
    for draft in ("1", "1.", "1.3"):
        require(not edit.sync_runtime(0.75),
                f"status polling must not overwrite numeric draft {draft!r}")
    first_revision, first_value = edit.prepare_commit("1.3")
    require(first_value == 1.3, "completed numeric draft must be accepted")
    edit.begin_edit()
    second_revision, second_value = edit.prepare_commit("1.1")
    require(not edit.accept(first_revision, first_value),
            "late response from an older numeric command must be ignored")
    require(edit.accept(second_revision, second_value) and
            edit.confirmed_value == 1.1,
            "newest numeric command response must become the confirmed value")
    edit.begin_edit()
    require(edit.cancel() == 1.1 and not edit.editing,
            "Escape semantics must restore the last confirmed value")

    class Variable:
        def __init__(self) -> None:
            self.value = "same"
            self.set_count = 0

        def get(self) -> str:
            return self.value

        def set(self, value: str) -> None:
            self.value = value
            self.set_count += 1

    variable = Variable()
    panel.AIMeControlPanel.set_if_changed(variable, "same")
    require(variable.set_count == 0,
            "unchanged status text must not trigger a Tk update")
    panel.AIMeControlPanel.set_if_changed(variable, "changed")
    require(variable.set_count == 1,
            "changed status text must update exactly once")

    def status_variable(value=""):
        instance = Variable()
        instance.value = value
        return instance

    cancelled = {"count": 0}
    fake_panel = SimpleNamespace(
        benchmark_mode=False,
        connected=False,
        paused=False,
        status_syncing=False,
        numeric_edits={
            "game_sensitivity": panel.NumericEditState(2.0, 0.001),
            "tracking_strength": panel.NumericEditState(0.5, 0.5, 1.5),
        },
        target_var=status_variable("t_head"),
        game_sensitivity_var=status_variable("2.000"),
        tracking_strength_var=status_variable("0.500"),
        conf_text=status_variable(""),
        nms_text=status_variable(""),
        preview_vars={option: status_variable(
            option not in {"enabled", "show_benchmark_timestamp"})
                      for option in panel.PREVIEW_COMMANDS},
        preview_telemetry_text=status_variable(),
        hotkey_vars={field: status_variable(panel.HOTKEY_NONE)
                     for field, _, _ in panel.HOTKEY_FIELDS},
        connection_text=status_variable(),
        pause_text=status_variable(),
        runtime_text=status_variable(),
        performance_text=status_variable(),
        tracking_text=status_variable(),
        latency_text=status_variable(),
        capture_text=status_variable(),
        optimization_text=status_variable(),
        error_text=status_variable(),
        cancel_hotkey_capture=lambda: cancelled.__setitem__(
            "count", cancelled["count"] + 1),
        set_if_changed=lambda target, value:
            panel.AIMeControlPanel.set_if_changed(target, value),
        update_buttons=lambda: None,
    )
    panel.AIMeControlPanel.apply_status(fake_panel, {
        "running": True,
        "paused": False,
        "tracking_trace_recording": True,
        "target": "ct_head",
        "backend": "gpu",
        "game_sensitivity": 1.0,
        "tracking_strength": 1.25,
        "conf_threshold": 0.6,
        "nms_threshold": 0.4,
        "lock_state": "searching",
        "track_id": 19,
        "candidate_count": 0,
        "track_switch_count": 3,
        "capture_requested_mode": "cs2-window",
        "capture_effective_mode": "primary-center",
        "capture_window_found": True,
        "capture_window_pid": 4321,
        "capture_output_match": False,
        "capture_fallback_reason": "cs2_window_off_selected_output",
        "capture_config_valid": False,
        "capture_mode": "primary-center",
        "capture_crop_width": 320,
        "capture_crop_height": 320,
        "output_index": 0,
        "preview_enabled": False,
        "preview_state": "error",
        "preview_error": "synthetic preview placement failure",
    })
    require(fake_panel.target_var.get() == "ct_head",
            "runtime target must replace a stale saved value")
    require(fake_panel.game_sensitivity_var.get() == "1.000",
            "runtime sensitivity must replace a stale saved value")
    require(fake_panel.tracking_strength_var.get() == "1.250",
            "runtime tracking strength must be shown exactly")
    require(fake_panel.conf_text.get().endswith("高置信度 0.60")
            and fake_panel.nms_text.get() == "关闭（端到端模型）",
            "runtime confidence and disabled external NMS must be read-only")
    require("搜索中" in fake_panel.tracking_text.get()
            and "当前轨迹 0" in fake_panel.tracking_text.get()
            and "上一轨迹 19" in fake_panel.tracking_text.get(),
            "searching must separate the inactive historical Track")
    require("cs2-window → primary-center" in fake_panel.capture_text.get()
            and "PID 4321" in fake_panel.capture_text.get()
            and "输出 不匹配" in fake_panel.capture_text.get()
            and "配置 无效" in fake_panel.capture_text.get()
            and "CS2 窗口不在所选输出" in fake_panel.capture_text.get(),
            "capture status must expose requested/effective mode and fallback truth")
    require(fake_panel.preview_telemetry_text.get().startswith("状态 错误")
            and "synthetic preview placement failure" in
                fake_panel.preview_telemetry_text.get(),
            "preview lifecycle and error telemetry must be localized and visible")
    require(cancelled["count"] == 1,
            "entering Benchmark mode must cancel hotkey recording")

    protected_strength = panel.NumericEditState(1.0, 0.5, 1.5)
    protected_strength.begin_edit()
    protected_panel = SimpleNamespace(
        **{**fake_panel.__dict__,
           "benchmark_mode": False,
           "numeric_edits": {
               "game_sensitivity": panel.NumericEditState(1.0, 0.001),
               "tracking_strength": protected_strength,
           },
           "tracking_strength_var": status_variable("1.")}
    )
    panel.AIMeControlPanel.apply_status(protected_panel, {
        "running": True,
        "tracking_strength": 0.75,
        "game_sensitivity": 1.0,
    })
    require(protected_panel.tracking_strength_var.get() == "1.",
            "polling during edit must preserve an incomplete tracking strength")

    ignored_keys = {0x85, ord("W")}
    candidates = panel.filter_hotkey_capture_triggers(
        [(0x85, "F22", True), (ord("W"), "W", False),
         (ord("K"), "K", False)],
        ignored_keys,
    )
    require([item[1] for item in candidates] == ["K"],
            "keys already held when recording starts must not block a new key")
    panel.filter_hotkey_capture_triggers([(0x85, "F22", True)], ignored_keys)
    require(ignored_keys == {0x85},
            "a released key must leave the ignored set so it can be recorded later")

    blocked = SimpleNamespace(
        benchmark_mode=True,
        benchmark_controls_locked=lambda: True,
        current_settings=lambda: (_ for _ in ()).throw(
            AssertionError("Benchmark mode must not read or send panel settings")),
    )
    panel.AIMeControlPanel.apply_live_settings_sync(blocked)

    runtime_paths = panel.RuntimePaths(
        tool_dir=PANEL_PATH.parent,
        root_dir=SOURCE_ROOT,
        shared_dir=Path(str(PROJECT_ROOT / "shared/runtime/r1")),
        executable=Path(str(PROJECT_ROOT / "build/bin/Release/AIMe.exe")),
        version_id="v1.23",
        data_dir=panel.FIXED_DATA_DIR,
    )
    launcher = SimpleNamespace(paths=runtime_paths)
    with patch.dict(os.environ, {
        "AIME_VERSION": "v1.23",
        "AIME_TRT_RTX_MODEL": str(panel.FIXED_MODEL_PATH),
        "AIME_TRT_RTX_CACHE": str(panel.FIXED_RUNTIME_CACHE_PATH),
    }, clear=False):
        environment = panel.AIMeControlPanel.build_env(launcher)
    require(Path(environment["AIME_TRT_RTX_MODEL"]) == panel.FIXED_MODEL_PATH,
            "panel must launch the only v1.23 model")
    require(Path(environment["AIME_TRT_RTX_CACHE"]) == panel.FIXED_RUNTIME_CACHE_PATH,
            "panel cache must be isolated by the complete model SHA-256")
    require(not hasattr(runtime_contract, "OPENCV_VIDEOIO_FFMPEG_DLL") and
            not hasattr(runtime_contract, "OPENCV_VIDEOIO_BIN"),
            "data-only Benchmark runtime must not require an FFmpeg VideoIO plugin")
    require(str(runtime_contract.OPENCV_RUNTIME_BIN) in environment["PATH"],
            "normal OpenCV runtime DLL discovery must remain available")
    require(panel.AIMeControlPanel.model_path(launcher) == panel.FIXED_MODEL_PATH,
            "panel command model path must be fixed")
    with patch.dict(os.environ, {"AIME_TRT_RTX_MODEL": r"D:\wrong.onnx"}, clear=False):
        try:
            panel.AIMeControlPanel.build_env(launcher)
        except ValueError:
            pass
        else:
            raise AssertionError("panel must reject a stale model environment override")

    valid_status = {
        "model_id": "cs2-v26m-320-mixed",
        "model_path": str(panel.FIXED_MODEL_PATH),
        "model_sha256": "7FFCBB6137AD9993832C58A58046ED32949EE3BEB1E29F5D48BA8CED11D593EF",
        "model_adapter": "EndToEndTopK300",
        "model_contract_sha256": runtime_contract.MODEL_CONTRACT_SHA256,
        "tracking_parameters_sha256": runtime_contract.TRACKING_PARAMETERS_SHA256,
        "model_runtime_cache_path": str(panel.FIXED_RUNTIME_CACHE_PATH),
        "model_input_name": "images", "model_input_dtype": "FLOAT",
        "model_input_shape": [1, 3, 320, 320],
        "model_output_name": "output0", "model_output_dtype": "FLOAT",
        "model_output_shape": [1, 300, 6],
        "model_output_fields": ["x1", "y1", "x2", "y2", "confidence", "class_id"],
        "model_class_remap": [1, 0, 3, 2],
        "model_coordinate_space": "model_320_px_xyxy",
        "model_end_to_end": True, "model_external_nms": False,
        "model_legacy_8400_decoder": False,
    }
    panel.validate_runtime_status(valid_status)
    invalid_status = dict(valid_status, model_class_remap=[0, 1, 2, 3])
    try:
        panel.validate_runtime_status(invalid_status)
    except ValueError:
        pass
    else:
        raise AssertionError("panel must reject a runtime class remap mismatch")
    ready_status = dict(
        valid_status,
        ok=True,
        running=True,
        paused=False,
        tracking_trace_recording=False,
        game_sensitivity=1.0,
        tracking_strength=1.0,
    )

    benchmark_configuration = panel.build_benchmark_configuration(
        scenario="实战观察",
        target="CT Head",
        duration_minutes="30",
        map_name="  de_dust2  ",
        weapon="  AK-47  ",
        distance_m="25.5",
        game_fps_cap="100",
        resolution="2048×1536",
        msaa="4x",
        fsr_profile="关闭",
    )
    require(benchmark_configuration.scenario == "实战观察",
            "Benchmark scenario must preserve the validated Chinese text")
    require(benchmark_configuration.target == "ct_head",
            "Benchmark target label must map to the head class")
    require(benchmark_configuration.duration_sec == 1800,
            "30 Benchmark minutes must map to 1800 seconds")
    require(benchmark_configuration.map_name == "de_dust2" and
            benchmark_configuration.weapon == "AK-47",
            "map and weapon must be trimmed")
    require(benchmark_configuration.distance_m == 25.5,
            "manual distance must remain scene metadata")
    require(benchmark_configuration.resolution == "2048x1536",
            "resolution must normalize to ASCII x")

    require(panel.parse_benchmark_int("duration", "1", 1, 30) == 1 and
            panel.parse_benchmark_int("duration", "30", 1, 30) == 30,
            "Benchmark integer bounds must be inclusive")
    for raw in ("0", "31", "1.5", "not-an-integer"):
        expect_value_error(
            lambda value=raw: panel.parse_benchmark_int(
                "duration", value, 1, 30),
            f"invalid Benchmark duration {raw!r} must be rejected")
    require(panel.parse_benchmark_distance("") is None and
            panel.parse_benchmark_distance("0.1") == 0.1 and
            panel.parse_benchmark_distance("500") == 500.0,
            "manual distance must accept blank and inclusive bounds")
    for raw in ("0.09", "500.1", "nan", "inf", "text"):
        expect_value_error(
            lambda value=raw: panel.parse_benchmark_distance(value),
            f"invalid manual distance {raw!r} must be rejected")
    require(panel.parse_benchmark_int("FPS", "30", 30, 1000) == 30 and
            panel.parse_benchmark_int("FPS", "1000", 30, 1000) == 1000,
            "FPS bounds must be inclusive")
    for raw in ("29", "1001", "100.5", "fps"):
        expect_value_error(
            lambda value=raw: panel.parse_benchmark_int(
                "FPS", value, 30, 1000),
            f"invalid FPS {raw!r} must be rejected")
    for raw, normalized_resolution in (
        ("640x480", "640x480"),
        ("7680X4320", "7680x4320"),
        ("2048 × 1536", "2048x1536"),
    ):
        require(panel.normalize_benchmark_resolution(raw) ==
                normalized_resolution,
                f"resolution {raw!r} must normalize exactly")
    for raw in ("639x480", "640x479", "7681x4320", "7680x4321", "2048"):
        expect_value_error(
            lambda value=raw: panel.normalize_benchmark_resolution(value),
            f"invalid resolution {raw!r} must be rejected")
    require(panel.normalize_benchmark_text("map", "x" * 64) == "x" * 64,
            "64-character Benchmark text must be accepted")
    require(panel.normalize_benchmark_text("map", "   ") == "",
            "blank Benchmark text must normalize to empty")
    expect_value_error(
        lambda: panel.normalize_benchmark_text("map", "x" * 65),
        "65-character Benchmark text must be rejected")
    expect_value_error(
        lambda: panel.normalize_benchmark_text("map", "de\ndust2"),
        "control characters in Benchmark text must be rejected")
    require(panel.normalize_benchmark_scenario("  中文自由场景  ") ==
            "中文自由场景",
            "free-form scenario text must be trimmed and preserved")
    expect_value_error(
        lambda: panel.normalize_benchmark_scenario("x" * 257),
        "overlong free-form scenarios must be rejected")
    expect_value_error(
        lambda: panel.normalize_benchmark_scenario("a\nb"),
        "control characters in free-form scenarios must be rejected")

    benchmark_command = panel.build_benchmark_command(
        Path("pythonw.exe"), Path("AIMeBenchmark.py"),
        benchmark_configuration, "11111111-1111-4111-8111-111111111111")
    require("--record-diagnostic-video" not in benchmark_command,
            "the control panel must never request built-in video recording")
    for flag, value in (
        ("--scenario", "实战观察"),
        ("--target", "ct_head"),
        ("--duration-sec", "1800"),
        ("--warmup-sec", "10"),
        ("--distance", "unspecified"),
        ("--fire-state", "unspecified"),
        ("--benchmark-session-owner", "control_panel"),
        ("--report-root", str(panel.BENCHMARK_REPORT_ROOT)),
    ):
        index = benchmark_command.index(flag)
        require(benchmark_command[index + 1] == value,
                f"Benchmark command must pass {flag}={value}")
    require("--distance-m" in benchmark_command and
            benchmark_command[benchmark_command.index("--distance-m") + 1] ==
            "25.5",
            "manual scene distance must be passed separately")
    no_distance_configuration = panel.BenchmarkConfiguration(
        **{**benchmark_configuration.__dict__, "distance_m": None})
    require("--distance-m" not in panel.build_benchmark_command(
        Path("pythonw.exe"), Path("AIMeBenchmark.py"),
        no_distance_configuration,
        "11111111-1111-4111-8111-111111111111"),
        "blank manual distance must omit --distance-m")

    require(panel.TARGET_OPTIONS == ("ct", "ct_head", "t", "t_head"),
            "A8 must preserve the four exact target choices")
    require(
        tuple(panel.body_aim_height_percent_from_offset(value)
              for value in (0.40, 0.22, 0.00, -0.40)) == (10, 28, 50, 90)
        and tuple(panel.body_anchor_offset_from_height_percent(value)
                  for value in (10, 28, 50, 90)) ==
        (0.40, 0.22, 0.00, -0.40),
        "body aim height must implement the approved top-ratio conversion",
    )
    for invalid_height in ("9", "91", "28.5", "not-a-number"):
        expect_value_error(
            lambda value=invalid_height:
            panel.body_anchor_offset_from_height_percent(value),
            f"invalid body aim height {invalid_height!r} must be rejected",
        )
    require(
        tuple(panel.current_aim_point_label(status) for status in (
            {"active_aim_region": "searching", "selected_class_id": -1},
            {"active_aim_region": "body", "selected_class_id": 0,
             "body_class_id": 0, "head_class_id": 1,
             "head_body_adaptive_enabled": False},
            {"active_aim_region": "head_fallback", "selected_class_id": 1,
             "body_class_id": 0, "head_class_id": 1,
             "head_body_adaptive_enabled": False},
            {"active_aim_region": "body", "selected_class_id": 0,
             "head_body_adaptive_enabled": True},
            {"active_aim_region": "head_fallback", "selected_class_id": 1,
             "head_body_adaptive_enabled": True},
        )) == ("未锁定", "精确身体", "精确头部", "身体优先", "头部回退"),
        "A8 current-aim status must use the five approved labels",
    )

    with tempfile.TemporaryDirectory(
        prefix="aimer-v123-panel-", dir=VALIDATION_ROOT,
    ) as temp:
        temp_root = Path(temp)
        MAIN_PACKAGE_PATH, MEASUREMENT_PACKAGE_PATH = (
            create_analysis_package_fixtures(
                temp_root / "analysis-packages", tracking_manifest
            )
        )
        executable = temp_root / "AIMe.exe"
        executable.write_bytes(b"test")
        runtime_paths = panel.RuntimePaths(
            tool_dir=PANEL_PATH.parent,
            root_dir=temp_root,
            shared_dir=Path(str(PROJECT_ROOT / "shared/runtime/r1")),
            executable=executable,
            version_id="v1.23",
            data_dir=temp_root / "data",
        )
        with (
            patch.object(panel, "resolve_paths", return_value=runtime_paths),
            patch.object(panel.AIMeControlPanel, "attach_or_start",
                         lambda _self: None),
            patch.object(panel.AIMeControlPanel, "poll_status",
                         lambda _self: None),
        ):
            application = panel.AIMeControlPanel()
        try:
            application.root.withdraw()
            application.root.update_idletasks()
            tab_names = tuple(
                application.notebook.tab(tab_id, "text")
                for tab_id in application.notebook.tabs())
            require(tab_names == (
                "运行与状态", "实时预览", "跟踪诊断", "Benchmark",
                "热键与日志"),
                "the real Tk notebook must expose five pages in order")
            require(
                application.other_features_frame.cget("text") == "其它功能"
                and application.head_body_adaptive_checkbutton.cget("text") ==
                "头身自适应"
                and isinstance(application.body_aim_height_scale,
                               panel.ttk.Scale)
                and isinstance(application.body_aim_height_spinbox,
                               panel.ttk.Spinbox)
                and float(application.body_aim_height_scale.cget("from")) == 10.0
                and float(application.body_aim_height_scale.cget("to")) == 90.0
                and application.body_aim_height_var.get() == "28"
                and application.current_aim_point_text.get() == "未锁定"
                and all(str(widget.cget("state")) == "disabled" for widget in (
                    application.head_body_adaptive_checkbutton,
                    application.body_aim_height_scale,
                    application.body_aim_height_spinbox,
                )),
                "A8 must add the approved two controls below Run Control without a tab",
            )
            require(len(application.preview_checkbuttons) == 9 and
                    application.preview_checkbuttons[-1].cget("text") ==
                    "显示 Benchmark 时间戳" and
                    not application.preview_vars[
                        "show_benchmark_timestamp"].get(),
                    "preview page must expose a default-off Benchmark timestamp switch")
            require(application.preview_telemetry_text.get().startswith("状态 已关闭"),
                    "preview page must initialize with the disabled lifecycle state")
            require(isinstance(application.benchmark_scenario_entry,
                               panel.ttk.Entry) and
                    str(application.benchmark_scenario_entry.cget("state")) ==
                    "normal",
                    "scenario must be a free-form Chinese text entry")
            require(isinstance(application.benchmark_duration_spinbox,
                               panel.ttk.Spinbox),
                    "duration must be a ttk Spinbox")
            require(application.benchmark_scenario_var.get() == "实战观察" and
                    application.benchmark_duration_var.get() == "30" and
                    application.benchmark_fps_var.get() == "100" and
                    application.benchmark_resolution_var.get() ==
                    "2048x1536" and
                    application.benchmark_msaa_var.get() == "4x" and
                    application.benchmark_fsr_var.get() == "关闭",
                    "Benchmark controls must use the approved defaults")
            module_rows = application.tracking_module_tree.get_children()
            require(len(module_rows) == 11 and
                    tuple(module_rows) == tuple(
                        module for module, _label in panel.TRACKING_MODULES),
                    "tracking diagnostics must expose all modules in order")
            module_text = tuple(
                application.tracking_module_tree.item(row, "text")
                for row in module_rows)
            require(all(label in text for (_module, label), text in zip(
                panel.TRACKING_MODULES, module_text)),
                    "tracking module navigation must use Chinese labels")
            require(tuple(
                application.tracking_parameter_tree.heading(column, "text")
                for column in ("parameter", "value", "unit", "status")
            ) == ("参数", "当前值", "单位", "状态"),
                    "tracking diagnostics table must expose the approved columns")
            require(tuple(button.cget("text") for button in
                          application.tracking_action_buttons) == (
                              "导入参数", "导入分析包", "导出参数", "应用更改",
                              "取消更改", "恢复默认"),
                    "tracking diagnostics must expose all transaction actions")
            require(all("." not in panel.AIMeControlPanel.tracking_display_label(
                application, definition)
                for definition in tracking_manifest.definitions),
                    "tracking diagnostics must display Chinese labels instead of raw identifiers")
            require(all(callable(getattr(application, method)) for method in (
                "start_benchmark", "stop_benchmark", "open_benchmark_directory",
                "open_benchmark_summary")),
                    "all Benchmark page callbacks must be implemented")

            class FakeTrackingClient:
                def __init__(self) -> None:
                    self.revision = 12
                    self.parameters = dict(default_tracking_profile.parameters)
                    self.locked = False
                    self.apply_requests = []
                    self.conflict_after_next_snapshot = False

                def snapshot(self) -> dict[str, object]:
                    profile = panel.tracking_profile_from_parameters(
                        tracking_manifest, self.parameters,
                        source_name="fake-runtime")
                    return {
                        "ok": True,
                        "revision": self.revision,
                        "manifest_sha256": tracking_manifest.sha256,
                        "profile_sha256": profile.profile_sha256,
                        "parameters": dict(self.parameters),
                        "locked": self.locked,
                        "lock": ({"session_id": "fake-lock"}
                                 if self.locked else None),
                    }

                def request_payload(self, payload, timeout=0.0):
                    del timeout
                    if payload["command"] == "get_tracking_parameters":
                        snapshot = self.snapshot()
                        if self.conflict_after_next_snapshot:
                            self.conflict_after_next_snapshot = False
                            self.revision += 1
                        return snapshot, None
                    if payload["command"] == "apply_tracking_parameters":
                        require(not self.locked,
                                "fake runtime must reject no transaction while unlocked")
                        require(payload["base_revision"] == self.revision,
                                "panel transaction must use the current revision")
                        self.apply_requests.append(copy.deepcopy(payload))
                        self.parameters = dict(payload["parameters"])
                        self.revision += 1
                        response = self.snapshot()
                        response.pop("parameters", None)
                        return response, None
                    raise AssertionError(payload["command"])

            class ImmediateThread:
                def __init__(self, *, target, args=(), daemon=None) -> None:
                    self.target = target
                    self.args = args
                    self.daemon = daemon

                def start(self) -> None:
                    self.target(*self.args)

            fake_tracking_client = FakeTrackingClient()
            application.client = fake_tracking_client
            application.connected = True
            application.tracking_edits.load_runtime_response(
                fake_tracking_client.snapshot(), preserve_pending=False)
            application.sync_other_features_from_tracking_snapshot(force=True)
            application.update_buttons()
            require(
                not application.head_body_adaptive_var.get()
                and application.body_aim_height_var.get() == "28"
                and all(str(widget.cget("state")) == "normal" for widget in (
                    application.head_body_adaptive_checkbutton,
                    application.body_aim_height_scale,
                    application.body_aim_height_spinbox,
                )),
                "connected unlocked A8 controls must reflect the runtime defaults",
            )

            toggle_before = dict(fake_tracking_client.parameters)
            application.head_body_adaptive_var.set(True)
            with patch.object(panel.threading, "Thread", ImmediateThread):
                application.commit_head_body_adaptive()
                application.drain_queue()
            toggle_request = fake_tracking_client.apply_requests[-1]
            require(
                len(toggle_request["parameters"]) == 129
                and {
                    name for name, value in toggle_request["parameters"].items()
                    if value != toggle_before[name]
                } == {panel.HEAD_BODY_ADAPTIVE_PARAMETER}
                and application.head_body_adaptive_var.get()
                and application.tracking_edits.runtime_parameters[
                    panel.HEAD_BODY_ADAPTIVE_PARAMETER] is True
                and application.tracking_edits.pending_count == 0
                and application.tracking_profile_text.get() == "自定义参数",
                "adaptive toggle must patch only one value in a fresh full profile",
            )

            scale_apply_before = len(fake_tracking_client.apply_requests)
            application.begin_body_height_scale_drag()
            for raw_height in ("31.2", "36.7", "42"):
                application.on_body_height_scale_changed(raw_height)
            require(len(fake_tracking_client.apply_requests) == scale_apply_before,
                    "scale motion must remain local before button release")
            with patch.object(panel.threading, "Thread", ImmediateThread):
                application.commit_body_height_scale_drag()
                application.drain_queue()
            require(
                len(fake_tracking_client.apply_requests) == scale_apply_before + 1
                and fake_tracking_client.parameters[
                    panel.BODY_ANCHOR_OFFSET_PARAMETER] == 0.08
                and application.body_aim_height_var.get() == "42",
                "one scale drag must submit exactly one 129-parameter transaction",
            )

            invalid_apply_before = len(fake_tracking_client.apply_requests)
            application.begin_body_height_spinbox_edit()
            application.body_aim_height_var.set("91")
            application.commit_body_height_spinbox_edit()
            require(
                len(fake_tracking_client.apply_requests) == invalid_apply_before
                and application.body_aim_height_var.get() == "42"
                and "参数错误" in application.tracking_operation_text.get(),
                "out-of-range Spinbox input must not reach the runtime",
            )
            application.begin_body_height_spinbox_edit()
            application.body_aim_height_var.set("90")
            with patch.object(panel.threading, "Thread", ImmediateThread):
                application.commit_body_height_spinbox_edit()
                application.drain_queue()
            require(
                fake_tracking_client.parameters[
                    panel.BODY_ANCHOR_OFFSET_PARAMETER] == -0.40
                and application.body_aim_height_var.get() == "90",
                "the Spinbox must accept and persist its inclusive 90% boundary",
            )

            persisted_a8_profile = panel.load_tracking_profile(
                application.active_tracking_profile_path, tracking_manifest)
            persisted_a8_settings = json.loads(
                application.settings_path.read_text(encoding="utf-8"))
            require(
                persisted_a8_profile.parameters[
                    panel.HEAD_BODY_ADAPTIVE_PARAMETER] is True
                and persisted_a8_profile.parameters[
                    panel.BODY_ANCHOR_OFFSET_PARAMETER] == -0.40
                and persisted_a8_profile.profile_sha256 ==
                persisted_a8_settings["tracking_profile_sha256"] ==
                application.settings.tracking_profile_sha256,
                "A8 success must synchronize runtime, profile, SHA and settings",
            )

            fake_tracking_client.parameters = dict(default_tracking_profile.parameters)
            fake_tracking_client.revision += 1
            application.restore_tracking_profile_sync()
            application.tracking_edits.load_runtime_response(
                fake_tracking_client.snapshot(), preserve_pending=False)
            application.sync_other_features_from_tracking_snapshot(force=True)
            require(
                fake_tracking_client.parameters[
                    panel.HEAD_BODY_ADAPTIVE_PARAMETER] is True
                and fake_tracking_client.parameters[
                    panel.BODY_ANCHOR_OFFSET_PARAMETER] == -0.40
                and application.head_body_adaptive_var.get()
                and application.body_aim_height_var.get() == "90",
                "a panel restart must restore both A8 values from the active profile",
            )

            conflict_apply_before = len(fake_tracking_client.apply_requests)
            fake_tracking_client.conflict_after_next_snapshot = True
            application.head_body_adaptive_var.set(False)
            with patch.object(panel.threading, "Thread", ImmediateThread):
                application.commit_head_body_adaptive()
                application.drain_queue()
            require(
                len(fake_tracking_client.apply_requests) == conflict_apply_before
                and application.head_body_adaptive_var.get()
                and "revision" in application.tracking_operation_text.get(),
                "revision conflict must reject the transaction and restore the UI",
            )

            rollback_parameters = dict(fake_tracking_client.parameters)
            rollback_profile_bytes = application.active_tracking_profile_path.read_bytes()
            rollback_settings_bytes = application.settings_path.read_bytes()
            original_replace = panel.os.replace
            failed_settings_replace = {"done": False}

            def fail_settings_replace_once(source, destination):
                if (not failed_settings_replace["done"] and
                        Path(destination).resolve() ==
                        application.settings_path.resolve()):
                    failed_settings_replace["done"] = True
                    raise OSError("synthetic A8 settings persistence failure")
                return original_replace(source, destination)

            application.begin_body_height_spinbox_edit()
            application.body_aim_height_var.set("50")
            with (
                patch.object(panel.os, "replace",
                             side_effect=fail_settings_replace_once),
                patch.object(panel.threading, "Thread", ImmediateThread),
            ):
                application.commit_body_height_spinbox_edit()
                application.drain_queue()
            require(
                failed_settings_replace["done"]
                and fake_tracking_client.parameters == rollback_parameters
                and application.active_tracking_profile_path.read_bytes() ==
                rollback_profile_bytes
                and application.settings_path.read_bytes() == rollback_settings_bytes
                and application.body_aim_height_var.get() == "90",
                "persistence failure must roll back runtime, files and A8 controls",
            )

            fake_tracking_client.locked = True
            application.tracking_edits.load_runtime_response(
                fake_tracking_client.snapshot(), preserve_pending=False)
            application.update_buttons()
            require(all(str(widget.cget("state")) == "disabled" for widget in (
                application.head_body_adaptive_checkbutton,
                application.body_aim_height_scale,
                application.body_aim_height_spinbox,
            )), "Benchmark/runtime lock must disable both A8 controls")
            fake_tracking_client.locked = False
            application.tracking_edits.load_runtime_response(
                fake_tracking_client.snapshot(), preserve_pending=False)
            application.tracking_edits.set_parameter_text(
                "association.low_max_cost", "0.56")
            application.update_buttons()
            require(all(str(widget.cget("state")) == "disabled" for widget in (
                application.head_body_adaptive_checkbutton,
                application.body_aim_height_scale,
                application.body_aim_height_spinbox,
            )), "a diagnostics draft must disable both A8 controls")
            application.tracking_edits.cancel()
            application.update_buttons()

            with (
                patch.object(application, "submit_command", lambda *_args: None),
                patch.object(panel.threading, "Thread", ImmediateThread),
            ):
                application.restore_defaults()
                application.drain_queue()
            require(
                fake_tracking_client.parameters[
                    panel.HEAD_BODY_ADAPTIVE_PARAMETER] is False
                and fake_tracking_client.parameters[
                    panel.BODY_ANCHOR_OFFSET_PARAMETER] == 0.22
                and not application.head_body_adaptive_var.get()
                and application.body_aim_height_var.get() == "28",
                "Restore defaults must atomically close adaptive mode and restore 28%",
            )

            diagnostic_base_revision = fake_tracking_client.revision
            application.tracking_selected_parameter = "association.low_max_cost"
            application.load_tracking_editor()
            application.tracking_editor_value_var.set("0.")
            application.update_buttons()
            require(
                application.tracking_editor_value_var.get() == "0."
                and all(str(widget.cget("state")) == "disabled" for widget in (
                    application.head_body_adaptive_checkbutton,
                    application.body_aim_height_scale,
                    application.body_aim_height_spinbox,
                )),
                "an uncommitted diagnostics draft must remain visible and disable A8",
            )
            application.tracking_editor_value_var.set("0.56")
            require(application.commit_tracking_editor(),
                    "valid table edits must be staged")
            with patch.object(panel.threading, "Thread", ImmediateThread):
                application.apply_tracking_changes()
                application.drain_queue()
            require(fake_tracking_client.revision == diagnostic_base_revision + 1 and
                    application.tracking_edits.pending_count == 0 and
                    application.tracking_profile_text.get() == "自定义参数",
                    "Apply must atomically update runtime, revision and profile state")
            require(application.active_tracking_profile_path.is_file() and
                    panel.load_tracking_profile(
                        application.active_tracking_profile_path,
                        tracking_manifest).profile_sha256 ==
                    fake_tracking_client.snapshot()["profile_sha256"],
                    "successful Apply must persist the active profile")
            exported_profile_path = temp_root / "exported-profile.json"
            application.export_tracking_worker(
                exported_profile_path,
                panel.load_tracking_profile(
                    application.active_tracking_profile_path,
                    tracking_manifest),
            )
            application.drain_queue()
            require(panel.load_tracking_profile(
                exported_profile_path, tracking_manifest).profile_sha256 ==
                    fake_tracking_client.snapshot()["profile_sha256"],
                    "Export must write an importable current profile")

            require(MAIN_PACKAGE_PATH.is_file() and
                    MEASUREMENT_PACKAGE_PATH.is_file(),
                    "A15 analysis packages must exist for the panel entry test")
            main_package_profile = panel.load_tracking_profile(
                MAIN_PACKAGE_PATH, tracking_manifest)
            measurement_package_profile = panel.load_tracking_profile(
                MEASUREMENT_PACKAGE_PATH, tracking_manifest)
            with (
                patch.object(
                    panel.filedialog,
                    "askopenfilename",
                    side_effect=(
                        str(MAIN_PACKAGE_PATH),
                        str(MEASUREMENT_PACKAGE_PATH),
                    ),
                ) as analysis_dialog,
                patch.object(
                    panel,
                    "import_tracking_profile_transaction",
                    wraps=panel.import_tracking_profile_transaction,
                ) as import_transaction,
                patch.object(panel.threading, "Thread", ImmediateThread),
            ):
                application.select_tracking_import(True)
                application.drain_queue()
                require(
                    fake_tracking_client.revision == diagnostic_base_revision + 2
                    and fake_tracking_client.parameters
                    == main_package_profile.parameters
                    and application.tracking_operation_text.get()
                    == "分析包已导入并应用。",
                    "the panel analysis-package entry must import and apply the main package",
                )
                application.select_tracking_import(True)
                application.drain_queue()

            require(
                fake_tracking_client.revision == diagnostic_base_revision + 3
                and fake_tracking_client.parameters
                == measurement_package_profile.parameters,
                "the panel analysis-package entry must apply main then measurement packages",
            )
            require(
                analysis_dialog.call_count == 2
                and all(
                    call.kwargs["title"] == "导入分析包"
                    and call.kwargs["filetypes"][0] == ("分析包", "*.zip")
                    for call in analysis_dialog.call_args_list
                ),
                "the actual analysis-package action must use the ZIP file dialog twice",
            )
            require(
                tuple(
                    call.args[1] for call in import_transaction.call_args_list
                ) == (MAIN_PACKAGE_PATH, MEASUREMENT_PACKAGE_PATH),
                "both one-click imports must use the production profile transaction",
            )
            persisted_analysis_profile = panel.load_tracking_profile(
                application.active_tracking_profile_path, tracking_manifest)
            persisted_analysis_settings = json.loads(
                application.settings_path.read_text(encoding="utf-8")
            )
            require(
                persisted_analysis_profile.profile_sha256
                == measurement_package_profile.profile_sha256
                == fake_tracking_client.snapshot()["profile_sha256"]
                == persisted_analysis_settings["tracking_profile_sha256"]
                == application.settings.tracking_profile_sha256,
                "panel import must keep runtime, active profile, settings file and UI model SHA-256 consistent",
            )
            require(
                application.tracking_profile_text.get()
                == MEASUREMENT_PACKAGE_PATH.stem
                and application.tracking_operation_text.get()
                == "分析包已导入并应用。"
                and application.tracking_edits.pending_count == 0,
                "successful one-click imports must refresh the panel state without pending edits",
            )

            application.tracking_selected_parameter = "association.low_max_cost"
            application.load_tracking_editor()
            application.tracking_editor_value_var.set("0.56")
            require(application.commit_tracking_editor(),
                    "a pending UI draft must be staged before lock rejection")
            draft_names_before = set(application.tracking_edits.pending_names)
            draft_text_before = application.tracking_editor_value_var.get()
            active_bytes_before = application.active_tracking_profile_path.read_bytes()
            settings_bytes_before = application.settings_path.read_bytes()
            fake_tracking_client.locked = True
            application.tracking_edits.load_runtime_response(
                fake_tracking_client.snapshot(), preserve_pending=True)
            application.update_buttons()
            require(all(str(button.cget("state")) == "disabled"
                         for button in application.tracking_action_buttons),
                    "Benchmark/runtime lock must disable every tracking action")
            with patch.object(
                panel.filedialog, "askopenfilename",
                return_value=str(MAIN_PACKAGE_PATH),
            ) as locked_dialog:
                application.select_tracking_import(True)
            require(
                locked_dialog.call_count == 0
                and fake_tracking_client.revision == diagnostic_base_revision + 3
                and set(application.tracking_edits.pending_names)
                == draft_names_before
                and application.tracking_editor_value_var.get()
                == draft_text_before
                and application.active_tracking_profile_path.read_bytes()
                == active_bytes_before
                and application.settings_path.read_bytes()
                == settings_bytes_before
                and "锁定" in application.tracking_operation_text.get(),
                "locked panel import must preserve revision, files and the pending UI draft",
            )
            fake_tracking_client.locked = False
            application.tracking_edits.load_runtime_response(
                fake_tracking_client.snapshot(), preserve_pending=False)
            application.update_buttons()
            application.client = SimpleNamespace(
                request=lambda *_args, **_kwargs: (ready_status, None))
            application.process = object()
            application.benchmark_process = object()
            require(application.process is not application.benchmark_process,
                    "AIMe and Benchmark process handles must be independent")
            application.process = None
            application.benchmark_process = None

            class FakeBenchmarkProcess:
                pid = 4242

                @staticmethod
                def poll():
                    return None

                @staticmethod
                def wait():
                    return 0

            class DeferredThread:
                def __init__(self, *, target, args=(), daemon=None) -> None:
                    self.target = target
                    self.args = args
                    self.daemon = daemon

                def start(self) -> None:
                    pass

            popen_calls = []

            def fake_popen(command, **kwargs):
                popen_calls.append((list(command), dict(kwargs)))
                return FakeBenchmarkProcess()

            application.client = SimpleNamespace(
                request=lambda *_args, **_kwargs: (ready_status, None))
            application.build_env = lambda: {"TEST": "1"}
            benchmark_log = temp_root / "benchmark-process.log"
            with (
                patch.object(panel, "BENCHMARK_PROCESS_LOG_PATH",
                             benchmark_log),
                patch.object(panel.subprocess, "Popen",
                             side_effect=fake_popen),
                patch.object(panel.threading, "Thread", DeferredThread),
            ):
                application.start_benchmark_worker(
                    benchmark_configuration,
                    "11111111-1111-4111-8111-111111111111")
            require(len(popen_calls) == 1,
                    "valid Benchmark preflight must launch one child")
            launched_command, launched_options = popen_calls[0]
            expected_launched_command = panel.build_benchmark_command(
                Path(sys.executable), PANEL_PATH.parent / "AIMeBenchmark.py",
                benchmark_configuration,
                "11111111-1111-4111-8111-111111111111")
            require(launched_command == expected_launched_command,
                    "panel child command must match the validated command")
            require("shell" not in launched_options,
                    "Benchmark child must not use shell command execution")
            require(launched_options["stdout"] is not None and
                    launched_options["stderr"] == panel.subprocess.STDOUT,
                    "Benchmark stdout and stderr must share the fixed log")
            if os.name == "nt":
                expected_flags = (
                    panel.subprocess.CREATE_NEW_PROCESS_GROUP |
                    panel.subprocess.CREATE_NO_WINDOW)
                require((launched_options["creationflags"] & expected_flags) ==
                        expected_flags,
                        "Benchmark child must use a new process group and no window")
            require(benchmark_log.is_file(),
                    "Benchmark child launch must create the fixed process log")
            event_kind, event_payload = application.ui_queue.get_nowait()
            require(event_kind == "benchmark_started" and
                    event_payload["pid"] == 4242,
                    "successful child launch must publish its PID and session")
            application.benchmark_process = None

            custom_draft = {
                "scenario": "中文未知场景 / 特殊:*?",
                "target": "CT Head",
                "duration_minutes": "+7",
                "map_name": "  de_ancient  ",
                "weapon": "  M4A1-S  ",
                "distance_m": "37.50",
                "game_fps_cap": "+240",
                "resolution": "2560 × 1600",
                "msaa": "2x",
                "fsr_profile": "质量",
            }
            draft_variables = {
                "scenario": application.benchmark_scenario_var,
                "target": application.benchmark_target_var,
                "duration_minutes": application.benchmark_duration_var,
                "map_name": application.benchmark_map_var,
                "weapon": application.benchmark_weapon_var,
                "distance_m": application.benchmark_distance_var,
                "game_fps_cap": application.benchmark_fps_var,
                "resolution": application.benchmark_resolution_var,
                "msaa": application.benchmark_msaa_var,
                "fsr_profile": application.benchmark_fsr_var,
            }
            for field, value in custom_draft.items():
                draft_variables[field].set(value)
            application.save_settings()
            require(application.current_benchmark_draft() == custom_draft,
                    "custom Benchmark draft must be persisted before a run")

            session_id = str(uuid.uuid4())
            authorization = panel.write_panel_authorization(
                session_id, data_dir=runtime_paths.data_dir)
            session_configuration = {
                "scenario": "walking",
                "target": "ct_head",
                "resolved_target": "t_head",
                "duration_sec": 120,
                "warmup_sec": 10.0,
                "map_name": "de_dust2",
                "weapon": "AK-47",
                "distance": "unspecified",
                "distance_m": 42.5,
                "faction": "unspecified",
                "fire_state": "unspecified",
                "game_fps_cap": 100.0,
                "resolution": "2048x1536",
                "msaa": "4x",
                "fsr_profile": "disabled",
                "game_sensitivity": 1.0,
                "tracking_strength": 1.0,
            }

            def session_snapshot(
                state: str,
                *,
                owner: str = "control_panel",
                current_session_id: str = session_id,
                run_dir: str = str(temp_root / "run"),
                result: dict | None = None,
            ) -> dict:
                return {
                    "schema": "aimer.v1.23.benchmark-session.v1",
                    "session_id": current_session_id,
                    "owner": owner,
                    "pid": os.getpid(),
                    "state": state,
                    "phase": state,
                    "progress": 0.25,
                    "run_dir": run_dir,
                    "configuration": dict(session_configuration),
                    "timing": {
                        "total_duration_sec": 120.0,
                        "elapsed_sec": 30.0,
                        "remaining_sec": 90.0,
                    },
                    "counts": {
                        "tracking_trace_count": 7,
                        "tracking_trace_dropped_count": 1,
                        "acquisition_trace_count": 8,
                        "acquisition_trace_dropped_count": 2,
                        "raw_input_trace_count": 9,
                        "raw_input_trace_dropped_count": 3,
                    },
                    "distance_counts": {"far": 11, "medium": 12, "near": 13},
                    "mouse_left_state": "pressed",
                    "result": result or {},
                    "stop_requested": False,
                }

            application.connected = True
            application.benchmark_mode = False
            application.preview_vars["show_benchmark_timestamp"].set(True)
            expected_phases = {
                "starting": "正在启动",
                "preflight": "环境检查",
                "warmup": "预热",
                "recording": "采集中",
                "finalizing": "正在收尾",
            }
            for state, label in expected_phases.items():
                application.apply_benchmark_session_poll({
                    "snapshot": session_snapshot(state),
                    "authorization": authorization,
                    "session_error": "",
                    "authorization_error": "",
                    "transient": False,
                })
                require(application.benchmark_stage_text.get() == label,
                        f"session state {state} must map to {label}")
                require(application.benchmark_session_active,
                        f"session state {state} must remain active")
                require(application.benchmark_session_authorized,
                        "matching panel UUID must restore stop permission")
                require(application.preview_vars[
                            "show_benchmark_timestamp"].get(),
                        "Benchmark lifecycle must not change the timestamp switch")
                require(application.current_benchmark_draft() == custom_draft,
                        f"{state} must not overwrite the saved Benchmark draft")
                for widget in (
                    application.start_button,
                    application.stop_button,
                    application.pause_button,
                    application.restart_button,
                    application.default_button,
                    application.target_combo,
                    application.game_sensitivity_entry,
                    application.tracking_strength_entry,
                    application.head_body_adaptive_checkbutton,
                    application.body_aim_height_scale,
                    application.body_aim_height_spinbox,
                    *application.hotkey_action_buttons,
                    *application.preview_checkbuttons,
                    *application.benchmark_input_widgets,
                    application.benchmark_start_button,
                ):
                    require(str(widget.cget("state")) == "disabled",
                            f"{state} must lock every mutable panel control")
                require(str(application.benchmark_stop_button.cget("state")) ==
                        "normal",
                        "authorized active session must allow graceful stop")

            require("场景 walking" in
                    application.benchmark_running_configuration_text.get() and
                    "目标 t_head" in
                    application.benchmark_running_configuration_text.get() and
                    "时长 2 分钟" in
                    application.benchmark_running_configuration_text.get(),
                    "active configuration must project only into the current-run display")
            require(application.benchmark_trace_count_text.get() ==
                    "7（丢弃 1）" and
                    application.benchmark_acquisition_count_text.get() ==
                    "8（丢弃 2）" and
                    application.benchmark_raw_input_count_text.get() ==
                    "9（丢弃 3）",
                    "three Trace families must retain independent drop counts")
            require(application.benchmark_distance_count_text.get() ==
                    "远 11 / 中 12 / 近 13" and
                    application.benchmark_mouse_left_text.get() == "按下",
                    "distance and time-ordered mouse state must be projected")

            with patch.object(
                    panel, "request_benchmark_session_stop") as stop_request:
                application.stop_benchmark_worker(session_id)
            stop_request.assert_called_once_with(
                session_id, data_dir=runtime_paths.data_dir)
            event_kind, event_payload = application.ui_queue.get_nowait()
            require(event_kind == "benchmark_stop_requested" and
                    event_payload["session_id"] == session_id,
                    "authorized stop must use the session protocol")
            with patch.object(
                panel,
                "request_benchmark_session_stop",
                side_effect=panel.BenchmarkSessionError("synthetic stop failure"),
            ):
                application.stop_benchmark_worker(session_id)
            event_kind, event_payload = application.ui_queue.get_nowait()
            require(event_kind == "benchmark_operation_error" and
                    "synthetic stop failure" in event_payload,
                    "stop protocol failures must remain visible")

            application.benchmark_session_active = False
            custom_draft = {
                **custom_draft,
                "scenario": "外部会话开始前的未保存中文草稿",
            }
            application.benchmark_scenario_var.set(custom_draft["scenario"])
            external_snapshot = session_snapshot(
                "warmup", owner="external", current_session_id=str(uuid.uuid4()))
            application.apply_benchmark_session_poll({
                "snapshot": external_snapshot,
                "authorization": None,
                "session_error": "",
                "authorization_error": "",
                "transient": False,
            })
            require(application.benchmark_session_active and
                    not application.benchmark_session_authorized and
                    str(application.benchmark_stop_button.cget("state")) ==
                    "disabled",
                    "external sessions must be visible but read-only")
            require(application.current_benchmark_draft() == custom_draft,
                    "external session configuration must never replace the draft")
            externally_saved = panel.panel_settings_from_dict(json.loads(
                application.settings_path.read_text(encoding="utf-8")))
            require(externally_saved.benchmark_draft == custom_draft,
                    "external session activation must persist the current draft")

            mismatch_snapshot = session_snapshot("recording")
            mismatch_authorization = dict(
                authorization, session_id=str(uuid.uuid4()))
            application.apply_benchmark_session_poll({
                "snapshot": mismatch_snapshot,
                "authorization": mismatch_authorization,
                "session_error": "",
                "authorization_error": "",
                "transient": False,
            })
            require(not application.benchmark_session_authorized and
                    str(application.benchmark_stop_button.cget("state")) ==
                    "disabled",
                    "UUID mismatch must remove stop permission")

            session_path = (
                runtime_paths.data_dir / "benchmark-session.json")
            session_path.parent.mkdir(parents=True, exist_ok=True)
            session_path.write_text(
                json.dumps(session_snapshot("warmup"), ensure_ascii=False),
                encoding="utf-8")
            panel.write_panel_authorization(
                session_id, data_dir=runtime_paths.data_dir)
            application.benchmark_session_worker()
            event_kind, event_payload = application.ui_queue.get_nowait()
            require(event_kind == "benchmark_session",
                    "reopened panel must poll the fixed session file")
            application.apply_benchmark_session_poll(event_payload)
            require(application.benchmark_session_active and
                    application.benchmark_session_authorized and
                    application.benchmark_session_id == session_id,
                    "reopened panel must restore matching UUID authorization")

            session_path.write_text("{broken", encoding="utf-8")
            application.benchmark_session_worker()
            event_kind, event_payload = application.ui_queue.get_nowait()
            require(event_kind == "benchmark_session" and
                    event_payload["session_error"],
                    "corrupt session JSON must be reported")
            application.apply_benchmark_session_poll(event_payload)
            require(not application.benchmark_session_authorized and
                    application.benchmark_stage_text.get() == "失败",
                    "corrupt session data must never retain stop authorization")

            result_root = temp_root / "benchmark" / "v1.23"
            run_dir = result_root / "run-complete"
            run_dir.mkdir(parents=True)
            (run_dir / "summary.md").write_text("summary", encoding="utf-8")
            terminal_result = {
                "status": "complete",
                "end_reason": "duration_completed",
                "final_status": {
                    "status": "complete",
                    "end_reason": "duration_completed",
                },
                "configuration_consistency": {"status": "PASS"},
                "data_sufficiency": {"status": "INCONCLUSIVE"},
                "performance": {"status": "PASS"},
                "tracking_quality": {"status": "INCONCLUSIVE"},
            }
            with patch.object(panel, "BENCHMARK_VERSION_ROOT", result_root):
                application.apply_benchmark_session_poll({
                    "snapshot": session_snapshot(
                        "complete", run_dir=str(run_dir),
                        result=terminal_result),
                    "authorization": authorization,
                    "session_error": "",
                    "authorization_error": "",
                    "transient": False,
                })
                require(application.benchmark_result_status_text.get() ==
                        "完成（duration_completed）" and
                        application.benchmark_result_config_text.get() == "通过" and
                        application.benchmark_result_data_text.get() == "数据不足" and
                        application.benchmark_result_performance_text.get() == "通过" and
                        application.benchmark_result_tracking_text.get() == "数据不足",
                        "terminal session must retain all five result projections")
                require(str(application.benchmark_open_dir_button.cget("state")) ==
                        "normal" and
                        str(application.benchmark_open_summary_button.cget("state")) ==
                        "normal",
                        "validated result and summary paths must be openable")
                require(application.current_benchmark_draft() == custom_draft,
                        "normal completion must preserve every Benchmark input")

                no_summary_dir = result_root / "run-no-summary"
                no_summary_dir.mkdir()
                application.benchmark_output_text.set(str(no_summary_dir))
                application.update_buttons()
                require(str(application.benchmark_open_dir_button.cget("state")) ==
                        "normal" and
                        str(application.benchmark_open_summary_button.cget("state")) ==
                        "disabled",
                        "missing summary.md must disable only the summary action")

                outside_dir = temp_root / "outside-run"
                outside_dir.mkdir()
                application.benchmark_output_text.set(str(outside_dir))
                application.update_buttons()
                require(str(application.benchmark_open_dir_button.cget("state")) ==
                        "disabled" and
                        str(application.benchmark_open_summary_button.cget("state")) ==
                        "disabled",
                        "paths outside the version Benchmark root must be rejected")
                expect_value_error(
                    lambda: panel.validate_benchmark_result_directory(
                        outside_dir, result_root),
                    "directory traversal outside Benchmark root must fail")

            class ExitedBenchmarkProcess:
                @staticmethod
                def poll():
                    return 3

            exited_process = ExitedBenchmarkProcess()
            application.benchmark_process = exited_process
            application.benchmark_session_active = False
            application.ui_queue.put(("benchmark_process_exit", {
                "process": exited_process,
                "session_id": session_id,
                "return_code": 3,
            }))
            application.drain_queue()
            require(application.benchmark_process is None and
                    application.benchmark_result_status_text.get() ==
                    "失败（子进程返回码 3）",
                    "early child exit must be visible and release its handle")
            require(application.current_benchmark_draft() == custom_draft,
                    "child failure must preserve every Benchmark input")
            application.apply_benchmark_session_poll({
                "snapshot": None,
                "authorization": None,
                "session_error": "",
                "authorization_error": "",
                "transient": False,
            })
            require(application.current_benchmark_draft() == custom_draft,
                    "session disappearance must preserve every Benchmark input")
            reloaded_settings = panel.panel_settings_from_dict(json.loads(
                application.settings_path.read_text(encoding="utf-8")))
            require(reloaded_settings.benchmark_draft == custom_draft,
                    "panel restart must restore every persisted Benchmark input")
        finally:
            application.closing = True
            application.root.destroy()

    class ClosingRoot:
        def __init__(self) -> None:
            self.destroy_count = 0
            self.after_count = 0

        def destroy(self) -> None:
            self.destroy_count += 1

        def after(self, *_args) -> None:
            self.after_count += 1

    for active_state in (
        "starting", "preflight", "warmup", "recording", "finalizing",
    ):
        closing_root = ClosingRoot()
        stop_calls = []
        closing_panel = SimpleNamespace(
            closing=False,
            benchmark_mode=False,
            benchmark_session_active=True,
            benchmark_operation_inflight=False,
            benchmark_process_running=lambda: False,
            benchmark_controls_locked=lambda: True,
            status_syncing=False,
            owns_process=True,
            connected=True,
            process=object(),
            root=closing_root,
            cancel_hotkey_capture=lambda: None,
            save_settings=lambda: (_ for _ in ()).throw(
                AssertionError("active Benchmark close must not save settings")),
            stop_worker=lambda *_args: stop_calls.append(active_state),
        )
        panel.AIMeControlPanel.on_close(closing_panel)
        require(closing_root.destroy_count == 1 and not stop_calls and
                closing_root.after_count == 0 and
                not closing_panel.owns_process,
                f"closing during {active_state} must detach without stopping "
                "Benchmark or AIMe")

    source_text = PANEL_PATH.read_text(encoding="utf-8")
    require("ttk.Notebook" in source_text,
            "control panel must expose module pages through ttk.Notebook")
    for page_name in (
            "运行与状态", "实时预览", "跟踪诊断", "Benchmark", "热键与日志"):
        require(page_name in source_text and "notebook.add(page, text=name)" in source_text,
                f"control panel must expose the {page_name} page")
    for forbidden in (
        "conf_scale", "nms_scale", "set_conf_threshold", "set_nms_threshold",
        "build_ui_legacy", "640×640（模型原生，固定）",
    ):
        require(forbidden not in source_text,
                f"control panel must not retain mutable or legacy control {forbidden}")
    for command in expected_preview_commands.values():
        require(command in source_text,
                f"control panel must expose preview command {command}")
    require("preview_telemetry_text" in source_text,
            "control panel must display preview telemetry")
    require("preview_state" in source_text and "preview_error" in source_text,
            "control panel must project preview lifecycle state and explicit errors")
    require("reset_benchmark_inputs" not in source_text and
            "benchmark_scenario_combo" not in source_text and
            "benchmark_scenario_entry" in source_text,
            "Benchmark lifecycle must retain drafts and use a free scenario entry")
    require("benchmark_running_configuration_text" in source_text,
            "external Benchmark configuration requires a separate status projection")
    for required_chinese_text in (
        "状态概览", "连接", "运行环境", "性能", "跟踪", "时延", "采集",
        "GPU 优化", "错误", "启动", "停止", "重新启动", "刷新", "恢复默认值",
        "实时检测与跟踪预览", "全局热键", "录制", "清除", "置信度（只读）",
        "外部 NMS（只读）", "解码 0.25 / 低置信度 0.30 / 高置信度",
        "关闭（端到端模型）", "其它功能", "头身自适应",
        "身体框优先；同一目标身体框不可用时切换到头框",
        "身体瞄点高度（自上而下）",
        "默认 28%：胸部偏上，不到脖子；仅作用于身体框", "当前瞄点",
    ):
        require(required_chinese_text in source_text,
                f"control panel must contain localized text {required_chinese_text}")
    for forbidden_ui_text in (
        'text="Status"', '"Connection"', '"Runtime"', '"Performance"',
        '"Tracking"', '"Latency"', '"Capture"', '"Optimization"',
        'text="Start"', 'text="Stop"', 'text="Restart"', 'text="Refresh"',
        'text="Restore defaults"', 'text="Target"', 'text="Game sensitivity"',
        'text="Backend"', 'text="Tracking strength"',
        'text="Real-time detection and tracking preview"',
        'text="Global hotkeys"', 'text="Record"', 'text="Clear"',
        'text="Capture size"', 'text="Confidence (read-only)"',
        'text="External NMS (read-only)"', "preview disabled",
        "active track", "last track", "infer actual", "self-test",
    ):
        require(forbidden_ui_text not in source_text,
                f"control panel must not retain English UI text {forbidden_ui_text}")
    require("只监听、不拦截原始输入" not in source_text,
            "removed explanatory sentence must not remain in the UI")
    require("for column in range(4)" in source_text,
            "four hotkey actions must use one four-column row")
    require("--backend" not in source_text and "--gpu-execution-mode" not in source_text,
            "v1.18 panel must expose only the fixed TensorRT RTX FP16 backend")
    for script_name in ("LaunchAIMeControlPanel.cmd", "RunAIMeBenchmark.cmd"):
        script = (SOURCE_ROOT / "tools" / script_name).read_text(encoding="utf-8")
        require("RunAIMeTool.ps1" in script,
                f"{script_name} must use the shared bundled-runtime launcher")
        require("LocalAppData" not in script and "D:\\\\almer" not in script,
                f"{script_name} must not rely on the old installation")
    runtime_launcher = (SOURCE_ROOT / "tools" / "RunAIMeTool.ps1").read_text(encoding="utf-8")
    require("pythonw.exe" in runtime_launcher and "shared\\\\runtime" in runtime_launcher,
            "panel must use the bundled interpreter")
    require(panel.FIXED_MODEL_PATH.is_file(), "relocated fixed model must exist")

    print("Control panel tests passed.")
    return 0


if __name__ == "__main__":
    if "--a13-mainloop-child" in sys.argv:
        raise SystemExit(run_a13_mainloop_child(5200))
    if "--a13-responding-probe" in sys.argv:
        raise SystemExit(run_a13_mainloop_child(20500))
    if "--a8-visual-probe" in sys.argv:
        raise SystemExit(run_a8_visual_probe(120000))
    if "--a16-actual-backend-probe" in sys.argv:
        probe_index = sys.argv.index("--a16-actual-backend-probe")
        require(len(sys.argv) > probe_index + 1,
                "A16 actual-backend probe requires a control port")
        raise SystemExit(run_a16_actual_backend_probe(
            int(sys.argv[probe_index + 1]), 20500))
    raise SystemExit(main())
