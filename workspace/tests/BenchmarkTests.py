from __future__ import annotations

import csv
import importlib.util
import io
import json
import shutil
import sys
import subprocess
import tempfile
import threading
import time
import uuid
import os
import re
import zipfile
from pathlib import Path

PROJECT_ROOT = Path(__file__).resolve().parents[2]
from types import SimpleNamespace
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
MODULE_PATH = ROOT / "tools" / "AIMeBenchmark.py"
sys.path.insert(0, str(MODULE_PATH.parent))
SPEC = importlib.util.spec_from_file_location("aimer_benchmark", MODULE_PATH)
if SPEC is None or SPEC.loader is None:
    raise RuntimeError(f"cannot load {MODULE_PATH}")
BENCHMARK = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = BENCHMARK
SPEC.loader.exec_module(BENCHMARK)


def make_record(record_id: int, track_id: int, *, active: bool = True) -> dict[str, object]:
    return BENCHMARK.enrich_trace_record({
        "session_id": 1,
        "record_id": record_id,
        "sequence_id": record_id * 2,
        "generation": 1,
        "event_type": "acquired" if record_id == 1 else "sample",
        "end_reason": "",
        "target_name": "ct_head",
        "algorithm_revision": "v1.14-gmc-recoil-compensated-servo",
        "requested_target_class_id": 1,
        "effective_target_family": "ct",
        "head_body_adaptive_enabled": False,
        "body_aim_top_ratio": 0.28,
        "allowed_class_mask": 2,
        "body_class_id": 0,
        "head_class_id": 1,
        "active_aim_region": "head" if track_id > 0 else "none",
        "aim_region_switch_reason": "legacy_exact",
        "aim_anchor_revision": 1,
        "aim_region_switch_count": 0,
        "body_candidate_count": 0,
        "head_candidate_count": 1 if track_id > 0 else 0,
        "paired_person_count": 0,
        "ambiguous_pair_count": 0,
        "has_target": track_id > 0,
        "lock_state": "locked" if active else "searching",
        "track_id": track_id,
        "track_observations": record_id,
        "candidate_count": 1 if track_id > 0 else 0,
        "selected_tracklet_id": track_id,
        "previous_tracklet_id": 0,
        "selection_state": "locked_clear" if track_id > 0 else "searching",
        "selection_reason": "initial_acquire" if record_id == 1 else "none",
        "selected_target_visible": track_id > 0,
        "identity_ambiguous": False,
        "occlusion_detected": False,
        "occluder_tracklet_id": 0,
        "successor_anchor_x": 0.0,
        "successor_anchor_y": 0.0,
        "successor_distance_px": 0.0,
        "visible_tracklet_count": 1 if track_id > 0 else 0,
        "retained_tracklet_count": 1 if track_id > 0 else 0,
        "observed_this_frame": track_id > 0,
        "coasting": False,
        "rate_limited": False,
        "acceleration_limited": False,
        "global_motion_valid": track_id > 0,
        "global_motion_mode": "partial_affine" if track_id > 0 else "invalid",
        "global_motion_ms": 1.25 if track_id > 0 else 0.0,
        "local_target_velocity_x": 120.0,
        "local_target_velocity_y": 0.0,
        "mixed_velocity_x": 125.0,
        "mixed_velocity_y": 0.0,
        "frame_dt_ms": 12.5,
        "presentation_time_ms": record_id * 12.5,
        "target_age_ms": 8.0,
        "raw_error_x": 40.0 - record_id,
        "raw_error_y": 2.0,
        "estimated_error_x": 40.0 - record_id,
        "estimated_error_y": 2.0,
        "target_velocity_x": 120.0,
        "target_velocity_y": 0.0,
        "nis_x": 1.0,
        "nis_y": 1.0,
        "maneuver_x": False,
        "maneuver_y": False,
        "velocity_confidence": 1.0,
        "velocity_confidence_x": 1.0,
        "velocity_confidence_y": 1.0,
        "first_command_delay_ms": 5.0,
        "box_width": 30.0,
        "box_height": 40.0 if track_id > 0 else 0.0,
        "detection_confidence": 0.82,
        "selected_class_id": 1,
        "raw_box_center_x": 330.0,
        "raw_box_center_y": 318.0,
        "raw_box_width": 30.0,
        "raw_box_height": 40.0 if track_id > 0 else 0.0,
        "filtered_box_center_x": 329.0,
        "filtered_box_center_y": 318.0,
        "filtered_box_width": 30.0,
        "filtered_box_height": 40.0 if track_id > 0 else 0.0,
        "raw_aim_point_x": 330.0,
        "raw_aim_point_y": 318.0,
        "filtered_aim_point_x": 329.0,
        "filtered_aim_point_y": 318.0,
        "final_aim_point_x": 328.5,
        "final_aim_point_y": 318.0,
        "game_sensitivity": 1.0,
        "tracking_strength": 1.0,
        "emitted_mouse_x": 1.0,
        "emitted_mouse_y": 0.0,
        "assist_state": "active" if active and track_id > 0 else "idle",
    })


def main() -> None:
    benchmark_source = MODULE_PATH.read_text(encoding="utf-8")
    runtime_control_source = (ROOT / "src" / "RuntimeControl.cpp").read_text(
        encoding="utf-8")
    for forbidden in (
        "set_conf_threshold", "set_nms_threshold",
        "--conf-threshold", "--nms-threshold",
        "--head-body-adaptive", "--body-aim-height",
    ):
        assert forbidden not in benchmark_source
        assert forbidden not in runtime_control_source
    assert benchmark_source.count("subprocess.run(") == 1
    assert benchmark_source.count("run_hidden_subprocess(") == 5
    shared_aim_region_fields = (
        "target_name", "algorithm_revision", "requested_target_class_id",
        "effective_target_family", "head_body_adaptive_enabled",
        "body_aim_top_ratio", "allowed_class_mask", "body_class_id",
        "head_class_id", "selected_class_id", "active_aim_region",
        "aim_region_switch_reason", "aim_anchor_revision",
        "aim_region_switch_count", "body_candidate_count",
        "head_candidate_count", "paired_person_count",
        "ambiguous_pair_count",
    )
    for fields in (
        BENCHMARK.CSV_FIELDS,
        BENCHMARK.TRACE_FIELDS,
        BENCHMARK.ACQUISITION_FIELDS,
        BENCHMARK.SELECTION_CANDIDATE_FIELDS,
    ):
        assert len(fields) == len(set(fields))
        assert all(field in fields for field in shared_aim_region_fields)
        assert [fields.index(field) for field in shared_aim_region_fields] == (
            sorted(fields.index(field) for field in shared_aim_region_fields)
        )
    selection_diagnostic_fields = (
        "detection_role", "person_tracklet_id", "paired", "pair_cost",
        "pair_ambiguous", "active_region_candidate",
    )
    assert all(
        field in BENCHMARK.SELECTION_CANDIDATE_FIELDS
        for field in selection_diagnostic_fields
    )
    normalized_config = BENCHMARK.runtime_config({
        "target": "ct_head",
        "algorithm_revision": BENCHMARK.AIM_REGION_ALGORITHM_REVISION,
        "head_body_adaptive_enabled": "false",
        "body_aim_top_ratio": "0.280000",
        "tracking_config_revision": "7",
        "tracking_profile_sha256": "ab" * 32,
    })
    assert normalized_config["head_body_adaptive_enabled"] is False
    assert normalized_config["body_aim_top_ratio"] == 0.28
    assert normalized_config["tracking_config_revision"] == 7
    assert normalized_config["tracking_profile_sha256"] == "AB" * 32
    assert BENCHMARK.configs_equal(normalized_config, dict(normalized_config))
    changed_config = dict(normalized_config, body_aim_top_ratio=0.29)
    assert not BENCHMARK.configs_equal(normalized_config, changed_config)
    changed_config = dict(
        normalized_config, head_body_adaptive_enabled=True)
    assert not BENCHMARK.configs_equal(normalized_config, changed_config)
    assert BENCHMARK.trace_config_matches_start({
        "target_name": "ct_head",
        "algorithm_revision": BENCHMARK.AIM_REGION_ALGORITHM_REVISION,
        "head_body_adaptive_enabled": False,
        "body_aim_top_ratio": 0.28,
    }, normalized_config)
    assert not BENCHMARK.trace_config_matches_start({
        "head_body_adaptive_enabled": True,
    }, normalized_config)

    def assert_hidden_helper_call(run_mock: object) -> None:
        call = run_mock.call_args
        assert call is not None
        kwargs = call.kwargs
        assert kwargs["shell"] is False
        startupinfo = kwargs["startupinfo"]
        assert startupinfo.dwFlags & BENCHMARK.subprocess.STARTF_USESHOWWINDOW
        assert startupinfo.wShowWindow == BENCHMARK.subprocess.SW_HIDE
        assert kwargs["creationflags"] & BENCHMARK.subprocess.CREATE_NO_WINDOW

    with patch.object(
        BENCHMARK.subprocess,
        "run",
        return_value=BENCHMARK.subprocess.CompletedProcess(
            ["powershell"], 0, stdout="4321\n"),
    ) as run_mock:
        assert BENCHMARK.locate_aimer_pid() == 4321
        assert_hidden_helper_call(run_mock)

    with patch.object(
        BENCHMARK.subprocess,
        "run",
        return_value=BENCHMARK.subprocess.CompletedProcess(
            ["tasklist"], 0, stdout="AIMe.exe  4321 Console  1 100 K\n"),
    ) as run_mock:
        assert BENCHMARK.is_process_running("AIMe.exe") is True
        assert_hidden_helper_call(run_mock)

    with patch.object(
        BENCHMARK.subprocess,
        "run",
        return_value=BENCHMARK.subprocess.CompletedProcess(
            ["nvidia-smi"], 0, stdout="37, 2048\n"),
    ) as run_mock:
        assert BENCHMARK.sample_nvidia() == {
            "gpu_util_percent": "37",
            "gpu_memory_mb": "2048",
        }
        assert_hidden_helper_call(run_mock)

    class TimedOutProcess:
        pid = 4321

        def wait(self, timeout: float) -> None:
            raise subprocess.TimeoutExpired("AIMe.exe", timeout)

    class ShutdownClient:
        def request(self, command: str, timeout: float) -> dict[str, bool]:
            assert command == "shutdown"
            assert timeout == 0.5
            return {"ok": True}

    with patch.object(
        BENCHMARK.subprocess,
        "run",
        return_value=BENCHMARK.subprocess.CompletedProcess(
            ["taskkill"], 0, stdout=""),
    ) as run_mock:
        managed = BENCHMARK.ManagedProcess(
            process=TimedOutProcess(), log_handle=io.StringIO(), pump_threads=[])
        BENCHMARK.graceful_stop(ShutdownClient(), managed)
        assert_hidden_helper_call(run_mock)

    class SettingsClient:
        def __init__(self) -> None:
            self.commands: list[tuple[str, object]] = []

        def request(
            self, command: str, value: object = None, timeout: float = 0.0,
        ) -> dict[str, object]:
            self.commands.append((command, value))
            return {"ok": True}

    settings_client = SettingsClient()
    BENCHMARK.apply_live_settings(settings_client, SimpleNamespace(
        target="current", resolved_target="ct_head",
        game_sensitivity=1.0, tracking_strength=1.0,
    ))
    assert settings_client.commands == [
        ("set_game_sensitivity", 1.0),
        ("set_tracking_strength", 1.0),
    ]

    with patch.object(sys, "argv", [
        str(MODULE_PATH), "--scenario", "angle_hold",
    ]):
        compatible_args = BENCHMARK.parse_args()
    assert compatible_args.scenario == "angle_hold"
    assert compatible_args.scenario_kind == "angle_hold"
    assert re.fullmatch(
        r"angle_hold-[0-9a-f]{12}", compatible_args.scenario_slug)
    assert compatible_args.distance_m is None
    assert compatible_args.benchmark_session_owner == "external"
    assert compatible_args.benchmark_session_id == ""
    with patch.object(sys, "argv", [
        str(MODULE_PATH), "--distance-m", "25.5",
    ]):
        configured_args = BENCHMARK.parse_args()
    assert configured_args.distance_m == 25.5
    assert configured_args.scenario == "实战观察"
    assert configured_args.scenario_kind == "live_observational"
    configured_args.resolved_target = "t_head"
    session_configuration = BENCHMARK.benchmark_session_configuration(
        configured_args)
    assert session_configuration["scenario"] == "实战观察"
    assert session_configuration["scenario_kind"] == "live_observational"
    assert session_configuration["scenario_slug"] == (
        configured_args.scenario_slug)
    assert session_configuration["target"] == "current"
    assert session_configuration["resolved_target"] == "t_head"
    assert session_configuration["duration_sec"] == (
        BENCHMARK.DEFAULT_DURATION_SEC)
    assert session_configuration["warmup_sec"] == 10.0
    assert session_configuration["distance_m"] == 25.5
    assert session_configuration["resolution"] == "2048x1536"
    assert session_configuration["msaa"] == "4x"
    assert session_configuration["fsr_profile"] == "disabled"
    assert "diagnostic_recording" not in session_configuration
    special_scenarios = (
        "中文自由场景",
        "x" * BENCHMARK.MAX_SCENARIO_LENGTH,
        r"..\..\CON: *? <自由场景>",
    )
    for scenario in special_scenarios:
        normalized = BENCHMARK.normalize_scenario_text(scenario)
        slug = BENCHMARK.build_scenario_slug(normalized)
        assert normalized == scenario
        assert re.fullmatch(
            r"[a-z0-9][a-z0-9_-]{0,47}-[0-9a-f]{12}", slug)
        assert all(token not in slug for token in ("..", "\\", "/", ":"))
    assert BENCHMARK.classify_scenario("未知专项测试") == "general"
    for invalid_scenario in ("", "   ", "line\nbreak", "x" * 257):
        try:
            BENCHMARK.normalize_scenario_text(invalid_scenario)
        except ValueError:
            pass
        else:
            raise AssertionError(
                f"invalid scenario must be rejected: {invalid_scenario!r}")
    assert BENCHMARK.tracking_quality_verdict(
        "general", True, True, True) == "PASS"
    assert BENCHMARK.tracking_quality_verdict(
        "general", True, False, True) == "FAIL"
    assert BENCHMARK.tracking_quality_verdict(
        "live_observational", True, True, True) == "INCONCLUSIVE"
    assert BENCHMARK.session_distance_counts([
        {"has_target": True, "box_height": 26.0},
        {"has_target": True, "box_height": 26.001},
        {"has_target": True, "box_height": 101.999},
        {"has_target": True, "box_height": 102.0},
        {"has_target": False, "box_height": 200.0},
    ]) == {"far": 1, "medium": 2, "near": 1}
    assert BENCHMARK.current_left_button_state([
        {"record_id": 3, "raw_input_time_ms": 30.0,
         "raw_input_left_up": True},
        {"record_id": 1, "raw_input_time_ms": 10.0,
         "raw_input_left_down": True},
        {"record_id": 2, "raw_input_time_ms": 20.0},
    ]) == "released"
    terminal_result = BENCHMARK.benchmark_session_terminal_result(
        {
            "config_valid": True,
            "data_sufficiency": {"performance": True},
            "verdicts": {
                "CONFIG_VALID": "PASS",
                "DATA_SUFFICIENT": "PASS",
                "PERFORMANCE_PASS": "PASS",
                "TRACKING_QUALITY_PASS": "INCONCLUSIVE",
            },
        },
        Path(str(PROJECT_ROOT / "build/dev/v1.23/benchmarks/synthetic")),
        "complete",
        "duration_completed",
    )
    assert {
        "final_status", "configuration_consistency", "data_sufficiency",
        "performance", "tracking_quality",
    }.issubset(terminal_result)
    assert "recording_integrity" not in terminal_result
    assert terminal_result["configuration_consistency"]["status"] == "PASS"
    assert terminal_result["tracking_quality"]["status"] == "INCONCLUSIVE"
    with patch.object(sys, "argv", [
        str(MODULE_PATH),
        "--benchmark-session-owner", "control_panel",
        "--benchmark-session-id", "01234567-89ab-cdef-0123-456789abcdef",
    ]):
        panel_session_args = BENCHMARK.parse_args()
    assert panel_session_args.benchmark_session_owner == "control_panel"
    assert panel_session_args.benchmark_session_id == (
        "01234567-89ab-cdef-0123-456789abcdef")
    with patch.object(sys, "argv", [
        str(MODULE_PATH), "--distance-m", "500.1",
    ]):
        try:
            BENCHMARK.parse_args()
        except SystemExit as exc:
            assert exc.code == 2
        else:
            raise AssertionError("out-of-range --distance-m must fail")

    idle = [make_record(index, 0, active=False) for index in range(1, 101)]
    tracked = [make_record(index, 7) for index in range(101, 221)]
    tracked[-1]["end_reason"] = "stop"
    combined = idle + tracked

    aim_region_rows: list[dict[str, object]] = []
    for index, (region, switch_count, ambiguous_count) in enumerate((
        ("body", 10, 0),
        ("head", 11, 1),
        ("head", 11, 0),
        ("body", 12, 2),
    ), start=1):
        aim_row = make_record(index, 70 + index)
        aim_row.update({
            "algorithm_revision": BENCHMARK.AIM_REGION_ALGORITHM_REVISION,
            "head_body_adaptive_enabled": True,
            "allowed_class_mask": 3,
            "selected_class_id": 0 if region == "body" else 1,
            "active_aim_region": region,
            "aim_region_switch_reason": (
                "body_recovered" if region == "body" else "body_missing"),
            "aim_anchor_revision": index,
            "aim_region_switch_count": switch_count,
            "body_candidate_count": 1,
            "head_candidate_count": 1,
            "paired_person_count": 1,
            "ambiguous_pair_count": ambiguous_count,
        })
        aim_region_rows.append(aim_row)
    aim_acquisition_rows = [dict(row) for row in aim_region_rows]
    aim_diagnostics = BENCHMARK.build_aim_region_diagnostics(
        aim_region_rows,
        aim_acquisition_rows,
        BENCHMARK.AIM_REGION_ALGORITHM_REVISION,
        switch_counter_baseline=9,
    )
    assert aim_diagnostics["available"] is True
    assert aim_diagnostics["record_schema_complete"] is True
    assert aim_diagnostics["tracking_body_frame_count"] == 2
    assert aim_diagnostics["tracking_head_fallback_frame_count"] == 2
    assert aim_diagnostics["acquisition_body_frame_count"] == 2
    assert aim_diagnostics["acquisition_head_fallback_frame_count"] == 2
    assert aim_diagnostics["aim_region_switch_count"] == 3
    assert aim_diagnostics["ambiguous_pair_count"] == 3
    assert aim_diagnostics["ambiguous_pair_frame_count"] == 2
    legacy_diagnostics = BENCHMARK.build_aim_region_diagnostics(
        [dict(aim_region_rows[0], algorithm_revision="historical-legacy")],
        [],
        "historical-legacy",
    )
    assert legacy_diagnostics["available"] is False
    assert legacy_diagnostics["status"] == "LEGACY_NOT_REINTERPRETED"
    assert legacy_diagnostics["tracking_body_frame_count"] == 0
    aim_summary_metadata = {
        "elapsed_sec": 60.0,
        "version": "v1.23",
        "algorithm_revision": BENCHMARK.AIM_REGION_ALGORITHM_REVISION,
        "aim_region_switch_counter_baseline": 9,
        "tracking_trace_dropped_count": 0,
    }
    aim_summary = BENCHMARK.build_summary(
        [], aim_region_rows, aim_summary_metadata,
        acquisition_rows=aim_acquisition_rows)
    assert "身体帧 / 头部回退帧（Tracking）：`2 / 2`" in aim_summary
    assert "区域切换 / 歧义配对观测 / 歧义帧：`3 / 3 / 2`" in (
        aim_summary)
    assert aim_summary_metadata["verdicts"][
        "TRACKING_QUALITY_PASS"] == "INCONCLUSIVE"

    assert BENCHMARK.tracking_rows_only(combined) == tracked
    assert BENCHMARK.observed_active_rows(combined) == tracked
    episodes = BENCHMARK.build_tracking_episodes(combined)
    assert len(episodes) == 1
    assert episodes[0]["sample_count"] == len(tracked)
    assert episodes[0]["end_reason"] == "stop"
    assert episodes[0]["radial_error_px_p50"] > 0.0

    valid_only_summary = BENCHMARK.build_summary(
        [],
        combined,
        {
            "elapsed_sec": 60.0,
            "version": "v1.14",
            "tracking_trace_dropped_count": 0,
        },
    )
    assert "tracking_trace rows / valid / active observed" in valid_only_summary
    assert "220 / 120 / 120" in valid_only_summary
    assert "轴向误差符号翻转诊断" in valid_only_summary
    assert "控制超调" in valid_only_summary
    assert "首次有效位置命令延迟" in valid_only_summary
    assert "速度置信度达到0.25/0.50" in valid_only_summary
    assert "变向到鼠标命令正确反向" in valid_only_summary
    assert "20px扰动恢复至2px内" in valid_only_summary
    assert "GMC valid / elapsed p50 / p95" in valid_only_summary
    assert "Benchmark 只保存数据与报告" in valid_only_summary
    assert "SID/SEQ/CAP/PTS" in valid_only_summary
    assert "鼠标左键输入" in valid_only_summary
    assert "不得称为子弹数、射击次数、命中或纯人工输入" in valid_only_summary

    acquisition_rows = [
        {
            "session_id": 1,
            "record_id": 1,
            "sequence_id": 501,
            "generation": 1,
            "capture_sequence": 41,
            "target_name": "ct_head",
            "selected_class_id": -1,
            "presentation_time_ms": 100.0,
            "inference_start_time_ms": 101.0,
            "inference_completed_time_ms": 104.0,
            "tracking_completed_time_ms": 104.5,
            "snapshot_publish_time_ms": 105.0,
            "control_publish_time_ms": -1.0,
            "raw_candidate_count": 25,
            "preferred_class_max_raw_confidence": 0.42,
            "preferred_class_above_threshold_count": 0,
            "pre_nms_candidate_count": 0,
            "post_nms_candidate_count": 0,
            "tracker_candidate_count": 0,
            "initial_lock_radius_rejected": False,
            "successor_gate_rejected": False,
            "tracker_accepted": False,
            "new_track_acquired": False,
            "track_established": False,
            "control_published": False,
            "track_id": 0,
            "lock_state": "searching",
            "rejection_reason": "no_target_score_above_threshold",
        },
        {
            "session_id": 1,
            "record_id": 2,
            "sequence_id": 502,
            "generation": 1,
            "capture_sequence": 42,
            "target_name": "ct_head",
            "selected_class_id": 1,
            "presentation_time_ms": 112.5,
            "inference_start_time_ms": 113.0,
            "inference_completed_time_ms": 116.0,
            "tracking_completed_time_ms": 116.5,
            "snapshot_publish_time_ms": 117.0,
            "control_publish_time_ms": 118.0,
            "raw_candidate_count": 30,
            "preferred_class_max_raw_confidence": 0.84,
            "preferred_class_above_threshold_count": 1,
            "pre_nms_candidate_count": 1,
            "post_nms_candidate_count": 1,
            "tracker_candidate_count": 1,
            "initial_lock_radius_rejected": False,
            "successor_gate_rejected": False,
            "tracker_accepted": True,
            "new_track_acquired": True,
            "track_established": True,
            "control_published": True,
            "track_id": 7,
            "lock_state": "locked",
            "rejection_reason": "accepted_new_track",
        },
    ]
    acquisition = BENCHMARK.build_acquisition_diagnostics(acquisition_rows)
    assert acquisition["record_count"] == 2
    assert acquisition["no_track_frame_count"] == 1
    assert acquisition["new_track_acquired_count"] == 1
    assert acquisition["rejection_reason_counts"] == {
        "no_target_score_above_threshold": 1,
    }
    assert acquisition["infer_ms_p50"] == 3.0
    assert acquisition["frame_to_control_publish_ms_p95"] == 5.5

    acquisition_rows[1].update({
        "control_plan_eligible": True,
        "control_plan_eligible_time_ms": 117.0,
        "controller_started": True,
        "controller_start_time_ms": 117.0,
        "nonzero_command_emitted": True,
        "nonzero_command_time_ms": 118.0,
    })
    acquisition = BENCHMARK.build_acquisition_diagnostics(
        acquisition_rows, tracked)
    assert acquisition["accepted_to_control_plan_ms_p90"] == 4.5
    assert acquisition["accepted_to_controller_start_ms_p90"] == 4.5
    assert acquisition["accepted_to_first_nonzero_command_ms_p90"] == 5.5
    assert acquisition["new_track_never_controlled_count"] == 0
    excluded = BENCHMARK.build_acquisition_diagnostics(
        acquisition_rows, tracked, preexisting_track_id=7)
    assert excluded["new_track_control_outcomes"] == []

    candidate_diagnostic_rows = [
        {
            "track_established": False,
            "candidate_valid": True,
            "candidate_class_id": 1,
            "class_id": 1,
            "candidate_confidence": 0.91,
            "candidate_box_x": 269.1,
            "candidate_box_y": 159.0,
            "candidate_box_width": 2.0,
            "candidate_box_height": 2.0,
            "candidate_aim_point_x": 270.1,
            "candidate_aim_point_y": 160.0,
            "aim_point_x": 270.1,
            "aim_point_y": 160.0,
            "candidate_center_distance_px": 110.1,
            "center_distance_px": 110.1,
            "candidate_applied_gate_px": 110.0,
            "applied_gate_px": 110.0,
            "candidate_rejection_reason": "initial_lock_radius",
            "rejection_reason": "initial_lock_radius",
        },
        {
            "track_established": False,
            "candidate_valid": False,
            "candidate_class_id": None,
            "class_id": None,
            "candidate_confidence": None,
            "candidate_box_x": None,
            "candidate_aim_point_x": None,
            "candidate_center_distance_px": None,
            "candidate_applied_gate_px": None,
            "candidate_rejection_reason": "",
            "rejection_reason": "no_target_score_above_threshold",
        },
        {
            "track_established": True,
            "candidate_valid": True,
            "candidate_class_id": 1,
            "candidate_rejection_reason": "none",
            "rejection_reason": "accepted_new_track",
        },
    ]
    candidate_diagnostics = BENCHMARK.build_acquisition_diagnostics(
        candidate_diagnostic_rows)
    assert candidate_diagnostics["real_candidate_frame_count"] == 2
    assert candidate_diagnostics["no_track_real_candidate_count"] == 1
    assert candidate_diagnostics["no_track_without_candidate_count"] == 1
    assert candidate_diagnostics["candidate_rejection_reason_counts"] == {
        "initial_lock_radius": 1,
    }
    candidate_summary = BENCHMARK.build_summary(
        [], combined, {
            "elapsed_sec": 60.0,
            "version": "v1.23",
            "tracking_trace_dropped_count": 0,
            "acquisition_trace_dropped_count": 0,
            "acquisition_trace_record_ids_contiguous": True,
            "acquisition_trace_sequence_ids_monotonic": True,
        }, acquisition_rows=candidate_diagnostic_rows)
    assert "真实候选诊断：有候选=`2`" in candidate_summary
    assert "无轨有候选=`1`" in candidate_summary
    assert "无轨无候选=`1`" in candidate_summary
    assert '"initial_lock_radius": 1' in candidate_summary

    class_diagnostics = BENCHMARK.build_class_tracking_diagnostics(combined)
    assert class_diagnostics["ct_head"]["sample_count"] == 120
    assert class_diagnostics["ct_head"]["confidence_p50"] == 0.82
    diagnostic_metadata = {
        "elapsed_sec": 60.0,
        "version": "v1.17",
        "tracking_trace_dropped_count": 0,
        "acquisition_trace_dropped_count": 0,
        "acquisition_trace_record_ids_contiguous": True,
        "acquisition_trace_sequence_ids_monotonic": True,
    }
    diagnostic_summary = BENCHMARK.build_summary(
        [], combined, diagnostic_metadata, acquisition_rows=acquisition_rows)
    assert "ACQUISITION_DIAGNOSTIC_ONLY：`AVAILABLE`" in diagnostic_summary
    assert "no_target_score_above_threshold" in diagnostic_summary
    assert "没有‘人物从哪一帧开始肉眼可见’" in diagnostic_summary
    assert diagnostic_metadata["data_sufficiency"][
        "acquisition_diagnostic"] is True
    assert diagnostic_metadata["class_tracking_diagnostics"][
        "ct_head"]["sample_count"] == 120

    diagnostic: list[dict[str, object]] = []
    raw_x = [0.0, 2.0, 4.0, 2.0, 0.0, 20.0, 1.0, 1.0]
    estimated_x = [1.0, 2.0, 4.0, 2.0, 1.0, 20.0, 1.0, 1.0]
    confidences = [0.0, 0.30, 0.55, 0.60, 0.70, 0.80, 0.90, 0.95]
    for index, (raw, estimated, confidence) in enumerate(
        zip(raw_x, estimated_x, confidences), start=1
    ):
        row = make_record(index, 9)
        row["presentation_time_ms"] = (index - 1) * 12.5
        row["raw_error_x"] = raw
        row["estimated_error_x"] = estimated
        row["estimated_error_y"] = 0.0
        row["velocity_confidence"] = confidence
        row["velocity_confidence_x"] = confidence
        row["velocity_confidence_y"] = confidence
        row["first_command_delay_ms"] = 5.0 if index in {1, 5} else -1.0
        row["emitted_mouse_x"] = -1.0 if index == 5 else 1.0
        row = BENCHMARK.enrich_trace_record(row)
        diagnostic.append(row)
    diagnostic[-1]["end_reason"] = "stop"

    assert BENCHMARK.first_position_command_delays_ms(diagnostic) == [5.0]
    assert BENCHMARK.velocity_confidence_ready_times_ms(diagnostic, 0.25) == [12.5]
    assert BENCHMARK.velocity_confidence_ready_times_ms(diagnostic, 0.50) == [25.0]
    assert BENCHMARK.turn_command_response_times_ms(diagnostic) == [17.5]
    assert BENCHMARK.disturbance_recovery_times_ms(diagnostic) == [12.5]

    record_ids = [int(row["record_id"]) for row in tracked]
    assert record_ids == sorted(record_ids)
    sequence_ids = [int(row["sequence_id"]) for row in tracked]
    assert all(current > previous for previous, current in zip(sequence_ids, sequence_ids[1:]))

    trace_output = io.StringIO()
    selection_output = io.StringIO()
    acquisition_output = io.StringIO()
    trace_writer = csv.DictWriter(
        trace_output, fieldnames=BENCHMARK.TRACE_FIELDS, extrasaction="ignore")
    selection_writer = csv.DictWriter(
        selection_output,
        fieldnames=BENCHMARK.SELECTION_CANDIDATE_FIELDS,
        extrasaction="ignore",
    )
    acquisition_writer = csv.DictWriter(
        acquisition_output,
        fieldnames=BENCHMARK.ACQUISITION_FIELDS,
        extrasaction="ignore",
    )
    trace_writer.writeheader()
    selection_writer.writeheader()
    acquisition_writer.writeheader()
    selection_record = make_record(1, 17)
    selection_record["selection_reason"] = "occlusion_handoff"
    selection_record["previous_tracklet_id"] = 11
    selection_record["occluder_tracklet_id"] = 17
    selection_record["selection_candidates"] = json.loads(json.dumps([
        {
            "tracklet_id": 11,
            "candidate_valid": True,
            "class_id": 1,
            "detection_role": "head",
            "person_tracklet_id": 701,
            "paired": True,
            "pair_cost": 0.125,
            "pair_ambiguous": True,
            "active_region_candidate": True,
            "selected": False,
            "visible": False,
            "box_x": 100.0,
            "box_y": 100.0,
            "box_width": 30.0,
            "box_height": 40.0,
            "confidence": 0.8,
            "observations": 8,
            "match_cost": 0.4,
            "aim_point_x": 115.25,
            "aim_point_y": 120.5,
            "center_distance_px": 44.75,
            "applied_gate_px": 32.0,
            "rejection_reason": "identity_ambiguous",
            "distance_to_selected_px": 12.0,
            "distance_to_successor_anchor_px": 0.0,
            "iou_with_selected": 0.2,
        },
        {
            "tracklet_id": 17,
            "candidate_valid": True,
            "class_id": 1,
            "detection_role": "head",
            "person_tracklet_id": 702,
            "paired": True,
            "pair_cost": 0.25,
            "pair_ambiguous": False,
            "active_region_candidate": True,
            "selected": True,
            "visible": True,
            "box_x": 110.0,
            "box_y": 100.0,
            "box_width": 32.0,
            "box_height": 42.0,
            "confidence": 0.9,
            "observations": 3,
            "match_cost": 0.2,
            "aim_point_x": 126.0,
            "aim_point_y": 121.0,
            "center_distance_px": 39.5,
            "applied_gate_px": 32.0,
            "rejection_reason": "none",
            "distance_to_selected_px": 0.0,
            "distance_to_successor_anchor_px": 0.0,
            "iou_with_selected": 1.0,
        },
    ]))
    appended: list[dict[str, object]] = []
    BENCHMARK.append_trace_records(
        [selection_record], appended, trace_writer, selection_writer)
    assert len(appended) == 1
    candidate_rows = list(csv.DictReader(io.StringIO(selection_output.getvalue())))
    assert len(candidate_rows) == 2
    assert candidate_rows[0]["selection_reason"] == "occlusion_handoff"
    assert candidate_rows[1]["tracklet_id"] == "17"
    assert candidate_rows[0]["candidate_valid"] == "True"
    assert candidate_rows[0]["class_id"] == "1"
    assert candidate_rows[0]["algorithm_revision"] == (
        "v1.14-gmc-recoil-compensated-servo")
    assert candidate_rows[0]["body_aim_top_ratio"] == "0.28"
    assert candidate_rows[0]["detection_role"] == "head"
    assert candidate_rows[0]["person_tracklet_id"] == "701"
    assert candidate_rows[0]["paired"] == "True"
    assert candidate_rows[0]["pair_cost"] == "0.125"
    assert candidate_rows[0]["pair_ambiguous"] == "True"
    assert candidate_rows[0]["active_region_candidate"] == "True"
    assert candidate_rows[0]["aim_point_x"] == "115.25"
    assert candidate_rows[0]["aim_point_y"] == "120.5"
    assert candidate_rows[0]["center_distance_px"] == "44.75"
    assert candidate_rows[0]["applied_gate_px"] == "32.0"
    assert candidate_rows[0]["rejection_reason"] == "identity_ambiguous"

    acquisition_transport_rows = json.loads(json.dumps([
        {
            "session_id": 1,
            "record_id": 31,
            "candidate_valid": True,
            "candidate_class_id": 1,
            "class_id": 1,
            "candidate_confidence": 0.91,
            "candidate_box_x": 269.1,
            "candidate_box_y": 159.0,
            "candidate_box_width": 2.0,
            "candidate_box_height": 2.0,
            "candidate_aim_point_x": 270.1,
            "candidate_aim_point_y": 160.0,
            "aim_point_x": 270.1,
            "aim_point_y": 160.0,
            "candidate_center_distance_px": 110.1,
            "center_distance_px": 110.1,
            "candidate_applied_gate_px": 110.0,
            "applied_gate_px": 110.0,
            "candidate_rejection_reason": "initial_lock_radius",
            "rejection_reason": "initial_lock_radius",
        },
        {
            "session_id": 1,
            "record_id": 32,
            "candidate_valid": False,
            "candidate_class_id": None,
            "class_id": None,
            "candidate_confidence": None,
            "candidate_box_x": None,
            "candidate_box_y": None,
            "candidate_box_width": None,
            "candidate_box_height": None,
            "candidate_aim_point_x": None,
            "candidate_aim_point_y": None,
            "aim_point_x": None,
            "aim_point_y": None,
            "candidate_center_distance_px": None,
            "center_distance_px": None,
            "candidate_applied_gate_px": None,
            "applied_gate_px": None,
            "candidate_rejection_reason": "",
            "rejection_reason": "no_target_score_above_threshold",
        },
    ]))
    acquisition_writer.writerows(acquisition_transport_rows)
    acquisition_round_trip = list(csv.DictReader(
        io.StringIO(acquisition_output.getvalue())))
    assert len(acquisition_round_trip) == 2
    assert acquisition_round_trip[0]["candidate_valid"] == "True"
    assert acquisition_round_trip[0]["candidate_class_id"] == "1"
    assert acquisition_round_trip[0]["candidate_confidence"] == "0.91"
    assert acquisition_round_trip[0]["candidate_box_x"] == "269.1"
    assert acquisition_round_trip[0]["candidate_aim_point_x"] == "270.1"
    assert acquisition_round_trip[0]["candidate_center_distance_px"] == "110.1"
    assert acquisition_round_trip[0]["candidate_applied_gate_px"] == "110.0"
    assert acquisition_round_trip[0]["candidate_rejection_reason"] == (
        "initial_lock_radius")
    assert acquisition_round_trip[1]["candidate_valid"] == "False"
    for nullable_field in (
        "candidate_class_id", "class_id", "candidate_confidence",
        "candidate_box_x", "candidate_aim_point_x",
        "candidate_center_distance_px", "candidate_applied_gate_px",
    ):
        assert acquisition_round_trip[1][nullable_field] == ""

    assert "infer_total_ms_p99" in BENCHMARK.STATUS_FIELDS
    assert "frame_to_publish_ms_p99" in BENCHMARK.STATUS_FIELDS
    assert "pipeline_sample_count" in BENCHMARK.STATUS_FIELDS
    assert "model_class_remap" in BENCHMARK.STATUS_FIELDS
    runtime_paths = BENCHMARK.RuntimePaths(
        tool_dir=MODULE_PATH.parent,
        root_dir=ROOT,
        shared_dir=Path(str(PROJECT_ROOT / "shared/runtime/r1")),
        executable=Path(str(PROJECT_ROOT / "build/bin/Release/AIMe.exe")),
        version_id="v1.23",
        data_dir=BENCHMARK.FIXED_DATA_DIR,
    )
    with patch.dict(os.environ, {
        "AIME_VERSION": "v1.23",
        "AIME_TRT_RTX_MODEL": str(BENCHMARK.FIXED_MODEL_PATH),
        "AIME_TRT_RTX_CACHE": str(BENCHMARK.FIXED_RUNTIME_CACHE_PATH),
    }, clear=False):
        runtime_environment = BENCHMARK.build_process_env(runtime_paths)
    assert Path(runtime_environment["AIME_TRT_RTX_MODEL"]) == BENCHMARK.FIXED_MODEL_PATH
    assert Path(runtime_environment["AIME_TRT_RTX_CACHE"]) == BENCHMARK.FIXED_RUNTIME_CACHE_PATH
    assert BENCHMARK.resolve_model_path(runtime_paths) == BENCHMARK.FIXED_MODEL_PATH
    with patch.dict(os.environ, {"AIME_TRT_RTX_CACHE": r"D:\stale-cache"}, clear=False):
        try:
            BENCHMARK.build_process_env(runtime_paths)
        except ValueError:
            pass
        else:
            raise AssertionError("Benchmark must reject a stale cache override")

    performance_rows: list[dict[str, object]] = []
    for index, frame_p99 in enumerate((4.0, 20.0, 6.0), start=1):
        row: dict[str, object] = {
            "control_reachable": True,
            "capture_published_count": index * 100,
            "mailbox_overwrite_count": index,
            "dxgi_accumulated_drop_count": 0 if index == 1 else index + 2,
            "dxgi_timestamp_error_count": 0,
            "requested_gpu_mode": "auto",
            "active_gpu_mode": BENCHMARK.ACTIVE_GPU_MODE,
            "capture_requested_mode": "cs2-window",
            "capture_effective_mode": "cs2-window",
            "capture_window_found": True,
            "capture_window_pid": 1234,
            "capture_output_match": True,
            "capture_fallback_reason": "none",
            "capture_config_valid": True,
            "capture_mode": "cs2-window",
            "gpu_mode_self_test_passed": True,
            "io_binding_enabled": True,
            "cuda_graph_enabled": True,
            "gpu_mode_fallback_reason": "",
            "cuda_graph_fallback_reason": "",
            "last_error": "",
            "infer_total_sample_count": index * 80,
            "pipeline_sample_count": index * 80,
            "performance_sample_limit": 2048,
            "capture_fps": 80.0,
            "infer_fps": 80.0,
            "infer_capacity_fps": 350.0,
            "control_hz": 500.0,
            "process_cpu_percent": 10.0,
            "process_ram_mb": 2000.0 + index,
            "gpu_util_percent": 60.0,
            "gpu_memory_mb": 2100.0,
        }
        for _, _, prefix in BENCHMARK.PERFORMANCE_STAGE_FIELDS:
            row[f"{prefix}_avg"] = 1.0 + index * 0.1
            row[f"{prefix}_p95"] = 2.0 + index * 0.1
            row[f"{prefix}_p99"] = (
                frame_p99 if prefix == "frame_to_publish_ms" else 3.0 + index * 0.1
            )
        performance_rows.append(row)

    performance_metadata = {
        "elapsed_sec": 3.0,
        "requested_backend": "gpu",
        "arguments": {"poll_sec": 1.0},
        "tracking_trace_counter_baseline": {
            "capture_published_count": 50,
            "mailbox_overwrite_count": 0,
            "dxgi_accumulated_drop_count": 0,
            "dxgi_timestamp_error_count": 0,
        },
    }
    performance = BENCHMARK.build_performance_telemetry(
        performance_rows, performance_metadata)
    assert performance["schema"] == BENCHMARK.PERFORMANCE_TELEMETRY_SCHEMA
    assert performance["measurement"]["control_reachable_ratio"] == 1.0
    assert performance["runtime"]["gpu_invariants_passed"] is True
    assert performance["counters"]["capture_published_delta"] == 250.0
    assert performance["counters"]["dxgi_accumulated_drop_delta"] == 5.0
    frame_stage = performance["stages"]["frame_to_publish"]
    assert frame_stage["rolling_p99_ms"]["last"] == 6.0
    assert frame_stage["rolling_p99_ms"]["max"] == 20.0
    performance_summary = BENCHMARK.build_summary(
        performance_rows, combined, performance_metadata, performance)
    assert "## v1.18.3 性能链路遥测" in performance_summary
    assert "测量期滚动 P99 峰值" in performance_summary
    assert "20.000 ms" in performance_summary

    capture_matrix = (
        ({
            "capture_requested_mode": "cs2-window",
            "capture_effective_mode": "cs2-window",
            "capture_window_found": True,
            "capture_window_pid": 101,
            "capture_output_match": True,
            "capture_fallback_reason": "none",
            "capture_config_valid": True,
            "capture_mode": "cs2-window",
        }, ("cs2-window", True, True, "none", True)),
        ({
            "capture_requested_mode": "cs2-window",
            "capture_effective_mode": "primary-center",
            "capture_window_found": False,
            "capture_window_pid": 0,
            "capture_output_match": False,
            "capture_fallback_reason": "cs2_window_not_found_or_invalid",
            "capture_config_valid": False,
            "capture_mode": "primary-center",
        }, ("primary-center", False, False,
             "cs2_window_not_found_or_invalid", False)),
        ({
            "capture_requested_mode": "cs2-window",
            "capture_effective_mode": "primary-center",
            "capture_window_found": False,
            "capture_window_pid": 202,
            "capture_output_match": False,
            "capture_fallback_reason": "cs2_window_not_found_or_invalid",
            "capture_config_valid": False,
            "capture_mode": "primary-center",
        }, ("primary-center", False, False,
             "cs2_window_not_found_or_invalid", False)),
        ({
            "capture_requested_mode": "cs2-window",
            "capture_effective_mode": "primary-center",
            "capture_window_found": True,
            "capture_window_pid": 303,
            "capture_output_match": False,
            "capture_fallback_reason": "cs2_window_off_selected_output",
            "capture_config_valid": False,
            "capture_mode": "primary-center",
        }, ("primary-center", True, False,
             "cs2_window_off_selected_output", False)),
        ({
            "capture_requested_mode": "primary-center",
            "capture_effective_mode": "primary-center",
            "capture_window_found": False,
            "capture_window_pid": 0,
            "capture_output_match": True,
            "capture_fallback_reason": "none",
            "capture_config_valid": True,
            "capture_mode": "primary-center",
        }, ("primary-center", False, True, "none", True)),
    )
    for source, expected in capture_matrix:
        normalized = BENCHMARK.normalized_capture_status(source)
        assert normalized["capture_effective_mode"] == expected[0]
        assert normalized["capture_window_found"] is expected[1]
        assert normalized["capture_output_match"] is expected[2]
        assert normalized["capture_fallback_reason"] == expected[3]
        assert normalized["capture_config_valid"] is expected[4]
        assert normalized["capture_mode"] == expected[0]
    assert BENCHMARK.tracking_quality_verdict(
        "walking", True, True, True) == "PASS"
    assert BENCHMARK.tracking_quality_verdict(
        "walking", True, True, False) == "INCONCLUSIVE"

    def gpu_invariants_for(
        rows: list[dict[str, object]],
    ) -> bool:
        result = BENCHMARK.build_performance_telemetry(rows, performance_metadata)
        return bool(result["runtime"]["gpu_invariants_passed"])

    def with_gpu_field(field: str, value: object) -> list[dict[str, object]]:
        return [{**row, field: value} for row in performance_rows]

    assert gpu_invariants_for(with_gpu_field(
        "active_gpu_mode", "tensorrt-rtx-fp16")) is False
    mixed_gpu_modes = [dict(row) for row in performance_rows]
    mixed_gpu_modes[-1]["active_gpu_mode"] = "tensorrt-rtx-fp16"
    assert gpu_invariants_for(mixed_gpu_modes) is False
    assert gpu_invariants_for(with_gpu_field("active_gpu_mode", "")) is False
    assert gpu_invariants_for(with_gpu_field(
        "gpu_mode_self_test_passed", False)) is False
    assert gpu_invariants_for(with_gpu_field("io_binding_enabled", False)) is False
    assert gpu_invariants_for(with_gpu_field("cuda_graph_enabled", False)) is False
    assert gpu_invariants_for(with_gpu_field(
        "gpu_mode_fallback_reason", "runtime_fallback")) is False
    assert gpu_invariants_for(with_gpu_field(
        "cuda_graph_fallback_reason", "graph_fallback")) is False
    assert gpu_invariants_for(with_gpu_field(
        "last_error", "runtime failure")) is False

    invalid_performance_rows = [
        {**performance_rows[0], "paused": True},
        {**performance_rows[0], "control_reachable": False},
        {
            **performance_rows[0],
            "running": False,
            "infer_total_sample_count": 0,
            "pipeline_sample_count": 0,
            "capture_fps": 0,
            "infer_fps": 0,
            "control_hz": 0,
        },
        performance_rows[1],
    ]
    assert BENCHMARK.performance_rows_only(invalid_performance_rows) == [
        performance_rows[1]]

    long_trace = []
    for index in range(1, 10_001):
        row = make_record(index, 23)
        row["presentation_time_ms"] = index * 2.0
        long_trace.append(row)
    started = time.perf_counter()
    correlations = BENCHMARK.command_error_correlations(long_trace)
    assert time.perf_counter() - started < 2.0
    assert correlations["0ms"]["samples"] > 0

    preexisting = BENCHMARK.build_tracking_episodes(
        tracked, preexisting_track_id=7, preexisting_target="ct_head")
    assert preexisting[0]["preexisting_at_trace_start"] is True
    assert preexisting[0]["first_error_px"] > 0.0
    assert "recovery_20_to_2_ms" in preexisting[0]

    with tempfile.TemporaryDirectory() as temporary_dir:
        run_dir = Path(temporary_dir)
        final_metadata = {
            **performance_metadata,
            "version": "v1.18-test",
            "scenario": "live_observational",
            "tracking_trace_dropped_count": 0,
            "tracking_trace_transport_error": "",
            "tracking_trace_record_ids_contiguous": True,
            "tracking_trace_sequence_ids_monotonic": True,
        }
        assert BENCHMARK.finalize_run(
            run_dir, performance_rows, combined, acquisition_rows,
            final_metadata, "interrupted")
        assert json.loads((run_dir / "run.json").read_text(
            encoding="utf-8"))["status"] == "interrupted"
        assert (run_dir / "summary.md").is_file()
        assert (run_dir / "tracking_episodes.csv").is_file()

    parameter_snapshot = BENCHMARK.build_parameter_snapshot(
        ROOT / "TRACKING_PARAMETERS.json",
        {"tracking_parameters_sha256": BENCHMARK.TRACKING_PARAMETERS_SHA256},
    )
    assert parameter_snapshot["schema"] == "aimer.v1.23.parameter-snapshot.v1"
    assert parameter_snapshot["source_sha256"] == BENCHMARK.TRACKING_PARAMETERS_SHA256
    assert parameter_snapshot["parameter_entries"]
    assert parameter_snapshot["status"] == "manifest_only"
    required_parameter_fields = {
        "name", "value", "unit", "coordinate_space", "source",
        "conversion_reason",
    }
    assert all(
        required_parameter_fields.issubset(entry)
        for entry in parameter_snapshot["parameter_entries"]
    )
    default_profile = json.loads(
        (ROOT / "AIMeTrackingProfile.json").read_text(encoding="utf-8")
    )
    runtime_lock = {
        "session_id": "snapshot-session",
        "owner_pid": os.getpid(),
        "revision": 7,
        "manifest_sha256": BENCHMARK.TRACKING_PARAMETERS_SHA256,
        "profile_sha256": default_profile["profile_sha256"],
        "lease_ms": 30_000,
        "remaining_lease_ms": 29_000,
    }
    runtime_parameter_response = {
        "ok": True,
        "revision": 7,
        "manifest_sha256": BENCHMARK.TRACKING_PARAMETERS_SHA256,
        "profile_sha256": default_profile["profile_sha256"],
        "parameters": default_profile["parameters"],
        "locked": True,
        "lock": runtime_lock,
    }
    locked_snapshot = BENCHMARK.build_parameter_snapshot(
        ROOT / "TRACKING_PARAMETERS.json", runtime_parameter_response)
    assert locked_snapshot["status"] == "locked_runtime_snapshot"
    assert locked_snapshot["revision"] == 7
    assert locked_snapshot["profile_sha256"] == (
        default_profile["profile_sha256"])
    assert locked_snapshot["parameters"] == default_profile["parameters"]
    assert all("runtime_value" in entry
               for entry in locked_snapshot["parameter_entries"])
    assert len(locked_snapshot["parameters"]) == (
        BENCHMARK.TRACKING_PARAMETER_COUNT)
    locked_aim_config = BENCHMARK.locked_aim_region_config(locked_snapshot)
    assert locked_aim_config == {
        "algorithm_revision": BENCHMARK.AIM_REGION_ALGORITHM_REVISION,
        "head_body_adaptive_enabled": False,
        "body_aim_top_ratio": 0.28,
        "tracking_config_revision": 7,
        "tracking_profile_sha256": default_profile["profile_sha256"],
    }
    validated_status = BENCHMARK.status_with_tracking_snapshot({
        "algorithm_revision": BENCHMARK.AIM_REGION_ALGORITHM_REVISION,
        "head_body_adaptive_enabled": False,
        "body_aim_top_ratio": 0.28,
    }, locked_snapshot, validate_aim_region=True)
    assert validated_status["tracking_config_revision"] == 7
    assert validated_status["tracking_profile_sha256"] == (
        default_profile["profile_sha256"])
    for invalid_status in (
        dict(validated_status, head_body_adaptive_enabled=True),
        dict(validated_status, body_aim_top_ratio=0.29),
        dict(validated_status, algorithm_revision="legacy"),
    ):
        try:
            BENCHMARK.status_with_tracking_snapshot(
                invalid_status, locked_snapshot, validate_aim_region=True)
        except ValueError:
            pass
        else:
            raise AssertionError(
                "locked aim-region configuration mismatch must fail")
    snapshot_metadata: dict[str, object] = {}
    BENCHMARK.update_tracking_snapshot_metadata(
        snapshot_metadata, locked_snapshot)
    run_snapshot = snapshot_metadata["tracking_parameter_snapshot"]
    assert isinstance(run_snapshot, dict)
    assert run_snapshot["parameter_count"] == 133
    assert len(run_snapshot["parameters"]) == 133
    assert run_snapshot["profile_sha256"] == default_profile[
        "profile_sha256"]
    assert run_snapshot["algorithm_revision"] == (
        BENCHMARK.AIM_REGION_ALGORITHM_REVISION)

    class FakeParameterLockClient:
        def __init__(self) -> None:
            self.commands: list[str] = []
            self.locked = False
            self.session_id = ""
            self.owner_pid = 0

        def response(self, *, include_parameters: bool = False) -> dict:
            lock = (
                {
                    "session_id": self.session_id,
                    "owner_pid": self.owner_pid,
                    "revision": 7,
                    "manifest_sha256": BENCHMARK.TRACKING_PARAMETERS_SHA256,
                    "profile_sha256": default_profile["profile_sha256"],
                    "lease_ms": 30_000,
                    "remaining_lease_ms": 29_000,
                }
                if self.locked else None
            )
            response = {
                "ok": True,
                "revision": 7,
                "manifest_sha256": BENCHMARK.TRACKING_PARAMETERS_SHA256,
                "profile_sha256": default_profile["profile_sha256"],
                "locked": self.locked,
                "lock": lock,
            }
            if include_parameters:
                response["parameters"] = default_profile["parameters"]
            return response

        def request_payload(
            self, payload: dict, timeout: float = 0.0,
        ) -> dict:
            del timeout
            command = str(payload["command"])
            self.commands.append(command)
            if command == "lock_tracking_parameters":
                self.locked = True
                self.session_id = str(payload["session_id"])
                self.owner_pid = int(payload["owner_pid"])
                return self.response()
            if command == "get_tracking_parameters":
                return self.response(include_parameters=True)
            if command == "heartbeat_tracking_parameters_lock":
                assert payload["session_id"] == self.session_id
                return self.response()
            if command == "unlock_tracking_parameters":
                assert payload["session_id"] == self.session_id
                self.locked = False
                return self.response()
            raise AssertionError(command)

    tracking_manifest = BENCHMARK.load_tracking_manifest(
        ROOT / "TRACKING_PARAMETERS.json")
    lock_client = FakeParameterLockClient()
    lease = BENCHMARK.TrackingParameterLease(
        lock_client,
        "snapshot-session",
        tracking_manifest,
        owner_pid=os.getpid(),
    )
    assert lease.acquire()["parameters"] == default_profile["parameters"]
    lease.heartbeat_if_due(force=True)
    assert lease.verify()["revision"] == 7
    assert lease.metadata()["profile_sha256"] == (
        default_profile["profile_sha256"])
    assert lease.release()["locked"] is False
    assert lock_client.commands == [
        "lock_tracking_parameters",
        "get_tracking_parameters",
        "heartbeat_tracking_parameters_lock",
        "heartbeat_tracking_parameters_lock",
        "get_tracking_parameters",
        "unlock_tracking_parameters",
    ]

    raw_record = BENCHMARK.align_raw_input_record({
        "session_id": 7,
        "record_id": 1,
        "raw_input_qpc_ticks": 10_000,
        "raw_input_qpc_frequency": 1_000,
        "raw_input_time_ms": 10_012.5,
        "raw_input_dx": 4,
        "raw_input_dy": -3,
    })
    assert raw_record["raw_input_qpc_time_ms"] == 10_000.0
    assert raw_record["raw_input_qpc_to_steady_offset_ms"] == 12.5

    class FakeRawInputClient:
        def request(
            self, command: str, value: object = None, timeout: float = 0.0,
        ) -> dict[str, object]:
            assert command == "drain_raw_input_trace"
            return {
                "ok": True,
                "session_id": 7,
                "remaining_count": 0,
                "dropped_count": 0,
                "records": [raw_record],
            }

    drained_raw, raw_status = BENCHMARK.drain_raw_input_until_empty(
        FakeRawInputClient(), 7)
    assert drained_raw[0]["raw_input_dx"] == 4
    assert raw_status["dropped_count"] == 0

    left_input = BENCHMARK.summarize_left_button_input([
        {
            "raw_input_device": "mouse-a",
            "raw_input_time_ms": 100.0,
            "raw_input_left_down": True,
        },
        {
            "raw_input_device": "mouse-a",
            "raw_input_time_ms": 160.0,
            "raw_input_left_up": True,
        },
        {
            "raw_input_device": "mouse-b",
            "raw_input_time_ms": 200.0,
            "raw_input_left_up": True,
        },
        {
            "raw_input_device": "mouse-a",
            "raw_input_time_ms": 300.0,
            "raw_input_left_down": True,
        },
        {
            "raw_input_device": "mouse-a",
            "raw_input_time_ms": 310.0,
            "raw_input_left_down": True,
        },
    ])
    assert left_input["left_button_down_edge_count"] == 3
    assert left_input["left_button_up_edge_count"] == 2
    assert left_input["left_button_paired_hold_count"] == 1
    assert left_input["left_button_paired_hold_duration_ms"] == 60.0
    assert left_input["left_button_longest_hold_ms"] == 60.0
    assert left_input["left_button_unmatched_down_count"] == 2
    assert left_input["left_button_unmatched_up_count"] == 1
    assert "not bullets" in left_input["semantics"]

    class FixedProcessSampler:
        def sample(self) -> dict[str, object]:
            return {
                "process_alive": True,
                "process_cpu_percent": 12.5,
                "process_ram_mb": 345.0,
            }

    gpu_started = threading.Event()
    gpu_release = threading.Event()

    def slow_gpu_sample() -> dict[str, object]:
        gpu_started.set()
        gpu_release.wait(timeout=1.0)
        return {"gpu_util_percent": 61.0, "gpu_memory_mb": 2048.0}

    resource_sampler = BENCHMARK.ResourceSampler(
        123,
        interval_sec=0.1,
        process_sampler=FixedProcessSampler(),
        gpu_sampler=slow_gpu_sample,
    )
    resource_sampler.start()
    assert gpu_started.wait(timeout=1.0)
    nonblocking_started = time.perf_counter()
    resource_sampler.latest()
    assert time.perf_counter() - nonblocking_started < 0.05
    gpu_release.set()
    deadline = time.monotonic() + 1.0
    resource_sample: dict[str, object] = {}
    while time.monotonic() < deadline:
        resource_sample = resource_sampler.latest()
        if resource_sample.get("gpu_util_percent") == 61.0:
            break
        time.sleep(0.01)
    resource_sampler.stop()
    assert resource_sample["process_cpu_percent"] == 12.5
    assert resource_sample["process_ram_mb"] == 345.0
    assert resource_sample["gpu_util_percent"] == 61.0
    assert resource_sample["gpu_memory_mb"] == 2048.0

    with tempfile.TemporaryDirectory() as temporary_dir:
        failed_run_dir = Path(temporary_dir) / "failed-run"
        failed_metadata = {
            "version": "v1.23",
            "scenario": "live_observational",
            "status": "initializing",
        }
        BENCHMARK.initialize_required_artifacts(
            failed_run_dir, failed_metadata)
        BENCHMARK.write_json_atomic(
            failed_run_dir / "parameter_snapshot.json", parameter_snapshot)
        assert BENCHMARK.abort_before_measurement(
            failed_run_dir, failed_metadata,
            "synthetic_startup_failure", "synthetic failure") == 2
        for required_name in (
            "run.json", "parameter_snapshot.json", "metrics.csv",
            "parameter_profile.json", "tracking_trace.csv",
            "tracking_episodes.csv", "selection_candidates.csv",
            "acquisition_trace.csv", "raw_input_trace.csv",
            "performance_telemetry.json", "summary.md", "package.json",
            "analysis_package.zip",
        ):
            assert (failed_run_dir / required_name).is_file(), required_name
        failed_run = json.loads((failed_run_dir / "run.json").read_text(
            encoding="utf-8"))
        assert failed_run["status"] == "failed"
        assert failed_run["end_reason"] == "synthetic_startup_failure"
        with (failed_run_dir / "raw_input_trace.csv").open(
            "r", encoding="utf-8-sig", newline="") as raw_handle:
            assert next(csv.reader(raw_handle)) == BENCHMARK.RAW_INPUT_FIELDS
        for name, fields in (
            ("metrics.csv", BENCHMARK.CSV_FIELDS),
            ("tracking_trace.csv", BENCHMARK.TRACE_FIELDS),
            ("selection_candidates.csv",
             BENCHMARK.SELECTION_CANDIDATE_FIELDS),
            ("acquisition_trace.csv", BENCHMARK.ACQUISITION_FIELDS),
        ):
            with (failed_run_dir / name).open(
                "r", encoding="utf-8-sig", newline=""
            ) as failed_handle:
                assert next(csv.reader(failed_handle)) == fields
        with zipfile.ZipFile(
            failed_run_dir / "analysis_package.zip", "r"
        ) as archive:
            assert set(archive.namelist()) == {
                BENCHMARK.PACKAGE_MANIFEST_NAME,
                *BENCHMARK.ANALYSIS_PACKAGE_MEMBERS,
            }
            package = json.loads(
                archive.read(BENCHMARK.PACKAGE_MANIFEST_NAME)
            )
            assert package["schema"] == BENCHMARK.ANALYSIS_PACKAGE_SCHEMA
            assert {entry["path"] for entry in package["files"]} == set(
                BENCHMARK.ANALYSIS_PACKAGE_MEMBERS)
            for entry in package["files"]:
                data = archive.read(entry["path"])
                assert len(data) == entry["size"]
                assert BENCHMARK.hashlib.sha256(data).hexdigest().upper() == (
                    entry["sha256"])

        importable_run_dir = Path(temporary_dir) / "importable-run"
        importable_metadata = {
            "version": "v1.23",
            "scenario": "中文自由场景 / 特殊:*?",
            "scenario_slug": BENCHMARK.build_scenario_slug(
                "中文自由场景 / 特殊:*?"),
            "scenario_kind": "general",
            "status": "complete",
        }
        BENCHMARK.initialize_required_artifacts(
            importable_run_dir, importable_metadata)
        BENCHMARK.write_runtime_parameter_artifacts(
            importable_run_dir,
            ROOT / "TRACKING_PARAMETERS.json",
            runtime_parameter_response,
        )
        BENCHMARK.write_json_atomic(
            importable_run_dir / "performance_telemetry.json",
            {"schema": BENCHMARK.PERFORMANCE_TELEMETRY_SCHEMA,
             "status": "complete"},
        )
        package_result = BENCHMARK.create_analysis_package(
            importable_run_dir, importable_metadata)
        assert Path(package_result["path"]).is_file()
        imported_profile = BENCHMARK.load_tracking_profile(
            Path(package_result["path"]), tracking_manifest)
        assert imported_profile.profile_sha256 == (
            default_profile["profile_sha256"])

        class FakeSessionRuntime:
            def __init__(self) -> None:
                self.finished: list[tuple[str, dict[str, object], str]] = []

            def finish(
                self, state: str, *, result: dict[str, object], error: str,
            ) -> None:
                self.finished.append((state, result, error))

        interrupted_session = FakeSessionRuntime()
        interrupted_dir = Path(temporary_dir) / "interrupted-run"
        interrupted_metadata = {
            "version": "v1.23",
            "scenario": "live_observational",
            "status": "initializing",
        }
        assert BENCHMARK.abort_before_measurement(
            interrupted_dir,
            interrupted_metadata,
            "panel_stop_requested",
            "synthetic panel stop",
            130,
            interrupted_session,
        ) == 130
        assert len(interrupted_session.finished) == 1
        interrupted_finish = interrupted_session.finished[0]
        assert interrupted_finish[0] == "interrupted"
        assert interrupted_finish[1]["status"] == "interrupted"
        assert interrupted_finish[1]["end_reason"] == (
            "panel_stop_requested")
        assert interrupted_finish[1]["run_dir"] == str(interrupted_dir)
        assert interrupted_finish[1]["final_status"] == {
            "status": "interrupted",
            "end_reason": "panel_stop_requested",
        }
        assert interrupted_finish[1]["performance"]["status"] == (
            "INCONCLUSIVE")
        assert interrupted_finish[2] == "synthetic panel stop"

        class FailingFinalSession:
            def finish(self, *args: object, **kwargs: object) -> None:
                raise OSError("synthetic session replace failure")

        failed_publish_dir = Path(temporary_dir) / "session-publish-failure"
        failed_publish_metadata = {
            "version": "v1.23",
            "scenario": "live_observational",
            "status": "initializing",
        }
        assert BENCHMARK.abort_before_measurement(
            failed_publish_dir,
            failed_publish_metadata,
            "panel_stop_requested",
            "synthetic panel stop",
            130,
            FailingFinalSession(),
        ) == 2
        failed_publish_run = json.loads(
            (failed_publish_dir / "run.json").read_text(encoding="utf-8"))
        assert failed_publish_run["status"] == "failed"
        assert failed_publish_run["end_reason"] == (
            "benchmark_session_publish_error")
        assert "synthetic session replace failure" in (
            failed_publish_run["benchmark_session_error"])

    sparse_rows = performance_rows * 4
    sparse_metadata = {
        **performance_metadata,
        "tracking_trace_counter_baseline": {
            **performance_metadata["tracking_trace_counter_baseline"],
            "infer_total_sample_count": 240,
            "pipeline_sample_count": 240,
        },
    }
    sparse_summary = BENCHMARK.build_summary(
        sparse_rows, combined, sparse_metadata)
    assert "PERFORMANCE_PASS：`INCONCLUSIVE`" in sparse_summary
    assert sparse_metadata["data_sufficiency"]["performance"] is False

    with tempfile.TemporaryDirectory() as temporary_dir:
        offline_root = Path(temporary_dir)
        source_run = offline_root / "source"
        output_run = offline_root / "output"
        source_run.mkdir()
        BENCHMARK.write_json_atomic(source_run / "run.json", {
            "version": "historical",
            "scenario": "live_observational",
            "status": "complete",
            "algorithm_revision": "historical-legacy-head-only",
        })
        BENCHMARK.write_csv_header(
            source_run / "metrics.csv", BENCHMARK.CSV_FIELDS)
        BENCHMARK.write_csv_header(
            source_run / "tracking_trace.csv", BENCHMARK.TRACE_FIELDS)
        BENCHMARK.write_csv_header(
            source_run / "acquisition_trace.csv",
            BENCHMARK.ACQUISITION_FIELDS)
        with (source_run / "raw_input_trace.csv").open(
            "w", encoding="utf-8-sig", newline="",
        ) as raw_handle:
            raw_writer = csv.DictWriter(
                raw_handle, fieldnames=BENCHMARK.RAW_INPUT_FIELDS,
                extrasaction="ignore")
            raw_writer.writeheader()
            raw_writer.writerow({
                "record_id": 1,
                "raw_input_device": "mouse-a",
                "raw_input_time_ms": 10.0,
                "raw_input_left_down": True,
            })
            raw_writer.writerow({
                "record_id": 2,
                "raw_input_device": "mouse-a",
                "raw_input_time_ms": 30.0,
                "raw_input_left_up": True,
            })
        assert BENCHMARK.regenerate_offline_report(
            source_run, output_run, "live_observational")
        offline_metadata = json.loads((output_run / "run.json").read_text(
            encoding="utf-8"))
        assert "diagnostic_recording" not in offline_metadata
        assert "diagnostic_video" not in offline_metadata
        assert not (output_run / "diagnostic_preview.mkv").exists()
        assert not (output_run / "diagnostic_preview_frames.csv").exists()
        assert offline_metadata["mouse_left_input"][
            "left_button_paired_hold_count"] == 1
        assert offline_metadata["aim_region_diagnostics"]["status"] == (
            "LEGACY_NOT_REINTERPRETED")
        assert offline_metadata["aim_region_diagnostics"][
            "tracking_body_frame_count"] == 0
        for name, fields in (
            ("metrics.csv", BENCHMARK.CSV_FIELDS),
            ("tracking_trace.csv", BENCHMARK.TRACE_FIELDS),
            ("selection_candidates.csv",
             BENCHMARK.SELECTION_CANDIDATE_FIELDS),
            ("acquisition_trace.csv", BENCHMARK.ACQUISITION_FIELDS),
            ("raw_input_trace.csv", BENCHMARK.RAW_INPUT_FIELDS),
        ):
            with (output_run / name).open(
                "r", encoding="utf-8-sig", newline=""
            ) as output_handle:
                assert next(csv.reader(output_handle)) == fields

    class FakeIntegratedControlClient:
        def __init__(self) -> None:
            self.commands: list[str] = []
            self.trace_session_id = 0
            self.status_request_count = 0
            self.fail_status_after: int | None = None
            self.initial_status_unavailable = False
            self.parameter_lock_session = ""
            self.parameter_lock_owner_pid = 0
            self.parameter_locked = False
            self.flip_adaptive_after: int | None = None
            self.trace_dropped_count = 0

        def parameter_response(
            self, *, include_parameters: bool = False,
        ) -> dict[str, object]:
            lock = (
                {
                    "session_id": self.parameter_lock_session,
                    "owner_pid": self.parameter_lock_owner_pid,
                    "revision": 1,
                    "manifest_sha256": BENCHMARK.TRACKING_PARAMETERS_SHA256,
                    "profile_sha256": default_profile["profile_sha256"],
                    "lease_ms": BENCHMARK.TRACKING_PARAMETER_LOCK_LEASE_MS,
                    "remaining_lease_ms": 29_000,
                }
                if self.parameter_locked else None
            )
            response: dict[str, object] = {
                "ok": True,
                "revision": 1,
                "manifest_sha256": BENCHMARK.TRACKING_PARAMETERS_SHA256,
                "profile_sha256": default_profile["profile_sha256"],
                "locked": self.parameter_locked,
                "lock": lock,
            }
            if include_parameters:
                response["parameters"] = default_profile["parameters"]
            return response

        def request_payload(
            self, payload: dict[str, object], timeout: float = 0.0,
        ) -> dict[str, object]:
            del timeout
            command = str(payload.get("command", ""))
            self.commands.append(command)
            if command == "lock_tracking_parameters":
                self.parameter_lock_session = str(payload["session_id"])
                self.parameter_lock_owner_pid = int(payload["owner_pid"])
                self.parameter_locked = True
                return self.parameter_response()
            if command == "get_tracking_parameters":
                return self.parameter_response(include_parameters=True)
            if command == "heartbeat_tracking_parameters_lock":
                assert payload["session_id"] == self.parameter_lock_session
                return self.parameter_response()
            if command == "unlock_tracking_parameters":
                assert payload["session_id"] == self.parameter_lock_session
                self.parameter_locked = False
                return self.parameter_response()
            raise AssertionError(command)

        def status(self) -> dict[str, object]:
            adaptive_enabled = (
                self.flip_adaptive_after is not None
                and self.status_request_count > self.flip_adaptive_after
            )
            return {
                "ok": True,
                "running": True,
                "paused": False,
                "target": "ct_head",
                "game_sensitivity": 1.0,
                "tracking_strength": 1.0,
                "conf_threshold": 0.60,
                "nms_threshold": 0.0,
                "backend": "gpu",
                "requested_gpu_mode": "tensorrt-rtx",
                "active_gpu_mode": BENCHMARK.ACTIVE_GPU_MODE,
                "gpu_mode_self_test_passed": True,
                "io_binding_enabled": True,
                "cuda_graph_enabled": True,
                "gpu_mode_fallback_reason": "",
                "cuda_graph_fallback_reason": "",
                "last_error": "",
                "capture_requested_mode": "cs2-window",
                "capture_effective_mode": "cs2-window",
                "capture_window_found": True,
                "capture_window_pid": 4321,
                "capture_output_match": True,
                "capture_fallback_reason": "none",
                "capture_config_valid": True,
                "capture_mode": "cs2-window",
                "tracking_trace_recording": False,
                "tracking_trace_session_id": 0,
                "raw_input_registered": True,
                "raw_input_error": "",
                "target_name": "ct_head",
                "algorithm_revision": (
                    BENCHMARK.AIM_REGION_ALGORITHM_REVISION),
                "requested_target_class_id": 1,
                "effective_target_family": "ct",
                "head_body_adaptive_enabled": adaptive_enabled,
                "body_aim_top_ratio": 0.28,
                "allowed_class_mask": 2 if not adaptive_enabled else 3,
                "body_class_id": 0,
                "head_class_id": 1,
                "selected_class_id": -1,
                "active_aim_region": "none",
                "aim_region_switch_reason": "none",
                "aim_anchor_revision": 0,
                "aim_region_switch_count": 0,
                "body_candidate_count": 0,
                "head_candidate_count": 0,
                "paired_person_count": 0,
                "ambiguous_pair_count": 0,
                "track_id": 0,
                "tracking_parameters_sha256": (
                    BENCHMARK.TRACKING_PARAMETERS_SHA256),
            }

        def request(
            self, command: str, value: object = None, timeout: float = 0.0,
        ) -> dict[str, object] | None:
            self.commands.append(command)
            if command == "get_status":
                self.status_request_count += 1
                if (
                    self.initial_status_unavailable
                    and self.status_request_count == 1
                ):
                    return None
                if (
                    self.fail_status_after is not None
                    and self.status_request_count > self.fail_status_after
                ):
                    return None
                return self.status()
            if command == "start_tracking_trace":
                self.trace_session_id = 41
                return {
                    "ok": True, "recording": True, "session_id": 41,
                    "remaining_count": 0, "dropped_count": 0,
                }
            if command == "stop_tracking_trace":
                return {
                    "ok": True, "recording": False, "session_id": 41,
                    "remaining_count": 0,
                    "dropped_count": self.trace_dropped_count,
                    "stop_flushed": True,
                }
            if command.startswith("drain_"):
                return {
                    "ok": True, "recording": False,
                    "session_id": self.trace_session_id,
                    "remaining_count": 0,
                    "dropped_count": self.trace_dropped_count,
                    "records": [],
                }
            return {"ok": True}

        def wait_ready(
            self, timeout_sec: float,
            cancelled: object = None,
        ) -> dict[str, object]:
            del timeout_sec, cancelled
            self.commands.append("wait_ready")
            return self.status()

    class FakeIntegratedChildProcess:
        pid = 9876
        returncode = 17

        def poll(self) -> int:
            return self.returncode

        def wait(self, timeout: float) -> int:
            del timeout
            return self.returncode

    class FakeIntegratedResourceSampler:
        def __init__(self, *args: object, **kwargs: object) -> None:
            pass

        def start(self) -> None:
            pass

        def stop(self) -> None:
            pass

        def latest(self) -> dict[str, object]:
            return {
                "process_alive": True,
                "process_cpu_percent": 1.0,
                "process_ram_mb": 100.0,
                "gpu_util_percent": 0.0,
                "gpu_memory_mb": 0.0,
            }

    class FakeIntegratedSession:
        instances: list["FakeIntegratedSession"] = []
        stop_after_checks: int | None = None
        forced_stop_reason = "panel_stop_requested"
        fail_finish = False

        def __init__(
            self, *, owner: str, session_id: str | None = None,
            run_dir: Path | None = None,
            configuration: dict[str, object] | None = None,
            total_duration_sec: float = 0.0,
        ) -> None:
            self.owner = owner
            self.session_id = session_id or str(
                uuid.UUID("01234567-89ab-cdef-0123-456789abcdef"))
            self.run_dir = run_dir
            self.started = False
            self.updates: list[tuple[str, float | None]] = []
            self.update_payloads: list[dict[str, object]] = []
            self.finished: tuple[str, dict[str, object], str] | None = None
            self.stop_checks = 0
            self.initial_configuration = dict(configuration or {})
            self.total_duration_sec = total_duration_sec
            self._stop_reason = ""
            self.instances.append(self)

        @property
        def stop_requested(self) -> bool:
            self.stop_checks += 1
            requested = (
                self.stop_after_checks is not None
                and self.stop_checks >= self.stop_after_checks
            )
            if requested:
                self._stop_reason = self.forced_stop_reason
            return requested

        @property
        def stop_reason(self) -> str:
            return self._stop_reason

        @property
        def publisher_error(self) -> str:
            return (
                "synthetic Benchmark session publish failure"
                if self._stop_reason == "benchmark_session_publish_error"
                else ""
            )

        def start(self) -> None:
            self.started = True

        def update(
            self, state: str, *, progress: float | None = None,
            **kwargs: object,
        ) -> None:
            self.updates.append((state, progress))
            self.update_payloads.append({
                "state": state,
                "progress": progress,
                **kwargs,
            })

        def finish(
            self, state: str, *, result: dict[str, object], error: str,
        ) -> None:
            self.finished = (state, result, error)
            if self.fail_finish:
                raise OSError("synthetic terminal session write failure")

    def run_integrated_session(
        report_root: Path,
        stop_after_checks: int | None,
        stop_reason: str = "panel_stop_requested",
        fail_finish: bool = False,
        fail_status_after: int | None = None,
        managed_exit_code: int | None = None,
        flip_adaptive_after: int | None = None,
        trace_dropped_count: int = 0,
    ) -> tuple[int, FakeIntegratedSession, FakeIntegratedControlClient]:
        FakeIntegratedSession.instances.clear()
        FakeIntegratedSession.stop_after_checks = stop_after_checks
        FakeIntegratedSession.forced_stop_reason = stop_reason
        FakeIntegratedSession.fail_finish = fail_finish
        fake_client = FakeIntegratedControlClient()
        fake_client.fail_status_after = fail_status_after
        fake_client.initial_status_unavailable = managed_exit_code is not None
        fake_client.flip_adaptive_after = flip_adaptive_after
        fake_client.trace_dropped_count = trace_dropped_count
        fake_managed = BENCHMARK.ManagedProcess(
            process=FakeIntegratedChildProcess(),
            log_handle=io.StringIO(),
            pump_threads=[],
        )
        if managed_exit_code is not None:
            fake_managed.process.returncode = managed_exit_code
        argv = [
            str(MODULE_PATH), "--duration-sec", "1", "--warmup-sec", "0",
            "--poll-sec", "0.2", "--report-root",
            str(report_root), "--benchmark-session-owner", "control_panel",
        ]
        if managed_exit_code is None:
            argv.append("--attach-only")
        with (
            patch.object(sys, "argv", argv),
            patch.object(BENCHMARK, "resolve_paths", return_value=runtime_paths),
            patch.object(BENCHMARK, "ControlClient", return_value=fake_client),
            patch.object(BENCHMARK, "BenchmarkSessionRuntime",
                         FakeIntegratedSession),
            patch.object(BENCHMARK, "ResourceSampler",
                         FakeIntegratedResourceSampler),
            patch.object(BENCHMARK, "launch_process",
                         return_value=fake_managed),
            patch.object(BENCHMARK, "validate_runtime_status",
                         side_effect=lambda status: None),
            patch.object(BENCHMARK, "is_process_running", return_value=False),
            patch.object(BENCHMARK, "locate_aimer_pid", return_value=None),
        ):
            exit_code = BENCHMARK.main()
        return exit_code, FakeIntegratedSession.instances[0], fake_client

    with tempfile.TemporaryDirectory() as temporary_dir:
        integration_root = Path(temporary_dir)
        complete_code, complete_session, complete_client = (
            run_integrated_session(integration_root / "complete", None))
        assert complete_code == 0
        assert complete_session.started is True
        assert complete_session.initial_configuration["scenario"] == (
            "实战观察")
        assert complete_session.initial_configuration["scenario_kind"] == (
            "live_observational")
        assert "diagnostic_recording" not in (
            complete_session.initial_configuration)
        assert complete_session.total_duration_sec == 1.0
        assert [state for state, _ in complete_session.updates][:4] == [
            "preflight", "preflight", "warmup", "recording"]
        assert "finalizing" in [
            state for state, _ in complete_session.updates]
        assert complete_session.finished is not None
        assert complete_session.finished[0] == "complete"
        complete_result = complete_session.finished[1]
        assert {
            "final_status", "configuration_consistency", "data_sufficiency",
            "performance", "tracking_quality",
        }.issubset(complete_result)
        assert "recording_integrity" not in complete_result
        assert any(
            payload.get("configuration", {}).get("resolved_target")
                == "ct_head"
            for payload in complete_session.update_payloads
        )
        recording_payloads = [
            payload for payload in complete_session.update_payloads
            if payload["state"] == "recording"
        ]
        assert recording_payloads
        assert any("elapsed_sec" in payload for payload in recording_payloads)
        assert any("distance_counts" in payload for payload in recording_payloads)
        assert any("mouse_left_state" in payload for payload in recording_payloads)
        assert complete_client.commands.index(
            "lock_tracking_parameters") < complete_client.commands.index(
                "start_tracking_trace")
        assert complete_client.commands.index(
            "start_tracking_trace") < complete_client.commands.index(
                "stop_tracking_trace") < complete_client.commands.index(
                    "unlock_tracking_parameters")
        assert "start_diagnostic_recording" not in complete_client.commands
        assert "stop_diagnostic_recording" not in complete_client.commands
        complete_runs = list((integration_root / "complete").glob(
            "*/run.json"))
        assert len(complete_runs) == 1
        complete_metadata = json.loads(
            complete_runs[0].read_text(encoding="utf-8"))
        assert complete_metadata["scenario"] == "实战观察"
        assert complete_metadata["scenario_slug"] in (
            complete_runs[0].parent.name)
        assert "实战观察" not in complete_runs[0].parent.name
        assert "diagnostic_recording" not in complete_metadata
        assert "diagnostic_video" not in complete_metadata
        assert complete_metadata["algorithm_revision"] == (
            BENCHMARK.AIM_REGION_ALGORITHM_REVISION)
        assert complete_metadata["tracking_config_revision"] == 1
        assert complete_metadata["tracking_profile_sha256"] == (
            default_profile["profile_sha256"])
        complete_snapshot = complete_metadata[
            "tracking_parameter_snapshot"]
        assert complete_snapshot["parameter_count"] == 133
        assert len(complete_snapshot["parameters"]) == 133
        assert complete_snapshot["profile_sha256"] == (
            complete_metadata["tracking_profile_sha256"])
        assert complete_snapshot["algorithm_revision"] == (
            complete_metadata["algorithm_revision"])
        saved_parameter_snapshot = json.loads(
            (complete_runs[0].parent / "parameter_snapshot.json").read_text(
                encoding="utf-8"))
        assert saved_parameter_snapshot["revision"] == (
            complete_metadata["tracking_config_revision"])
        assert saved_parameter_snapshot["profile_sha256"] == (
            complete_metadata["tracking_profile_sha256"])
        assert len(saved_parameter_snapshot["parameters"]) == 133
        with (complete_runs[0].parent / "metrics.csv").open(
            "r", encoding="utf-8-sig", newline=""
        ) as metrics_handle:
            metrics_reader = csv.DictReader(metrics_handle)
            assert metrics_reader.fieldnames == BENCHMARK.CSV_FIELDS
            metrics_rows = list(metrics_reader)
        assert metrics_rows
        assert all(row["algorithm_revision"] == (
            BENCHMARK.AIM_REGION_ALGORITHM_REVISION) for row in metrics_rows)
        assert all(row["tracking_config_revision"] == "1"
                   for row in metrics_rows)
        assert all(row["tracking_profile_sha256"] == (
            default_profile["profile_sha256"]) for row in metrics_rows)
        assert complete_metadata["aim_region_diagnostics"][
            "status"] == "AVAILABLE"
        assert complete_result["tracking_quality"]["status"] == (
            "INCONCLUSIVE")
        assert not (complete_runs[0].parent / "diagnostic_preview.mkv").exists()
        assert not (
            complete_runs[0].parent / "diagnostic_preview_frames.csv").exists()
        complete_package = complete_runs[0].parent / "analysis_package.zip"
        assert complete_package.is_file()
        imported = BENCHMARK.load_tracking_profile(
            complete_package, tracking_manifest)
        assert imported.profile_sha256 == default_profile["profile_sha256"]
        with zipfile.ZipFile(complete_package, "r") as archive:
            package = json.loads(
                archive.read(BENCHMARK.PACKAGE_MANIFEST_NAME))
            assert len(package["files"]) == len(
                BENCHMARK.ANALYSIS_PACKAGE_MEMBERS)
            assert all(
                BENCHMARK.hashlib.sha256(
                    archive.read(entry["path"])
                ).hexdigest().upper() == entry["sha256"]
                and len(archive.read(entry["path"])) == entry["size"]
                for entry in package["files"]
            )

        mixed_root = integration_root / "mixed-config"
        mixed_code, mixed_session, mixed_client = run_integrated_session(
            mixed_root, None, flip_adaptive_after=4)
        assert mixed_code == 0
        assert mixed_session.finished is not None
        mixed_runs = list(mixed_root.glob("*/run.json"))
        assert len(mixed_runs) == 1
        mixed_metadata = json.loads(
            mixed_runs[0].read_text(encoding="utf-8"))
        assert mixed_metadata["mixed_tracking_config"] is True
        assert mixed_metadata["config_valid"] is False
        assert mixed_metadata["verdicts"]["CONFIG_VALID"] == "FAIL"
        assert mixed_metadata["verdicts"][
            "TRACKING_QUALITY_PASS"] == "INCONCLUSIVE"
        assert len(mixed_metadata["tracking_configuration_segments"]) >= 2
        assert "unlock_tracking_parameters" in mixed_client.commands

        dropped_root = integration_root / "dropped-trace"
        dropped_code, dropped_session, dropped_client = (
            run_integrated_session(
                dropped_root, None, trace_dropped_count=3))
        assert dropped_code == 0
        assert dropped_session.finished is not None
        dropped_runs = list(dropped_root.glob("*/run.json"))
        assert len(dropped_runs) == 1
        dropped_metadata = json.loads(
            dropped_runs[0].read_text(encoding="utf-8"))
        assert dropped_metadata["tracking_trace_dropped_count"] == 3
        assert dropped_metadata["data_sufficiency"]["trace_complete"] is False
        assert "unlock_tracking_parameters" in dropped_client.commands

        interrupted_code, interrupted_session, interrupted_client = (
            run_integrated_session(integration_root / "interrupted", 3))
        assert interrupted_code == 3
        assert interrupted_session.finished is not None
        assert interrupted_session.finished[0] == "interrupted"
        assert interrupted_session.finished[1][
            "end_reason"] == "panel_stop_requested"
        assert "stop_tracking_trace" in interrupted_client.commands
        if "lock_tracking_parameters" in interrupted_client.commands:
            assert "unlock_tracking_parameters" in interrupted_client.commands

        control_failure_root = integration_root / "control-failure"
        control_failure_code, control_failure_session, control_failure_client = (
            run_integrated_session(
                control_failure_root,
                None,
                fail_status_after=3,
            ))
        assert control_failure_code == 3
        assert control_failure_session.finished is not None
        assert control_failure_session.finished[0] == "failed"
        assert control_failure_session.finished[1]["end_reason"] == (
            "control_unreachable")
        assert "unlock_tracking_parameters" in control_failure_client.commands
        control_failure_packages = list(
            control_failure_root.glob("v1.23/*/analysis_package.zip"))
        assert len(control_failure_packages) == 1

        child_failure_root = integration_root / "child-failure"
        child_failure_code, child_failure_session, child_failure_client = (
            run_integrated_session(
                child_failure_root,
                None,
                managed_exit_code=17,
            ))
        assert child_failure_code == 3
        assert child_failure_session.finished is not None
        assert child_failure_session.finished[0] == "failed"
        assert child_failure_session.finished[1]["end_reason"] == (
            "aimer_exited_17")
        assert "wait_ready" in child_failure_client.commands
        assert "unlock_tracking_parameters" in child_failure_client.commands
        child_failure_runs = list(
            child_failure_root.glob("*/run.json"))
        assert len(child_failure_runs) == 1
        child_failure_metadata = json.loads(
            child_failure_runs[0].read_text(encoding="utf-8"))
        assert child_failure_metadata["status"] == "failed"
        assert child_failure_metadata["end_reason"] == "aimer_exited_17"
        assert child_failure_metadata["attached_existing"] is False
        child_failure_package = child_failure_runs[0].parent / (
            "analysis_package.zip")
        assert child_failure_package.is_file()
        with zipfile.ZipFile(child_failure_package, "r") as archive:
            packaged_child_run = json.loads(archive.read("run.json"))
        assert packaged_child_run["end_reason"] == "aimer_exited_17"

        publish_error_code, publish_error_session, _ = (
            run_integrated_session(
                integration_root / "publish-error",
                1,
                "benchmark_session_publish_error",
            ))
        assert publish_error_code == 2
        assert publish_error_session.finished is not None
        assert publish_error_session.finished[0] == "failed"
        assert publish_error_session.finished[1]["end_reason"] == (
            "benchmark_session_publish_error")

        terminal_failure_root = integration_root / "terminal-failure"
        terminal_failure_code, terminal_failure_session, _ = (
            run_integrated_session(
                terminal_failure_root,
                None,
                fail_finish=True,
            ))
        assert terminal_failure_code == 3
        assert terminal_failure_session.finished is not None
        terminal_failure_runs = list(
            terminal_failure_root.glob("*/run.json"))
        assert len(terminal_failure_runs) == 1
        terminal_failure_metadata = json.loads(
            terminal_failure_runs[0].read_text(encoding="utf-8"))
        assert terminal_failure_metadata["status"] == "failed"
        assert terminal_failure_metadata["end_reason"] == (
            "benchmark_session_publish_error")
        assert "synthetic terminal session write failure" in (
            terminal_failure_metadata["benchmark_session_error"])
        terminal_package = terminal_failure_runs[0].parent / (
            "analysis_package.zip")
        assert terminal_package.is_file()
        with zipfile.ZipFile(terminal_package, "r") as archive:
            packaged_run = json.loads(archive.read("run.json"))
        assert packaged_run["end_reason"] == (
            "benchmark_session_publish_error")


if __name__ == "__main__":
    main()
