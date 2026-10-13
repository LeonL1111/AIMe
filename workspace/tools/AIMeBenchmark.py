# Required Notice: Copyright (c) 2026 AIMe
# Full license: PolyForm Noncommercial License 1.0.0
# Complete license text located at repository root LICENSE file
# https://polyformproject.org/licenses/noncommercial/1.0.0

from __future__ import annotations

from AIMePaths import ROOT, RUNTIME_ROOT, VERSION_ROOT, EXECUTABLE, BENCHMARK_ROOT
import AIMePaths

import argparse
import csv
import copy
import ctypes
import ctypes.wintypes as wintypes
import hashlib
import json
import math
import os
import re
import shutil
import socket
import subprocess
import sys
import threading
import time
import unicodedata
import uuid
import zipfile
from dataclasses import dataclass, replace
from datetime import datetime, timezone
from pathlib import Path
from statistics import mean, median
from typing import Any, Callable, Iterable

from BenchmarkSession import (
    BenchmarkSessionError,
    BenchmarkSessionRuntime,
)
from TrackingProfile import (
    ANALYSIS_PACKAGE_SCHEMA,
    PACKAGE_MANIFEST_NAME,
    PROFILE_MEMBER_NAME,
    PROFILE_SCHEMA,
    VERSION_ID as FIXED_VERSION_ID,
    TrackingParameterManifest,
    TrackingProfileError,
    encode_json_document,
    load_tracking_manifest,
    load_tracking_profile,
    validate_tracking_profile_document,
)
from V123RuntimeContract import (
    ACTIVE_GPU_MODE,
    DATA_DIR as FIXED_DATA_DIR,
    MODEL_PATH as FIXED_MODEL_PATH,
    RUNTIME_CACHE_PATH as FIXED_RUNTIME_CACHE_PATH,
    TRACKING_PARAMETERS_SHA256,
    build_fixed_runtime_env,
    validate_fixed_model_file,
    validate_runtime_status,
)

DEFAULT_CONTROL_PORT = 47639
DEFAULT_DURATION_SEC = 900
DEFAULT_WARMUP_SEC = 10.0
DEFAULT_POLL_SEC = 1.0
MAX_CONTROL_RESPONSE_BYTES = 8 * 1024 * 1024
MAX_SCENARIO_LENGTH = 256
TRACKING_PARAMETER_LOCK_LEASE_MS = 30_000
TRACKING_PARAMETER_LOCK_HEARTBEAT_SEC = 5.0
TRACKING_PARAMETER_COUNT = 133
_RESULT_WRITER = None
HEAD_BODY_ADAPTIVE_PARAMETER = (
    "selection.body_first_head_fallback_enabled")
BODY_ANCHOR_OFFSET_PARAMETER = "control.body_anchor_offset_ratio"
AIM_REGION_ALGORITHM_REVISION = (
    "v1.23-person-fusion-body-first-head-fallback")
FIXED_HIGH_CONFIDENCE_THRESHOLD = 0.60
FIXED_NMS_THRESHOLD = 0.0
PASS_LIMITS = {
    "infer_total_ms_p95_max": 12.5,
    "infer_capture_ratio_min": 0.98,
    "mailbox_overwrite_rate_max": 0.01,
    "frame_to_publish_ms_p95_max": 36.0,
    "control_hz_p5_min": 400.0,
    "target_age_ms_p95_max": 80.0,
    "near_target_jitter_rms_px_max": 2.5,
    "overshoot_per_min_max": 3.0,
    "sign_flip_per_min_max": 10.0,
    "lost_events_per_min_max": 5.0,
    "memory_growth_mb_max": 150.0,
    "locked_sample_ratio_min": 0.10,
    "control_reachable_ratio_min": 0.99,
    "frame_to_publish_ms_p99_peak_max": 37.5,
}


def run_hidden_subprocess(
    args: Iterable[str], **kwargs: Any,
) -> subprocess.CompletedProcess[str]:
    """Run a Windows helper without creating a visible console window."""
    requested_shell = kwargs.pop("shell", False)
    if requested_shell is not False:
        raise ValueError("Benchmark helper subprocesses require shell=False")
    kwargs["shell"] = False
    if os.name == "nt":
        startupinfo = subprocess.STARTUPINFO()
        startupinfo.dwFlags |= subprocess.STARTF_USESHOWWINDOW
        startupinfo.wShowWindow = subprocess.SW_HIDE
        kwargs["startupinfo"] = startupinfo
        kwargs["creationflags"] = subprocess.CREATE_NO_WINDOW
    return subprocess.run(list(args), **kwargs)


SCENARIO_ALIASES = {
    "walking": "walking",
    "左右walking": "walking",
    "adad_reversal": "adad_reversal",
    "快速adad变向": "adad_reversal",
    "angle_hold": "angle_hold",
    "角度保持": "angle_hold",
    "static_fire": "static_fire",
    "静态开火": "static_fire",
    "live_observational": "live_observational",
    "实战观察": "live_observational",
}

ANALYSIS_PACKAGE_MEMBERS = (
    "run.json",
    PROFILE_MEMBER_NAME,
    "parameter_snapshot.json",
    "metrics.csv",
    "tracking_trace.csv",
    "tracking_episodes.csv",
    "selection_candidates.csv",
    "acquisition_trace.csv",
    "raw_input_trace.csv",
    "performance_telemetry.json",
    "summary.md",
)


def normalize_scenario_text(raw: Any) -> str:
    original = str(raw or "")
    if any(
        unicodedata.category(character) in {"Cc", "Cs"}
        for character in original
    ):
        raise ValueError("scenario must not contain control characters")
    scenario = original.strip()
    if not scenario:
        raise ValueError("scenario must not be empty")
    if len(scenario) > MAX_SCENARIO_LENGTH:
        raise ValueError(
            f"scenario must contain at most {MAX_SCENARIO_LENGTH} characters"
        )
    return scenario


def classify_scenario(scenario: str) -> str:
    normalized = unicodedata.normalize("NFKC", scenario).strip().casefold()
    normalized = re.sub(r"\s+", " ", normalized)
    return SCENARIO_ALIASES.get(normalized, "general")


def build_scenario_slug(scenario: str) -> str:
    validated = normalize_scenario_text(scenario)
    classification = classify_scenario(validated)
    if classification != "general":
        stem = classification
    else:
        ascii_text = unicodedata.normalize("NFKD", validated).encode(
            "ascii", "ignore"
        ).decode("ascii")
        stem = re.sub(r"[^a-z0-9]+", "-", ascii_text.casefold()).strip("-")
        stem = stem[:32].rstrip("-") or "custom"
    digest = hashlib.sha256(validated.encode("utf-8")).hexdigest()[:12]
    slug = f"{stem}-{digest}"
    if not re.fullmatch(r"[a-z0-9][a-z0-9_-]{0,47}-[0-9a-f]{12}", slug):
        raise ValueError("scenario could not be converted to a safe directory name")
    return slug

CAPTURE_STATUS_FIELDS = (
    "capture_requested_mode",
    "capture_effective_mode",
    "capture_window_found",
    "capture_window_pid",
    "capture_output_match",
    "capture_fallback_reason",
    "capture_config_valid",
    "capture_mode",
)

CONFIG_STATUS_FIELDS = (
    "target",
    "algorithm_revision",
    "head_body_adaptive_enabled",
    "body_aim_top_ratio",
    "tracking_config_revision",
    "tracking_profile_sha256",
    "game_sensitivity",
    "tracking_strength",
    "conf_threshold",
    "nms_threshold",
    "backend",
    "requested_gpu_mode",
    "active_gpu_mode",
    *CAPTURE_STATUS_FIELDS,
)

PERFORMANCE_TELEMETRY_SCHEMA = "aimer.v1.16.performance.v1"
PERFORMANCE_STAGE_FIELDS = (
    ("detector_infer_total", "Detector infer total", "infer_total_ms"),
    ("capture", "DXGI capture", "capture_ms"),
    ("gpu_preprocess", "GPU upload + preprocess", "preprocess_ms"),
    ("tensorrt_inference", "TensorRT RTX inference", "ort_run_ms"),
    ("gpu_decode_copy", "GPU decode + compact copy", "d2h_ms"),
    ("cpu_topk_decode", "CPU End-to-End TopK decode", "postprocess_ms"),
    ("tracking", "Tracking", "track_ms"),
    ("detect_loop", "Detect loop", "detect_loop_ms"),
    ("frame_to_publish", "Frame to publish", "frame_to_publish_ms"),
    ("infer_pipeline", "Inference pipeline", "infer_pipeline_ms"),
)

STATUS_FIELDS = [
    "running", "paused", "backend", "driver", "target", "game_sensitivity",
    "target_name", "algorithm_revision", "requested_target_class_id",
    "effective_target_family", "head_body_adaptive_enabled",
    "body_aim_top_ratio", "allowed_class_mask", "body_class_id",
    "head_class_id", "selected_class_id", "active_aim_region",
    "aim_region_switch_reason", "aim_anchor_revision",
    "aim_region_switch_count", "body_candidate_count",
    "head_candidate_count", "paired_person_count", "ambiguous_pair_count",
    "tracking_config_revision", "tracking_profile_sha256",
    "tracking_strength",
    "conf_threshold", "nms_threshold", "fps_1s", "fps_5s", "capture_fps",
    "infer_fps", "infer_capacity_fps", "infer_fps_p1", "infer_fps_p50", "infer_fps_p95",
    "infer_total_sample_count", "pipeline_sample_count", "performance_sample_limit",
    "infer_total_ms_avg", "infer_total_ms_p50", "infer_total_ms_p95", "infer_total_ms_p99",
    "capture_published_count", "mailbox_overwrite_count",
    "dxgi_accumulated_drop_count", "dxgi_timestamp_error_count",
    "capture_ms_avg", "capture_ms_p95", "capture_ms_p99",
    "preprocess_ms_avg", "preprocess_ms_p95", "preprocess_ms_p99",
    "ort_run_ms_avg", "ort_run_ms_p95", "ort_run_ms_p99",
    "postprocess_ms_avg", "postprocess_ms_p95", "postprocess_ms_p99",
    "h2d_ms_avg", "h2d_ms_p95", "h2d_ms_p99",
    "cuda_compute_ms_avg", "cuda_compute_ms_p95", "cuda_compute_ms_p99",
    "d2h_ms_avg", "d2h_ms_p95", "d2h_ms_p99",
    "track_ms_avg", "track_ms_p95", "track_ms_p99",
    "detect_loop_ms_avg", "detect_loop_ms_p95", "detect_loop_ms_p99",
    "frame_to_publish_ms_avg", "frame_to_publish_ms_p95", "frame_to_publish_ms_p99",
    "infer_pipeline_ms_avg", "infer_pipeline_ms_p95", "infer_pipeline_ms_p99",
    "io_binding_enabled", "cuda_graph_enabled", "cuda_graph_fallback_reason",
    "requested_gpu_mode", "active_gpu_mode", "gpu_mode_self_test_passed",
    "gpu_mode_fallback_reason",
    "model_id", "model_path", "model_sha256", "model_adapter",
    "model_contract_sha256", "tracking_parameters_sha256",
    "model_runtime_cache_path", "model_input_name", "model_input_dtype",
    "model_input_shape", "model_output_name", "model_output_dtype",
    "model_output_shape", "model_output_fields", "model_class_remap",
    "model_coordinate_space", "model_end_to_end", "model_external_nms",
    "model_legacy_8400_decoder",
    "control_hz", "lock_state", "missed_frames", "output_index",
    *CAPTURE_STATUS_FIELDS,
    "capture_left", "capture_top", "capture_width",
    "capture_height", "capture_crop_width", "capture_crop_height", "track_id",
    "candidate_count", "crowd_mode", "track_switch_count", "settings_source",
    "target_error_px", "target_age_ms", "mouse_speed", "mouse_accel",
    "assist_state", "target_speed_px_s", "prediction_lead_ms",
    "stale_drop_count", "unstable_suppressed_count", "assist_suppressed_count",
    "near_target_jitter_rms_px", "telemetry_samples", "locked_samples",
    "near_target_samples", "sign_flip_count", "overshoot_count", "uptime",
    "tracking_trace_session_id", "tracking_trace_recording",
    "tracking_trace_dropped_count", "acquisition_trace_dropped_count",
    "raw_input_trace_dropped_count", "raw_input_registered",
    "raw_input_error",
    "last_error",
]

CSV_FIELDS = [
    "timestamp", "elapsed_sec", "version", "pid", "attached_existing",
    "cs2_running", "control_reachable", "process_alive", "process_cpu_percent",
    "process_ram_mb", "gpu_util_percent", "gpu_memory_mb",
    "resource_sample_time", "resource_sample_age_ms", "resource_sample_error",
    *STATUS_FIELDS,
]

RAW_INPUT_FIELDS = [
    "session_id", "record_id", "raw_input_qpc_ticks",
    "raw_input_qpc_frequency", "raw_input_qpc_time_ms",
    "raw_input_time_ms", "raw_input_qpc_to_steady_offset_ms",
    "raw_input_device", "raw_input_event_kind", "raw_input_relative",
    "raw_input_dx", "raw_input_dy", "raw_input_button_flags",
    "raw_input_wheel_delta", "raw_input_horizontal_wheel_delta",
    "raw_input_left_down", "raw_input_left_up", "raw_input_right_down",
    "raw_input_right_up", "raw_input_middle_down", "raw_input_middle_up",
    "raw_input_button4_down", "raw_input_button4_up",
    "raw_input_button5_down", "raw_input_button5_up",
]

TRACE_FIELDS = [
    "session_id", "record_id", "sequence_id", "generation", "event_type",
    "end_reason", "target_name", "algorithm_revision", "has_target",
    "requested_target_class_id", "effective_target_family",
    "head_body_adaptive_enabled", "body_aim_top_ratio",
    "allowed_class_mask", "body_class_id", "head_class_id",
    "selected_class_id", "active_aim_region", "aim_region_switch_reason",
    "aim_anchor_revision", "aim_region_switch_count",
    "body_candidate_count", "head_candidate_count", "paired_person_count",
    "ambiguous_pair_count",
    "lock_state", "track_id", "track_observations", "candidate_count",
    "high_candidate_count", "low_candidate_count",
    "shadow_low_candidate_count", "candidate_overflow_count",
    "observed_this_frame", "crowd_mode", "selected_tracklet_id",
    "previous_tracklet_id", "selection_state", "selection_reason",
    "selected_target_visible", "identity_ambiguous", "occlusion_detected",
    "occluder_tracklet_id", "successor_anchor_x", "successor_anchor_y",
    "successor_distance_px", "visible_tracklet_count",
    "retained_tracklet_count", "association_visible", "selection_visible",
    "measurement_quality", "association_stage", "association_cost",
    "association_second_best_margin", "low_confidence_match",
    "low_match_reject_reason", "last_high_age_ms", "track_age_ms", "track_confirmed",
    "track_missed_frames", "ocm_horizon_ms", "ocm_actual_dt_ms",
    "ocm_velocity_x", "ocm_velocity_y", "ocm_prediction_dt_ms",
    "ocm_velocity_trusted", "oru_applied", "oru_steps", "oru_gap_ms",
    "oru_reject_reason", "sign_flip",
    "coasting", "rate_limited", "acceleration_limited", "fire_down",
    "fire_pressed_edge", "burst_id",
    "frame_dt_ms", "presentation_time_ms", "target_age_ms", "missed_seconds",
    "raw_error_x", "raw_error_y", "estimated_error_x", "estimated_error_y",
    "predicted_error_x", "predicted_error_y", "effective_error_x",
    "effective_error_y", "target_velocity_x", "target_velocity_y",
    "mixed_velocity_x", "mixed_velocity_y", "local_target_velocity_x",
    "local_target_velocity_y", "capture_sequence",
    "global_motion_reference_sequence", "global_motion_valid",
    "global_motion_mode", "global_motion_x", "global_motion_y",
    "global_motion_rotation_deg", "global_motion_scale",
    "global_motion_inliers", "global_motion_inlier_ratio",
    "global_motion_covered_cells", "global_motion_coverage_ratio",
    "global_motion_residual_px", "global_motion_p90_residual_px",
    "global_motion_variance_x", "global_motion_variance_y",
    "global_motion_ms", "pending_command_effect_x",
    "pending_command_effect_y", "position_servo_term_x",
    "position_servo_term_y", "velocity_servo_term_x",
    "velocity_servo_term_y",
    "box_width", "box_height", "detection_confidence",
    "raw_box_center_x", "raw_box_center_y", "raw_box_width",
    "raw_box_height", "filtered_box_center_x", "filtered_box_center_y",
    "filtered_box_width", "filtered_box_height", "raw_aim_point_x",
    "raw_aim_point_y", "filtered_aim_point_x", "filtered_aim_point_y",
    "final_aim_point_x", "final_aim_point_y", "innovation_x",
    "innovation_y", "position_nis", "nis_x", "nis_y", "maneuver_x",
    "maneuver_y", "measurement_residual_px",
    "association_score", "bandwidth",
    "target_scale", "velocity_confidence", "velocity_confidence_x",
    "velocity_confidence_y", "gmc_velocity_weight",
    "reacquire_gain_enabled", "fire_gain_enabled", "desired_rate_x",
    "desired_rate_y", "control_rate_start_x", "control_rate_start_y",
    "control_rate_end_x", "control_rate_end_y", "game_sensitivity",
    "tracking_strength", "conf_threshold", "nms_threshold",
    "direction_change_x", "direction_change_y",
    "direction_brake_triggered_x", "direction_brake_triggered_y",
    "direction_old_rate_x", "direction_old_rate_y",
    "direction_new_demand_x", "direction_new_demand_y",
    "direction_rate_after_x", "direction_rate_after_y",
    "direction_response_ms_x", "direction_response_ms_y",
    "direction_brake_ticks_x", "direction_brake_ticks_y",
    "direction_wrong_way_ticks_x", "direction_wrong_way_ticks_y",
    "direction_residual_cleared_x", "direction_residual_cleared_y",
    "damping_ratio", "observer_measurement_accepted",
    "observer_measurement_status",
    "first_command_delay_ms", "emitted_mouse_x",
    "emitted_mouse_y", "assist_state",
    "radial_error_px", "along_motion_lag_px", "along_motion_lag_abs_px",
    "radial_group", "head_size_group",
]

ACQUISITION_FIELDS = [
    "session_id", "record_id", "sequence_id", "generation",
    "capture_sequence", "target_name", "algorithm_revision",
    "requested_target_class_id", "effective_target_family",
    "head_body_adaptive_enabled", "body_aim_top_ratio",
    "allowed_class_mask", "body_class_id", "head_class_id",
    "selected_class_id", "active_aim_region", "aim_region_switch_reason",
    "aim_anchor_revision", "aim_region_switch_count",
    "body_candidate_count", "head_candidate_count", "paired_person_count",
    "ambiguous_pair_count",
    "presentation_time_ms", "inference_start_time_ms",
    "inference_completed_time_ms", "tracking_completed_time_ms",
    "snapshot_publish_time_ms", "control_publish_time_ms",
    "control_plan_eligible_time_ms", "controller_start_time_ms",
    "nonzero_command_time_ms",
    "raw_candidate_count", "preferred_class_max_raw_confidence",
    "preferred_class_above_threshold_count", "pre_nms_candidate_count",
    "post_nms_candidate_count", "tracker_candidate_count",
    "initial_lock_radius_rejected", "successor_gate_rejected",
    "tracker_accepted", "new_track_acquired", "track_established",
    "control_published", "control_plan_eligible", "controller_started",
    "nonzero_command_emitted", "track_id", "lock_state",
    "candidate_valid", "candidate_class_id", "class_id",
    "candidate_confidence", "candidate_box_x", "candidate_box_y",
    "candidate_box_width", "candidate_box_height",
    "candidate_aim_point_x", "candidate_aim_point_y",
    "aim_point_x", "aim_point_y",
    "candidate_center_distance_px", "center_distance_px",
    "candidate_applied_gate_px", "applied_gate_px",
    "candidate_rejection_reason",
    "rejection_reason", "no_output_reason",
    "conf_threshold", "nms_threshold", "raw_box_center_x",
    "raw_box_center_y", "raw_box_width", "raw_box_height",
    "filtered_box_center_x", "filtered_box_center_y",
    "filtered_box_width", "filtered_box_height", "raw_aim_point_x",
    "raw_aim_point_y", "filtered_aim_point_x", "filtered_aim_point_y",
    "final_aim_point_x", "final_aim_point_y",
]

SELECTION_CANDIDATE_FIELDS = [
    "session_id", "record_id", "sequence_id", "presentation_time_ms",
    "target_name", "algorithm_revision", "requested_target_class_id",
    "effective_target_family", "head_body_adaptive_enabled",
    "body_aim_top_ratio", "allowed_class_mask", "body_class_id",
    "head_class_id", "selected_class_id", "active_aim_region",
    "aim_region_switch_reason", "aim_anchor_revision",
    "aim_region_switch_count", "body_candidate_count",
    "head_candidate_count", "paired_person_count", "ambiguous_pair_count",
    "selection_state", "selection_reason", "selected_tracklet_id",
    "previous_tracklet_id", "occluder_tracklet_id", "identity_ambiguous",
    "occlusion_detected", "successor_anchor_x", "successor_anchor_y",
    "tracklet_id", "candidate_valid", "class_id", "detection_role",
    "person_tracklet_id", "paired", "pair_cost", "pair_ambiguous",
    "active_region_candidate", "selected", "visible",
    "box_x", "box_y",
    "box_width", "box_height", "confidence", "observations", "match_cost",
    "aim_point_x", "aim_point_y", "center_distance_px", "applied_gate_px",
    "rejection_reason",
    "association_visible", "selection_visible", "measurement_quality",
    "association_stage", "second_best_margin", "low_match_reject_reason",
    "last_high_age_ms", "track_age_ms", "track_confirmed", "missed_frames",
    "ocm_horizon_ms", "ocm_actual_dt_ms", "ocm_velocity_x",
    "ocm_velocity_y", "ocm_prediction_dt_ms", "ocm_velocity_trusted",
    "distance_to_selected_px", "distance_to_successor_anchor_px",
    "iou_with_selected",
]

EPISODE_FIELDS = [
    "session_id", "episode_index", "track_id", "target_name", "generation",
    "start_presentation_time_ms", "end_presentation_time_ms", "duration_ms",
    "sample_count", "observed_count", "active_count", "coasting_count",
    "unstable_count", "stale_count", "axis_sign_flip_count",
    "rate_limited_count", "acceleration_limited_count",
    "radial_error_px_p50", "radial_error_px_p95", "radial_error_px_max",
    "first_error_px", "peak_error_px", "recovery_20_to_5_ms",
    "recovery_20_to_2_ms", "max_consecutive_wrong_way_ms",
    "first_nonzero_command_ms", "never_controlled",
    "preexisting_at_trace_start",
    "along_motion_lag_abs_px_p50", "along_motion_lag_abs_px_p95",
    "center_error_rotation_turns", "end_reason",
]


@dataclass(frozen=True)
class RuntimePaths:
    tool_dir: Path
    root_dir: Path
    shared_dir: Path
    executable: Path
    version_id: str
    data_dir: Path


@dataclass
class ManagedProcess:
    process: subprocess.Popen[str]
    log_handle: Any
    pump_threads: list[threading.Thread]

    def close_log(self) -> None:
        try:
            self.log_handle.flush()
            self.log_handle.close()
        except OSError:
            pass


class ControlClient:
    def __init__(self, port: int) -> None:
        self.port = port
        self._v2 = None
        if getattr(AIMePaths, 'WORKER_LAUNCH', None) is not None:
            import WorkerControl
            value = WorkerControl.current()
            WorkerControl.require(value is not None and port == value['launch']['core_identity']['control_port'],
                                  'WORKER_CORE_PORT')
            self._v2 = WorkerControl.ControlClient(value)

    def request_payload(
        self,
        payload: dict[str, Any],
        timeout: float = 0.6,
    ) -> dict[str, Any] | None:
        if self._v2 is not None:
            return self._v2.request_payload(payload, timeout)
        if not isinstance(payload, dict) or not isinstance(
            payload.get("command"), str
        ):
            return None
        try:
            encoded = (
                json.dumps(
                    payload,
                    ensure_ascii=False,
                    separators=(",", ":"),
                    allow_nan=False,
                )
                + "\n"
            ).encode("utf-8")
        except (TypeError, ValueError, UnicodeEncodeError):
            return None
        if len(encoded) > 65_536:
            return None

        try:
            with socket.create_connection(
                ("127.0.0.1", self.port), timeout=timeout
            ) as sock:
                sock.settimeout(timeout)
                sock.sendall(encoded)
                chunks: list[bytes] = []
                total = 0
                while True:
                    chunk = sock.recv(8192)
                    if not chunk:
                        break
                    chunks.append(chunk)
                    total += len(chunk)
                    if total > MAX_CONTROL_RESPONSE_BYTES:
                        raise OSError("control response exceeded size limit")
                    if b"\n" in chunk:
                        break
            raw = b"".join(chunks).split(b"\n", 1)[0].decode(
                "utf-8", errors="strict"
            )
            result = json.loads(raw or "{}")
            return result if isinstance(result, dict) else None
        except (OSError, UnicodeDecodeError, json.JSONDecodeError):
            return None

    def request(
        self,
        command: str,
        value: Any = None,
        timeout: float = 0.6,
    ) -> dict[str, Any] | None:
        payload: dict[str, Any] = {"command": command}
        if value is not None:
            payload["value"] = value
        return self.request_payload(payload, timeout=timeout)

    def wait_ready(
        self,
        timeout_sec: float,
        cancelled: Callable[[], bool] | None = None,
    ) -> dict[str, Any] | None:
        deadline = time.monotonic() + timeout_sec
        while time.monotonic() < deadline:
            if callable(cancelled) and cancelled():
                return None
            status = self.request("get_status", timeout=0.5)
            if status and status.get("ok"):
                return status
            time.sleep(0.2)
        return None


def utc_timestamp() -> str:
    return datetime.now(timezone.utc).isoformat(timespec="seconds").replace(
        "+00:00", "Z"
    )


def validated_runtime_profile(
    response: dict[str, Any],
    manifest: TrackingParameterManifest,
    *,
    created_at: str | None = None,
):
    if response.get("ok") is not True:
        raise RuntimeError("runtime rejected the tracking parameter snapshot")
    revision = response.get("revision")
    if type(revision) is not int or revision < 1:
        raise RuntimeError("runtime returned an invalid tracking revision")
    if str(response.get("manifest_sha256", "")).upper() != manifest.sha256:
        raise RuntimeError("runtime tracking manifest SHA-256 mismatches")
    parameters = response.get("parameters")
    if not isinstance(parameters, dict):
        raise RuntimeError("runtime did not return the complete tracking parameters")
    try:
        return validate_tracking_profile_document(
            {
                "schema": PROFILE_SCHEMA,
                "version": FIXED_VERSION_ID,
                "manifest_sha256": manifest.sha256,
                "profile_sha256": str(
                    response.get("profile_sha256", "")
                ).upper(),
                "created_at": created_at or utc_timestamp(),
                "parameters": parameters,
            },
            manifest,
            source_name="Benchmark runtime snapshot",
        )
    except TrackingProfileError as exc:
        raise RuntimeError(
            f"runtime tracking parameter snapshot is invalid: {exc.code}: {exc}"
        ) from exc


class TrackingParameterLease:
    def __init__(
        self,
        client: ControlClient,
        session_id: str,
        manifest: TrackingParameterManifest,
        *,
        owner_pid: int | None = None,
        lease_ms: int = TRACKING_PARAMETER_LOCK_LEASE_MS,
        heartbeat_sec: float = TRACKING_PARAMETER_LOCK_HEARTBEAT_SEC,
    ) -> None:
        self.client = client
        self.session_id = str(session_id)
        self.manifest = manifest
        self.owner_pid = int(owner_pid if owner_pid is not None else os.getpid())
        self.lease_ms = int(lease_ms)
        self.heartbeat_sec = float(heartbeat_sec)
        self.acquired = False
        self.acquired_at = ""
        self.last_heartbeat_at = ""
        self.next_heartbeat = 0.0
        self.revision = 0
        self.profile_sha256 = ""
        self.lock_info: dict[str, Any] = {}
        self.snapshot_response: dict[str, Any] = {}

    def _validate_locked_response(
        self,
        response: dict[str, Any] | None,
        *,
        require_parameters: bool,
    ) -> dict[str, Any]:
        if not isinstance(response, dict) or response.get("ok") is not True:
            raise RuntimeError(f"tracking parameter lock request failed: {response}")
        if response.get("locked") is not True:
            raise RuntimeError("tracking parameter lock is no longer held")
        lock = response.get("lock")
        if not isinstance(lock, dict):
            raise RuntimeError("tracking parameter lock metadata is missing")
        if str(lock.get("session_id", "")) != self.session_id:
            raise RuntimeError("tracking parameter lock session changed")
        if int(lock.get("owner_pid", 0) or 0) != self.owner_pid:
            raise RuntimeError("tracking parameter lock owner changed")
        revision = response.get("revision")
        lock_revision = lock.get("revision")
        if type(revision) is not int or revision < 1 or lock_revision != revision:
            raise RuntimeError("tracking parameter lock revision is invalid")
        manifest_sha256 = str(response.get("manifest_sha256", "")).upper()
        profile_sha256 = str(response.get("profile_sha256", "")).upper()
        if (
            manifest_sha256 != self.manifest.sha256
            or str(lock.get("manifest_sha256", "")).upper() != manifest_sha256
            or str(lock.get("profile_sha256", "")).upper() != profile_sha256
        ):
            raise RuntimeError("tracking parameter lock hashes are inconsistent")
        if self.revision and (
            revision != self.revision or profile_sha256 != self.profile_sha256
        ):
            raise RuntimeError("tracking parameters changed while Benchmark was locked")
        if require_parameters:
            validated_runtime_profile(response, self.manifest)
        self.revision = revision
        self.profile_sha256 = profile_sha256
        self.lock_info = dict(lock)
        return response

    def acquire(self) -> dict[str, Any]:
        if self.acquired:
            raise RuntimeError("tracking parameter lock is already acquired")
        response = self.client.request_payload(
            {
                "command": "lock_tracking_parameters",
                "session_id": self.session_id,
                "owner_pid": self.owner_pid,
                "lease_ms": self.lease_ms,
            },
            timeout=1.5,
        )
        try:
            self._validate_locked_response(response, require_parameters=False)
            snapshot = self.client.request_payload(
                {"command": "get_tracking_parameters"}, timeout=1.5
            )
            self.snapshot_response = dict(
                self._validate_locked_response(snapshot, require_parameters=True)
            )
        except BaseException:
            self.client.request_payload(
                {
                    "command": "unlock_tracking_parameters",
                    "session_id": self.session_id,
                },
                timeout=1.0,
            )
            raise
        self.acquired = True
        self.acquired_at = utc_timestamp()
        self.last_heartbeat_at = self.acquired_at
        self.next_heartbeat = time.monotonic() + self.heartbeat_sec
        return dict(self.snapshot_response)

    def heartbeat_if_due(self, *, force: bool = False) -> None:
        if not self.acquired:
            raise RuntimeError("tracking parameter lock is not held")
        now = time.monotonic()
        if not force and now < self.next_heartbeat:
            return
        response = self.client.request_payload(
            {
                "command": "heartbeat_tracking_parameters_lock",
                "session_id": self.session_id,
            },
            timeout=1.5,
        )
        self._validate_locked_response(response, require_parameters=False)
        self.last_heartbeat_at = utc_timestamp()
        self.next_heartbeat = now + self.heartbeat_sec

    def verify(self) -> dict[str, Any]:
        if not self.acquired:
            raise RuntimeError("tracking parameter lock is not held")
        self.heartbeat_if_due(force=True)
        response = self.client.request_payload(
            {"command": "get_tracking_parameters"}, timeout=1.5
        )
        validated = self._validate_locked_response(
            response, require_parameters=True
        )
        self.snapshot_response = dict(validated)
        return dict(validated)

    def release(self) -> dict[str, Any]:
        if not self.acquired:
            return {"ok": True, "locked": False, "already_released": True}
        try:
            response = self.client.request_payload(
                {
                    "command": "unlock_tracking_parameters",
                    "session_id": self.session_id,
                },
                timeout=1.5,
            )
            if (
                not isinstance(response, dict)
                or response.get("ok") is not True
                or response.get("locked") is not False
            ):
                raise RuntimeError(
                    f"tracking parameter unlock failed: {response}"
                )
            return response
        finally:
            self.acquired = False

    def metadata(self) -> dict[str, Any]:
        return {
            "session_id": self.session_id,
            "owner_pid": self.owner_pid,
            "revision": self.revision,
            "manifest_sha256": self.manifest.sha256,
            "profile_sha256": self.profile_sha256,
            "lease_ms": self.lease_ms,
            "heartbeat_interval_sec": self.heartbeat_sec,
            "acquired_at": self.acquired_at,
            "last_heartbeat_at": self.last_heartbeat_at,
            "locked": self.acquired,
            "lock": dict(self.lock_info),
        }


class FILETIME(ctypes.Structure):
    _fields_ = [("dwLowDateTime", wintypes.DWORD), ("dwHighDateTime", wintypes.DWORD)]


class PROCESS_MEMORY_COUNTERS(ctypes.Structure):
    _fields_ = [
        ("cb", wintypes.DWORD),
        ("PageFaultCount", wintypes.DWORD),
        ("PeakWorkingSetSize", ctypes.c_size_t),
        ("WorkingSetSize", ctypes.c_size_t),
        ("QuotaPeakPagedPoolUsage", ctypes.c_size_t),
        ("QuotaPagedPoolUsage", ctypes.c_size_t),
        ("QuotaPeakNonPagedPoolUsage", ctypes.c_size_t),
        ("QuotaNonPagedPoolUsage", ctypes.c_size_t),
        ("PagefileUsage", ctypes.c_size_t),
        ("PeakPagefileUsage", ctypes.c_size_t),
    ]


class ProcessSampler:
    PROCESS_QUERY_LIMITED_INFORMATION = 0x1000
    PROCESS_VM_READ = 0x0010

    def __init__(self, pid: int | None) -> None:
        self.pid = pid
        self.cpu_count = max(1, os.cpu_count() or 1)
        self.previous_wall: float | None = None
        self.previous_cpu: float | None = None
        self.available = os.name == "nt" and pid is not None
        self._pinned = None
        launch = getattr(AIMePaths, 'WORKER_LAUNCH', None)
        if launch is not None:
            if pid != launch['launch']['core_identity']['core_pid']:
                raise RuntimeError('WORKER_CORE_PID')
            self._pinned = launch['process']
        if not self.available:
            return

        self.kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
        self.psapi = ctypes.WinDLL("psapi", use_last_error=True)
        self.OpenProcess = self.kernel32.OpenProcess
        self.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
        self.OpenProcess.restype = wintypes.HANDLE
        self.CloseHandle = self.kernel32.CloseHandle
        self.CloseHandle.argtypes = [wintypes.HANDLE]
        self.CloseHandle.restype = wintypes.BOOL
        self.GetProcessTimes = self.kernel32.GetProcessTimes
        self.GetProcessTimes.argtypes = [
            wintypes.HANDLE,
            ctypes.POINTER(FILETIME), ctypes.POINTER(FILETIME),
            ctypes.POINTER(FILETIME), ctypes.POINTER(FILETIME),
        ]
        self.GetProcessTimes.restype = wintypes.BOOL
        self.GetProcessMemoryInfo = self.psapi.GetProcessMemoryInfo
        self.GetProcessMemoryInfo.argtypes = [
            wintypes.HANDLE, ctypes.POINTER(PROCESS_MEMORY_COUNTERS), wintypes.DWORD
        ]
        self.GetProcessMemoryInfo.restype = wintypes.BOOL

    @staticmethod
    def _filetime_seconds(value: FILETIME) -> float:
        ticks = (int(value.dwHighDateTime) << 32) + int(value.dwLowDateTime)
        return ticks / 10_000_000.0

    def sample(self) -> dict[str, Any]:
        if self._pinned is not None:
            now = time.monotonic()
            process_cpu, ram_mb = self._pinned.resource_values()
            cpu_percent: float | str = ""
            if self.previous_wall is not None and self.previous_cpu is not None:
                wall_delta = max(1e-6, now - self.previous_wall)
                cpu_delta = max(0.0, process_cpu - self.previous_cpu)
                cpu_percent = min(100.0, 100.0 * cpu_delta / (wall_delta * self.cpu_count))
            self.previous_wall, self.previous_cpu = now, process_cpu
            return {'process_alive': True, 'process_cpu_percent': cpu_percent, 'process_ram_mb': ram_mb}
        if not self.available or self.pid is None:
            return {"process_alive": "", "process_cpu_percent": "", "process_ram_mb": ""}

        handle = self.OpenProcess(
            self.PROCESS_QUERY_LIMITED_INFORMATION | self.PROCESS_VM_READ,
            False,
            self.pid,
        )
        if not handle:
            return {"process_alive": False, "process_cpu_percent": "", "process_ram_mb": ""}

        try:
            creation = FILETIME()
            exit_time = FILETIME()
            kernel = FILETIME()
            user = FILETIME()
            counters = PROCESS_MEMORY_COUNTERS()
            counters.cb = ctypes.sizeof(PROCESS_MEMORY_COUNTERS)
            now = time.monotonic()
            cpu_percent: float | str = ""

            if self.GetProcessTimes(
                handle,
                ctypes.byref(creation), ctypes.byref(exit_time),
                ctypes.byref(kernel), ctypes.byref(user),
            ):
                process_cpu = self._filetime_seconds(kernel) + self._filetime_seconds(user)
                if self.previous_wall is not None and self.previous_cpu is not None:
                    wall_delta = max(1e-6, now - self.previous_wall)
                    cpu_delta = max(0.0, process_cpu - self.previous_cpu)
                    cpu_percent = min(100.0, 100.0 * cpu_delta / (wall_delta * self.cpu_count))
                self.previous_wall = now
                self.previous_cpu = process_cpu

            ram_mb: float | str = ""
            if self.GetProcessMemoryInfo(handle, ctypes.byref(counters), ctypes.sizeof(counters)):
                ram_mb = counters.WorkingSetSize / (1024.0 * 1024.0)

            return {
                "process_alive": True,
                "process_cpu_percent": cpu_percent,
                "process_ram_mb": ram_mb,
            }
        finally:
            self.CloseHandle(handle)


def sanitize_version_id(raw: str) -> str:
    clean = "".join(ch if ch.isalnum() or ch in "._-" else "_" for ch in raw.strip())
    return clean.strip("._-") or "unknown-version"


def ancestors_inclusive(path: Path, limit: int = 6) -> Iterable[Path]:
    current = path.resolve()
    for _ in range(limit):
        yield current
        if current.parent == current:
            break
        current = current.parent


def infer_version_id(tool_dir: Path) -> str:
    env_version = os.environ.get("AIME_VERSION")
    if env_version:
        return sanitize_version_id(env_version)

    for directory in ancestors_inclusive(tool_dir):
        version_file = directory / "VERSION.json"
        if version_file.exists():
            try:
                data = json.loads(version_file.read_text(encoding="utf-8"))
                version = str(data.get("version", "")).strip()
                if version:
                    return sanitize_version_id(version)
            except (OSError, json.JSONDecodeError):
                pass
        if directory.name.lower().startswith("v") and any(ch.isdigit() for ch in directory.name):
            return sanitize_version_id(directory.name)
    return sanitize_version_id(tool_dir.parent.name)


def find_executable(candidates: Iterable[Path]) -> Path | None:
    explicit = os.environ.get("AIME_EXE")
    if explicit:
        path = Path(explicit).expanduser().resolve()
        if path.is_file():
            return path

    relative_candidates = (
        Path("AIMe.exe"),
        Path("bin/AIMe.exe"),
        Path("Release/AIMe.exe"),
        Path("x64/Release/AIMe.exe"),
        Path("build/Release/AIMe.exe"),
        Path("out/build/x64-Release/AIMe.exe"),
    )
    seen: set[Path] = set()
    for root in candidates:
        try:
            root = root.resolve()
        except OSError:
            continue
        if root in seen:
            continue
        seen.add(root)
        for relative in relative_candidates:
            candidate = root / relative
            if candidate.is_file():
                return candidate
    return None


def resolve_paths() -> RuntimePaths:
    FIXED_DATA_DIR.mkdir(parents=True, exist_ok=True)
    return RuntimePaths(
        tool_dir=Path(__file__).resolve().parent,
        root_dir=ROOT,
        shared_dir=RUNTIME_ROOT,
        executable=EXECUTABLE,
        version_id=FIXED_VERSION_ID,
        data_dir=FIXED_DATA_DIR,
    )


def build_process_env(paths: RuntimePaths) -> dict[str, str]:
    env = build_fixed_runtime_env(os.environ)
    env["AIME_ROOT"] = str(paths.root_dir)
    env["AIME_SHARED_ROOT"] = str(paths.shared_dir)
    tensor_rt_root = Path(env.get("AIME_TRT_RTX_ROOT", str(RUNTIME_ROOT)))
    ort_root = Path(env.get(
        "AIME_ORT_ROOT", tensor_rt_root / "onnxruntime-win-x64-1.25.1"))
    provider_root = Path(env.get(
        "AIME_TRT_RTX_EP_ROOT",
        tensor_rt_root / "TensorRT-RTX-EP-ABI-v0.3.0-cu12"))
    cuda_root = Path(env.get("AIME_CUDA_ROOT", tensor_rt_root / "CUDA 12.9"))
    env["AIME_TRT_RTX_ROOT"] = str(tensor_rt_root)
    env["AIME_ORT_ROOT"] = str(ort_root)
    env["AIME_TRT_RTX_EP_ROOT"] = str(provider_root)
    env["AIME_CUDA_ROOT"] = str(cuda_root)
    env["PATH"] = os.pathsep.join([
        str(paths.executable.parent),
        str(paths.shared_dir),
        str(ort_root / "lib"),
        str(provider_root),
        str(cuda_root / "bin"),
        env.get("PATH", ""),
    ])
    return env


def resolve_model_path(paths: RuntimePaths) -> Path:
    return FIXED_MODEL_PATH


def load_saved_target(paths: RuntimePaths) -> str:
    candidates = (
        paths.data_dir / "settings.json",
    )
    for path in candidates:
        try:
            payload = json.loads(path.read_text(encoding="utf-8"))
        except (OSError, UnicodeDecodeError, json.JSONDecodeError):
            continue
        target = str(payload.get("target", "")).strip()
        if target in {"ct", "ct_head", "t", "t_head"}:
            return target
    return "ct_head"


def resolve_requested_target(
    paths: RuntimePaths,
    args: argparse.Namespace,
    status: dict[str, Any] | None = None,
) -> str:
    if args.target != "current":
        return args.target
    runtime_target = str((status or {}).get("target", "")).strip()
    if runtime_target in {"ct", "ct_head", "t", "t_head"}:
        return runtime_target
    return load_saved_target(paths)


def build_start_command(paths: RuntimePaths, args: argparse.Namespace) -> list[str]:
    target = str(getattr(args, "resolved_target", "") or
                 resolve_requested_target(paths, args))
    command = [
        str(paths.executable),
        "-n", "cs2",
        "-t", target,
        "--game-sensitivity", f"{args.game_sensitivity:.4f}",
        "--tracking-strength", f"{args.tracking_strength:.4f}",
        "-m", str(resolve_model_path(paths)),
        "--control-port", str(args.control_port),
        "--output-index", "0",
        "--capture-mode", "cs2-window",
        "--aim-mapping", "adaptive_resolution",
        "--settings-source", f"benchmark:{paths.version_id}",
    ]
    return command


def validate_launch_inputs(paths: RuntimePaths, args: argparse.Namespace) -> None:
    if not paths.executable.is_file():
        raise FileNotFoundError(f"AIMe.exe not found: {paths.executable}")
    validate_fixed_model_file(resolve_model_path(paths))
    build_fixed_runtime_env(os.environ)


def pump_stream(stream: Any, log_handle: Any, prefix: str) -> None:
    try:
        for line in iter(stream.readline, ""):
            if not line:
                break
            log_handle.write(f"[{prefix}] {line}")
            log_handle.flush()
    finally:
        try:
            stream.close()
        except OSError:
            pass


def launch_process(paths: RuntimePaths, args: argparse.Namespace, log_path: Path) -> ManagedProcess:
    validate_launch_inputs(paths, args)
    log_handle = log_path.open("a", encoding="utf-8", buffering=1)
    startupinfo = None
    creationflags = 0
    if os.name == "nt":
        startupinfo = subprocess.STARTUPINFO()
        startupinfo.dwFlags |= subprocess.STARTF_USESHOWWINDOW
        creationflags = getattr(subprocess, "CREATE_NO_WINDOW", 0)

    process = subprocess.Popen(
        build_start_command(paths, args),
        cwd=paths.executable.parent,
        env=build_process_env(paths),
        stdin=subprocess.DEVNULL,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        encoding="utf-8",
        errors="replace",
        bufsize=1,
        startupinfo=startupinfo,
        creationflags=creationflags,
    )
    threads: list[threading.Thread] = []
    for stream, prefix in ((process.stdout, "stdout"), (process.stderr, "stderr")):
        if stream is None:
            continue
        thread = threading.Thread(target=pump_stream, args=(stream, log_handle, prefix), daemon=True)
        thread.start()
        threads.append(thread)
    return ManagedProcess(process=process, log_handle=log_handle, pump_threads=threads)


def locate_aimer_pid() -> int | None:
    launch = getattr(AIMePaths, 'WORKER_LAUNCH', None)
    if launch is None:
        raise RuntimeError('WORKER_CONTEXT_REQUIRED')
    launch['process'].verify()
    return launch['launch']['core_identity']['core_pid']


def is_process_running(image_name: str) -> bool:
    if getattr(AIMePaths, 'WORKER_LAUNCH', None) is not None:
        import WorkerControl
        return WorkerControl.is_image_running(image_name)
    if os.name != "nt":
        return False
    try:
        result = run_hidden_subprocess(
            ["tasklist", "/FI", f"IMAGENAME eq {image_name}", "/NH"],
            stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL,
            text=True,
            timeout=1.5,
            check=False,
        )
        return image_name.casefold() in result.stdout.casefold()
    except (OSError, subprocess.TimeoutExpired):
        return False


def sample_nvidia() -> dict[str, Any]:
    if getattr(AIMePaths, 'WORKER_LAUNCH', None) is not None:
        import WorkerControl
        return WorkerControl.sample_gpu()
    try:
        result = run_hidden_subprocess(
            ["nvidia-smi", "--query-gpu=utilization.gpu,memory.used", "--format=csv,noheader,nounits"],
            stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL,
            text=True,
            timeout=1.5,
            check=False,
        )
    except (OSError, subprocess.TimeoutExpired):
        return {"gpu_util_percent": "", "gpu_memory_mb": ""}
    if result.returncode != 0 or not result.stdout.strip():
        return {"gpu_util_percent": "", "gpu_memory_mb": ""}
    parts = [part.strip() for part in result.stdout.splitlines()[0].split(",")]
    if len(parts) < 2:
        return {"gpu_util_percent": "", "gpu_memory_mb": ""}
    return {"gpu_util_percent": parts[0], "gpu_memory_mb": parts[1]}


class ResourceSampler:
    """Samples process and GPU resources without blocking the benchmark loop."""

    def __init__(
        self,
        pid: int | None,
        interval_sec: float = 1.0,
        process_sampler: ProcessSampler | None = None,
        gpu_sampler: Any = None,
    ) -> None:
        self._interval_sec = max(0.1, float(interval_sec))
        self._process_sampler = process_sampler or ProcessSampler(pid)
        self._gpu_sampler = gpu_sampler or sample_nvidia
        self._stop_event = threading.Event()
        self._lock = threading.Lock()
        self._thread: threading.Thread | None = None
        self._latest: dict[str, Any] = {
            "process_alive": "",
            "process_cpu_percent": "",
            "process_ram_mb": "",
            "gpu_util_percent": "",
            "gpu_memory_mb": "",
            "resource_sample_time": "",
            "resource_sample_monotonic": "",
            "resource_sample_error": "",
        }

    def start(self) -> None:
        if self._thread is not None and self._thread.is_alive():
            return
        self._stop_event.clear()
        self._thread = threading.Thread(
            target=self._run,
            name="AIMeBenchmarkResourceSampler",
            daemon=True,
        )
        self._thread.start()

    def stop(self) -> None:
        self._stop_event.set()
        thread = self._thread
        if thread is not None:
            thread.join(timeout=3.0)
            if thread.is_alive():
                raise RuntimeError('WORKER_RESOURCE_THREAD_STOP_TIMEOUT')
        self._thread = None

    def latest(self) -> dict[str, Any]:
        with self._lock:
            sample = dict(self._latest)
        sampled_at = as_float(sample.pop("resource_sample_monotonic", ""))
        sample["resource_sample_age_ms"] = (
            max(0.0, (time.monotonic() - sampled_at) * 1000.0)
            if sampled_at is not None else ""
        )
        return sample

    def _run(self) -> None:
        while not self._stop_event.is_set():
            started = time.monotonic()
            try:
                process_sample = self._process_sampler.sample()
                gpu_sample = self._gpu_sampler()
                sample = {
                    **process_sample,
                    **gpu_sample,
                    "resource_sample_time": datetime.now().isoformat(
                        timespec="milliseconds"),
                    "resource_sample_monotonic": time.monotonic(),
                    "resource_sample_error": gpu_sample.get('resource_sample_error', ''),
                }
            except Exception as exc:
                sample = {
                    "process_alive": "",
                    "process_cpu_percent": "",
                    "process_ram_mb": "",
                    "gpu_util_percent": "",
                    "gpu_memory_mb": "",
                    "resource_sample_time": datetime.now().isoformat(
                        timespec="milliseconds"),
                    "resource_sample_monotonic": time.monotonic(),
                    "resource_sample_error": f"{type(exc).__name__}: {exc}",
                }
            with self._lock:
                self._latest = sample
            remaining = self._interval_sec - (time.monotonic() - started)
            if remaining > 0.0:
                self._stop_event.wait(remaining)


def as_float(value: Any) -> float | None:
    try:
        result = float(value)
        return result if math.isfinite(result) else None
    except (TypeError, ValueError):
        return None


def numeric(rows: list[dict[str, Any]], field: str) -> list[float]:
    return [value for row in rows if (value := as_float(row.get(field))) is not None]


def percentile(values: list[float], pct: float) -> float:
    clean = sorted(value for value in values if math.isfinite(value))
    if not clean:
        return 0.0
    if len(clean) == 1:
        return clean[0]
    rank = (len(clean) - 1) * pct
    low = math.floor(rank)
    high = math.ceil(rank)
    if low == high:
        return clean[low]
    weight = rank - low
    return clean[low] * (1.0 - weight) + clean[high] * weight


def delta_counter(rows: list[dict[str, Any]], field: str) -> float:
    values = numeric(rows, field)
    return max(values[-1] - values[0], 0.0) if len(values) >= 2 else 0.0


def count_transitions(rows: list[dict[str, Any]], field: str, target: str) -> int:
    count = 0
    previous: Any = None
    for row in rows:
        current = row.get(field)
        if current == target and previous != target:
            count += 1
        previous = current
    return count


def last_number(rows: list[dict[str, Any]], field: str) -> float:
    values = numeric(rows, field)
    return values[-1] if values else 0.0


def last_value(rows: list[dict[str, Any]], field: str) -> Any:
    for row in reversed(rows):
        value = row.get(field)
        if value not in (None, ""):
            return value
    return ""


def as_bool(value: Any) -> bool:
    if isinstance(value, bool):
        return value
    if isinstance(value, (int, float)):
        return value != 0
    return str(value).strip().casefold() in {"1", "true", "yes", "on"}


def describe_samples(values: list[float]) -> dict[str, float | int]:
    clean = [value for value in values if math.isfinite(value)]
    if not clean:
        return {
            "count": 0, "mean": 0.0, "min": 0.0, "p50": 0.0,
            "p95": 0.0, "p99": 0.0, "max": 0.0, "last": 0.0,
        }
    return {
        "count": len(clean),
        "mean": mean(clean),
        "min": min(clean),
        "p50": percentile(clean, 0.50),
        "p95": percentile(clean, 0.95),
        "p99": percentile(clean, 0.99),
        "max": max(clean),
        "last": clean[-1],
    }


def distinct_nonempty(rows: list[dict[str, Any]], field: str) -> list[str]:
    result: list[str] = []
    seen: set[str] = set()
    for row in rows:
        value = str(row.get(field, "") or "").strip()
        if not value or value in seen:
            continue
        seen.add(value)
        result.append(value)
    return result


def boolean_series_health(
    rows: list[dict[str, Any]], field: str,
) -> dict[str, int | bool]:
    values = [row.get(field) for row in rows if row.get(field) not in (None, "")]
    true_count = sum(as_bool(value) for value in values)
    return {
        "sample_count": len(values),
        "true_count": true_count,
        "false_count": len(values) - true_count,
        "all_true": bool(values) and true_count == len(values),
    }


def performance_rows_only(rows: list[dict[str, Any]]) -> list[dict[str, Any]]:
    """Return measurement rows that represent a live, unpaused runtime window."""
    result: list[dict[str, Any]] = []
    signal_fields = (
        "infer_total_sample_count", "pipeline_sample_count",
        "capture_fps", "infer_fps", "control_hz",
    )
    for row in rows:
        if not as_bool(row.get("control_reachable")):
            continue
        if "running" in row and row.get("running") not in (None, "") \
                and not as_bool(row.get("running")):
            continue
        if as_bool(row.get("paused")):
            continue
        present_signals = [field for field in signal_fields if field in row]
        if present_signals and not any(
            (as_float(row.get(field)) or 0.0) > 0.0 for field in present_signals
        ):
            continue
        result.append(row)
    return result


def build_performance_telemetry(
    rows: list[dict[str, Any]], metadata: dict[str, Any],
) -> dict[str, Any]:
    rows = performance_rows_only(rows)
    counter_baseline = metadata.get("tracking_trace_counter_baseline", {})
    if not isinstance(counter_baseline, dict):
        counter_baseline = {}

    def session_delta(field: str) -> float:
        baseline = as_float(counter_baseline.get(field)) or 0.0
        return max(last_number(rows, field) - baseline, 0.0)

    reachable_count = sum(as_bool(row.get("control_reachable")) for row in rows)
    reachable_ratio = reachable_count / len(rows) if rows else 0.0
    published_delta = session_delta("capture_published_count")
    overwrite_delta = session_delta("mailbox_overwrite_count")
    dxgi_drop_delta = session_delta("dxgi_accumulated_drop_count")
    timestamp_error_delta = session_delta("dxgi_timestamp_error_count")
    active_modes = distinct_nonempty(rows, "active_gpu_mode")
    requested_modes = distinct_nonempty(rows, "requested_gpu_mode")
    self_test = boolean_series_health(rows, "gpu_mode_self_test_passed")
    io_binding = boolean_series_health(rows, "io_binding_enabled")
    cuda_graph = boolean_series_health(rows, "cuda_graph_enabled")
    fallback_reasons = distinct_nonempty(rows, "gpu_mode_fallback_reason")
    cuda_graph_fallback_reasons = distinct_nonempty(rows, "cuda_graph_fallback_reason")
    last_errors = distinct_nonempty(rows, "last_error")
    expected_gpu = str(metadata.get("requested_backend", "")).casefold() == "gpu"
    gpu_invariants_passed = (
        not expected_gpu or (
            active_modes == [ACTIVE_GPU_MODE]
            and self_test["all_true"]
            and io_binding["all_true"]
            and cuda_graph["all_true"]
            and not fallback_reasons
            and not cuda_graph_fallback_reasons
            and not last_errors
        )
    )

    stages: dict[str, Any] = {}
    for key, label, prefix in PERFORMANCE_STAGE_FIELDS:
        stages[key] = {
            "label": label,
            "rolling_avg_ms": describe_samples(numeric(rows, f"{prefix}_avg")),
            "rolling_p95_ms": describe_samples(numeric(rows, f"{prefix}_p95")),
            "rolling_p99_ms": describe_samples(numeric(rows, f"{prefix}_p99")),
        }

    arguments = metadata.get("arguments", {})
    poll_sec = as_float(arguments.get("poll_sec")) if isinstance(arguments, dict) else None
    return {
        "schema": PERFORMANCE_TELEMETRY_SCHEMA,
        "measurement": {
            "elapsed_sec": as_float(metadata.get("elapsed_sec")) or 0.0,
            "poll_sec": poll_sec or 0.0,
            "row_count": len(rows),
            "control_reachable_count": reachable_count,
            "control_reachable_ratio": reachable_ratio,
        },
        "runtime": {
            "requested_backend": str(metadata.get("requested_backend", "")),
            "requested_gpu_modes": requested_modes,
            "active_gpu_modes": active_modes,
            "gpu_self_test": self_test,
            "io_binding": io_binding,
            "cuda_graph": cuda_graph,
            "gpu_fallback_reasons": fallback_reasons,
            "cuda_graph_fallback_reasons": cuda_graph_fallback_reasons,
            "last_errors": last_errors,
            "gpu_invariants_passed": gpu_invariants_passed,
        },
        "counters": {
            "capture_published_delta": published_delta,
            "mailbox_overwrite_delta": overwrite_delta,
            "mailbox_overwrite_rate": (
                overwrite_delta / published_delta if published_delta > 0.0 else 0.0
            ),
            "dxgi_accumulated_drop_delta": dxgi_drop_delta,
            "dxgi_drop_per_published": (
                dxgi_drop_delta / published_delta if published_delta > 0.0 else 0.0
            ),
            "dxgi_timestamp_error_delta": timestamp_error_delta,
        },
        "runtime_windows": {
            "infer_total_sample_count": describe_samples(
                numeric(rows, "infer_total_sample_count")),
            "pipeline_sample_count": describe_samples(
                numeric(rows, "pipeline_sample_count")),
            "performance_sample_limit": last_number(rows, "performance_sample_limit"),
        },
        "resources": {
            field: describe_samples(numeric(rows, field)) for field in (
                "capture_fps", "infer_fps", "infer_capacity_fps", "control_hz",
                "process_cpu_percent", "process_ram_mb", "gpu_util_percent",
                "gpu_memory_mb",
            )
        },
        "stages": stages,
        "health": {
            "control_reachable": (
                reachable_ratio >= PASS_LIMITS["control_reachable_ratio_min"]
            ),
            "dxgi_timestamp_clean": timestamp_error_delta == 0.0,
            "runtime_error_free": not last_errors,
            "gpu_invariants_passed": gpu_invariants_passed,
        },
    }


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for chunk in iter(lambda: handle.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def sha256_if_file(path: Path) -> str:
    try:
        return sha256_file(path) if path.is_file() else ""
    except OSError:
        return ""


def resolve_tracking_parameters_path(paths: RuntimePaths) -> Path:
    candidates = (
        paths.root_dir / "TRACKING_PARAMETERS.json",
        paths.root_dir / "source" / "AIMe" / "TRACKING_PARAMETERS.json",
        paths.tool_dir / "TRACKING_PARAMETERS.json",
        paths.tool_dir.parent / "TRACKING_PARAMETERS.json",
    )
    for candidate in candidates:
        if candidate.is_file():
            return candidate.resolve()
    return candidates[0].resolve()


def build_parameter_snapshot(
    parameter_path: Path,
    runtime_status: dict[str, Any] | None = None,
) -> dict[str, Any]:
    payload = json.loads(parameter_path.read_text(encoding="utf-8"))
    entries = payload.get("parameter_entries")
    if not isinstance(entries, list) or not entries:
        raise ValueError("TRACKING_PARAMETERS.json has no parameter_entries")
    if len(entries) != TRACKING_PARAMETER_COUNT:
        raise ValueError(
            "TRACKING_PARAMETERS.json must contain exactly "
            f"{TRACKING_PARAMETER_COUNT} parameters, got {len(entries)}"
        )
    required = {"name", "value", "unit", "coordinate_space", "source", "conversion_reason"}
    for index, entry in enumerate(entries):
        if not isinstance(entry, dict) or not required.issubset(entry):
            missing = sorted(required - set(entry) if isinstance(entry, dict) else required)
            raise ValueError(
                f"parameter_entries[{index}] is incomplete: missing {missing}")
    actual_sha256 = sha256_file(parameter_path).upper()
    if actual_sha256 != TRACKING_PARAMETERS_SHA256:
        raise ValueError(
            "tracking parameter SHA-256 mismatch: expected "
            f"{TRACKING_PARAMETERS_SHA256}, got {actual_sha256}")
    status = runtime_status or {}
    runtime_sha256 = str(status.get("tracking_parameters_sha256", "") or "")
    if runtime_sha256 and runtime_sha256 != actual_sha256:
        raise ValueError(
            "runtime tracking parameter SHA-256 mismatch: expected "
            f"{actual_sha256}, got {runtime_sha256}")
    result: dict[str, Any] = {
        "schema": "aimer.v1.23.parameter-snapshot.v1",
        "version": FIXED_VERSION_ID,
        "generated_at": datetime.now().isoformat(timespec="seconds"),
        "source_path": str(parameter_path),
        "source_sha256": actual_sha256,
        "runtime_reported_sha256": runtime_sha256,
        "coordinate_contract": payload.get("coordinate_contract", {}),
        "migration": payload.get("migration", {}),
        "parameter_entries": entries,
    }
    if isinstance(status.get("parameters"), dict):
        manifest = load_tracking_manifest(parameter_path)
        profile = validated_runtime_profile(status, manifest)
        lock = status.get("lock")
        if status.get("locked") is not True or not isinstance(lock, dict):
            raise ValueError(
                "runtime tracking parameters must be captured under a lock"
            )
        if (
            lock.get("revision") != status.get("revision")
            or str(lock.get("manifest_sha256", "")).upper() != manifest.sha256
            or str(lock.get("profile_sha256", "")).upper()
            != profile.profile_sha256
        ):
            raise ValueError("runtime tracking lock snapshot is inconsistent")
        runtime_parameters = dict(profile.parameters)
        if len(runtime_parameters) != TRACKING_PARAMETER_COUNT:
            raise ValueError(
                "runtime Tracking Profile must contain exactly "
                f"{TRACKING_PARAMETER_COUNT} parameters, got "
                f"{len(runtime_parameters)}"
            )
        result.update({
            "status": "locked_runtime_snapshot",
            "revision": int(status["revision"]),
            "manifest_sha256": manifest.sha256,
            "profile_sha256": profile.profile_sha256,
            "parameters": runtime_parameters,
            "locked": True,
            "lock": dict(lock),
            "parameter_entries": [
                {
                    **entry,
                    "runtime_value": runtime_parameters[str(entry["name"])],
                }
                for entry in entries
            ],
        })
    else:
        result.update({
            "status": "manifest_only",
            "revision": None,
            "manifest_sha256": actual_sha256,
            "profile_sha256": None,
            "parameters": {},
            "locked": False,
            "lock": None,
        })
    return result


def locked_aim_region_config(
    parameter_snapshot: dict[str, Any],
) -> dict[str, Any]:
    parameters = parameter_snapshot.get("parameters")
    if not isinstance(parameters, dict):
        raise ValueError("locked runtime parameter snapshot is missing parameters")
    if len(parameters) != TRACKING_PARAMETER_COUNT:
        raise ValueError(
            "locked runtime parameter snapshot must contain exactly "
            f"{TRACKING_PARAMETER_COUNT} parameters"
        )
    adaptive = parameters.get(HEAD_BODY_ADAPTIVE_PARAMETER)
    if not isinstance(adaptive, bool):
        raise ValueError(
            f"{HEAD_BODY_ADAPTIVE_PARAMETER} must be a boolean")
    body_anchor_offset = as_float(parameters.get(BODY_ANCHOR_OFFSET_PARAMETER))
    if (
        body_anchor_offset is None
        or not -0.40 <= body_anchor_offset <= 0.40
    ):
        raise ValueError(
            f"{BODY_ANCHOR_OFFSET_PARAMETER} must be within -0.40..0.40")
    revision = parameter_snapshot.get("revision")
    if isinstance(revision, bool) or not isinstance(revision, int):
        raise ValueError("locked runtime parameter revision must be an integer")
    profile_sha256 = str(
        parameter_snapshot.get("profile_sha256", "") or "").upper()
    if re.fullmatch(r"[0-9A-F]{64}", profile_sha256) is None:
        raise ValueError("locked runtime Profile SHA-256 is invalid")
    return {
        "algorithm_revision": AIM_REGION_ALGORITHM_REVISION,
        "head_body_adaptive_enabled": adaptive,
        "body_aim_top_ratio": round(0.5 - body_anchor_offset, 6),
        "tracking_config_revision": revision,
        "tracking_profile_sha256": profile_sha256,
    }


def status_with_tracking_snapshot(
    status: dict[str, Any],
    parameter_snapshot: dict[str, Any],
    *,
    validate_aim_region: bool = False,
) -> dict[str, Any]:
    result = dict(status)
    expected = locked_aim_region_config(parameter_snapshot)
    result["tracking_config_revision"] = expected[
        "tracking_config_revision"]
    result["tracking_profile_sha256"] = expected[
        "tracking_profile_sha256"]
    if not validate_aim_region:
        return result
    algorithm_revision = str(result.get("algorithm_revision", "") or "")
    if algorithm_revision != AIM_REGION_ALGORITHM_REVISION:
        raise ValueError(
            "runtime algorithm revision mismatch: expected "
            f"{AIM_REGION_ALGORITHM_REVISION}, got {algorithm_revision or '<empty>'}"
        )
    if as_bool(result.get("head_body_adaptive_enabled")) != expected[
        "head_body_adaptive_enabled"
    ]:
        raise ValueError(
            "runtime head/body adaptive switch does not match the locked Profile"
        )
    runtime_body_aim_top_ratio = as_float(
        result.get("body_aim_top_ratio"))
    if (
        runtime_body_aim_top_ratio is None
        or abs(
            runtime_body_aim_top_ratio - expected["body_aim_top_ratio"]
        ) > 1e-6
    ):
        raise ValueError(
            "runtime body aim height does not match the locked Profile")
    return result


def update_tracking_snapshot_metadata(
    metadata: dict[str, Any],
    parameter_snapshot: dict[str, Any],
) -> dict[str, Any]:
    locked_config = locked_aim_region_config(parameter_snapshot)
    parameters = dict(parameter_snapshot["parameters"])
    metadata.update({
        "algorithm_revision": AIM_REGION_ALGORITHM_REVISION,
        "tracking_config_revision": locked_config[
            "tracking_config_revision"],
        "tracking_manifest_sha256": parameter_snapshot[
            "manifest_sha256"],
        "tracking_profile_sha256": locked_config[
            "tracking_profile_sha256"],
        "tracking_parameter_count": len(parameters),
        "tracking_parameter_snapshot": {
            "schema": "aimer.v1.23.run-parameter-snapshot.v1",
            "algorithm_revision": AIM_REGION_ALGORITHM_REVISION,
            "revision": locked_config["tracking_config_revision"],
            "manifest_sha256": parameter_snapshot["manifest_sha256"],
            "profile_sha256": locked_config["tracking_profile_sha256"],
            "parameter_count": len(parameters),
            "parameters": parameters,
        },
        "locked_aim_region_config": locked_config,
    })
    return locked_config


def write_runtime_parameter_artifacts(
    run_dir: Path,
    parameter_path: Path,
    runtime_snapshot: dict[str, Any],
) -> dict[str, Any]:
    manifest = load_tracking_manifest(parameter_path)
    created_at = utc_timestamp()
    profile = validated_runtime_profile(
        runtime_snapshot, manifest, created_at=created_at
    )
    parameter_snapshot = build_parameter_snapshot(
        parameter_path, runtime_snapshot
    )
    parameter_snapshot["generated_at"] = created_at
    write_text_atomic(
        run_dir / PROFILE_MEMBER_NAME,
        profile.encoded().decode("utf-8"),
    )
    write_json_atomic(run_dir / "parameter_snapshot.json", parameter_snapshot)
    return parameter_snapshot


def write_csv_header(path: Path, fields: list[str]) -> None:
    with path.open("w", encoding="utf-8-sig", newline="") as handle:
        csv.DictWriter(handle, fieldnames=fields, extrasaction=csv_extras_action()).writeheader()


def write_csv_records(
    path: Path,
    fields: list[str],
    records: list[dict[str, Any]],
) -> None:
    with path.open("w", encoding="utf-8-sig", newline="") as handle:
        writer = csv.DictWriter(
            handle, fieldnames=fields, extrasaction=csv_extras_action())
        writer.writeheader()
        writer.writerows(records)


def initialize_required_artifacts(
    run_dir: Path,
    metadata: dict[str, Any],
) -> None:
    run_dir.mkdir(parents=True, exist_ok=True)
    write_csv_header(run_dir / "metrics.csv", CSV_FIELDS)
    write_csv_header(run_dir / "tracking_trace.csv", TRACE_FIELDS)
    write_csv_header(
        run_dir / "selection_candidates.csv", SELECTION_CANDIDATE_FIELDS)
    write_csv_header(run_dir / "acquisition_trace.csv", ACQUISITION_FIELDS)
    write_csv_header(run_dir / "raw_input_trace.csv", RAW_INPUT_FIELDS)
    write_csv_header(run_dir / "tracking_episodes.csv", EPISODE_FIELDS)
    write_json_atomic(run_dir / "run.json", metadata)
    write_text_atomic(run_dir / "summary.md", initial_summary(metadata))


def align_raw_input_record(record: dict[str, Any]) -> dict[str, Any]:
    aligned = dict(record)
    ticks = as_float(record.get("raw_input_qpc_ticks"))
    frequency = as_float(record.get("raw_input_qpc_frequency"))
    steady_time_ms = as_float(record.get("raw_input_time_ms"))
    if ticks is not None and frequency is not None and frequency > 0.0:
        qpc_time_ms = ticks * 1000.0 / frequency
        aligned["raw_input_qpc_time_ms"] = qpc_time_ms
        aligned["raw_input_qpc_to_steady_offset_ms"] = (
            steady_time_ms - qpc_time_ms
            if steady_time_ms is not None else ""
        )
    else:
        aligned["raw_input_qpc_time_ms"] = ""
        aligned["raw_input_qpc_to_steady_offset_ms"] = ""
    return aligned


def summarize_left_button_input(
    records: list[dict[str, Any]],
) -> dict[str, Any]:
    active_down_by_device: dict[str, float | None] = {}
    down_edges = 0
    up_edges = 0
    paired_holds = 0
    paired_duration_ms = 0.0
    longest_hold_ms = 0.0
    unmatched_down = 0
    unmatched_up = 0

    for record in records:
        device = str(record.get("raw_input_device", "") or "unknown")
        event_time_ms = as_float(record.get("raw_input_time_ms"))
        if event_time_ms is None:
            event_time_ms = as_float(record.get("raw_input_qpc_time_ms"))
        if as_bool(record.get("raw_input_left_down")):
            down_edges += 1
            if device in active_down_by_device:
                unmatched_down += 1
            active_down_by_device[device] = event_time_ms
        if as_bool(record.get("raw_input_left_up")):
            up_edges += 1
            if device not in active_down_by_device:
                unmatched_up += 1
                continue
            down_time_ms = active_down_by_device.pop(device)
            paired_holds += 1
            if down_time_ms is not None and event_time_ms is not None:
                hold_ms = max(event_time_ms - down_time_ms, 0.0)
                paired_duration_ms += hold_ms
                longest_hold_ms = max(longest_hold_ms, hold_ms)

    unmatched_down += len(active_down_by_device)
    return {
        "left_button_down_edge_count": down_edges,
        "left_button_up_edge_count": up_edges,
        "left_button_paired_hold_count": paired_holds,
        "left_button_paired_hold_duration_ms": round(
            paired_duration_ms, 3),
        "left_button_longest_hold_ms": round(longest_hold_ms, 3),
        "left_button_unmatched_down_count": unmatched_down,
        "left_button_unmatched_up_count": unmatched_up,
        "semantics": (
            "Windows Raw Input mouse-left edges; not bullets, shots, hits, "
            "or pure human input."
        ),
    }


def current_left_button_state(records: list[dict[str, Any]]) -> str:
    state = "unknown"
    ordered = sorted(
        enumerate(records),
        key=lambda item: (
            as_float(item[1].get("raw_input_time_ms"))
            if as_float(item[1].get("raw_input_time_ms")) is not None
            else as_float(item[1].get("raw_input_qpc_time_ms"))
            if as_float(item[1].get("raw_input_qpc_time_ms")) is not None
            else math.inf,
            int(as_float(item[1].get("record_id")) or item[0]),
        ),
    )
    for _, record in ordered:
        if as_bool(record.get("raw_input_left_down")):
            state = "pressed"
        if as_bool(record.get("raw_input_left_up")):
            state = "released"
    return state


def session_distance_counts(
    trace_rows: list[dict[str, Any]],
) -> dict[str, int]:
    counts = {"far": 0, "medium": 0, "near": 0}
    for row in trace_rows:
        height = as_float(row.get("box_height")) or 0.0
        if height <= 0.0 or not as_bool(row.get("has_target")):
            continue
        if height <= 26.0:
            counts["far"] += 1
        elif height >= 102.0:
            counts["near"] += 1
        else:
            counts["medium"] += 1
    return counts


def benchmark_session_configuration(
    args: argparse.Namespace,
) -> dict[str, Any]:
    return {
        "scenario": args.scenario,
        "scenario_slug": args.scenario_slug,
        "scenario_kind": args.scenario_kind,
        "target": args.target,
        "resolved_target": str(getattr(args, "resolved_target", "") or ""),
        "duration_sec": int(args.duration_sec),
        "warmup_sec": float(args.warmup_sec),
        "map_name": str(args.map_name or "").strip(),
        "weapon": str(args.weapon or "").strip(),
        "distance": args.distance,
        "distance_m": args.distance_m,
        "faction": args.faction,
        "fire_state": args.fire_state,
        "game_fps_cap": float(args.game_fps_cap),
        "resolution": args.resolution,
        "msaa": args.msaa,
        "fsr_profile": args.fsr_profile,
        "game_sensitivity": float(args.game_sensitivity),
        "tracking_strength": float(args.tracking_strength),
    }


def benchmark_session_stop_outcome(
    session_runtime: BenchmarkSessionRuntime,
    stage: str,
) -> tuple[str, str, int]:
    reason = str(getattr(session_runtime, "stop_reason", "") or "")
    publisher_error = str(
        getattr(session_runtime, "publisher_error", "") or "")
    if reason == "benchmark_session_publish_error" or publisher_error:
        detail = publisher_error or (
            f"Benchmark session publishing failed during {stage}")
        return "benchmark_session_publish_error", detail, 2
    return (
        "panel_stop_requested",
        f"panel stop requested during {stage}",
        130,
    )


def benchmark_session_terminal_result(
    metadata: dict[str, Any],
    run_dir: Path,
    final_status: str,
    end_reason: str,
) -> dict[str, Any]:
    verdicts = metadata.get("verdicts", {})
    if not isinstance(verdicts, dict):
        verdicts = {}
    sufficiency = metadata.get("data_sufficiency", {})
    if not isinstance(sufficiency, dict):
        sufficiency = {}
    aim_region = metadata.get("aim_region_diagnostics", {})
    if not isinstance(aim_region, dict):
        aim_region = {}
    return {
        "status": final_status,
        "end_reason": end_reason,
        "run_dir": str(run_dir),
        "final_status": {
            "status": final_status,
            "end_reason": end_reason,
        },
        "configuration_consistency": {
            "status": str(verdicts.get("CONFIG_VALID", "INCONCLUSIVE")),
            "valid": metadata.get("config_valid"),
        },
        "data_sufficiency": {
            "status": str(verdicts.get("DATA_SUFFICIENT", "INCONCLUSIVE")),
            "details": dict(sufficiency),
        },
        "performance": {
            "status": str(verdicts.get(
                "PERFORMANCE_PASS", "INCONCLUSIVE")),
        },
        "tracking_quality": {
            "status": str(verdicts.get(
                "TRACKING_QUALITY_PASS", "INCONCLUSIVE")),
        },
        "aim_region": dict(aim_region),
    }


def normalized_capture_status(status: dict[str, Any] | None) -> dict[str, Any]:
    source = status or {}
    effective = str(
        source.get("capture_effective_mode")
        or source.get("capture_mode")
        or "")
    requested = str(source.get("capture_requested_mode") or effective)
    window_found = (
        as_bool(source.get("capture_window_found"))
        if "capture_window_found" in source
        else effective == "cs2-window"
    )
    output_match = (
        as_bool(source.get("capture_output_match"))
        if "capture_output_match" in source
        else effective == "cs2-window" or requested == "primary-center"
    )
    fallback_reason = str(source.get("capture_fallback_reason", "") or "")
    if not fallback_reason:
        fallback_reason = (
            "none" if requested == effective
            else "cs2_window_not_found_or_invalid")
    config_valid = (
        as_bool(source.get("capture_config_valid"))
        if "capture_config_valid" in source
        else requested == effective
    )
    return {
        "capture_requested_mode": requested,
        "capture_effective_mode": effective,
        "capture_window_found": window_found,
        "capture_window_pid": int(
            as_float(source.get("capture_window_pid")) or 0),
        "capture_output_match": output_match,
        "capture_fallback_reason": fallback_reason,
        "capture_config_valid": config_valid,
        "capture_mode": effective,
    }


def runtime_config(status: dict[str, Any] | None) -> dict[str, Any]:
    source = status or {}
    capture = normalized_capture_status(source)
    result: dict[str, Any] = {}
    for field in CONFIG_STATUS_FIELDS:
        if field in capture:
            result[field] = capture[field]
            continue
        value = source.get(field, "")
        if field in {
            "game_sensitivity", "tracking_strength",
            "conf_threshold", "nms_threshold", "body_aim_top_ratio",
        }:
            number = as_float(value)
            result[field] = round(number, 6) if number is not None else None
        elif field == "head_body_adaptive_enabled":
            result[field] = as_bool(value)
        elif field == "tracking_config_revision":
            number = as_float(value)
            result[field] = int(number) if number is not None else None
        elif field == "tracking_profile_sha256":
            result[field] = str(value or "").upper()
        else:
            result[field] = str(value or "")
    return result


def tracking_quality_verdict(
    scenario_kind: str,
    tracking_data_sufficient: bool,
    tracking_checks_passed: bool,
    config_valid: bool,
) -> str:
    if not config_valid or scenario_kind == "live_observational" \
            or not tracking_data_sufficient:
        return "INCONCLUSIVE"
    return "PASS" if tracking_checks_passed else "FAIL"


def configs_equal(left: dict[str, Any], right: dict[str, Any]) -> bool:
    for field in CONFIG_STATUS_FIELDS:
        lhs = left.get(field)
        rhs = right.get(field)
        if isinstance(lhs, (int, float)) or isinstance(rhs, (int, float)):
            lhs_number = as_float(lhs)
            rhs_number = as_float(rhs)
            if lhs_number is None or rhs_number is None:
                return False
            if abs(lhs_number - rhs_number) > 1e-4:
                return False
        elif str(lhs or "") != str(rhs or ""):
            return False
    return True


def trace_config_matches_start(
    record: dict[str, Any],
    effective_config_start: dict[str, Any],
) -> bool:
    checks: tuple[tuple[str, str, str], ...] = (
        ("target_name", "target", "text"),
        ("algorithm_revision", "algorithm_revision", "text"),
        (
            "head_body_adaptive_enabled",
            "head_body_adaptive_enabled",
            "bool",
        ),
        ("body_aim_top_ratio", "body_aim_top_ratio", "number"),
        ("game_sensitivity", "game_sensitivity", "number"),
        ("tracking_strength", "tracking_strength", "number"),
        ("conf_threshold", "conf_threshold", "number"),
        ("nms_threshold", "nms_threshold", "number"),
    )
    for record_field, config_field, value_type in checks:
        if record_field not in record or record.get(record_field) in {None, ""}:
            continue
        expected = effective_config_start.get(config_field)
        if value_type == "number":
            actual_number = as_float(record.get(record_field))
            expected_number = as_float(expected)
            if (
                actual_number is None
                or expected_number is None
                or abs(actual_number - expected_number) > 1e-4
            ):
                return False
        elif value_type == "bool":
            if as_bool(record.get(record_field)) != bool(expected):
                return False
        elif str(record.get(record_field) or "") != str(expected or ""):
            return False
    return True


def build_aim_region_diagnostics(
    trace_rows: list[dict[str, Any]],
    acquisition_rows: list[dict[str, Any]],
    algorithm_revision: str,
    switch_counter_baseline: int | float | str | None = None,
) -> dict[str, Any]:
    available = algorithm_revision == AIM_REGION_ALGORITHM_REVISION
    current_trace = [
        row for row in trace_rows
        if str(row.get("algorithm_revision", "") or "")
        == AIM_REGION_ALGORITHM_REVISION
    ]
    current_acquisition = [
        row for row in acquisition_rows
        if str(row.get("algorithm_revision", "") or "")
        == AIM_REGION_ALGORITHM_REVISION
    ]
    required_fields = (
        "requested_target_class_id", "effective_target_family",
        "head_body_adaptive_enabled", "body_aim_top_ratio",
        "allowed_class_mask", "body_class_id", "head_class_id",
        "selected_class_id", "active_aim_region",
        "aim_region_switch_reason", "aim_anchor_revision",
        "aim_region_switch_count", "body_candidate_count",
        "head_candidate_count", "paired_person_count",
        "ambiguous_pair_count",
    )
    current_records = [*current_trace, *current_acquisition]
    schema_complete = bool(current_records) and all(
        all(field in row for field in required_fields)
        for row in current_records
    )

    def region_count(records: list[dict[str, Any]], region: str) -> int:
        return sum(
            str(row.get("active_aim_region", "") or "").casefold()
            == region
            for row in records
        )

    switch_values = [
        int(value)
        for row in current_trace
        if (value := as_float(row.get("aim_region_switch_count"))) is not None
        and value >= 0.0
    ]
    baseline = as_float(switch_counter_baseline)
    if switch_values:
        effective_baseline = (
            int(baseline) if baseline is not None else min(switch_values))
        switch_count = max(0, max(switch_values) - effective_baseline)
    else:
        switch_count = 0
    ambiguity_source = (
        current_acquisition if current_acquisition else current_trace)
    ambiguous_pair_count = sum(
        max(0, int(as_float(row.get("ambiguous_pair_count")) or 0))
        for row in ambiguity_source
    )
    ambiguous_pair_frame_count = sum(
        (as_float(row.get("ambiguous_pair_count")) or 0.0) > 0.0
        for row in ambiguity_source
    )
    return {
        "available": available,
        "status": "AVAILABLE" if available else "LEGACY_NOT_REINTERPRETED",
        "algorithm_revision": algorithm_revision,
        "record_schema_complete": schema_complete,
        "tracking_record_count": len(current_trace),
        "tracking_body_frame_count": region_count(current_trace, "body"),
        "tracking_head_fallback_frame_count": region_count(
            current_trace, "head"),
        "tracking_no_target_frame_count": region_count(
            current_trace, "none"),
        "acquisition_record_count": len(current_acquisition),
        "acquisition_body_frame_count": region_count(
            current_acquisition, "body"),
        "acquisition_head_fallback_frame_count": region_count(
            current_acquisition, "head"),
        "acquisition_no_target_frame_count": region_count(
            current_acquisition, "none"),
        "aim_region_switch_count": switch_count,
        "ambiguous_pair_count": ambiguous_pair_count,
        "ambiguous_pair_frame_count": ambiguous_pair_frame_count,
        "ambiguity_source": (
            "acquisition_trace" if current_acquisition
            else "tracking_trace" if current_trace else "none"),
    }


def enrich_trace_record(record: dict[str, Any]) -> dict[str, Any]:
    estimated_x = as_float(record.get("estimated_error_x")) or 0.0
    estimated_y = as_float(record.get("estimated_error_y")) or 0.0
    velocity_x = as_float(record.get("target_velocity_x")) or 0.0
    velocity_y = as_float(record.get("target_velocity_y")) or 0.0
    box_height = as_float(record.get("box_height")) or 0.0
    radial = math.hypot(estimated_x, estimated_y)
    speed = math.hypot(velocity_x, velocity_y)
    along_motion_lag = (
        (estimated_x * velocity_x + estimated_y * velocity_y) / speed
        if speed >= 1.0 else 0.0
    )
    if radial < 30.0:
        radial_group = "center_0_30"
    elif radial < 90.0:
        radial_group = "middle_30_90"
    else:
        radial_group = "outer_90_plus"
    if box_height <= 26.0:
        head_size_group = "far_le_26"
    elif box_height >= 102.0:
        head_size_group = "near_ge_102"
    else:
        head_size_group = "medium_26_102"

    enriched = dict(record)
    enriched["radial_error_px"] = radial
    enriched["along_motion_lag_px"] = along_motion_lag
    enriched["along_motion_lag_abs_px"] = abs(along_motion_lag)
    enriched["radial_group"] = radial_group
    enriched["head_size_group"] = head_size_group
    return enriched


def grouped_median(
    rows: list[dict[str, Any]],
    group_field: str,
    value_field: str,
) -> dict[str, float]:
    groups: dict[str, list[float]] = {}
    for row in rows:
        group = str(row.get(group_field, "") or "")
        value = as_float(row.get(value_field))
        if group and value is not None:
            groups.setdefault(group, []).append(value)
    return {name: median(values) for name, values in sorted(groups.items()) if values}


def center_hold_times_ms(rows: list[dict[str, Any]]) -> list[float]:
    results: list[float] = []
    pending_start: dict[tuple[int, int], float] = {}
    stable_count: dict[tuple[int, int], int] = {}
    for row in rows:
        session_id = int(as_float(row.get("session_id")) or 0)
        track_id = int(as_float(row.get("track_id")) or 0)
        timestamp = as_float(row.get("presentation_time_ms"))
        radial = as_float(row.get("radial_error_px"))
        key = (session_id, track_id)
        if track_id <= 0 or timestamp is None or radial is None or not as_bool(row.get("has_target")):
            continue
        if radial <= 20.0:
            if key not in pending_start:
                pending_start[key] = timestamp
                stable_count[key] = 1
            else:
                stable_count[key] = stable_count.get(key, 0) + 1
            if stable_count[key] == 5:
                results.append(max(0.0, timestamp - pending_start[key]))
        else:
            pending_start.pop(key, None)
            stable_count.pop(key, None)
    return results


def tracking_rows_only(rows: list[dict[str, Any]]) -> list[dict[str, Any]]:
    return [
        row for row in rows
        if int(as_float(row.get("track_id")) or 0) > 0
        and as_bool(row.get("has_target"))
        and (as_float(row.get("box_height")) or 0.0) > 0.0
    ]


def observed_active_rows(rows: list[dict[str, Any]]) -> list[dict[str, Any]]:
    return [
        row for row in tracking_rows_only(rows)
        if as_bool(row.get("observed_this_frame"))
        and str(row.get("assist_state", "")).casefold() == "active"
    ]


def center_rotation_turns(rows: list[dict[str, Any]]) -> float:
    angles: list[float] = []
    for row in rows:
        x = as_float(row.get("estimated_error_x"))
        y = as_float(row.get("estimated_error_y"))
        if x is None or y is None:
            continue
        radius = math.hypot(x, y)
        if 5.0 <= radius <= 60.0:
            angles.append(math.atan2(y, x))
    total = 0.0
    for previous, current in zip(angles, angles[1:]):
        delta = (current - previous + math.pi) % (2.0 * math.pi) - math.pi
        total += abs(delta)
    return total / (2.0 * math.pi)


def trace_episode_groups(rows: list[dict[str, Any]]) -> list[list[dict[str, Any]]]:
    groups: list[list[dict[str, Any]]] = []
    current: list[dict[str, Any]] = []
    current_key: tuple[int, int, int, str] | None = None
    for row in rows:
        track_id = int(as_float(row.get("track_id")) or 0)
        if track_id <= 0:
            continue
        key = (
            int(as_float(row.get("session_id")) or 0),
            track_id,
            int(as_float(row.get("generation")) or 0),
            str(row.get("target_name", "")),
        )
        if current_key is not None and key != current_key:
            if current:
                groups.append(current)
            current = []
        current_key = key
        current.append(row)
        if str(row.get("end_reason", "")):
            groups.append(current)
            current = []
            current_key = None
    if current:
        groups.append(current)
    return groups


def first_position_command_delays_ms(rows: list[dict[str, Any]]) -> list[float]:
    delays: list[float] = []
    for episode in trace_episode_groups(rows):
        start = as_float(episode[0].get("presentation_time_ms"))
        if start is None:
            continue
        for row in episode:
            local_delay = as_float(row.get("first_command_delay_ms"))
            timestamp = as_float(row.get("presentation_time_ms"))
            if local_delay is None or local_delay < 0.0 or timestamp is None:
                continue
            delays.append(max(0.0, timestamp + local_delay - start))
            break
    return delays


def velocity_confidence_ready_times_ms(
    rows: list[dict[str, Any]],
    threshold: float,
) -> list[float]:
    ready: list[float] = []
    for episode in trace_episode_groups(rows):
        start = as_float(episode[0].get("presentation_time_ms"))
        if start is None:
            continue
        for row in episode:
            timestamp = as_float(row.get("presentation_time_ms"))
            confidence = as_float(row.get("velocity_confidence"))
            if timestamp is not None and confidence is not None and confidence >= threshold:
                ready.append(max(0.0, timestamp - start))
                break
    return ready


def turn_command_response_times_ms(rows: list[dict[str, Any]]) -> list[float]:
    explicit_responses: list[float] = []
    for row in rows:
        for axis in ("x", "y"):
            if not as_bool(row.get(f"direction_change_{axis}")):
                continue
            value = as_float(row.get(f"direction_response_ms_{axis}"))
            if value is not None and value >= 0.0:
                explicit_responses.append(value)
    if explicit_responses:
        return explicit_responses

    # Compatibility path for v1.16 traces.  It is deliberately linear-time;
    # v1.17 traces use the controller's explicit direction-change events above.
    responses: list[float] = []
    for episode in trace_episode_groups(rows):
        observed = [row for row in episode if as_bool(row.get("observed_this_frame"))]
        for axis in ("x", "y"):
            raw_field = f"raw_error_{axis}"
            mouse_field = f"emitted_mouse_{axis}"
            last_stable_sign = 0
            establishing_sign = 0
            establishing_count = 0
            candidate_sign = 0
            candidate_count = 0
            candidate_index = -1
            pending_event_time: float | None = None
            pending_sign = 0
            for index in range(1, len(observed)):
                if pending_event_time is not None:
                    emitted = as_float(observed[index].get(mouse_field)) or 0.0
                    if emitted * pending_sign > 0.0:
                        command_time = as_float(
                            observed[index].get("presentation_time_ms"))
                        local_delay = as_float(
                            observed[index].get("first_command_delay_ms"))
                        if command_time is not None:
                            if local_delay is not None and local_delay >= 0.0:
                                command_time += local_delay
                            responses.append(max(0.0, command_time - pending_event_time))
                        pending_event_time = None
                        pending_sign = 0
                previous_time = as_float(observed[index - 1].get("presentation_time_ms"))
                current_time = as_float(observed[index].get("presentation_time_ms"))
                previous_raw = as_float(observed[index - 1].get(raw_field))
                current_raw = as_float(observed[index].get(raw_field))
                if None in (previous_time, current_time, previous_raw, current_raw):
                    continue
                dt_seconds = (current_time - previous_time) * 0.001
                if dt_seconds <= 0.0:
                    continue
                raw_rate = (current_raw - previous_raw) / dt_seconds
                sign = 1 if raw_rate >= 120.0 else (-1 if raw_rate <= -120.0 else 0)
                if sign == 0:
                    continue
                if last_stable_sign == 0:
                    if sign == establishing_sign:
                        establishing_count += 1
                    else:
                        establishing_sign = sign
                        establishing_count = 1
                    if establishing_count >= 2:
                        last_stable_sign = sign
                    continue
                if sign == last_stable_sign:
                    candidate_sign = 0
                    candidate_count = 0
                    candidate_index = -1
                    continue
                if sign != candidate_sign:
                    candidate_sign = sign
                    candidate_count = 1
                    candidate_index = index
                else:
                    candidate_count += 1
                if candidate_count < 2:
                    continue

                event_time = as_float(observed[candidate_index].get("presentation_time_ms"))
                if event_time is not None:
                    emitted = as_float(observed[index].get(mouse_field)) or 0.0
                    if emitted * candidate_sign > 0.0:
                        command_time = current_time
                        local_delay = as_float(
                            observed[index].get("first_command_delay_ms"))
                        if local_delay is not None and local_delay >= 0.0:
                            command_time += local_delay
                        responses.append(max(0.0, command_time - event_time))
                    else:
                        pending_event_time = event_time
                        pending_sign = candidate_sign
                last_stable_sign = candidate_sign
                establishing_sign = candidate_sign
                establishing_count = 2
                candidate_sign = 0
                candidate_count = 0
                candidate_index = -1
    return responses


def disturbance_recovery_times_ms(rows: list[dict[str, Any]]) -> list[float]:
    recoveries: list[float] = []
    for episode in trace_episode_groups(rows):
        pending_start: float | None = None
        stable_start: float | None = None
        stable_count = 0
        previous_radial: float | None = None
        for row in episode:
            if not as_bool(row.get("observed_this_frame")):
                continue
            timestamp = as_float(row.get("presentation_time_ms"))
            radial = as_float(row.get("radial_error_px"))
            if timestamp is None or radial is None:
                continue
            if pending_start is None:
                if previous_radial is not None and previous_radial <= 5.0 and radial >= 20.0:
                    pending_start = timestamp
                previous_radial = radial
                continue
            if radial <= 2.0:
                if stable_count == 0:
                    stable_start = timestamp
                stable_count += 1
                if stable_count >= 2 and stable_start is not None:
                    recoveries.append(max(0.0, stable_start - pending_start))
                    pending_start = None
                    stable_start = None
                    stable_count = 0
            else:
                stable_start = None
                stable_count = 0
            previous_radial = radial
    return recoveries


def build_tracking_episodes(
    rows: list[dict[str, Any]],
    preexisting_track_id: int = 0,
    preexisting_target: str = "",
) -> list[dict[str, Any]]:
    episodes: list[dict[str, Any]] = []
    current: list[dict[str, Any]] = []
    current_key: tuple[int, int, int, str] | None = None

    def finish(end_reason: str = "") -> None:
        nonlocal current, current_key
        if not current or current_key is None:
            current = []
            current_key = None
            return
        timestamps = numeric(current, "presentation_time_ms")
        radial = numeric(current, "radial_error_px")
        lags = [
            value for row in current
            if math.hypot(
                as_float(row.get("target_velocity_x")) or 0.0,
                as_float(row.get("target_velocity_y")) or 0.0,
            ) >= 60.0
            if (value := as_float(row.get("along_motion_lag_abs_px"))) is not None
        ]
        session_id, track_id, generation, target_name = current_key
        def recovery_time_ms(threshold: float) -> float:
            disturbance_time: float | None = None
            for row in current:
                timestamp = as_float(row.get("presentation_time_ms"))
                radial_error = as_float(row.get("radial_error_px"))
                if timestamp is None or radial_error is None:
                    continue
                if disturbance_time is None:
                    if radial_error >= 20.0:
                        disturbance_time = timestamp
                    continue
                if radial_error <= threshold:
                    return max(0.0, timestamp - disturbance_time)
            return -1.0

        first_nonzero_command_ms = -1.0
        if timestamps:
            for row in current:
                emitted = abs(as_float(row.get("emitted_mouse_x")) or 0.0) + abs(
                    as_float(row.get("emitted_mouse_y")) or 0.0)
                local_delay = as_float(row.get("first_command_delay_ms"))
                timestamp = as_float(row.get("presentation_time_ms"))
                if emitted <= 0.0 or timestamp is None:
                    continue
                first_nonzero_command_ms = max(
                    0.0,
                    timestamp + max(local_delay or 0.0, 0.0) - timestamps[0],
                )
                break
        wrong_way_ticks = max(
            [
                max(
                    int(as_float(row.get("direction_wrong_way_ticks_x")) or 0),
                    int(as_float(row.get("direction_wrong_way_ticks_y")) or 0),
                )
                for row in current
            ],
            default=0,
        )
        episode_index = len(episodes) + 1
        reason = end_reason or next(
            (str(row.get("end_reason", "")) for row in reversed(current)
             if str(row.get("end_reason", ""))),
            "open",
        )
        episodes.append({
            "session_id": session_id,
            "episode_index": episode_index,
            "track_id": track_id,
            "target_name": target_name,
            "generation": generation,
            "start_presentation_time_ms": timestamps[0] if timestamps else 0.0,
            "end_presentation_time_ms": timestamps[-1] if timestamps else 0.0,
            "duration_ms": max(timestamps[-1] - timestamps[0], 0.0) if len(timestamps) >= 2 else 0.0,
            "sample_count": len(current),
            "observed_count": sum(as_bool(row.get("observed_this_frame")) for row in current),
            "active_count": sum(str(row.get("assist_state", "")).casefold() == "active" for row in current),
            "coasting_count": sum(as_bool(row.get("coasting")) for row in current),
            "unstable_count": sum(str(row.get("lock_state", "")).casefold() == "unstable" for row in current),
            "stale_count": sum(str(row.get("assist_state", "")).casefold() == "stale" for row in current),
            "axis_sign_flip_count": sum(as_bool(row.get("sign_flip")) for row in current),
            "rate_limited_count": sum(as_bool(row.get("rate_limited")) for row in current),
            "acceleration_limited_count": sum(as_bool(row.get("acceleration_limited")) for row in current),
            "radial_error_px_p50": percentile(radial, 0.50),
            "radial_error_px_p95": percentile(radial, 0.95),
            "radial_error_px_max": max(radial) if radial else 0.0,
            "first_error_px": radial[0] if radial else 0.0,
            "peak_error_px": max(radial) if radial else 0.0,
            "recovery_20_to_5_ms": recovery_time_ms(5.0),
            "recovery_20_to_2_ms": recovery_time_ms(2.0),
            "max_consecutive_wrong_way_ms": wrong_way_ticks * 2.0,
            "first_nonzero_command_ms": first_nonzero_command_ms,
            "never_controlled": first_nonzero_command_ms < 0.0,
            "preexisting_at_trace_start": (
                episode_index == 1
                and preexisting_track_id > 0
                and track_id == preexisting_track_id
                and (not preexisting_target or target_name == preexisting_target)
            ),
            "along_motion_lag_abs_px_p50": percentile(lags, 0.50),
            "along_motion_lag_abs_px_p95": percentile(lags, 0.95),
            "center_error_rotation_turns": center_rotation_turns(current),
            "end_reason": reason,
        })
        current = []
        current_key = None

    for row in rows:
        track_id = int(as_float(row.get("track_id")) or 0)
        if track_id <= 0:
            continue
        key = (
            int(as_float(row.get("session_id")) or 0),
            track_id,
            int(as_float(row.get("generation")) or 0),
            str(row.get("target_name", "")),
        )
        if current_key is not None and key != current_key:
            finish("boundary")
        current_key = key
        current.append(row)
        if str(row.get("end_reason", "")):
            finish()
    finish()
    return episodes


def pearson(values_x: list[float], values_y: list[float]) -> float | None:
    if len(values_x) < 8 or len(values_x) != len(values_y):
        return None
    mean_x = mean(values_x)
    mean_y = mean(values_y)
    dx = [value - mean_x for value in values_x]
    dy = [value - mean_y for value in values_y]
    denominator = math.sqrt(sum(value * value for value in dx) * sum(value * value for value in dy))
    if denominator <= 1e-12:
        return None
    return sum(x * y for x, y in zip(dx, dy)) / denominator


def command_error_correlations(rows: list[dict[str, Any]]) -> dict[str, dict[str, float | int]]:
    buckets_ms = (0.0, 12.5, 25.0, 37.5, 50.0)
    output: dict[str, dict[str, float | int]] = {}
    episodes = trace_episode_groups(tracking_rows_only(rows))
    for lag in buckets_ms:
        command_x: list[float] = []
        command_y: list[float] = []
        response_x: list[float] = []
        response_y: list[float] = []
        minimum_delta = max(lag - 6.25, 0.0)
        maximum_delta = lag + 12.5
        for episode in episodes:
            later_index = 1
            for index, row in enumerate(episode):
                start_time = as_float(row.get("presentation_time_ms"))
                start_x = as_float(row.get("raw_error_x"))
                start_y = as_float(row.get("raw_error_y"))
                emitted_x = as_float(row.get("emitted_mouse_x"))
                emitted_y = as_float(row.get("emitted_mouse_y"))
                if None in (start_time, start_x, start_y, emitted_x, emitted_y):
                    continue
                later_index = max(later_index, index + 1)
                while later_index < len(episode):
                    later_time = as_float(
                        episode[later_index].get("presentation_time_ms"))
                    if later_time is None or later_time - start_time < minimum_delta:
                        later_index += 1
                        continue
                    break
                if later_index >= len(episode):
                    break
                later = episode[later_index]
                later_time = as_float(later.get("presentation_time_ms"))
                later_x = as_float(later.get("raw_error_x"))
                later_y = as_float(later.get("raw_error_y"))
                if None in (later_time, later_x, later_y):
                    continue
                if later_time - start_time > maximum_delta:
                    continue
                command_x.append(emitted_x)
                command_y.append(emitted_y)
                response_x.append(later_x - start_x)
                response_y.append(later_y - start_y)
        corr_x = pearson(command_x, response_x)
        corr_y = pearson(command_y, response_y)
        output[f"{lag:g}ms"] = {
            "x": round(corr_x, 6) if corr_x is not None else 0.0,
            "y": round(corr_y, 6) if corr_y is not None else 0.0,
            "samples": min(len(command_x), len(command_y)),
        }
    return output


def build_class_tracking_diagnostics(
    rows: list[dict[str, Any]],
) -> dict[str, dict[str, Any]]:
    grouped: dict[str, dict[str, Any]] = {}
    previous_raw: dict[tuple[int, int, str], tuple[float, float]] = {}
    for row in observed_active_rows(rows):
        target = str(row.get("target_name", "") or "unknown")
        group = grouped.setdefault(target, {
            "confidence": [],
            "radial_error": [],
            "raw_to_filtered": [],
            "raw_to_final": [],
            "raw_center_step": [],
            "raw_box_height": [],
            "distance_counts": {},
        })
        confidence = as_float(row.get("detection_confidence"))
        radial = as_float(row.get("radial_error_px"))
        raw_x = as_float(row.get("raw_aim_point_x"))
        raw_y = as_float(row.get("raw_aim_point_y"))
        filtered_x = as_float(row.get("filtered_aim_point_x"))
        filtered_y = as_float(row.get("filtered_aim_point_y"))
        final_x = as_float(row.get("final_aim_point_x"))
        final_y = as_float(row.get("final_aim_point_y"))
        raw_height = as_float(row.get("raw_box_height"))
        if confidence is not None:
            group["confidence"].append(confidence)
        if radial is not None:
            group["radial_error"].append(radial)
        if None not in (raw_x, raw_y, filtered_x, filtered_y):
            group["raw_to_filtered"].append(math.hypot(
                filtered_x - raw_x, filtered_y - raw_y))
        if None not in (raw_x, raw_y, final_x, final_y):
            group["raw_to_final"].append(math.hypot(
                final_x - raw_x, final_y - raw_y))
        if raw_height is not None and raw_height > 0.0:
            group["raw_box_height"].append(raw_height)
        distance = str(row.get("head_size_group", "") or "unknown")
        distance_counts = group["distance_counts"]
        distance_counts[distance] = distance_counts.get(distance, 0) + 1
        key = (
            int(as_float(row.get("session_id")) or 0),
            int(as_float(row.get("track_id")) or 0),
            target,
        )
        if raw_x is not None and raw_y is not None:
            prior = previous_raw.get(key)
            if prior is not None:
                group["raw_center_step"].append(math.hypot(
                    raw_x - prior[0], raw_y - prior[1]))
            previous_raw[key] = (raw_x, raw_y)

    result: dict[str, dict[str, Any]] = {}
    for target, group in sorted(grouped.items()):
        result[target] = {
            "sample_count": len(group["radial_error"]),
            "confidence_p10": percentile(group["confidence"], 0.10),
            "confidence_p50": percentile(group["confidence"], 0.50),
            "confidence_p90": percentile(group["confidence"], 0.90),
            "radial_error_px_p50": percentile(group["radial_error"], 0.50),
            "radial_error_px_p90": percentile(group["radial_error"], 0.90),
            "raw_to_filtered_px_p50": percentile(
                group["raw_to_filtered"], 0.50),
            "raw_to_filtered_px_p90": percentile(
                group["raw_to_filtered"], 0.90),
            "raw_to_final_px_p50": percentile(group["raw_to_final"], 0.50),
            "raw_to_final_px_p90": percentile(group["raw_to_final"], 0.90),
            "raw_center_step_px_p50": percentile(
                group["raw_center_step"], 0.50),
            "raw_center_step_px_p90": percentile(
                group["raw_center_step"], 0.90),
            "raw_box_height_px_p50": percentile(
                group["raw_box_height"], 0.50),
            "distance_counts": group["distance_counts"],
        }
    return result


def build_acquisition_diagnostics(
    rows: list[dict[str, Any]],
    tracking_rows: list[dict[str, Any]] | None = None,
    preexisting_track_id: int = 0,
) -> dict[str, Any]:
    if tracking_rows is None:
        tracking_rows = []
    no_track = [row for row in rows if not as_bool(row.get("track_established"))]
    rejection_counts: dict[str, int] = {}
    candidate_rejection_counts: dict[str, int] = {}
    for row in no_track:
        reason = str(row.get("rejection_reason", "") or "unknown")
        rejection_counts[reason] = rejection_counts.get(reason, 0) + 1
        if as_bool(row.get("candidate_valid")):
            candidate_reason = str(
                row.get("candidate_rejection_reason", reason) or "none")
            candidate_rejection_counts[candidate_reason] = (
                candidate_rejection_counts.get(candidate_reason, 0) + 1)

    def positive_delta(end_field: str, start_field: str) -> list[float]:
        values: list[float] = []
        for row in rows:
            end = as_float(row.get(end_field))
            start = as_float(row.get(start_field))
            if end is not None and start is not None and end >= start:
                values.append(end - start)
        return values

    raw_scores = [
        value for row in rows
        if (value := as_float(
            row.get("preferred_class_max_raw_confidence"))) is not None
        and value >= 0.0
    ]
    no_track_scores = [
        value for row in no_track
        if (value := as_float(
            row.get("preferred_class_max_raw_confidence"))) is not None
        and value >= 0.0
    ]
    frame_to_infer = positive_delta(
        "inference_completed_time_ms", "presentation_time_ms")
    infer = positive_delta(
        "inference_completed_time_ms", "inference_start_time_ms")
    track = positive_delta(
        "tracking_completed_time_ms", "inference_completed_time_ms")
    frame_to_snapshot = positive_delta(
        "snapshot_publish_time_ms", "presentation_time_ms")
    control = [
        end - start for row in rows
        if as_bool(row.get("control_published"))
        if (end := as_float(row.get("control_publish_time_ms"))) is not None
        if (start := as_float(row.get("presentation_time_ms"))) is not None
        if end >= start
    ]
    tracking_by_key: dict[tuple[int, int, int], list[dict[str, Any]]] = {}
    for row in tracking_rows:
        key = (
            int(as_float(row.get("session_id")) or 0),
            int(as_float(row.get("generation")) or 0),
            int(as_float(row.get("track_id")) or 0),
        )
        if key[2] > 0:
            tracking_by_key.setdefault(key, []).append(row)

    new_track_outcomes: list[dict[str, Any]] = []
    plan_delays: list[float] = []
    controller_delays: list[float] = []
    nonzero_delays: list[float] = []
    for row in rows:
        if not as_bool(row.get("new_track_acquired")):
            continue
        track_id = int(as_float(row.get("track_id")) or 0)
        if track_id <= 0 or track_id == preexisting_track_id:
            continue
        accepted_time = as_float(row.get("presentation_time_ms"))
        if accepted_time is None:
            continue
        control_plan_eligible = as_bool(
            row.get("control_plan_eligible", row.get("control_published")))
        controller_started = as_bool(
            row.get("controller_started", row.get("control_published")))
        plan_time = as_float(row.get("control_plan_eligible_time_ms"))
        if plan_time is None or plan_time < 0.0:
            plan_time = as_float(row.get("control_publish_time_ms"))
        controller_time = as_float(row.get("controller_start_time_ms"))
        if controller_time is None or controller_time < 0.0:
            controller_time = as_float(row.get("control_publish_time_ms"))
        plan_delay = (
            max(0.0, plan_time - accepted_time)
            if control_plan_eligible and plan_time is not None and plan_time >= accepted_time
            else -1.0
        )
        controller_delay = (
            max(0.0, controller_time - accepted_time)
            if controller_started and controller_time is not None
            and controller_time >= accepted_time
            else -1.0
        )
        nonzero_delay = -1.0
        immediate_time = as_float(row.get("nonzero_command_time_ms"))
        if (as_bool(row.get("nonzero_command_emitted"))
                and immediate_time is not None and immediate_time >= accepted_time):
            nonzero_delay = immediate_time - accepted_time
        else:
            key = (
                int(as_float(row.get("session_id")) or 0),
                int(as_float(row.get("generation")) or 0),
                track_id,
            )
            for trace in tracking_by_key.get(key, []):
                timestamp = as_float(trace.get("presentation_time_ms"))
                if timestamp is None or timestamp < accepted_time:
                    continue
                emitted = abs(as_float(trace.get("emitted_mouse_x")) or 0.0) + abs(
                    as_float(trace.get("emitted_mouse_y")) or 0.0)
                if emitted <= 0.0:
                    continue
                local_delay = max(
                    as_float(trace.get("first_command_delay_ms")) or 0.0,
                    0.0,
                )
                nonzero_delay = max(
                    0.0, timestamp + local_delay - accepted_time)
                break
        if plan_delay >= 0.0:
            plan_delays.append(plan_delay)
        if controller_delay >= 0.0:
            controller_delays.append(controller_delay)
        if nonzero_delay >= 0.0:
            nonzero_delays.append(nonzero_delay)
        no_output_reason = str(row.get("no_output_reason", "") or "")
        if nonzero_delay < 0.0 and not no_output_reason:
            no_output_reason = "lost_or_switched_before_nonzero_command"
        new_track_outcomes.append({
            "session_id": int(as_float(row.get("session_id")) or 0),
            "generation": int(as_float(row.get("generation")) or 0),
            "track_id": track_id,
            "accepted_to_control_plan_ms": plan_delay,
            "accepted_to_controller_start_ms": controller_delay,
            "accepted_to_first_nonzero_command_ms": nonzero_delay,
            "never_emitted_control": nonzero_delay < 0.0,
            "no_output_reason": no_output_reason,
        })
    return {
        "record_count": len(rows),
        "no_track_frame_count": len(no_track),
        "track_established_frame_count": sum(
            as_bool(row.get("track_established")) for row in rows),
        "new_track_acquired_count": sum(
            as_bool(row.get("new_track_acquired")) for row in rows),
        "control_published_count": sum(
            as_bool(row.get("control_published")) for row in rows),
        "control_plan_eligible_count": sum(
            as_bool(row.get("control_plan_eligible", row.get("control_published")))
            for row in rows),
        "controller_started_count": sum(
            as_bool(row.get("controller_started", row.get("control_published")))
            for row in rows),
        "nonzero_command_emitted_count": sum(
            as_bool(row.get("nonzero_command_emitted")) for row in rows),
        "new_track_control_outcomes": new_track_outcomes,
        "real_candidate_frame_count": sum(
            as_bool(row.get("candidate_valid")) for row in rows),
        "no_track_real_candidate_count": sum(
            as_bool(row.get("candidate_valid")) for row in no_track),
        "no_track_without_candidate_count": sum(
            not as_bool(row.get("candidate_valid")) for row in no_track),
        "candidate_rejection_reason_counts": candidate_rejection_counts,
        "new_track_never_controlled_count": sum(
            bool(item["never_emitted_control"]) for item in new_track_outcomes),
        "accepted_to_control_plan_ms_p50": percentile(plan_delays, 0.50),
        "accepted_to_control_plan_ms_p90": percentile(plan_delays, 0.90),
        "accepted_to_controller_start_ms_p50": percentile(
            controller_delays, 0.50),
        "accepted_to_controller_start_ms_p90": percentile(
            controller_delays, 0.90),
        "accepted_to_first_nonzero_command_ms_p50": percentile(
            nonzero_delays, 0.50),
        "accepted_to_first_nonzero_command_ms_p90": percentile(
            nonzero_delays, 0.90),
        "rejection_reason_counts": rejection_counts,
        "raw_score_p10": percentile(raw_scores, 0.10),
        "raw_score_p50": percentile(raw_scores, 0.50),
        "raw_score_p90": percentile(raw_scores, 0.90),
        "no_track_raw_score_p50": percentile(no_track_scores, 0.50),
        "no_track_raw_score_p90": percentile(no_track_scores, 0.90),
        "frame_to_infer_complete_ms_p50": percentile(frame_to_infer, 0.50),
        "frame_to_infer_complete_ms_p95": percentile(frame_to_infer, 0.95),
        "infer_ms_p50": percentile(infer, 0.50),
        "infer_ms_p95": percentile(infer, 0.95),
        "tracking_ms_p50": percentile(track, 0.50),
        "tracking_ms_p95": percentile(track, 0.95),
        "frame_to_snapshot_ms_p50": percentile(frame_to_snapshot, 0.50),
        "frame_to_snapshot_ms_p95": percentile(frame_to_snapshot, 0.95),
        "frame_to_control_publish_ms_p50": percentile(control, 0.50),
        "frame_to_control_publish_ms_p95": percentile(control, 0.95),
    }


def write_json_atomic(path: Path, payload: Any) -> None:
    if _RESULT_WRITER is not None and path.parent == _RESULT_WRITER.directory:
        if path.name == 'run.json':
            _RESULT_WRITER.publish_run(payload)
        else:
            if path.name == 'parameter_snapshot.json' and payload.get('status') == 'locked_runtime_snapshot':
                source = _RESULT_WRITER.source
                if (payload.get('revision') != source['tracking_config_revision']
                        or str(payload.get('profile_sha256', '')).lower() != source['profile_canonical_sha256']):
                    raise ValueError('BENCH_PROFILE_CHANGED')
            _RESULT_WRITER.write_json(path.name, payload)
        return
    temporary = path.with_suffix(path.suffix + ".tmp")
    temporary.write_text(json.dumps(payload, ensure_ascii=False, indent=2), encoding="utf-8")
    os.replace(temporary, path)


def write_text_atomic(path: Path, text: str) -> None:
    if _RESULT_WRITER is not None and path.parent == _RESULT_WRITER.directory:
        if path.name == 'summary.md':
            # The final package renderer owns this derived document.
            return
        if path.name == PROFILE_MEMBER_NAME:
            profile = json.loads(text)
            if str(profile.get('profile_sha256', '')).lower() != _RESULT_WRITER.source['profile_canonical_sha256']:
                raise ValueError('BENCH_PROFILE_CHANGED')
            text = _RESULT_WRITER.profile_bytes.decode('utf-8')
        _RESULT_WRITER.write_bytes(path.name, text.encode('utf-8'))
        return
    temporary = path.with_suffix(path.suffix + ".tmp")
    temporary.write_text(text, encoding="utf-8")
    os.replace(temporary, path)


def ensure_analysis_package_artifacts(
    run_dir: Path,
    metadata: dict[str, Any],
) -> None:
    run_dir.mkdir(parents=True, exist_ok=True)
    csv_artifacts = {
        "metrics.csv": CSV_FIELDS,
        "tracking_trace.csv": TRACE_FIELDS,
        "tracking_episodes.csv": EPISODE_FIELDS,
        "selection_candidates.csv": SELECTION_CANDIDATE_FIELDS,
        "acquisition_trace.csv": ACQUISITION_FIELDS,
        "raw_input_trace.csv": RAW_INPUT_FIELDS,
    }
    for name, fields in csv_artifacts.items():
        path = run_dir / name
        if not path.is_file():
            write_csv_header(path, fields)
    if not (run_dir / PROFILE_MEMBER_NAME).is_file():
        write_json_atomic(run_dir / PROFILE_MEMBER_NAME, {
            "schema": "aimer.v1.23.tracking-profile-unavailable.v1",
            "version": FIXED_VERSION_ID,
            "status": "unavailable",
            "error": "runtime tracking parameters were not locked and captured",
        })
    if not (run_dir / "parameter_snapshot.json").is_file():
        write_json_atomic(run_dir / "parameter_snapshot.json", {
            "schema": "aimer.v1.23.parameter-snapshot.v1",
            "version": FIXED_VERSION_ID,
            "status": "unavailable",
            "error": "runtime tracking parameter snapshot is unavailable",
            "parameter_entries": [],
            "parameters": {},
        })
    if not (run_dir / "performance_telemetry.json").is_file():
        write_json_atomic(run_dir / "performance_telemetry.json", {
            "schema": PERFORMANCE_TELEMETRY_SCHEMA,
            "version": FIXED_VERSION_ID,
            "status": "unavailable",
            "reason": str(metadata.get("end_reason", "not_finalized") or
                          "not_finalized"),
        })
    if not (run_dir / "summary.md").is_file():
        write_text_atomic(
            run_dir / "summary.md",
            failure_summary(metadata, "summary was unavailable"),
        )
    if not (run_dir / "run.json").is_file():
        write_json_atomic(run_dir / "run.json", metadata)


def create_analysis_package(
    run_dir: Path,
    metadata: dict[str, Any],
) -> dict[str, Any]:
    ensure_analysis_package_artifacts(run_dir, metadata)
    if _RESULT_WRITER is not None and run_dir == _RESULT_WRITER.directory:
        return _RESULT_WRITER.publish_package(metadata)
    file_entries: list[dict[str, Any]] = []
    for name in ANALYSIS_PACKAGE_MEMBERS:
        path = run_dir / name
        if not path.is_file():
            raise OSError(f"analysis package member is missing: {name}")
        file_entries.append({
            "path": name,
            "sha256": sha256_file(path).upper(),
            "size": path.stat().st_size,
        })
    package_document = {
        "schema": ANALYSIS_PACKAGE_SCHEMA,
        "version": FIXED_VERSION_ID,
        "manifest_sha256": TRACKING_PARAMETERS_SHA256,
        "created_at": utc_timestamp(),
        "scenario": str(metadata.get("scenario", "") or ""),
        "scenario_slug": str(metadata.get("scenario_slug", "") or ""),
        "status": str(metadata.get("status", "") or ""),
        "files": file_entries,
    }
    package_path = run_dir / PACKAGE_MANIFEST_NAME
    write_text_atomic(
        package_path,
        encode_json_document(package_document).decode("utf-8"),
    )

    archive_path = run_dir / "analysis_package.zip"
    temporary = run_dir / (
        f".{archive_path.name}.{os.getpid()}.{uuid.uuid4().hex}.tmp"
    )
    try:
        with zipfile.ZipFile(
            temporary,
            mode="x",
            compression=zipfile.ZIP_DEFLATED,
            compresslevel=6,
        ) as archive:
            archive.write(package_path, PACKAGE_MANIFEST_NAME)
            for name in ANALYSIS_PACKAGE_MEMBERS:
                archive.write(run_dir / name, name)
        os.replace(temporary, archive_path)
    finally:
        try:
            temporary.unlink()
        except OSError:
            pass
    return {
        "path": str(archive_path),
        "sha256": sha256_file(archive_path).upper(),
        "size": archive_path.stat().st_size,
        "member_count": len(ANALYSIS_PACKAGE_MEMBERS) + 1,
    }


def initial_summary(metadata: dict[str, Any]) -> str:
    from BenchmarkResult import runtime_conditions_markdown
    return "\n".join([
        "# AIMe Benchmark",
        "",
        "- STATUS: `INCOMPLETE_OR_FAILED`",
        f"- version: `{metadata.get('version', '-')}`",
        f"- scenario: `{metadata.get('scenario', '-')}`",
        f"- started_at: `{metadata.get('started_at', '-')}`",
        "- 说明：正式统计尚未完成；若进程异常终止，本文件即为最小失败报告。",
        "",
    ]) + runtime_conditions_markdown(metadata)


def build_summary(
    rows: list[dict[str, Any]],
    trace_rows: list[dict[str, Any]],
    metadata: dict[str, Any],
    performance_telemetry: dict[str, Any] | None = None,
    acquisition_rows: list[dict[str, Any]] | None = None,
    tracking_episodes: list[dict[str, Any]] | None = None,
    analysis_result: dict[str, Any] | None = None,
) -> str:
    rows = performance_rows_only(rows)
    if acquisition_rows is None:
        acquisition_rows = []
    if performance_telemetry is None:
        performance_telemetry = build_performance_telemetry(rows, metadata)
    performance_stages = performance_telemetry.get("stages", {})
    performance_counters = performance_telemetry.get("counters", {})
    performance_runtime = performance_telemetry.get("runtime", {})
    performance_measurement = performance_telemetry.get("measurement", {})
    performance_windows = performance_telemetry.get("runtime_windows", {})
    aim_region_diagnostics = build_aim_region_diagnostics(
        trace_rows,
        acquisition_rows,
        str(metadata.get("algorithm_revision", "") or ""),
        metadata.get("aim_region_switch_counter_baseline"),
    )
    metadata["aim_region_diagnostics"] = aim_region_diagnostics

    def stage_stat(stage: str, distribution: str, statistic: str) -> float:
        stage_data = performance_stages.get(stage, {})
        if not isinstance(stage_data, dict):
            return 0.0
        values = stage_data.get(distribution, {})
        if not isinstance(values, dict):
            return 0.0
        return as_float(values.get(statistic)) or 0.0

    duration = max(float(metadata.get("elapsed_sec", 0.0)), 0.001)
    wall_minutes = duration / 60.0
    counter_baseline = metadata.get("tracking_trace_counter_baseline", {})
    if not isinstance(counter_baseline, dict):
        counter_baseline = {}

    def session_delta(field: str) -> float:
        baseline = as_float(counter_baseline.get(field)) or 0.0
        return max(last_number(rows, field) - baseline, 0.0)

    infer = numeric(rows, "infer_fps")
    capture = numeric(rows, "capture_fps")
    capacity = numeric(rows, "infer_capacity_fps")
    control = numeric(rows, "control_hz")
    ram = numeric(rows, "process_ram_mb")
    telemetry_samples = session_delta("telemetry_samples")
    locked_samples = session_delta("locked_samples")
    locked_ratio = locked_samples / telemetry_samples if telemetry_samples > 0 else 0.0
    infer_avg = mean(infer) if infer else 0.0
    capture_avg = mean(capture) if capture else 0.0
    inferred_capture_ratio = infer_avg / capture_avg if capture_avg > 0.0 else 0.0
    published_delta = session_delta("capture_published_count")
    overwrite_delta = session_delta("mailbox_overwrite_count")
    mailbox_overwrite_rate = overwrite_delta / published_delta if published_delta > 0.0 else 0.0

    tracked = tracking_rows_only(trace_rows)
    observed_active = observed_active_rows(trace_rows)
    active_control = [
        row for row in tracked
        if str(row.get("assist_state", "")).casefold() == "active"
    ]
    moving_active = [
        row for row in observed_active
        if math.hypot(
            as_float(row.get("target_velocity_x")) or 0.0,
            as_float(row.get("target_velocity_y")) or 0.0,
        ) >= 60.0
    ]
    lag_values = numeric(moving_active, "along_motion_lag_px")
    lag_abs_values = numeric(moving_active, "along_motion_lag_abs_px")
    radial_values = numeric(observed_active, "radial_error_px")
    target_age_values = numeric(observed_active, "target_age_ms")
    near_target_steps: list[float] = []
    previous_near: tuple[int, int, float, float] | None = None
    for row in observed_active:
        radial = as_float(row.get("radial_error_px"))
        x = as_float(row.get("estimated_error_x"))
        y = as_float(row.get("estimated_error_y"))
        key = (
            int(as_float(row.get("session_id")) or 0),
            int(as_float(row.get("track_id")) or 0),
        )
        if radial is None or radial > 20.0 or x is None or y is None:
            previous_near = None
            continue
        if previous_near is not None and previous_near[:2] == key:
            near_target_steps.append(math.hypot(
                x - previous_near[2], y - previous_near[3]))
        previous_near = (key[0], key[1], x, y)
    center_hold = center_hold_times_ms(observed_active)
    first_command_delays = first_position_command_delays_ms(trace_rows)
    confidence_025_times = velocity_confidence_ready_times_ms(trace_rows, 0.25)
    confidence_050_times = velocity_confidence_ready_times_ms(trace_rows, 0.50)
    turn_response_times = turn_command_response_times_ms(trace_rows)
    disturbance_recovery_times = disturbance_recovery_times_ms(trace_rows)
    rate_limited_count = sum(as_bool(row.get("rate_limited")) for row in active_control)
    accel_limited_count = sum(as_bool(row.get("acceleration_limited")) for row in active_control)
    trace_count = len(trace_rows)
    active_count = len(active_control)
    rate_limited_ratio = rate_limited_count / active_count if active_count else 0.0
    accel_limited_ratio = accel_limited_count / active_count if active_count else 0.0
    center_quantized = [
        row for row in observed_active
        if 1.25 <= (as_float(row.get("radial_error_px")) or -1.0) < 5.0
    ]
    center_zero_command_ratio = (
        sum(
            (as_float(row.get("emitted_mouse_x")) or 0.0) == 0.0 and
            (as_float(row.get("emitted_mouse_y")) or 0.0) == 0.0
            for row in center_quantized
        ) / len(center_quantized)
        if center_quantized else 0.0
    )
    radial_error_groups = grouped_median(moving_active, "radial_group", "along_motion_lag_abs_px")
    size_error_groups = grouped_median(observed_active, "head_size_group", "radial_error_px")
    radial_group_counts = {
        name: sum(row.get("radial_group") == name for row in observed_active)
        for name in ("center_0_30", "middle_30_90", "outer_90_plus")
    }
    size_group_counts = {
        name: sum(row.get("head_size_group") == name for row in observed_active)
        for name in ("far_le_26", "medium_26_102", "near_ge_102")
    }
    preexisting_track_id = int(
        as_float(metadata.get("preexisting_track_id")) or 0)
    preexisting_target = str(metadata.get("preexisting_target", "") or "")
    episodes = (
        tracking_episodes
        if tracking_episodes is not None
        else build_tracking_episodes(
            trace_rows, preexisting_track_id, preexisting_target)
    )
    measured_episodes = [
        episode for episode in episodes
        if not as_bool(episode.get("preexisting_at_trace_start"))
    ]
    episode_radial_p95 = numeric(measured_episodes, "radial_error_px_p95")
    episode_recovery_20_to_2 = [
        value for value in numeric(measured_episodes, "recovery_20_to_2_ms")
        if value >= 0.0
    ]
    worst_episode = max(
        measured_episodes,
        key=lambda episode: as_float(episode.get("peak_error_px")) or 0.0,
        default=None,
    )
    episode_durations = numeric(episodes, "duration_ms")
    tracking_minutes = sum(episode_durations) / 60_000.0
    rate_denominator = max(tracking_minutes, 1e-9)
    axis_sign_flips = sum(as_bool(row.get("sign_flip")) for row in tracked)
    overshoot_events = session_delta("overshoot_count")
    lost_events = sum(
        str(row.get("event_type", "")).casefold() == "lost"
        or str(row.get("end_reason", "")).casefold() == "lost"
        for row in trace_rows
    )
    reacquisitions = max(sum(str(row.get("event_type", "")).casefold() == "acquired" for row in trace_rows) - len({
        int(as_float(row.get("session_id")) or 0) for row in trace_rows
        if str(row.get("event_type", "")).casefold() == "acquired"
    }), 0)
    end_reasons: dict[str, int] = {}
    for episode in episodes:
        reason = str(episode.get("end_reason", "") or "open")
        end_reasons[reason] = end_reasons.get(reason, 0) + 1
    idle_rows = sum(
        str(row.get("event_type", "")).casefold() not in {"lost"}
        and int(as_float(row.get("track_id")) or 0) <= 0
        for row in trace_rows
    )
    record_ids = [int(as_float(row.get("record_id")) or 0) for row in trace_rows]
    record_ids_contiguous = (
        not record_ids
        or record_ids == list(range(record_ids[0], record_ids[0] + len(record_ids)))
    )
    sequence_ids = [int(as_float(row.get("sequence_id")) or 0) for row in trace_rows]
    sequence_ids_monotonic = all(current > previous for previous, current in zip(sequence_ids, sequence_ids[1:]))
    trace_dropped = int(metadata.get("tracking_trace_dropped_count", 0) or 0)
    class_tracking_diagnostics = build_class_tracking_diagnostics(trace_rows)
    acquisition_diagnostics = build_acquisition_diagnostics(
        acquisition_rows, trace_rows, preexisting_track_id)
    acquisition_dropped = int(
        metadata.get("acquisition_trace_dropped_count", 0) or 0)
    acquisition_transport_error = str(
        metadata.get("acquisition_trace_transport_error", "") or "")
    acquisition_record_ids_contiguous = bool(metadata.get(
        "acquisition_trace_record_ids_contiguous", not acquisition_rows))
    acquisition_sequence_ids_monotonic = bool(metadata.get(
        "acquisition_trace_sequence_ids_monotonic", not acquisition_rows))
    acquisition_available = (
        bool(acquisition_rows)
        and acquisition_dropped == 0
        and not acquisition_transport_error
        and acquisition_record_ids_contiguous
        and acquisition_sequence_ids_monotonic
    )
    state_counts = {
        state: sum(str(row.get("assist_state", "")).casefold() == state for row in tracked)
        for state in ("active", "unstable", "stale", "coasting")
    }
    selection_state_counts: dict[str, int] = {}
    selection_reason_counts: dict[str, int] = {}
    for row in trace_rows:
        selection_state = str(row.get("selection_state", "") or "unknown").casefold()
        selection_state_counts[selection_state] = selection_state_counts.get(selection_state, 0) + 1
        selection_reason = str(row.get("selection_reason", "") or "none").casefold()
        if selection_reason != "none":
            selection_reason_counts[selection_reason] = selection_reason_counts.get(selection_reason, 0) + 1
    identity_ambiguous_count = sum(
        as_bool(row.get("identity_ambiguous")) for row in trace_rows)
    occlusion_detected_count = sum(
        as_bool(row.get("occlusion_detected")) for row in trace_rows)
    correlations = command_error_correlations(trace_rows)
    gmc_valid_rows = [
        row for row in observed_active if as_bool(row.get("global_motion_valid"))
    ]
    gmc_valid_ratio = (
        len(gmc_valid_rows) / len(observed_active) if observed_active else 0.0
    )
    gmc_ms_values = numeric(gmc_valid_rows, "global_motion_ms")
    firing_rows = [row for row in observed_active if as_bool(row.get("fire_down"))]
    firing_local_speeds = [
        math.hypot(
            as_float(row.get("local_target_velocity_x")) or 0.0,
            as_float(row.get("local_target_velocity_y")) or 0.0,
        )
        for row in firing_rows
    ]
    firing_mixed_speeds = [
        math.hypot(
            as_float(row.get("mixed_velocity_x")) or 0.0,
            as_float(row.get("mixed_velocity_y")) or 0.0,
        )
        for row in firing_rows
    ]

    metrics = {
        "capture_fps_avg": capture_avg,
        "infer_fps_avg": infer_avg,
        "infer_capacity_fps_avg": mean(capacity) if capacity else 0.0,
        "infer_capture_ratio": inferred_capture_ratio,
        "mailbox_overwrite_rate": mailbox_overwrite_rate,
        "infer_total_ms_p95": stage_stat(
            "detector_infer_total", "rolling_p95_ms", "last"),
        "infer_total_ms_p99": stage_stat(
            "detector_infer_total", "rolling_p99_ms", "last"),
        "infer_total_ms_p99_peak": stage_stat(
            "detector_infer_total", "rolling_p99_ms", "max"),
        "infer_fps_p1": percentile(infer, 0.01),
        "infer_fps_p50": percentile(infer, 0.50),
        "infer_fps_p95": percentile(infer, 0.95),
        "control_hz_p5": percentile(control, 0.05),
        "control_hz_p95": percentile(control, 0.95),
        "target_age_ms_p95": percentile(target_age_values, 0.95),
        "target_error_px_median": percentile(radial_values, 0.50),
        "near_target_jitter_rms_px": (
            math.sqrt(mean(value * value for value in near_target_steps))
            if near_target_steps else 0.0
        ),
        "detect_loop_ms_p95": stage_stat("detect_loop", "rolling_p95_ms", "last"),
        "detect_loop_ms_p99": stage_stat("detect_loop", "rolling_p99_ms", "last"),
        "detect_loop_ms_p99_peak": stage_stat("detect_loop", "rolling_p99_ms", "max"),
        "frame_to_publish_ms_p95": stage_stat(
            "frame_to_publish", "rolling_p95_ms", "last"),
        "frame_to_publish_ms_p99": stage_stat(
            "frame_to_publish", "rolling_p99_ms", "last"),
        "frame_to_publish_ms_p99_peak": stage_stat(
            "frame_to_publish", "rolling_p99_ms", "max"),
        "infer_pipeline_ms_p95": stage_stat(
            "infer_pipeline", "rolling_p95_ms", "last"),
        "infer_pipeline_ms_p99": stage_stat(
            "infer_pipeline", "rolling_p99_ms", "last"),
        "infer_pipeline_ms_p99_peak": stage_stat(
            "infer_pipeline", "rolling_p99_ms", "max"),
        "capture_ms_p95": last_number(rows, "capture_ms_p95"),
        "preprocess_ms_p95": last_number(rows, "preprocess_ms_p95"),
        "ort_run_ms_p95": last_number(rows, "ort_run_ms_p95"),
        "postprocess_ms_p95": last_number(rows, "postprocess_ms_p95"),
        "h2d_ms_p95": last_number(rows, "h2d_ms_p95"),
        "cuda_compute_ms_p95": last_number(rows, "cuda_compute_ms_p95"),
        "d2h_ms_p95": last_number(rows, "d2h_ms_p95"),
        "track_ms_p95": last_number(rows, "track_ms_p95"),
        "axis_sign_flip_per_tracking_min": axis_sign_flips / rate_denominator,
        "axis_sign_flip_per_wall_min": axis_sign_flips / wall_minutes,
        "overshoot_per_tracking_min": overshoot_events / rate_denominator,
        "overshoot_per_wall_min": overshoot_events / wall_minutes,
        "lost_events_per_tracking_min": lost_events / rate_denominator,
        "lost_events_per_wall_min": lost_events / wall_minutes,
        "track_switch_per_wall_min": session_delta("track_switch_count") / wall_minutes,
        "stale_drop_per_wall_min": session_delta("stale_drop_count") / wall_minutes,
        "unstable_suppressed_per_wall_min": session_delta("unstable_suppressed_count") / wall_minutes,
        "assist_suppressed_per_wall_min": session_delta("assist_suppressed_count") / wall_minutes,
        "memory_growth_mb": (ram[-1] - ram[0]) if len(ram) >= 2 else 0.0,
        "locked_sample_ratio": locked_ratio,
        "along_motion_lag_px_p50": percentile(lag_values, 0.50),
        "along_motion_lag_abs_px_p90": percentile(lag_abs_values, 0.90),
        "along_motion_lag_px_p95": percentile(lag_values, 0.95),
        "along_motion_lag_abs_px_p95": percentile(lag_abs_values, 0.95),
        "center_hold_time_ms_p50": percentile(center_hold, 0.50),
        "first_position_command_delay_ms_p90": percentile(first_command_delays, 0.90),
        "velocity_confidence_025_ms_p50": percentile(confidence_025_times, 0.50),
        "velocity_confidence_050_ms_p50": percentile(confidence_050_times, 0.50),
        "turn_command_response_ms_p50": percentile(turn_response_times, 0.50),
        "turn_command_response_ms_p90": percentile(turn_response_times, 0.90),
        "disturbance_recovery_ms_p50": percentile(disturbance_recovery_times, 0.50),
        "disturbance_recovery_ms_p90": percentile(disturbance_recovery_times, 0.90),
        "episode_equal_radial_p95_p50": percentile(episode_radial_p95, 0.50),
        "episode_equal_radial_p95_p90": percentile(episode_radial_p95, 0.90),
        "episode_recovery_20_to_2_ms_p50": percentile(
            episode_recovery_20_to_2, 0.50),
        "episode_recovery_20_to_2_ms_p90": percentile(
            episode_recovery_20_to_2, 0.90),
        "episode_max_wrong_way_ms": max(
            numeric(measured_episodes, "max_consecutive_wrong_way_ms"),
            default=0.0,
        ),
        "episode_never_controlled_count": sum(
            as_bool(episode.get("never_controlled"))
            for episode in measured_episodes
        ),
        "center_1_25_5_zero_command_ratio": center_zero_command_ratio,
        "command_rate_limited_ratio": rate_limited_ratio,
        "command_accel_limited_ratio": accel_limited_ratio,
        "center_error_rotation_turns_total": sum(
            as_float(episode.get("center_error_rotation_turns")) or 0.0
            for episode in episodes
        ),
        "gmc_valid_ratio": gmc_valid_ratio,
        "gmc_ms_p50": percentile(gmc_ms_values, 0.50),
        "gmc_ms_p95": percentile(gmc_ms_values, 0.95),
        "firing_local_speed_px_s_p50": percentile(firing_local_speeds, 0.50),
        "firing_local_speed_px_s_p95": percentile(firing_local_speeds, 0.95),
        "firing_mixed_speed_px_s_p50": percentile(firing_mixed_speeds, 0.50),
        "firing_mixed_speed_px_s_p95": percentile(firing_mixed_speeds, 0.95),
        "control_reachable_ratio": (
            as_float(performance_measurement.get("control_reachable_ratio")) or 0.0
        ),
        "dxgi_drop_delta": (
            as_float(performance_counters.get("dxgi_accumulated_drop_delta")) or 0.0
        ),
        "dxgi_timestamp_error_delta": (
            as_float(performance_counters.get("dxgi_timestamp_error_delta")) or 0.0
        ),
        "infer_sample_delta": session_delta("infer_total_sample_count"),
        "pipeline_sample_delta": session_delta("pipeline_sample_count"),
    }

    performance_checks = [
        ("infer_total_ms_p95 < 12.5", metrics["infer_total_ms_p95"] < PASS_LIMITS["infer_total_ms_p95_max"], f"{metrics['infer_total_ms_p95']:.2f} ms"),
        ("infer_fps / capture_fps >= 98%", metrics["infer_capture_ratio"] >= PASS_LIMITS["infer_capture_ratio_min"], f"{metrics['infer_capture_ratio'] * 100.0:.2f}%"),
        ("mailbox_overwrite_rate <= 1%", metrics["mailbox_overwrite_rate"] <= PASS_LIMITS["mailbox_overwrite_rate_max"], f"{metrics['mailbox_overwrite_rate'] * 100.0:.2f}%"),
        ("frame_to_publish_ms_p95 < 36", metrics["frame_to_publish_ms_p95"] < PASS_LIMITS["frame_to_publish_ms_p95_max"], f"{metrics['frame_to_publish_ms_p95']:.2f} ms"),
        ("frame_to_publish rolling p99 peak < 37.5", metrics["frame_to_publish_ms_p99_peak"] < PASS_LIMITS["frame_to_publish_ms_p99_peak_max"], f"{metrics['frame_to_publish_ms_p99_peak']:.2f} ms"),
        ("control telemetry reachable >= 99%", metrics["control_reachable_ratio"] >= PASS_LIMITS["control_reachable_ratio_min"], f"{metrics['control_reachable_ratio'] * 100.0:.2f}%"),
        ("DXGI timestamp errors == 0", metrics["dxgi_timestamp_error_delta"] == 0.0, f"{int(metrics['dxgi_timestamp_error_delta'])}"),
        ("GPU telemetry invariants", bool(performance_runtime.get("gpu_invariants_passed")), str(bool(performance_runtime.get("gpu_invariants_passed")))),
        ("control_hz_p5 >= 400", metrics["control_hz_p5"] >= PASS_LIMITS["control_hz_p5_min"], f"{metrics['control_hz_p5']:.1f} Hz"),
        ("target_age_ms_p95 <= 80", metrics["target_age_ms_p95"] <= PASS_LIMITS["target_age_ms_p95_max"], f"{metrics['target_age_ms_p95']:.1f} ms"),
        ("memory_growth_mb <= 150", metrics["memory_growth_mb"] <= PASS_LIMITS["memory_growth_mb_max"], f"{metrics['memory_growth_mb']:.1f} MB"),
    ]
    tracking_checks = [
        ("tracking trace dropped == 0", trace_dropped == 0, str(trace_dropped)),
        ("tracking trace idle rows == 0", idle_rows == 0, str(idle_rows)),
        ("tracking trace record_id contiguous", record_ids_contiguous, str(record_ids_contiguous)),
        ("tracking trace sequence_id monotonic", sequence_ids_monotonic, str(sequence_ids_monotonic)),
    ]
    scenario = str(metadata.get("scenario", "实战观察"))
    scenario_kind = str(
        metadata.get("scenario_kind", "") or classify_scenario(scenario)
    )
    direction_event_count = sum(
        as_bool(row.get("direction_change_x"))
        + as_bool(row.get("direction_change_y"))
        for row in trace_rows
    )
    near_center_count = sum(
        radial is not None and radial <= 20.0
        for radial in (
            as_float(row.get("radial_error_px")) for row in observed_active
        )
    )
    if scenario_kind == "walking":
        scenario_samples_sufficient = len(moving_active) >= 100
        tracking_checks.extend([
            (
                "walking absolute lag p50/p90/p95 <= 8/20/30 px",
                percentile(lag_abs_values, 0.50) <= 8.0
                and metrics["along_motion_lag_abs_px_p90"] <= 20.0
                and metrics["along_motion_lag_abs_px_p95"] <= 30.0,
                f"{percentile(lag_abs_values, 0.50):.2f}/"
                f"{metrics['along_motion_lag_abs_px_p90']:.2f}/"
                f"{metrics['along_motion_lag_abs_px_p95']:.2f} px",
            ),
            (
                "lost events / tracking minute <= 5",
                metrics["lost_events_per_tracking_min"]
                <= PASS_LIMITS["lost_events_per_min_max"],
                f"{metrics['lost_events_per_tracking_min']:.2f}",
            ),
        ])
    elif scenario_kind == "adad_reversal":
        scenario_samples_sufficient = direction_event_count >= 5
        tracking_checks.extend([
            (
                "direction response p90 <= 20 ms",
                len(turn_response_times) >= 5
                and metrics["turn_command_response_ms_p90"] <= 20.0,
                f"{metrics['turn_command_response_ms_p90']:.2f} ms "
                f"(N={len(turn_response_times)})",
            ),
            (
                "wrong-way output <= one 2 ms tick",
                metrics["episode_max_wrong_way_ms"] <= 2.0,
                f"{metrics['episode_max_wrong_way_ms']:.2f} ms",
            ),
            (
                "episode recovery 20→2 px p50/p90 <= 80/120 ms",
                bool(episode_recovery_20_to_2)
                and metrics["episode_recovery_20_to_2_ms_p50"] <= 80.0
                and metrics["episode_recovery_20_to_2_ms_p90"] <= 120.0,
                f"{metrics['episode_recovery_20_to_2_ms_p50']:.2f}/"
                f"{metrics['episode_recovery_20_to_2_ms_p90']:.2f} ms",
            ),
        ])
    elif scenario_kind == "angle_hold":
        scenario_samples_sufficient = near_center_count >= 100
        tracking_checks.extend([
            (
                "near-target trace jitter RMS <= 2.5 px",
                metrics["near_target_jitter_rms_px"] <= PASS_LIMITS[
                    "near_target_jitter_rms_px_max"],
                f"{metrics['near_target_jitter_rms_px']:.2f} px",
            ),
            (
                "1.25–5 px zero-command ratio < 10%",
                bool(center_quantized)
                and metrics["center_1_25_5_zero_command_ratio"] < 0.10,
                f"{metrics['center_1_25_5_zero_command_ratio'] * 100.0:.2f}%",
            ),
        ])
    elif scenario_kind == "static_fire":
        scenario_samples_sufficient = len(firing_rows) >= 100
        firing_errors = numeric(firing_rows, "radial_error_px")
        tracking_checks.extend([
            (
                "GMC valid ratio >= 95%",
                metrics["gmc_valid_ratio"] >= 0.95,
                f"{metrics['gmc_valid_ratio'] * 100.0:.2f}%",
            ),
            (
                "firing local speed p50/p95 <= 15/60 px/s",
                metrics["firing_local_speed_px_s_p50"] <= 15.0
                and metrics["firing_local_speed_px_s_p95"] <= 60.0,
                f"{metrics['firing_local_speed_px_s_p50']:.2f}/"
                f"{metrics['firing_local_speed_px_s_p95']:.2f} px/s",
            ),
            (
                "firing error p50/p90 <= 3.5/8 px",
                percentile(firing_errors, 0.50) <= 3.5
                and percentile(firing_errors, 0.90) <= 8.0,
                f"{percentile(firing_errors, 0.50):.2f}/"
                f"{percentile(firing_errors, 0.90):.2f} px",
            ),
        ])
    elif scenario_kind == "live_observational":
        scenario_samples_sufficient = len(observed_active) >= 100
    else:
        scenario_samples_sufficient = len(observed_active) >= 100
        tracking_checks.extend([
            (
                "generic locked sample ratio >= 10%",
                metrics["locked_sample_ratio"] >=
                PASS_LIMITS["locked_sample_ratio_min"],
                f"{metrics['locked_sample_ratio'] * 100.0:.2f}%",
            ),
            (
                "generic lost events / tracking minute <= 5",
                metrics["lost_events_per_tracking_min"]
                <= PASS_LIMITS["lost_events_per_min_max"],
                f"{metrics['lost_events_per_tracking_min']:.2f}",
            ),
            (
                "generic sign flips / tracking minute <= 10",
                metrics["axis_sign_flip_per_tracking_min"]
                <= PASS_LIMITS["sign_flip_per_min_max"],
                f"{metrics['axis_sign_flip_per_tracking_min']:.2f}",
            ),
            (
                "generic overshoot / tracking minute <= 3",
                metrics["overshoot_per_tracking_min"]
                <= PASS_LIMITS["overshoot_per_min_max"],
                f"{metrics['overshoot_per_tracking_min']:.2f}",
            ),
        ])

    performance_data_sufficient = (
        len(rows) >= 10
        and metrics["infer_sample_delta"] >= 30
        and metrics["pipeline_sample_delta"] >= 30
    )
    tracking_data_sufficient = (
        len(observed_active) >= 100 and bool(episodes)
        and scenario_samples_sufficient
    )
    trace_complete = (
        len(trace_rows) >= 100
        and trace_dropped == 0
        and not str(metadata.get("tracking_trace_transport_error", "") or "")
        and record_ids_contiguous
        and sequence_ids_monotonic
    )
    data_sufficient = (
        performance_data_sufficient
        and trace_complete
        and scenario_samples_sufficient
    )
    mixed_config = bool(metadata.get("mixed_tracking_config"))
    config_valid = bool(metadata.get("config_valid", not mixed_config))
    performance_status = (
        "INCONCLUSIVE" if not performance_data_sufficient
        else ("PASS" if all(ok for _, ok, _ in performance_checks) else "FAIL")
    )
    tracking_status = tracking_quality_verdict(
        scenario_kind,
        tracking_data_sufficient,
        all(ok for _, ok, _ in tracking_checks),
        config_valid,
    )
    verdicts = {
        "CONFIG_VALID": "PASS" if config_valid else "FAIL",
        "DATA_SUFFICIENT": "PASS" if data_sufficient else "FAIL",
        "PERFORMANCE_PASS": performance_status,
        "TRACKING_QUALITY_PASS": tracking_status,
        "ACQUISITION_DIAGNOSTIC_ONLY": (
            "AVAILABLE" if acquisition_available else "INCONCLUSIVE"),
    }
    metadata["class_tracking_diagnostics"] = class_tracking_diagnostics
    metadata["acquisition_diagnostics"] = acquisition_diagnostics
    metadata["verdicts"] = verdicts
    metadata["data_sufficiency"] = {
        "performance": performance_data_sufficient,
        "tracking": tracking_data_sufficient,
        "acquisition_diagnostic": acquisition_available,
        "acquisition_record_count": len(acquisition_rows),
        "scenario_samples": scenario_samples_sufficient,
        "scenario_kind": scenario_kind,
        "trace_complete": trace_complete,
        "direction_event_count": direction_event_count,
        "near_center_count": near_center_count,
        "firing_count": len(firing_rows),
    }
    checks = [*performance_checks, *tracking_checks]
    bottlenecks = sorted(
        [
            (key, stage_stat(key, "rolling_p99_ms", "max"))
            for key, _, _ in PERFORMANCE_STAGE_FIELDS
        ],
        key=lambda item: item[1],
        reverse=True,
    )
    telemetry_stage_lines = [
        "| 阶段 | 末次滚动平均 | 末次滚动 P95 | 末次滚动 P99 | 测量期滚动 P99 峰值 |",
        "| --- | ---: | ---: | ---: | ---: |",
    ]
    for key, label, _ in PERFORMANCE_STAGE_FIELDS:
        telemetry_stage_lines.append(
            f"| {label} | "
            f"{stage_stat(key, 'rolling_avg_ms', 'last'):.3f} ms | "
            f"{stage_stat(key, 'rolling_p95_ms', 'last'):.3f} ms | "
            f"{stage_stat(key, 'rolling_p99_ms', 'last'):.3f} ms | "
            f"{stage_stat(key, 'rolling_p99_ms', 'max'):.3f} ms |"
        )

    scenario_context = metadata.get("scenario_context", {})
    if not isinstance(scenario_context, dict):
        scenario_context = {}
    mouse_left_input = metadata.get("mouse_left_input", {})
    if not isinstance(mouse_left_input, dict):
        mouse_left_input = {}

    lines = [
        "# AIMe 基准测试报告",
        "",
        f"- 生成时间：`{datetime.now().strftime('%Y-%m-%d %H:%M:%S')}`",
        f"- 版本：`{metadata.get('version', '-')}`",
        f"- PID：`{metadata.get('pid', '-')}`",
        f"- 测试时长：`{duration:.1f}` 秒",
        f"- 独立预热：`{float(metadata.get('warmup_sec', 0.0)):.1f}` 秒",
        f"- 结束原因：`{metadata.get('end_reason', '-')}`",
        f"- 运行方式：`{'附加现有进程' if metadata.get('attached_existing') else '由基准工具启动'}`",
        f"- 测试场景：`{scenario}`",
        f"- 场景目录标识：`{metadata.get('scenario_slug', '-')}` / 分类：`{scenario_kind}`",
        f"- 人工记录实际距离：`{scenario_context.get('distance_m') if scenario_context.get('distance_m') is not None else '-'}` m（不参与算法）",
        f"- CONFIG_VALID：`{verdicts['CONFIG_VALID']}`",
        f"- DATA_SUFFICIENT：`{verdicts['DATA_SUFFICIENT']}`",
        f"- PERFORMANCE_PASS：`{verdicts['PERFORMANCE_PASS']}`",
        f"- TRACKING_QUALITY_PASS：`{verdicts['TRACKING_QUALITY_PASS']}`",
        f"- ACQUISITION_DIAGNOSTIC_ONLY：`{verdicts['ACQUISITION_DIAGNOSTIC_ONLY']}`（仅诊断候选获取链路，不代表肉眼可见到首次检测的真实延迟）",
        f"- 跟踪配置：游戏灵敏度 `{metadata.get('game_sensitivity', '-')}` / 跟踪强度 `{metadata.get('tracking_strength', '-')}`",
        f"- 跟踪参数快照：revision `{metadata.get('tracking_config_revision', '-')}` / profile `{metadata.get('tracking_profile_sha256', '-')}` / 单一 revision 验证=`{bool(metadata.get('tracking_parameter_lock_verified'))}`",
        f"- Trace 会话：`{metadata.get('tracking_trace_session_id', '-')}` / 算法修订号：`{metadata.get('algorithm_revision', '-')}`",
        f"- 混合配置：`{'yes' if mixed_config else 'no'}`；混合配置报告不生成调参结论",
        f"- 头身区域诊断：`{aim_region_diagnostics['status']}` / 字段完整=`{aim_region_diagnostics['record_schema_complete']}`",
        "",
        "## 核心指标",
        "",
        f"- 身体帧 / 头部回退帧（Tracking）：`{aim_region_diagnostics['tracking_body_frame_count']} / {aim_region_diagnostics['tracking_head_fallback_frame_count']}`",
        f"- 身体帧 / 头部回退帧（Acquisition）：`{aim_region_diagnostics['acquisition_body_frame_count']} / {aim_region_diagnostics['acquisition_head_fallback_frame_count']}`",
        f"- 区域切换 / 歧义配对观测 / 歧义帧：`{aim_region_diagnostics['aim_region_switch_count']} / {aim_region_diagnostics['ambiguous_pair_count']} / {aim_region_diagnostics['ambiguous_pair_frame_count']}`",
        f"- `infer_fps_avg / p1 / p50 / p95`：`{metrics['infer_fps_avg']:.1f} / {metrics['infer_fps_p1']:.1f} / {metrics['infer_fps_p50']:.1f} / {metrics['infer_fps_p95']:.1f}`",
        f"- `capture / infer actual / infer capacity`：`{metrics['capture_fps_avg']:.1f} / {metrics['infer_fps_avg']:.1f} / {metrics['infer_capacity_fps_avg']:.1f}`",
        f"- `infer/capture / mailbox overwrite`：`{metrics['infer_capture_ratio'] * 100.0:.2f}% / {metrics['mailbox_overwrite_rate'] * 100.0:.2f}%`",
        f"- `infer_total_ms p95/p99/rolling-p99-peak`：`{metrics['infer_total_ms_p95']:.2f} / {metrics['infer_total_ms_p99']:.2f} / {metrics['infer_total_ms_p99_peak']:.2f}`",
        f"- `infer_pipeline_ms p95/p99/rolling-p99-peak`：`{metrics['infer_pipeline_ms_p95']:.2f} / {metrics['infer_pipeline_ms_p99']:.2f} / {metrics['infer_pipeline_ms_p99_peak']:.2f}`",
        f"- `H2D / CUDA compute / D2H p95`：`{metrics['h2d_ms_p95']:.2f} / {metrics['cuda_compute_ms_p95']:.2f} / {metrics['d2h_ms_p95']:.2f}`",
        f"- `GPU requested / active / self-test`：`{last_value(rows, 'requested_gpu_mode')} / {last_value(rows, 'active_gpu_mode')} / {last_value(rows, 'gpu_mode_self_test_passed')}`",
        f"- `GPU fallback reason`：`{last_value(rows, 'gpu_mode_fallback_reason') or '-'}`",
        f"- `control_hz_p5 / p95`：`{metrics['control_hz_p5']:.1f} / {metrics['control_hz_p95']:.1f}`",
        f"- `target_age_ms_p95`：`{metrics['target_age_ms_p95']:.1f}`",
        f"- `GMC valid / elapsed p50 / p95`：`{metrics['gmc_valid_ratio'] * 100.0:.2f}% / {metrics['gmc_ms_p50']:.2f} / {metrics['gmc_ms_p95']:.2f} ms`",
        f"- 开枪期间混合速度 p50/p95 → 局部人物速度 p50/p95：`{metrics['firing_mixed_speed_px_s_p50']:.1f}/{metrics['firing_mixed_speed_px_s_p95']:.1f} → {metrics['firing_local_speed_px_s_p50']:.1f}/{metrics['firing_local_speed_px_s_p95']:.1f} px/s`（N={len(firing_rows)}）",
        f"- 有效 Active 观测误差中位数：`{metrics['target_error_px_median']:.2f} px`",
        f"- `near_target_jitter_rms_px`（兼容字段，非核心门禁）：`{metrics['near_target_jitter_rms_px']:.2f}`",
        f"- 同轨迹移动滞后 p50 / p95 / 绝对值p95：`{metrics['along_motion_lag_px_p50']:.2f} / {metrics['along_motion_lag_px_p95']:.2f} / {metrics['along_motion_lag_abs_px_p95']:.2f} px`",
        f"- walking验收参考（绝对滞后 p50 / p90 / p95）：`{percentile(lag_abs_values, 0.50):.2f} / {metrics['along_motion_lag_abs_px_p90']:.2f} / {metrics['along_motion_lag_abs_px_p95']:.2f} px`",
        f"- 首次有效位置命令延迟 p90：`{metrics['first_position_command_delay_ms_p90']:.2f} ms`（N={len(first_command_delays)}）",
        f"- 速度置信度达到0.25/0.50的时间 p50：`{metrics['velocity_confidence_025_ms_p50']:.2f} / {metrics['velocity_confidence_050_ms_p50']:.2f} ms`（N={len(confidence_025_times)}/{len(confidence_050_times)}）",
        f"- 变向到鼠标命令正确反向 p50 / p90：`{metrics['turn_command_response_ms_p50']:.2f} / {metrics['turn_command_response_ms_p90']:.2f} ms`（N={len(turn_response_times)}）",
        f"- 20px扰动恢复至2px内 p50 / p90：`{metrics['disturbance_recovery_ms_p50']:.2f} / {metrics['disturbance_recovery_ms_p90']:.2f} ms`（N={len(disturbance_recovery_times)}）",
        f"- 1.25～5px区域零命令比例：`{metrics['center_1_25_5_zero_command_ratio'] * 100.0:.2f}%`",
        f"- 中心保持时间 p50：`{metrics['center_hold_time_ms_p50']:.2f} ms`（原“五帧进入20px”，不等同稳定时间）",
        f"- `command rate / acceleration limit ratio`：`{metrics['command_rate_limited_ratio'] * 100.0:.2f}% / {metrics['command_accel_limited_ratio'] * 100.0:.2f}%`",
        f"- `radial-bin absolute lag medians`：`{json.dumps(radial_error_groups, ensure_ascii=False, sort_keys=True)}`",
        f"- `head-size error medians`：`{json.dumps(size_error_groups, ensure_ascii=False, sort_keys=True)}`",
        f"- 径向区域有效样本数：`{json.dumps(radial_group_counts, ensure_ascii=False, sort_keys=True)}`",
        f"- 近/中/远距离有效样本数：`{json.dumps(size_group_counts, ensure_ascii=False, sort_keys=True)}`",
        f"- `tracking_trace rows / valid / active observed / dropped / idle`：`{trace_count} / {len(tracked)} / {len(observed_active)} / {trace_dropped} / {idle_rows}`",
        f"- Trace序号：record_id连续=`{record_ids_contiguous}`，AimSnapshot序号严格递增=`{sequence_ids_monotonic}`",
        f"- `CT/T 分组跟踪诊断`：`{json.dumps(class_tracking_diagnostics, ensure_ascii=False, sort_keys=True)}`",
        "- CT/T 分组只比较模型框、置信度和控制误差，不包含真实人体头部标注，因此不能证明解剖学瞄准点偏差。",
        f"- `acquisition rows / no-track / new-track / control-published / dropped`：`{len(acquisition_rows)} / {acquisition_diagnostics['no_track_frame_count']} / {acquisition_diagnostics['new_track_acquired_count']} / {acquisition_diagnostics['control_published_count']} / {acquisition_dropped}`",
        f"- 新 Track 控制链路：计划允许/控制器启动/非零命令=`{acquisition_diagnostics['control_plan_eligible_count']} / {acquisition_diagnostics['controller_started_count']} / {acquisition_diagnostics['nonzero_command_emitted_count']}`；从未输出=`{acquisition_diagnostics['new_track_never_controlled_count']}`",
        f"- 检测接纳→控制允许 p50/p90：`{acquisition_diagnostics['accepted_to_control_plan_ms_p50']:.2f} / {acquisition_diagnostics['accepted_to_control_plan_ms_p90']:.2f} ms`",
        f"- 检测接纳→控制器启动 p50/p90：`{acquisition_diagnostics['accepted_to_controller_start_ms_p50']:.2f} / {acquisition_diagnostics['accepted_to_controller_start_ms_p90']:.2f} ms`",
        f"- 检测接纳→首次非零命令 p50/p90：`{acquisition_diagnostics['accepted_to_first_nonzero_command_ms_p50']:.2f} / {acquisition_diagnostics['accepted_to_first_nonzero_command_ms_p90']:.2f} ms`",
        f"- 新 Track 未输出明细（包含丢失/切换删失样本）：`{json.dumps(acquisition_diagnostics['new_track_control_outcomes'], ensure_ascii=False, sort_keys=True)}`",
        f"- 候选获取拒绝原因：`{json.dumps(acquisition_diagnostics['rejection_reason_counts'], ensure_ascii=False, sort_keys=True)}`",
        f"- 真实候选诊断：有候选=`{acquisition_diagnostics['real_candidate_frame_count']}`，无轨有候选=`{acquisition_diagnostics['no_track_real_candidate_count']}`，无轨无候选=`{acquisition_diagnostics['no_track_without_candidate_count']}`，拒绝原因=`{json.dumps(acquisition_diagnostics['candidate_rejection_reason_counts'], ensure_ascii=False, sort_keys=True)}`",
        f"- 目标类别原始最高分 p10/p50/p90；无轨帧 p50/p90：`{acquisition_diagnostics['raw_score_p10']:.4f} / {acquisition_diagnostics['raw_score_p50']:.4f} / {acquisition_diagnostics['raw_score_p90']:.4f}；{acquisition_diagnostics['no_track_raw_score_p50']:.4f} / {acquisition_diagnostics['no_track_raw_score_p90']:.4f}`",
        f"- 帧→推理完成 p50/p95；推理 p50/p95：`{acquisition_diagnostics['frame_to_infer_complete_ms_p50']:.2f} / {acquisition_diagnostics['frame_to_infer_complete_ms_p95']:.2f}；{acquisition_diagnostics['infer_ms_p50']:.2f} / {acquisition_diagnostics['infer_ms_p95']:.2f} ms`",
        f"- 跟踪阶段 p50/p95；帧→快照发布 p50/p95；帧→控制计划发布 p50/p95：`{acquisition_diagnostics['tracking_ms_p50']:.2f} / {acquisition_diagnostics['tracking_ms_p95']:.2f}；{acquisition_diagnostics['frame_to_snapshot_ms_p50']:.2f} / {acquisition_diagnostics['frame_to_snapshot_ms_p95']:.2f}；{acquisition_diagnostics['frame_to_control_publish_ms_p50']:.2f} / {acquisition_diagnostics['frame_to_control_publish_ms_p95']:.2f} ms`",
        f"- 候选获取 Trace 完整性：record_id连续=`{acquisition_record_ids_contiguous}`，sequence_id严格递增=`{acquisition_sequence_ids_monotonic}`，传输错误=`{acquisition_transport_error or '-'}`",
        f"- Raw Input rows / dropped / devices：`{metadata.get('raw_input_trace_count', 0)} / {metadata.get('raw_input_trace_dropped_count', 0)} / {metadata.get('raw_input_device_count', 0)}`",
        f"- Raw Input 完整性：record_id连续=`{metadata.get('raw_input_trace_record_ids_contiguous', True)}`，QPC/steady对齐有效=`{metadata.get('raw_input_qpc_alignment_valid', True)}`，传输错误=`{metadata.get('raw_input_trace_transport_error', '') or '-'}`",
        f"- 鼠标左键输入：按下/松开边沿=`{mouse_left_input.get('left_button_down_edge_count', 0)} / {mouse_left_input.get('left_button_up_edge_count', 0)}`，完整配对按住=`{mouse_left_input.get('left_button_paired_hold_count', 0)}`，累计/最长=`{float(mouse_left_input.get('left_button_paired_hold_duration_ms', 0.0) or 0.0):.3f} / {float(mouse_left_input.get('left_button_longest_hold_ms', 0.0) or 0.0):.3f} ms`，未配对按下/松开=`{mouse_left_input.get('left_button_unmatched_down_count', 0)} / {mouse_left_input.get('left_button_unmatched_up_count', 0)}`",
        f"- `frame_to_publish_ms p95/p99/rolling-p99-peak`：`{metrics['frame_to_publish_ms_p95']:.2f} / {metrics['frame_to_publish_ms_p99']:.2f} / {metrics['frame_to_publish_ms_p99_peak']:.2f}`",
        f"- Episode：数量 `{len(episodes)}` / 跟踪时长 `{tracking_minutes:.2f}` 分钟 / 重捕获 `{reacquisitions}`",
        f"- Episode 等权径向误差 P95 的 p50/p90：`{metrics['episode_equal_radial_p95_p50']:.2f} / {metrics['episode_equal_radial_p95_p90']:.2f} px`",
        f"- Episode 20→2 px 回稳 p50/p90：`{metrics['episode_recovery_20_to_2_ms_p50']:.2f} / {metrics['episode_recovery_20_to_2_ms_p90']:.2f} ms`；从未输出控制=`{metrics['episode_never_controlled_count']}`",
        f"- 最差 Episode：`{json.dumps(worst_episode or {}, ensure_ascii=False, sort_keys=True)}`",
        f"- Episode终止原因：`{json.dumps(end_reasons, ensure_ascii=False, sort_keys=True)}`",
        f"- Active/Unstable/Stale/Coasting：`{json.dumps(state_counts, ensure_ascii=False, sort_keys=True)}`",
        f"- 多目标选择状态：`{json.dumps(selection_state_counts, ensure_ascii=False, sort_keys=True)}`",
        f"- 显式选择原因：`{json.dumps(selection_reason_counts, ensure_ascii=False, sort_keys=True)}`",
        f"- 身份歧义帧 / 遮挡判定帧：`{identity_ambiguous_count} / {occlusion_detected_count}`",
        f"- 轴向符号翻转：`{metrics['axis_sign_flip_per_tracking_min']:.2f}/跟踪分钟`，`{metrics['axis_sign_flip_per_wall_min']:.2f}/墙钟分钟`",
        f"- Lost：`{metrics['lost_events_per_tracking_min']:.2f}/跟踪分钟`，`{metrics['lost_events_per_wall_min']:.2f}/墙钟分钟`",
        f"- `track_switch / stale / unstable / assist suppressed`（墙钟分钟）：`{metrics['track_switch_per_wall_min']:.2f} / {metrics['stale_drop_per_wall_min']:.2f} / {metrics['unstable_suppressed_per_wall_min']:.2f} / {metrics['assist_suppressed_per_wall_min']:.2f}`",
        f"- 中心误差向量累计旋转：`{metrics['center_error_rotation_turns_total']:.2f}` 圈",
        f"- 鼠标输出与后续原始误差变化相关性（0～50 ms）：`{json.dumps(correlations, ensure_ascii=False, sort_keys=True)}`",
        f"- `locked_sample_ratio`：`{metrics['locked_sample_ratio'] * 100.0:.1f}%`",
        f"- `memory_growth_mb`：`{metrics['memory_growth_mb']:.1f}`",
        f"- `滚动 P99 峰值瓶颈排序`：`{' > '.join(f'{name} {value:.2f}ms' for name, value in bottlenecks)}`",
        "",
        "## v1.18.3 性能链路遥测",
        "",
        f"- 状态采样：`{int(performance_measurement.get('control_reachable_count', 0) or 0)}/{int(performance_measurement.get('row_count', 0) or 0)}` 可达（`{metrics['control_reachable_ratio'] * 100.0:.2f}%`）",
        f"- 运行期模式集合：requested=`{json.dumps(performance_runtime.get('requested_gpu_modes', []), ensure_ascii=False)}` / active=`{json.dumps(performance_runtime.get('active_gpu_modes', []), ensure_ascii=False)}`",
        f"- GPU 自检 / IoBinding / CUDA Graph 全程有效：`{performance_runtime.get('gpu_self_test', {}).get('all_true', False)} / {performance_runtime.get('io_binding', {}).get('all_true', False)} / {performance_runtime.get('cuda_graph', {}).get('all_true', False)}`",
        f"- GPU/Graph 回退原因：`{json.dumps(performance_runtime.get('gpu_fallback_reasons', []), ensure_ascii=False)} / {json.dumps(performance_runtime.get('cuda_graph_fallback_reasons', []), ensure_ascii=False)}`",
        f"- 运行错误集合：`{json.dumps(performance_runtime.get('last_errors', []), ensure_ascii=False)}`",
        f"- 捕获发布 / 邮箱覆盖 / DXGI 累积丢帧 / 时间戳错误增量：`{int(performance_counters.get('capture_published_delta', 0) or 0)} / {int(performance_counters.get('mailbox_overwrite_delta', 0) or 0)} / {int(metrics['dxgi_drop_delta'])} / {int(metrics['dxgi_timestamp_error_delta'])}`",
        f"- C++ 运行窗口样本：infer=`{int(performance_windows.get('infer_total_sample_count', {}).get('last', 0) or 0)}` / pipeline=`{int(performance_windows.get('pipeline_sample_count', {}).get('last', 0) or 0)}` / 上限=`{int(performance_windows.get('performance_sample_limit', 0) or 0)}`",
        f"- 正式测量新增有效样本：infer=`{int(metrics['infer_sample_delta'])}` / pipeline=`{int(metrics['pipeline_sample_delta'])}`；两者均至少 30 才允许性能 PASS/FAIL。",
        "",
        *telemetry_stage_lines,
        "",
        "## 判定项",
        "",
    ]
    lines.extend(f"- `{'PASS' if ok else 'FAIL'}` {name}：{value}" for name, ok, value in checks)
    if not tracking_data_sufficient:
        lines.extend([
            "",
            "## 数据有效性",
            "",
            "有效锁定样本不足，因此报告标记为 `INCONCLUSIVE`，不会把缺少目标场景误判成性能失败。",
        ])
    lines.extend([
        "",
        "## 说明",
        "",
        "- Benchmark 只保存数据与报告，不保存截图或视频；外部录屏可用实时预览中的 SID/SEQ/CAP/PTS 标识反查三类 Trace。",
        "- 重点观察 P95/P99 类长尾延迟，而不是只看平均 FPS。",
        "- 阶段 P95/P99 来自 C++ 最近 2048 个有效样本的滚动窗口；Benchmark 每次状态采样都会保存该窗口，报告中的峰值用于避免只看结束时刻而漏掉中途慢帧。",
        "- `target_age_ms` 使用 DXGI 桌面呈现时间；高值通常意味着捕获、推理或线程调度产生了滞后。",
        "- `axis_sign_flip` 仅表示轴向误差符号翻转诊断，不直接等同于控制超调。",
        "- tracking_trace按跟踪Episode产生；连续Searching/Idle不进入跟踪质量统计。",
        "- acquisition_trace按推理帧记录阈值前后、NMS、目标接纳和控制计划发布结果，包含没有建立Track的帧。",
        "- acquisition_trace没有‘人物从哪一帧开始肉眼可见’的人工真值，因此只能定位候选获取链路，不能测量真正的可见到首次检测延迟。",
        "- control_publish_time表示控制线程接纳并发布控制计划的时间，不等同于首个物理鼠标计数产生时间。",
        "- raw_input_trace只记录 Windows Raw Input 可见的相对移动、按钮边沿、设备和时间；它可能同时包含物理与软件注入输入，不能称为‘纯人工输入’。",
        "- 鼠标左键输入统计只表示Raw Input可见的按下/松开边沿及配对时长，不得称为子弹数、射击次数、命中或纯人工输入。",
    ])
    if analysis_result is not None:
        analysis_result["metrics"] = dict(metrics)
    return "\n".join(lines) + "\n"


@dataclass(frozen=True)
class BenchmarkAnalysis:
    metrics: dict[str, float | int]
    verdicts: dict[str, str]
    data_sufficiency: dict[str, Any]
    diagnostics: dict[str, Any]
    markdown: str


def analyze_summary(
    rows: list[dict[str, Any]],
    trace_rows: list[dict[str, Any]],
    metadata: dict[str, Any],
    performance_telemetry: dict[str, Any] | None = None,
    acquisition_rows: list[dict[str, Any]] | None = None,
    tracking_episodes: list[dict[str, Any]] | None = None,
) -> BenchmarkAnalysis:
    """Capture the original calculation and its rendered text in one analysis pass."""
    captured: dict[str, Any] = {}
    markdown = build_summary(rows, trace_rows, metadata, performance_telemetry,
                             acquisition_rows, tracking_episodes, analysis_result=captured)
    metrics = captured["metrics"]
    if any(type(value) not in (int, float) or not math.isfinite(value) for value in metrics.values()):
        raise ValueError("BENCH_ANALYSIS_NONFINITE")
    diagnostics = {key: value for key, value in metadata.items() if key.endswith("_diagnostics")}
    return BenchmarkAnalysis(copy.deepcopy(metrics), copy.deepcopy(metadata["verdicts"]),
                             copy.deepcopy(metadata["data_sufficiency"]),
                             copy.deepcopy(diagnostics), markdown)


def mirror_latest(run_dir: Path, latest_dir: Path) -> None:
    latest_dir.mkdir(parents=True, exist_ok=True)
    names = (
        "metrics.csv", "tracking_trace.csv", "tracking_episodes.csv",
        "selection_candidates.csv", "acquisition_trace.csv",
        "raw_input_trace.csv", PROFILE_MEMBER_NAME,
        "parameter_snapshot.json", PACKAGE_MANIFEST_NAME,
        "analysis_package.zip",
        "summary.md", "run.json", "performance_telemetry.json",
        "aimer.log",
    )
    if _RESULT_WRITER is not None and run_dir == _RESULT_WRITER.directory:
        names = (*[member['path'] for member in _RESULT_WRITER.snapshot.definition('package')['members']],
                 'package.json', 'analysis_package.zip')
    for name in names:
        source = run_dir / name
        if source.exists():
            try:
                shutil.copy2(source, latest_dir / name)
            except OSError:
                pass


def drain_trace_until_empty(
    client: ControlClient,
    expected_session_id: int,
    timeout: float = 1.0,
) -> tuple[list[dict[str, Any]], dict[str, Any]]:
    records: list[dict[str, Any]] = []
    last_response: dict[str, Any] = {}
    for _ in range(256):
        response = client.request("drain_tracking_trace", timeout=timeout)
        if not response or not response.get("ok"):
            raise RuntimeError("drain_tracking_trace failed")
        response_session_id = int(as_float(response.get("session_id")) or 0)
        if response_session_id != expected_session_id:
            raise RuntimeError(
                f"tracking trace session changed: expected {expected_session_id}, "
                f"received {response_session_id}")
        batch = response.get("records", [])
        if not isinstance(batch, list):
            raise RuntimeError("drain_tracking_trace returned invalid records")
        if _RESULT_WRITER is not None and any(not isinstance(record, dict) for record in batch):
            raise RuntimeError('BENCH_TRACKING_SAMPLE_OBJECT')
        records.extend(record for record in batch if isinstance(record, dict))
        last_response = response
        if int(as_float(response.get("remaining_count")) or 0) <= 0:
            return records, last_response
    raise RuntimeError("tracking trace queue did not drain after 256 batches")


def drain_acquisition_until_empty(
    client: ControlClient,
    expected_session_id: int,
    timeout: float = 1.0,
) -> tuple[list[dict[str, Any]], dict[str, Any]]:
    records: list[dict[str, Any]] = []
    last_response: dict[str, Any] = {}
    for _ in range(256):
        response = client.request("drain_acquisition_trace", timeout=timeout)
        if not response or not response.get("ok"):
            raise RuntimeError("drain_acquisition_trace failed")
        response_session_id = int(as_float(response.get("session_id")) or 0)
        if response_session_id != expected_session_id:
            raise RuntimeError(
                f"acquisition trace session changed: expected {expected_session_id}, "
                f"received {response_session_id}")
        batch = response.get("records", [])
        if not isinstance(batch, list):
            raise RuntimeError("drain_acquisition_trace returned invalid records")
        if _RESULT_WRITER is not None and any(not isinstance(record, dict) for record in batch):
            raise RuntimeError('BENCH_ACQUISITION_SAMPLE_OBJECT')
        records.extend(record for record in batch if isinstance(record, dict))
        last_response = response
        if int(as_float(response.get("remaining_count")) or 0) <= 0:
            return records, last_response
    raise RuntimeError("acquisition trace queue did not drain after 256 batches")


def drain_raw_input_until_empty(
    client: ControlClient,
    expected_session_id: int,
    timeout: float = 1.0,
) -> tuple[list[dict[str, Any]], dict[str, Any]]:
    records: list[dict[str, Any]] = []
    last_response: dict[str, Any] = {}
    for _ in range(256):
        response = client.request("drain_raw_input_trace", timeout=timeout)
        if not response or not response.get("ok"):
            raise RuntimeError("drain_raw_input_trace failed")
        response_session_id = int(as_float(response.get("session_id")) or 0)
        if response_session_id != expected_session_id:
            raise RuntimeError(
                f"raw input trace session changed: expected {expected_session_id}, "
                f"received {response_session_id}")
        batch = response.get("records", [])
        if not isinstance(batch, list):
            raise RuntimeError("drain_raw_input_trace returned invalid records")
        if _RESULT_WRITER is not None and any(not isinstance(record, dict) for record in batch):
            raise RuntimeError('BENCH_RAW_INPUT_SAMPLE_OBJECT')
        records.extend(
            align_raw_input_record(record)
            for record in batch if isinstance(record, dict)
        )
        last_response = response
        if int(as_float(response.get("remaining_count")) or 0) <= 0:
            return records, last_response
    raise RuntimeError("raw input trace queue did not drain after 256 batches")


def append_trace_records(
    raw_records: list[dict[str, Any]],
    trace_rows: list[dict[str, Any]],
    writer: csv.DictWriter,
    selection_writer: csv.DictWriter,
) -> None:
    from BenchmarkResult import OPTIONAL_TRACE_FIELDS, optional_trace_conditions
    for raw_record in raw_records:
        optional_trace_conditions(raw_record)
        record = enrich_trace_record(raw_record)
        trace_rows.append(record)
        persisted = dict(record)
        persisted.pop('selection_candidates', None)  # This transport object has its own CSV stream.
        for field in OPTIONAL_TRACE_FIELDS:
            if field not in writer.fieldnames:
                persisted.pop(field, None)
        writer.writerow(persisted)
        candidates = raw_record.get("selection_candidates", [])
        if not isinstance(candidates, list):
            if _RESULT_WRITER is not None:
                raise RuntimeError('BENCH_SELECTION_CANDIDATES')
            continue
        if _RESULT_WRITER is not None:
            for candidate in candidates:
                _RESULT_WRITER.snapshot.validate_record('selection_candidates', candidate)
        topology_event = (
            len(candidates) > 1
            or str(raw_record.get("selection_reason", "none")) != "none"
            or str(raw_record.get("selection_state", "locked_clear"))
                not in {"locked_clear", "searching"}
        )
        if not topology_event:
            continue
        common = {
            field: raw_record.get(field, "")
            for field in SELECTION_CANDIDATE_FIELDS
            if field not in {
                "tracklet_id", "selected", "visible", "box_x", "box_y",
                "box_width", "box_height", "confidence", "observations",
                "match_cost", "association_visible", "selection_visible",
                "measurement_quality", "association_stage",
                "second_best_margin", "low_match_reject_reason",
                "candidate_valid", "class_id", "detection_role",
                "person_tracklet_id", "paired", "pair_cost",
                "pair_ambiguous", "active_region_candidate",
                "aim_point_x", "aim_point_y",
                "center_distance_px", "applied_gate_px", "rejection_reason",
                "last_high_age_ms", "track_age_ms", "track_confirmed", "missed_frames",
                "ocm_horizon_ms", "ocm_actual_dt_ms", "ocm_velocity_x",
                "ocm_velocity_y", "ocm_prediction_dt_ms",
                "ocm_velocity_trusted", "distance_to_selected_px",
                "distance_to_successor_anchor_px", "iou_with_selected",
            }
        }
        for candidate in candidates:
            if not isinstance(candidate, dict):
                continue
            selection_writer.writerow({**common, **candidate})


def write_tracking_episodes(path: Path, episodes: list[dict[str, Any]]) -> None:
    temporary = path.with_suffix(path.suffix + ".tmp")
    with temporary.open("w", encoding="utf-8-sig", newline="") as handle:
        writer = csv.DictWriter(handle, fieldnames=EPISODE_FIELDS, extrasaction=csv_extras_action())
        writer.writeheader()
        writer.writerows(episodes)
    os.replace(temporary, path)


def failure_summary(metadata: dict[str, Any], error: str) -> str:
    from BenchmarkResult import runtime_conditions_markdown
    return "\n".join([
        "# AIMe Benchmark 失败报告",
        "",
        f"- STATUS: `{metadata.get('status', 'failed')}`",
        f"- version: `{metadata.get('version', '-')}`",
        f"- scenario: `{metadata.get('scenario', '-')}`",
        f"- scenario_slug: `{metadata.get('scenario_slug', '-')}`",
        f"- tracking_revision: `{metadata.get('tracking_config_revision', '-')}`",
        f"- tracking_profile_sha256: `{metadata.get('tracking_profile_sha256', '-')}`",
        f"- end_reason: `{metadata.get('end_reason', '-')}`",
        f"- error: `{error}`",
        "- 已保留现有 CSV；本报告不输出质量 PASS。",
        "",
    ]) + runtime_conditions_markdown(metadata)


def abort_before_measurement(
    run_dir: Path,
    metadata: dict[str, Any],
    reason: str,
    detail: str,
    code: int = 2,
    session_runtime: BenchmarkSessionRuntime | None = None,
) -> int:
    initialize_required_artifacts(run_dir, metadata)
    snapshot_path = run_dir / "parameter_snapshot.json"
    if not snapshot_path.exists():
        write_json_atomic(snapshot_path, {
            "schema": "aimer.v1.23.parameter-snapshot.v1",
            "version": metadata.get("version", FIXED_VERSION_ID),
            "status": "unavailable",
            "error": "parameter snapshot was unavailable before startup",
            "parameter_entries": [],
        })
    metadata.update({
        "status": "interrupted" if code == 130 else "failed",
        "ended_at": datetime.now().isoformat(timespec="seconds"),
        "end_reason": reason,
        "report_error": detail,
        "analysis_package": {
            "path": str(run_dir / "analysis_package.zip"),
            "manifest": PACKAGE_MANIFEST_NAME,
        },
    })
    metadata.setdefault(
        "aim_region_diagnostics",
        build_aim_region_diagnostics(
            [], [], str(metadata.get("algorithm_revision", "") or "")),
    )
    write_text_atomic(
        run_dir / "summary.md", failure_summary(metadata, detail))
    write_json_atomic(run_dir / "run.json", metadata)
    if session_runtime is not None:
        try:
            session_runtime.finish(
                "interrupted" if code == 130 else "failed",
                result=benchmark_session_terminal_result(
                    metadata, run_dir, metadata["status"], reason),
                error=detail,
            )
        except (BenchmarkSessionError, OSError) as exc:
            publish_detail = f"{type(exc).__name__}: {exc}"
            metadata.update({
                "status": "failed",
                "end_reason": "benchmark_session_publish_error",
                "benchmark_session_error": publish_detail,
                "report_error": publish_detail,
            })
            write_text_atomic(
                run_dir / "summary.md",
                failure_summary(metadata, publish_detail),
            )
            write_json_atomic(run_dir / "run.json", metadata)
            print(
                f"Benchmark session final publish failed: {publish_detail}",
                file=sys.stderr,
            )
            code = 2
    try:
        create_analysis_package(run_dir, metadata)
    except (OSError, ValueError, TrackingProfileError, zipfile.BadZipFile) as exc:
        package_detail = f"{type(exc).__name__}: {exc}"
        metadata.update({
            "status": "failed",
            "end_reason": "analysis_package_failed",
            "report_error": package_detail,
        })
        write_text_atomic(
            run_dir / "summary.md", failure_summary(metadata, package_detail)
        )
        write_json_atomic(run_dir / "run.json", metadata)
        print(f"Analysis package failed: {package_detail}", file=sys.stderr)
        return 2
    return code


def finalize_run(
    run_dir: Path,
    rows: list[dict[str, Any]],
    trace_rows: list[dict[str, Any]],
    acquisition_rows: list[dict[str, Any]],
    metadata: dict[str, Any],
    desired_status: str,
) -> bool:
    from BenchmarkResult import optional_trace_conditions, runtime_conditions_markdown
    # shortcut: optional Trace flags persist as final metadata; version samples for per-record storage.
    conditions = next((condition for row in reversed(trace_rows)
                       if (condition := optional_trace_conditions(row)) is not None), None)
    if conditions is not None:
        metadata["tracking_output_conditions_last"] = conditions
    metadata["status"] = "finalizing"
    write_json_atomic(run_dir / "run.json", metadata)
    try:
        episodes = build_tracking_episodes(
            trace_rows,
            int(as_float(metadata.get("preexisting_track_id")) or 0),
            str(metadata.get("preexisting_target", "") or ""),
        )
        write_tracking_episodes(run_dir / "tracking_episodes.csv", episodes)
        performance_telemetry = build_performance_telemetry(rows, metadata)
        write_json_atomic(
            run_dir / "performance_telemetry.json", performance_telemetry)
        analysis = analyze_summary(
            rows, trace_rows, metadata, performance_telemetry,
            acquisition_rows, episodes)
        summary = analysis.markdown + runtime_conditions_markdown(metadata)
        if _RESULT_WRITER is not None and run_dir == _RESULT_WRITER.directory:
            _RESULT_WRITER.analysis = analysis
        write_text_atomic(run_dir / "summary.md", summary)
        metadata["status"] = desired_status
        write_json_atomic(run_dir / "run.json", metadata)
        return True
    except Exception as exc:  # report finalization must leave a readable state
        metadata["status"] = "failed"
        metadata["report_error"] = f"{type(exc).__name__}: {exc}"
        metadata["end_reason"] = metadata.get(
            "end_reason", "report_generation_failed")
        write_text_atomic(
            run_dir / "summary.md",
            failure_summary(metadata, metadata["report_error"]),
        )
        write_json_atomic(run_dir / "run.json", metadata)
        return False


def load_csv_records(path: Path) -> list[dict[str, Any]]:
    if not path.is_file():
        return []
    with path.open("r", encoding="utf-8-sig", newline="") as handle:
        return [dict(row) for row in csv.DictReader(handle)]


def regenerate_offline_report(
    source_dir: Path, run_dir: Path, scenario: str,
) -> bool:
    load_started = time.perf_counter()
    if not source_dir.is_dir():
        raise ValueError(f"offline run directory does not exist: {source_dir}")
    metadata: dict[str, Any] = {}
    source_metadata = source_dir / "run.json"
    if source_metadata.is_file():
        metadata = json.loads(source_metadata.read_text(encoding="utf-8-sig"))
        from BenchmarkResult import validate_runtime_metadata
        validate_runtime_metadata(metadata)
        if metadata.get("schema") == "aime.benchmark.result" and metadata.get("schema_version") == "1.0.0":
            metadata = copy.deepcopy(metadata["legacy_payload"])
            validate_runtime_metadata(metadata)
    rows = load_csv_records(source_dir / "metrics.csv")
    trace_rows = [
        enrich_trace_record(row)
        for row in load_csv_records(source_dir / "tracking_trace.csv")
    ]
    acquisition_rows = load_csv_records(source_dir / "acquisition_trace.csv")
    selection_rows = load_csv_records(
        source_dir / "selection_candidates.csv")
    raw_input_rows = load_csv_records(source_dir / "raw_input_trace.csv")
    load_elapsed = time.perf_counter() - load_started
    run_dir.mkdir(parents=True, exist_ok=False)
    elapsed_values = numeric(rows, "elapsed_sec")
    metadata.update({
        "version": "v1.18.3-offline-report",
        "scenario": scenario,
        "scenario_slug": build_scenario_slug(scenario),
        "scenario_kind": classify_scenario(scenario),
        "source_run_dir": str(source_dir),
        "started_at": metadata.get("started_at", "historical"),
        "ended_at": datetime.now().isoformat(timespec="seconds"),
        "elapsed_sec": max(elapsed_values, default=0.0),
        "end_reason": "offline_regeneration",
        "interrupted": False,
        "tracking_trace_count": len(trace_rows),
        "acquisition_trace_count": len(acquisition_rows),
        "tracking_trace_transport_error": "",
        "acquisition_trace_transport_error": "",
        "tracking_trace_dropped_count": int(
            metadata.get("tracking_trace_dropped_count", 0) or 0),
        "acquisition_trace_dropped_count": int(
            metadata.get("acquisition_trace_dropped_count", 0) or 0),
        "tracking_trace_record_ids_contiguous": True,
        "tracking_trace_sequence_ids_monotonic": True,
        "acquisition_trace_record_ids_contiguous": True,
        "acquisition_trace_sequence_ids_monotonic": True,
        "mouse_left_input": summarize_left_button_input(raw_input_rows),
    })
    write_csv_records(run_dir / "metrics.csv", CSV_FIELDS, rows)
    write_csv_records(
        run_dir / "tracking_trace.csv", TRACE_FIELDS, trace_rows)
    write_csv_records(
        run_dir / "selection_candidates.csv",
        SELECTION_CANDIDATE_FIELDS,
        selection_rows,
    )
    write_csv_records(
        run_dir / "acquisition_trace.csv",
        ACQUISITION_FIELDS,
        acquisition_rows,
    )
    write_csv_records(
        run_dir / "raw_input_trace.csv", RAW_INPUT_FIELDS, raw_input_rows)
    for name in (PROFILE_MEMBER_NAME, "parameter_snapshot.json"):
        source = source_dir / name
        if source.is_file():
            shutil.copy2(source, run_dir / name)
    write_json_atomic(run_dir / "run.json", metadata)
    write_text_atomic(run_dir / "summary.md", initial_summary(metadata))

    finalize_started = time.perf_counter()
    success = finalize_run(
        run_dir, rows, trace_rows, acquisition_rows, metadata, "complete")
    metadata["analysis_package"] = {
        "path": str(run_dir / "analysis_package.zip"),
        "manifest": PACKAGE_MANIFEST_NAME,
    }
    write_json_atomic(run_dir / "run.json", metadata)
    try:
        create_analysis_package(run_dir, metadata)
    except (OSError, ValueError, TrackingProfileError, zipfile.BadZipFile) as exc:
        metadata.update({
            "status": "failed",
            "end_reason": "analysis_package_failed",
            "report_error": f"{type(exc).__name__}: {exc}",
        })
        write_json_atomic(run_dir / "run.json", metadata)
        write_text_atomic(
            run_dir / "summary.md",
            failure_summary(metadata, metadata["report_error"]),
        )
        success = False
    finalize_elapsed = time.perf_counter() - finalize_started
    print(
        f"Offline load: {load_elapsed:.3f}s; "
        f"summary finalization: {finalize_elapsed:.3f}s")
    return success


def graceful_stop(client: ControlClient, managed: ManagedProcess | None) -> None:
    client.request("shutdown", timeout=0.5)
    if managed is None:
        return
    try:
        managed.process.wait(timeout=3.0)
    except subprocess.TimeoutExpired:
        if os.name == "nt":
            run_hidden_subprocess(
                ["taskkill", "/PID", str(managed.process.pid), "/T", "/F"],
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
                timeout=3.0,
                check=False,
            )
        else:
            managed.process.kill()
    finally:
        managed.close_log()


def apply_live_settings(client: ControlClient, args: argparse.Namespace) -> None:
    settings: list[tuple[str, Any]] = [
        ("set_game_sensitivity", args.game_sensitivity),
        ("set_tracking_strength", args.tracking_strength),
    ]
    if args.target != "current":
        settings.insert(0, ("set_target", args.resolved_target))
    for command, value in settings:
        response = client.request(command, value, timeout=0.7)
        if not response or not response.get("ok"):
            raise RuntimeError(f"failed to apply {command}: {response}")


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="Run AIMe telemetry benchmark and generate CSV/Markdown reports.")
    parser.add_argument("--duration-sec", type=int, default=DEFAULT_DURATION_SEC)
    parser.add_argument("--warmup-sec", type=float, default=DEFAULT_WARMUP_SEC)
    parser.add_argument("--poll-sec", type=float, default=DEFAULT_POLL_SEC)
    parser.add_argument(
        "--target",
        choices=("current", "ct", "ct_head", "t", "t_head"),
        default="current",
        help="Use the live/saved target by default; an explicit class forces it.",
    )
    parser.add_argument(
        "--scenario",
        default="实战观察",
        help=(
            "Free-form scenario text. It is recorded verbatim after trimming; "
            "a separate hash-suffixed slug is used for the output directory."
        ),
    )
    parser.add_argument("--map-name", default="")
    parser.add_argument(
        "--distance", choices=("unspecified", "near", "medium", "far", "mixed"),
        default="unspecified")
    parser.add_argument(
        "--distance-m", type=float, default=None,
        help=(
            "Optional manually measured scene distance in metres; recorded "
            "as context only and never used by the tracking algorithm."
        ),
    )
    parser.add_argument(
        "--faction", choices=("unspecified", "ct", "t", "mixed"),
        default="unspecified")
    parser.add_argument("--weapon", default="")
    parser.add_argument(
        "--fire-state", choices=("unspecified", "no_fire", "single", "burst", "spray", "mixed"),
        default="unspecified")
    parser.add_argument("--game-fps-cap", type=float, default=100.0)
    parser.add_argument("--resolution", default="2048x1536")
    parser.add_argument("--fsr-profile", default="disabled")
    parser.add_argument("--msaa", default="4x")
    parser.add_argument("--game-sensitivity", type=float, default=1.0)
    parser.add_argument("--tracking-strength", type=float, default=1.0)
    launch = getattr(AIMePaths, 'WORKER_LAUNCH', None)
    parser.add_argument("--control-port", type=int,
                        default=launch['launch']['core_identity']['control_port'] if launch else DEFAULT_CONTROL_PORT)
    parser.add_argument("--report-root", type=Path, default=None)
    parser.add_argument(
        "--offline-run-dir", type=Path, default=None,
        help="Regenerate a report from an existing run without launching AIMe.",
    )
    parser.add_argument("--attach-only", action="store_true", help="Do not launch AIMe when the control port is unavailable.")
    parser.add_argument("--stop-on-cs2-exit", action=argparse.BooleanOptionalAction, default=True)
    parser.add_argument("--leave-running", action="store_true", help="Keep a process launched by this benchmark running after completion.")
    parser.add_argument(
        "--benchmark-session-owner",
        choices=("external", "control_panel"),
        default="external",
        help=argparse.SUPPRESS,
    )
    parser.add_argument(
        "--benchmark-session-id",
        default="",
        help=argparse.SUPPRESS,
    )
    args = parser.parse_args()
    if launch is not None:
        if any(isinstance(value, float) and not math.isfinite(value) for value in vars(args).values()):
            parser.error('WORKER_NONFINITE_ARGUMENT')
        if (args.control_port != launch['launch']['core_identity']['control_port']
                or args.offline_run_dir is not None
                or args.report_root is not None and args.report_root != launch['output_dir']
                or args.benchmark_session_id and args.benchmark_session_id != launch['launch']['session_id']):
            parser.error('WORKER_ROUTING_OVERRIDE')
        args.attach_only = True
        args.leave_running = True
        args.report_root = launch['output_dir']
        args.benchmark_session_owner = launch['launch']['owner']
        args.benchmark_session_id = launch['launch']['session_id']

    if args.duration_sec <= 0:
        parser.error("--duration-sec must be positive")
    if args.warmup_sec < 0.0:
        parser.error("--warmup-sec must be non-negative")
    if args.poll_sec < 0.2:
        parser.error("--poll-sec must be at least 0.2")
    if args.game_sensitivity <= 0:
        parser.error("--game-sensitivity must be positive")
    if args.game_fps_cap <= 0:
        parser.error("--game-fps-cap must be positive")
    if args.distance_m is not None and not 0.1 <= args.distance_m <= 500.0:
        parser.error("--distance-m must be between 0.1 and 500.0 metres")
    if not 0.5 <= args.tracking_strength <= 1.5:
        parser.error("--tracking-strength must be between 0.50 and 1.50")
    if not 1 <= args.control_port <= 65535:
        parser.error("--control-port must be between 1 and 65535")
    try:
        args.scenario = normalize_scenario_text(args.scenario)
        args.scenario_kind = classify_scenario(args.scenario)
        args.scenario_slug = build_scenario_slug(args.scenario)
    except ValueError as exc:
        parser.error(str(exc))
    return args


def csv_extras_action() -> str:
    return 'raise' if _RESULT_WRITER is not None else 'ignore'


ACQUISITION_TRANSPORT_FIELDS = frozenset({'active_region_candidate', 'detection_role', 'pair_ambiguous',
                                         'pair_cost', 'paired', 'person_tracklet_id'})


def verify_collection_capabilities(snapshot, response):
    from BenchmarkResult import OPTIONAL_TRACE_FIELDS
    if not response or response.get('ok') is not True or response.get('schema') != 'aime.v2.benchmark-collection.v1':
        raise RuntimeError('BENCH_CORE_CAPABILITIES')
    native = response.get('fields')
    expected_streams = {'status', 'tracking_trace', 'selection_candidates', 'acquisition_trace', 'raw_input_trace'}
    if not isinstance(native, dict) or set(native) != expected_streams:
        raise RuntimeError('BENCH_CORE_CAPABILITIES')
    if any(not isinstance(fields, list) or not all(isinstance(field, str) for field in fields)
           or len(fields) != len(set(fields)) for fields in native.values()):
        raise RuntimeError('BENCH_CORE_CAPABILITIES')
    required_status = set(STATUS_FIELDS) - {'tracking_config_revision', 'tracking_profile_sha256'}
    if not required_status <= set(native['status']):
        raise RuntimeError('BENCH_CORE_STATUS_FIELDS')
    derived = {'tracking_trace': set(enrich_trace_record({})), 'raw_input_trace': set(align_raw_input_record({})),
               'acquisition_trace': set()}
    transport = {'tracking_trace': {'selection_candidates'}, 'raw_input_trace': set(),
                 'acquisition_trace': ACQUISITION_TRANSPORT_FIELDS}
    for stream in derived:
        expected = set(snapshot.fields(stream)) - derived[stream]
        optional = set(OPTIONAL_TRACE_FIELDS) - expected if stream == 'tracking_trace' else set()
        if set(native[stream]) - optional != expected | transport[stream]:
            raise RuntimeError('BENCH_CORE_STREAM_FIELDS: ' + stream)
    candidate_fields = set(native['selection_candidates'])
    required_candidates = set(snapshot.fields('selection_candidates')) - set(native['tracking_trace'])
    if not required_candidates <= candidate_fields <= set(snapshot.fields('selection_candidates')):
        raise RuntimeError('BENCH_CORE_STREAM_FIELDS: selection_candidates')


def acquisition_csv_record(record):
    if _RESULT_WRITER is None:
        return record
    persisted = {key: value for key, value in record.items() if key not in ACQUISITION_TRANSPORT_FIELDS}
    _RESULT_WRITER.snapshot.validate_record('acquisition_trace', persisted)
    return persisted


def start_result_writer(run_dir: Path, args: argparse.Namespace):
    from BenchmarkResult import ResultWriter, SessionContractSnapshot
    launch = AIMePaths.WORKER_LAUNCH
    context = launch['context']
    client = ControlClient(args.control_port)
    status = client.request('get_status', timeout=2.0)
    if not status or not status.get('ok'):
        raise RuntimeError('BENCH_CORE_STATUS')
    missing = sorted(set(STATUS_FIELDS) - {'tracking_config_revision', 'tracking_profile_sha256'} - set(status))
    if missing:
        raise RuntimeError('BENCH_CORE_FIELDS: ' + ','.join(missing))
    parameters = client.request('get_tracking_parameters', timeout=2.0)
    manifest = load_tracking_manifest(AIMePaths.CONTRACT_DIR / 'TRACKING_PARAMETERS.json')
    profile = validated_runtime_profile(parameters or {}, manifest)
    profile_bytes = profile.encoded()
    identity = launch['launch']['core_identity']
    source = {key: context[key] for key in ('application_id', 'app_version', 'mode', 'artifact_origin',
                                           'workspace_id', 'release_id', 'build_id', 'instance_id')}
    components = dict(context['build_snapshot']['components'])
    components['core'] = identity['component_ids']['core']
    source.update(components=components, producer_id=launch['launch']['producer_id'],
                  session_id=launch['launch']['session_id'], algorithm_revision=status['algorithm_revision'],
                  model_sha256=identity['model_sha256'].lower(), model_contract_sha256=identity['model_contract_sha256'].lower(),
                  parameter_manifest_sha256=manifest.sha256.lower(), profile_document_sha256=hashlib.sha256(profile_bytes).hexdigest(),
                  profile_canonical_sha256=profile.profile_sha256.lower(), tracking_config_revision=parameters['revision'])
    values = {key: str(value) if isinstance(value, Path) else value for key, value in vars(args).items()}
    values['resolved_target'] = resolve_requested_target(resolve_paths(), args, status)
    values['thresholds'] = dict(PASS_LIMITS)
    values['profile_parameters'] = profile.document()['parameters']
    snapshot = SessionContractSnapshot(values)
    capabilities = client.request('get_benchmark_capabilities', timeout=2.0)
    capability_error = ''
    try:
        verify_collection_capabilities(snapshot, capabilities)
    except RuntimeError as exc:
        capability_error = str(exc)
    # The first-party stream layout is selected from the definitions frozen for this session.
    for stream_id, name in [('metrics', 'CSV_FIELDS'), ('tracking_trace', 'TRACE_FIELDS'),
                            ('tracking_episodes', 'EPISODE_FIELDS'), ('selection_candidates', 'SELECTION_CANDIDATE_FIELDS'),
                            ('acquisition_trace', 'ACQUISITION_FIELDS'), ('raw_input_trace', 'RAW_INPUT_FIELDS')]:
        globals()[name] = snapshot.fields(stream_id)
    streams = snapshot.definition('samples')['streams']
    collection = {'samples_schema_version': snapshot.versions['samples']['schema_version'],
                  'stream_ids': [stream['stream_id'] for stream in streams],
                  'fields': {stream['stream_id']: stream['fields'] for stream in streams}}
    writer = ResultWriter(run_dir, snapshot, source, collection, profile_bytes, context=context,
                          secrets=(launch['auth_token'],), core_capabilities=capabilities)
    writer.capability_error = capability_error
    return writer


def main() -> int:
    global _RESULT_WRITER
    _RESULT_WRITER = None
    args = parse_args()
    if args.offline_run_dir is None and getattr(AIMePaths, 'WORKER_LAUNCH', None) is None:
        print('WORKER_CONTEXT_REQUIRED', file=sys.stderr)
        return 2
    args.resolved_target = ""
    paths = resolve_paths()
    default_report_root = Path(os.environ.get("AIME_BENCHMARK_ROOT", str(BENCHMARK_ROOT)))
    report_root = (args.report_root or default_report_root).expanduser().resolve()
    run_name = (
        datetime.now().strftime("%Y%m%d_%H%M%S_%f")
        + f"_{args.scenario_slug}"
    )
    run_dir = report_root / run_name
    if args.offline_run_dir is not None:
        try:
            success = regenerate_offline_report(
                args.offline_run_dir.expanduser().resolve(),
                run_dir,
                args.scenario,
            )
        except (OSError, ValueError, json.JSONDecodeError) as exc:
            print(f"Offline report regeneration failed: {exc}", file=sys.stderr)
            return 2
        print(f"Offline summary: {run_dir / 'summary.md'}")
        return 0 if success else 3

    if getattr(AIMePaths, 'WORKER_LAUNCH', None) is not None:
        try:
            _RESULT_WRITER = start_result_writer(run_dir, args)
        except (OSError, ValueError, RuntimeError, TrackingProfileError) as exc:
            print(f'Benchmark result preparation failed: {exc}', file=sys.stderr)
            return 2

    session_runtime: BenchmarkSessionRuntime | None = None
    try:
        session_runtime = BenchmarkSessionRuntime(
            owner=args.benchmark_session_owner,
            session_id=args.benchmark_session_id or None,
            run_dir=run_dir,
            configuration=benchmark_session_configuration(args),
            total_duration_sec=float(args.duration_sec),
        )
        session_runtime.start()
        session_runtime.update(
            "preflight", progress=0.0, run_dir=run_dir, force=True)
    except (BenchmarkSessionError, OSError) as exc:
        if session_runtime is not None:
            try:
                session_runtime.finish(
                    "failed",
                    result={
                        "status": "failed",
                        "end_reason": "benchmark_session_publish_error",
                        "run_dir": str(run_dir),
                    },
                    error=str(exc),
                )
            except (BenchmarkSessionError, OSError):
                pass
        print(f"Benchmark session could not start: {exc}", file=sys.stderr)
        return 2

    client = ControlClient(args.control_port)
    latest_dir = report_root / "latest"
    log_path = run_dir / "aimer.log"
    metadata: dict[str, Any] = {
        "version": paths.version_id,
        "scenario": args.scenario,
        "scenario_slug": args.scenario_slug,
        "scenario_kind": args.scenario_kind,
        "status": "initializing",
        "started_at": datetime.now().isoformat(timespec="seconds"),
        "arguments": vars(args) | {"report_root": str(report_root)},
    }
    try:
        initialize_required_artifacts(run_dir, metadata)
    except OSError as exc:
        try:
            session_runtime.finish(
                "failed",
                result=benchmark_session_terminal_result(
                    metadata,
                    run_dir,
                    "failed",
                    "artifact_initialization_failed",
                ),
                error=f"Benchmark artifact initialization failed: {exc}",
            )
        except (BenchmarkSessionError, OSError) as session_exc:
            print(
                f"Benchmark session final publish failed: {session_exc}",
                file=sys.stderr,
            )
        print(f"Benchmark artifact initialization failed: {exc}", file=sys.stderr)
        return 2

    managed: ManagedProcess | None = None
    parameter_lease: TrackingParameterLease | None = None

    def release_parameter_lease() -> None:
        if parameter_lease is None:
            return
        release_ok = True
        release_error = ""
        try:
            parameter_lease.release()
        except RuntimeError as exc:
            release_ok = False
            release_error = str(exc)
        lock_metadata = parameter_lease.metadata()
        lock_metadata.update({
            "released_at": utc_timestamp(),
            "release_ok": release_ok,
            "release_error": release_error,
            "locked": False,
        })
        metadata["tracking_parameter_lock"] = lock_metadata

    def abort_run(reason: str, detail: str, code: int = 2) -> int:
        release_parameter_lease()
        if managed is not None:
            graceful_stop(client, managed)
        return abort_before_measurement(
            run_dir, metadata, reason, detail, code, session_runtime)
    if _RESULT_WRITER is not None and _RESULT_WRITER.capability_error:
        return abort_run('collection_capabilities_unsupported', _RESULT_WRITER.capability_error)
    # Preserve the frozen resolver while routing its first candidate to the verified producer.
    parameter_paths = (replace(paths, root_dir=AIMePaths.CONTRACT_DIR)
                       if getattr(AIMePaths, 'WORKER_LAUNCH', None) is not None else paths)
    parameter_path = resolve_tracking_parameters_path(parameter_paths)
    try:
        parameter_snapshot = build_parameter_snapshot(parameter_path)
        write_json_atomic(run_dir / "parameter_snapshot.json", parameter_snapshot)
    except (OSError, ValueError, json.JSONDecodeError) as exc:
        write_json_atomic(run_dir / "parameter_snapshot.json", {
            "schema": "aimer.v1.23.parameter-snapshot.v1",
            "version": paths.version_id,
            "status": "invalid",
            "source_path": str(parameter_path),
            "error": f"{type(exc).__name__}: {exc}",
            "parameter_entries": [],
        })
        return abort_run("parameter_snapshot_failed", str(exc))

    attached_existing = False
    status = client.request("get_status", timeout=0.5)
    if status and status.get("ok"):
        try:
            validate_runtime_status(status)
        except ValueError as exc:
            return abort_run("runtime_contract_mismatch", str(exc))
        attached_existing = True
        args.resolved_target = resolve_requested_target(paths, args, status)
    else:
        args.resolved_target = resolve_requested_target(paths, args)
        if args.attach_only:
            print("AIMe control port is unavailable and --attach-only was specified.", file=sys.stderr)
            return abort_run(
                "control_unavailable", "attach-only control port unavailable")
        try:
            managed = launch_process(paths, args, log_path)
        except (OSError, ValueError) as exc:
            print(str(exc), file=sys.stderr)
            return abort_run("launch_failed", str(exc))
        status = client.wait_ready(
            60.0, cancelled=lambda: session_runtime.stop_requested)
        if not status:
            if session_runtime.stop_requested:
                reason, detail, code = benchmark_session_stop_outcome(
                    session_runtime, "AIMe startup")
                print(detail, file=sys.stderr)
                return abort_run(reason, detail, code)
            print("AIMe control port did not become ready within 60 seconds.", file=sys.stderr)
            return abort_run(
                "startup_timeout", "control port was not ready within 60 seconds")
        try:
            validate_runtime_status(status)
        except ValueError as exc:
            return abort_run("runtime_contract_mismatch", str(exc))

    session_runtime.update(
        "preflight",
        progress=0.0,
        configuration=benchmark_session_configuration(args),
    )
    if session_runtime.stop_requested:
        reason, detail, code = benchmark_session_stop_outcome(
            session_runtime, "preflight")
        return abort_run(reason, detail, code)

    try:
        apply_live_settings(client, args)
    except RuntimeError as exc:
        print(str(exc), file=sys.stderr)
        return abort_run("settings_apply_failed", str(exc))

    pre_warmup_status = client.request("get_status", timeout=1.0)
    if not pre_warmup_status or not pre_warmup_status.get("ok"):
        print("Failed to inspect tracking Trace before warmup.", file=sys.stderr)
        return abort_run(
            "prewarmup_status_failed", "failed to inspect Trace before warmup")
    from BenchmarkResult import runtime_conditions_from_status
    try:
        conditions = runtime_conditions_from_status(pre_warmup_status)
        if conditions is not None:
            metadata["runtime_conditions"] = conditions
    except ValueError as exc:
        return abort_run("runtime_conditions_invalid", str(exc))
    if as_bool(pre_warmup_status.get("tracking_trace_recording")):
        print("Another tracking Trace session is already recording.", file=sys.stderr)
        return abort_run(
            "trace_already_recording", "another Trace session is active")
    if not as_bool(pre_warmup_status.get("raw_input_registered")):
        detail = str(pre_warmup_status.get("raw_input_error", "") or
                     "Raw Input monitor is not registered")
        return abort_run("raw_input_unavailable", detail)
    try:
        tracking_manifest = load_tracking_manifest(parameter_path)
        parameter_lease = TrackingParameterLease(
            client,
            session_runtime.session_id,
            tracking_manifest,
        )
        runtime_parameter_snapshot = parameter_lease.acquire()
        parameter_snapshot = write_runtime_parameter_artifacts(
            run_dir, parameter_path, runtime_parameter_snapshot
        )
        update_tracking_snapshot_metadata(metadata, parameter_snapshot)
        metadata["tracking_parameter_lock"] = parameter_lease.metadata()
        write_json_atomic(run_dir / "run.json", metadata)
    except (
        OSError,
        ValueError,
        RuntimeError,
        TrackingProfileError,
        json.JSONDecodeError,
    ) as exc:
        return abort_run("tracking_parameter_lock_failed", str(exc))
    pre_warmup_session_id = int(
        as_float(pre_warmup_status.get("tracking_trace_session_id")) or 0)
    try:
        old_records, _ = drain_trace_until_empty(
            client, pre_warmup_session_id, timeout=1.0)
        old_acquisition_records, _ = drain_acquisition_until_empty(
            client, pre_warmup_session_id, timeout=1.0)
        old_raw_input_records, _ = drain_raw_input_until_empty(
            client, pre_warmup_session_id, timeout=1.0)
    except RuntimeError as exc:
        print(f"Failed to clear an earlier stopped Trace session: {exc}", file=sys.stderr)
        return abort_run("trace_cleanup_failed", str(exc))

    session_runtime.update("warmup", progress=0.0)
    if args.warmup_sec > 0.0:
        print(f"Warming up for {args.warmup_sec:.1f} seconds before measurement.")
        warmup_deadline = time.monotonic() + args.warmup_sec
        try:
            while True:
                remaining = warmup_deadline - time.monotonic()
                if remaining <= 0.0:
                    break
                try:
                    parameter_lease.heartbeat_if_due()
                    metadata["tracking_parameter_lock"] = (
                        parameter_lease.metadata()
                    )
                except RuntimeError as exc:
                    return abort_run(
                        "tracking_parameter_lock_heartbeat_failed", str(exc)
                    )
                session_runtime.update(
                    "warmup",
                    progress=0.05 * (
                        1.0 - remaining / args.warmup_sec),
                )
                if session_runtime.stop_requested:
                    reason, detail, code = benchmark_session_stop_outcome(
                        session_runtime, "warmup")
                    return abort_run(reason, detail, code)
                warmup_status = client.request("get_status", timeout=0.7)
                if not warmup_status or not warmup_status.get("ok"):
                    print("AIMe control port became unavailable during warmup.", file=sys.stderr)
                    return abort_run(
                        "warmup_control_unavailable",
                        "control port became unavailable during warmup",
                    )
                if managed and managed.process.poll() is not None:
                    print(
                        f"AIMe exited during warmup with code {managed.process.returncode}.",
                        file=sys.stderr,
                    )
                    return abort_run(
                        "warmup_process_exited",
                        f"AIMe exited with code {managed.process.returncode}",
                    )
                time.sleep(min(0.25, remaining))
        except KeyboardInterrupt:
            return abort_run(
                "interrupted", "interrupted during warmup", 130)
    elif session_runtime.stop_requested:
        reason, detail, code = benchmark_session_stop_outcome(
            session_runtime, "pre-measurement")
        return abort_run(reason, detail, code)
    try:
        outside_session_records, outside_session_status = drain_trace_until_empty(
            client, pre_warmup_session_id, timeout=1.0)
        outside_acquisition_records, outside_acquisition_status = (
            drain_acquisition_until_empty(
                client, pre_warmup_session_id, timeout=1.0)
        )
        outside_raw_input_records, outside_raw_input_status = (
            drain_raw_input_until_empty(
                client, pre_warmup_session_id, timeout=1.0)
        )
    except RuntimeError as exc:
        print(f"Failed to verify the no-session Trace invariant: {exc}", file=sys.stderr)
        return abort_run("trace_invariant_failed", str(exc))
    if (
        outside_session_records
        or outside_acquisition_records
        or outside_raw_input_records
        or as_bool(outside_session_status.get("recording"))
        or as_bool(outside_acquisition_status.get("recording"))
        or as_bool(outside_raw_input_status.get("recording"))
    ):
        print(
            "Tracking Trace accumulated records without an active Benchmark session.",
            file=sys.stderr,
        )
        return abort_run(
            "trace_outside_session", "Trace accumulated outside a session")
    baseline_status = client.request("get_status", timeout=1.0)
    if not baseline_status or not baseline_status.get("ok"):
        print("Failed to capture the measurement counter baseline.", file=sys.stderr)
        return abort_run(
            "baseline_status_failed", "failed to capture counter baseline")
    try:
        conditions = runtime_conditions_from_status(baseline_status)
        if conditions is not None:
            metadata["runtime_conditions"] = conditions
        runtime_parameter_snapshot = parameter_lease.verify()
        parameter_snapshot = write_runtime_parameter_artifacts(
            run_dir, parameter_path, runtime_parameter_snapshot
        )
        update_tracking_snapshot_metadata(metadata, parameter_snapshot)
        baseline_status = status_with_tracking_snapshot(
            baseline_status,
            parameter_snapshot,
            validate_aim_region=True,
        )
        metadata["tracking_parameter_lock"] = parameter_lease.metadata()
    except (
        OSError,
        ValueError,
        RuntimeError,
        TrackingProfileError,
        json.JSONDecodeError,
    ) as exc:
        return abort_run("parameter_snapshot_runtime_mismatch", str(exc))

    trace_start = client.request("start_tracking_trace", timeout=1.0)
    if not trace_start or not trace_start.get("ok") or not as_bool(trace_start.get("recording")):
        print(f"Failed to start tracking trace session: {trace_start}", file=sys.stderr)
        return abort_run(
            "trace_start_failed", f"start_tracking_trace: {trace_start}")
    trace_session_id = int(as_float(trace_start.get("session_id")) or 0)
    if trace_session_id <= 0:
        print("Tracking trace returned an invalid session_id.", file=sys.stderr)
        return abort_run(
            "invalid_trace_session", "tracking trace returned invalid session_id")

    pid = managed.process.pid if managed else locate_aimer_pid()
    resource_sampler = ResourceSampler(pid, interval_sec=min(1.0, args.poll_sec))
    resource_sampler.start()
    benchmark_path = Path(__file__).resolve()
    counter_baseline = {
        field: baseline_status.get(field, "") for field in (
            "capture_published_count", "mailbox_overwrite_count",
            "dxgi_accumulated_drop_count", "dxgi_timestamp_error_count",
            "infer_total_sample_count", "pipeline_sample_count",
            "track_switch_count", "stale_drop_count",
            "unstable_suppressed_count", "assist_suppressed_count",
            "telemetry_samples", "locked_samples", "near_target_samples",
            "sign_flip_count", "overshoot_count",
        )
    }
    model_path = resolve_model_path(paths)
    tensor_rt_model = Path(build_process_env(paths).get("AIME_TRT_RTX_MODEL", ""))
    requested_config = {
        "target": args.resolved_target,
        "game_sensitivity": round(args.game_sensitivity, 6),
        "tracking_strength": round(args.tracking_strength, 6),
        "conf_threshold": FIXED_HIGH_CONFIDENCE_THRESHOLD,
        "nms_threshold": FIXED_NMS_THRESHOLD,
        "backend": "gpu",
        "requested_gpu_mode": "tensorrt-rtx",
        "capture_requested_mode": "cs2-window",
        "capture_mode": "cs2-window",
    }
    metadata.update({
        "version": paths.version_id,
        "pid": pid,
        "attached_existing": attached_existing,
        "scenario": args.scenario,
        "scenario_context": {
            "map_name": args.map_name,
            "distance": args.distance,
            "distance_m": args.distance_m,
            "faction": args.faction,
            "weapon": args.weapon,
            "fire_state": args.fire_state,
            "game_fps_cap": args.game_fps_cap,
            "resolution": args.resolution,
            "fsr_profile": args.fsr_profile,
            "msaa": args.msaa,
        },
        "requested_backend": "gpu",
        "requested_gpu_mode": "tensorrt-rtx",
        "requested_config": requested_config,
        "effective_config_start": runtime_config(baseline_status),
        "preexisting_track_id": int(
            as_float(baseline_status.get("track_id")) or 0),
        "preexisting_target": str(
            baseline_status.get("target", "") or ""),
        "game_sensitivity": args.game_sensitivity,
        "tracking_strength": args.tracking_strength,
        "mixed_tracking_config": False,
        "algorithm_revision": AIM_REGION_ALGORITHM_REVISION,
        "tracking_trace_session_id": trace_session_id,
        "benchmark_session_id": session_runtime.session_id,
        "benchmark_session_owner": session_runtime.owner,
        "tracking_trace_counter_baseline": counter_baseline,
        "aim_region_switch_counter_baseline": int(
            as_float(baseline_status.get("aim_region_switch_count")) or 0),
        "pre_session_history_cleared_count": len(old_records),
        "pre_session_raw_input_cleared_count": len(old_raw_input_records),
        "outside_session_record_count": len(outside_session_records),
        "outside_session_raw_input_record_count": len(
            outside_raw_input_records),
        "tracking_trace_dropped_count": 0,
        "tracking_trace_stop_flushed": False,
        "raw_input_trace_dropped_count": 0,
        "raw_input_trace_transport_error": "",
        "raw_input_semantics": (
            "Windows Raw Input events include physical and software-injected "
            "input visible to Raw Input; they are not classified as pure human input."
        ),
        "performance_telemetry_schema": PERFORMANCE_TELEMETRY_SCHEMA,
        "aimer_exe_sha256": sha256_file(paths.executable),
        "benchmark_sha256": sha256_file(benchmark_path),
        "model_sha256": sha256_if_file(model_path),
        "fp16_model_sha256": sha256_if_file(tensor_rt_model),
        "warmup_sec": args.warmup_sec,
        "status": "recording",
        "paths": {
            "tool_dir": str(paths.tool_dir),
            "root_dir": str(paths.root_dir),
            "shared_dir": str(paths.shared_dir),
            "executable": str(paths.executable),
            "data_dir": str(paths.data_dir),
            "model": str(model_path),
            "fp16_model": str(tensor_rt_model),
        },
        "arguments": vars(args) | {"report_root": str(report_root)},
    })
    write_json_atomic(run_dir / "run.json", metadata)
    session_runtime.update(
        "recording",
        progress=0.05,
        total_duration_sec=float(args.duration_sec),
        elapsed_sec=0.0,
        distance_counts=session_distance_counts([]),
        mouse_left_state="unknown",
        counts={
            "metrics_count": 0,
            "tracking_trace_count": 0,
            "tracking_trace_dropped_count": 0,
            "acquisition_trace_count": 0,
            "acquisition_trace_dropped_count": 0,
            "raw_input_trace_count": 0,
            "raw_input_trace_dropped_count": 0,
            "body_frame_count": 0,
            "head_fallback_frame_count": 0,
            "aim_region_switch_count": 0,
            "ambiguous_pair_count": 0,
        },
    )

    print(f"AIMe version: {paths.version_id}")
    print(f"Report directory: {run_dir}")
    print(f"Mode: {'attach existing' if attached_existing else 'launched by benchmark'}")
    print("Press Ctrl+C to end early and generate a partial report.")

    rows: list[dict[str, Any]] = []
    trace_rows: list[dict[str, Any]] = []
    acquisition_rows: list[dict[str, Any]] = []
    raw_input_rows: list[dict[str, Any]] = []
    start = time.monotonic()
    next_sample = start
    seen_cs2 = False
    end_reason = "duration_completed"
    interrupted = False
    mixed_tracking_config = False
    effective_config_start = runtime_config(baseline_status)
    trace_dropped_count = 0
    trace_stop_flushed = False
    trace_transport_error = ""
    acquisition_dropped_count = 0
    acquisition_transport_error = ""
    raw_input_dropped_count = 0
    raw_input_transport_error = ""
    trace_stop_attempted = False

    metrics_path = run_dir / "metrics.csv"
    trace_path = run_dir / "tracking_trace.csv"
    selection_path = run_dir / "selection_candidates.csv"
    acquisition_path = run_dir / "acquisition_trace.csv"
    raw_input_path = run_dir / "raw_input_trace.csv"
    try:
        with (
            metrics_path.open("w", encoding="utf-8-sig", newline="") as handle,
            trace_path.open("w", encoding="utf-8-sig", newline="") as trace_handle,
            selection_path.open("w", encoding="utf-8-sig", newline="") as selection_handle,
            acquisition_path.open("w", encoding="utf-8-sig", newline="") as acquisition_handle,
            raw_input_path.open("w", encoding="utf-8-sig", newline="") as raw_input_handle,
        ):
            writer = csv.DictWriter(handle, fieldnames=CSV_FIELDS, extrasaction=csv_extras_action())
            trace_writer = csv.DictWriter(
                trace_handle, fieldnames=TRACE_FIELDS, extrasaction=csv_extras_action())
            selection_writer = csv.DictWriter(
                selection_handle,
                fieldnames=SELECTION_CANDIDATE_FIELDS,
                extrasaction=csv_extras_action(),
            )
            acquisition_writer = csv.DictWriter(
                acquisition_handle,
                fieldnames=ACQUISITION_FIELDS,
                extrasaction=csv_extras_action(),
            )
            raw_input_writer = csv.DictWriter(
                raw_input_handle,
                fieldnames=RAW_INPUT_FIELDS,
                extrasaction=csv_extras_action(),
            )
            writer.writeheader()
            trace_writer.writeheader()
            selection_writer.writeheader()
            acquisition_writer.writeheader()
            raw_input_writer.writeheader()
            try:
                while True:
                    now = time.monotonic()
                    elapsed = now - start
                    try:
                        parameter_lease.heartbeat_if_due()
                        metadata["tracking_parameter_lock"] = (
                            parameter_lease.metadata()
                        )
                    except RuntimeError as exc:
                        end_reason = "tracking_parameter_lock_lost"
                        metadata["tracking_parameter_lock_error"] = str(exc)
                        break
                    session_runtime.update(
                        "recording",
                        progress=0.05 + 0.90 * min(
                            elapsed / args.duration_sec, 1.0),
                        elapsed_sec=elapsed,
                        distance_counts=session_distance_counts(trace_rows),
                        mouse_left_state=current_left_button_state(
                            raw_input_rows),
                        counts={
                            "metrics_count": len(rows),
                            "tracking_trace_count": len(trace_rows),
                            "tracking_trace_dropped_count": (
                                trace_dropped_count),
                            "acquisition_trace_count": len(acquisition_rows),
                            "acquisition_trace_dropped_count": (
                                acquisition_dropped_count),
                            "raw_input_trace_count": len(raw_input_rows),
                            "raw_input_trace_dropped_count": (
                                raw_input_dropped_count),
                        },
                    )
                    if session_runtime.stop_requested:
                        reason, detail, code = benchmark_session_stop_outcome(
                            session_runtime, "measurement")
                        interrupted = code == 130
                        end_reason = reason
                        if code != 130:
                            metadata["benchmark_session_error"] = detail
                        break
                    if elapsed >= args.duration_sec:
                        break
                    if now < next_sample:
                        time.sleep(min(0.05, next_sample - now))
                        continue
                    next_sample += args.poll_sec
                    if next_sample < now:
                        next_sample = now + args.poll_sec

                    cs2_running = is_process_running("cs2.exe")
                    seen_cs2 = seen_cs2 or cs2_running
                    if args.stop_on_cs2_exit and seen_cs2 and not cs2_running:
                        end_reason = "cs2_exited"
                        break

                    status = client.request(
                        "get_status",
                        timeout=min(0.8, args.poll_sec * 0.8),
                    ) or {}
                    reachable = bool(status.get("ok"))
                    if reachable:
                        status = status_with_tracking_snapshot(
                            status, parameter_snapshot)
                    if reachable and not configs_equal(
                        runtime_config(status), effective_config_start
                    ):
                        mixed_tracking_config = True

                    if reachable:
                        new_trace_records, trace_response = drain_trace_until_empty(
                            client,
                            trace_session_id,
                            timeout=min(1.0, max(0.8, args.poll_sec)),
                        )
                        append_trace_records(
                            new_trace_records, trace_rows, trace_writer,
                            selection_writer)
                        trace_dropped_count = max(
                            trace_dropped_count,
                            int(as_float(trace_response.get("dropped_count")) or 0),
                        )
                        for record in new_trace_records:
                            if not trace_config_matches_start(
                                record, effective_config_start
                            ):
                                mixed_tracking_config = True

                        new_acquisition_records, acquisition_response = (
                            drain_acquisition_until_empty(
                                client,
                                trace_session_id,
                                timeout=min(1.0, max(0.8, args.poll_sec)),
                            )
                        )
                        for acquisition_record in new_acquisition_records:
                            acquisition_rows.append(acquisition_record)
                            acquisition_writer.writerow(acquisition_csv_record(acquisition_record))
                        acquisition_dropped_count = max(
                            acquisition_dropped_count,
                            int(as_float(
                                acquisition_response.get("dropped_count")) or 0),
                        )

                        new_raw_input_records, raw_input_response = (
                            drain_raw_input_until_empty(
                                client,
                                trace_session_id,
                                timeout=min(1.0, max(0.8, args.poll_sec)),
                            )
                        )
                        for raw_input_record in new_raw_input_records:
                            raw_input_rows.append(raw_input_record)
                            raw_input_writer.writerow(raw_input_record)
                        raw_input_dropped_count = max(
                            raw_input_dropped_count,
                            int(as_float(
                                raw_input_response.get("dropped_count")) or 0),
                        )

                    resource_sample = resource_sampler.latest()

                    row: dict[str, Any] = {
                        "timestamp": datetime.now().isoformat(timespec="seconds"),
                        "elapsed_sec": round(elapsed, 3),
                        "version": paths.version_id,
                        "pid": pid or "",
                        "attached_existing": attached_existing,
                        "cs2_running": cs2_running,
                        "control_reachable": reachable,
                        **resource_sample,
                    }
                    for field in STATUS_FIELDS:
                        row[field] = status.get(field, "")
                    rows.append(row)
                    writer.writerow(row)
                    handle.flush()
                    trace_handle.flush()
                    selection_handle.flush()
                    acquisition_handle.flush()
                    raw_input_handle.flush()

                    if managed and managed.process.poll() is not None:
                        end_reason = f"aimer_exited_{managed.process.returncode}"
                        break
                    if not reachable and len(rows) >= 3 and all(
                        not as_bool(row.get("control_reachable")) for row in rows[-3:]
                    ):
                        end_reason = "control_unreachable"
                        break
            finally:
                trace_stop_attempted = True
                stop_response = client.request("stop_tracking_trace", timeout=1.0)
                if stop_response and stop_response.get("ok"):
                    trace_stop_flushed = as_bool(stop_response.get("stop_flushed"))
                    trace_dropped_count = max(
                        trace_dropped_count,
                        int(as_float(stop_response.get("dropped_count")) or 0),
                    )
                    try:
                        final_records, final_response = drain_trace_until_empty(
                            client, trace_session_id, timeout=1.0)
                        append_trace_records(
                            final_records, trace_rows, trace_writer,
                            selection_writer)
                        trace_dropped_count = max(
                            trace_dropped_count,
                            int(as_float(final_response.get("dropped_count")) or 0),
                        )
                    except RuntimeError as exc:
                        trace_transport_error = str(exc)
                    try:
                        final_acquisition_records, final_acquisition_response = (
                            drain_acquisition_until_empty(
                                client, trace_session_id, timeout=1.0)
                        )
                        for acquisition_record in final_acquisition_records:
                            acquisition_rows.append(acquisition_record)
                            acquisition_writer.writerow(acquisition_csv_record(acquisition_record))
                        acquisition_dropped_count = max(
                            acquisition_dropped_count,
                            int(as_float(final_acquisition_response.get(
                                "dropped_count")) or 0),
                        )
                    except RuntimeError as exc:
                        acquisition_transport_error = str(exc)
                else:
                    trace_transport_error = f"stop_tracking_trace failed: {stop_response}"
                try:
                    final_raw_input_records, final_raw_input_response = (
                        drain_raw_input_until_empty(
                            client, trace_session_id, timeout=1.0)
                    )
                    for raw_input_record in final_raw_input_records:
                        raw_input_rows.append(raw_input_record)
                        raw_input_writer.writerow(raw_input_record)
                    raw_input_dropped_count = max(
                        raw_input_dropped_count,
                        int(as_float(final_raw_input_response.get(
                            "dropped_count")) or 0),
                    )
                except RuntimeError as exc:
                    raw_input_transport_error = str(exc)
                trace_handle.flush()
                selection_handle.flush()
                acquisition_handle.flush()
                raw_input_handle.flush()
    except KeyboardInterrupt:
        interrupted = True
        end_reason = "interrupted"
    except (RuntimeError, ValueError) as exc:
        if "raw input" in str(exc).casefold():
            raw_input_transport_error = str(exc)
            end_reason = "raw_input_trace_transport_error"
        elif "acquisition" in str(exc).casefold():
            acquisition_transport_error = str(exc)
            end_reason = "acquisition_trace_transport_error"
        else:
            trace_transport_error = str(exc)
            end_reason = "tracking_trace_transport_error"
    except OSError as exc:
        trace_transport_error = f"Benchmark output failed: {exc}"
        end_reason = "benchmark_output_error"
    finally:
        if not trace_stop_attempted:
            stop_response = client.request("stop_tracking_trace", timeout=1.0)
            if stop_response and stop_response.get("ok"):
                trace_stop_flushed = as_bool(
                    stop_response.get("stop_flushed"))
                trace_dropped_count = max(
                    trace_dropped_count,
                    int(as_float(stop_response.get("dropped_count")) or 0),
                )
                try:
                    final_records, final_response = drain_trace_until_empty(
                        client, trace_session_id, timeout=1.0)
                    trace_rows.extend(
                        enrich_trace_record(record)
                        for record in final_records
                    )
                    trace_dropped_count = max(
                        trace_dropped_count,
                        int(as_float(
                            final_response.get("dropped_count")) or 0),
                    )
                except RuntimeError as exc:
                    trace_transport_error = str(exc)
                try:
                    final_acquisition_records, final_acquisition_response = (
                        drain_acquisition_until_empty(
                            client, trace_session_id, timeout=1.0)
                    )
                    acquisition_rows.extend(final_acquisition_records)
                    acquisition_dropped_count = max(
                        acquisition_dropped_count,
                        int(as_float(final_acquisition_response.get(
                            "dropped_count")) or 0),
                    )
                except RuntimeError as exc:
                    acquisition_transport_error = str(exc)
                try:
                    final_raw_records, final_raw_response = (
                        drain_raw_input_until_empty(
                            client, trace_session_id, timeout=1.0)
                    )
                    raw_input_rows.extend(final_raw_records)
                    raw_input_dropped_count = max(
                        raw_input_dropped_count,
                        int(as_float(
                            final_raw_response.get("dropped_count")) or 0),
                    )
                except RuntimeError as exc:
                    raw_input_transport_error = str(exc)
            else:
                trace_transport_error = (
                    f"stop_tracking_trace failed: {stop_response}")
        resource_sampler.stop()

    try:
        parameter_lease.verify()
        metadata["tracking_parameter_lock"] = parameter_lease.metadata()
        metadata["tracking_parameter_lock_verified"] = True
    except RuntimeError as exc:
        metadata["tracking_parameter_lock_verified"] = False
        metadata["tracking_parameter_lock_error"] = str(exc)
        if not end_reason.startswith("aimer_exited_"):
            end_reason = "tracking_parameter_lock_lost"

    elapsed = time.monotonic() - start
    record_ids = [int(as_float(row.get("record_id")) or 0) for row in trace_rows]
    trace_record_ids_contiguous = (
        not record_ids
        or record_ids == list(range(1, len(record_ids) + 1))
    )
    sequence_ids = [int(as_float(row.get("sequence_id")) or 0) for row in trace_rows]
    trace_sequence_ids_monotonic = all(
        current > previous for previous, current in zip(sequence_ids, sequence_ids[1:]))
    idle_trace_count = sum(
        str(row.get("event_type", "")).casefold() != "lost"
        and int(as_float(row.get("track_id")) or 0) <= 0
        for row in trace_rows
    )
    acquisition_record_ids = [
        int(as_float(row.get("record_id")) or 0)
        for row in acquisition_rows
    ]
    acquisition_record_ids_contiguous = (
        not acquisition_record_ids
        or acquisition_record_ids == list(
            range(1, len(acquisition_record_ids) + 1))
    )
    acquisition_sequence_ids = [
        int(as_float(row.get("sequence_id")) or 0)
        for row in acquisition_rows
    ]
    acquisition_sequence_ids_monotonic = all(
        current > previous
        for previous, current in zip(
            acquisition_sequence_ids, acquisition_sequence_ids[1:])
    )
    raw_input_record_ids = [
        int(as_float(row.get("record_id")) or 0)
        for row in raw_input_rows
    ]
    raw_input_record_ids_contiguous = (
        not raw_input_record_ids
        or raw_input_record_ids == list(
            range(1, len(raw_input_record_ids) + 1))
    )
    raw_input_qpc_valid = all(
        (as_float(row.get("raw_input_qpc_frequency")) or 0.0) > 0.0
        and as_float(row.get("raw_input_qpc_time_ms")) is not None
        and as_float(row.get("raw_input_time_ms")) is not None
        for row in raw_input_rows
    )
    left_button_input = summarize_left_button_input(raw_input_rows)
    configuration_segments: list[dict[str, Any]] = []
    for row in rows:
        if not as_bool(row.get("control_reachable")):
            continue
        configuration = runtime_config(row)
        elapsed_sec = as_float(row.get("elapsed_sec")) or 0.0
        if (
            configuration_segments
            and configs_equal(configuration_segments[-1], configuration)
        ):
            configuration_segments[-1]["last_elapsed_sec"] = elapsed_sec
        else:
            configuration_segments.append({
                **configuration,
                "first_elapsed_sec": elapsed_sec,
                "last_elapsed_sec": elapsed_sec,
            })
    effective_end_status = client.request("get_status", timeout=1.0) or {}
    if effective_end_status.get("ok"):
        effective_end_status = status_with_tracking_snapshot(
            effective_end_status, parameter_snapshot)
    effective_config_end = runtime_config(effective_end_status)
    if effective_end_status.get("ok") and not configs_equal(
        effective_config_start, effective_config_end
    ):
        mixed_tracking_config = True
    requested_match = all(
        (
            abs(float(requested_config[field]) - float(
                effective_config_start[field])) <= 1e-4
            if field in {
                "game_sensitivity", "tracking_strength",
                "conf_threshold", "nms_threshold",
            }
            else str(requested_config[field]) == str(
                effective_config_start[field])
        )
        for field in requested_config
    )
    config_valid = (
        requested_match
        and not mixed_tracking_config
        and bool(metadata.get("tracking_parameter_lock_verified"))
        and bool(effective_end_status.get("ok"))
        and bool(effective_config_start.get("capture_config_valid"))
        and bool(effective_config_end.get("capture_config_valid"))
        and bool(configuration_segments)
        and all(bool(segment.get("capture_config_valid"))
                for segment in configuration_segments)
    )
    aim_region_diagnostics = build_aim_region_diagnostics(
        trace_rows,
        acquisition_rows,
        AIM_REGION_ALGORITHM_REVISION,
        metadata.get("aim_region_switch_counter_baseline"),
    )
    metadata.update({
        "ended_at": datetime.now().isoformat(timespec="seconds"),
        "elapsed_sec": elapsed,
        "end_reason": end_reason,
        "interrupted": interrupted,
        "sample_count": len(rows),
        "tracking_trace_count": len(trace_rows),
        "tracking_trace_dropped_count": trace_dropped_count,
        "tracking_trace_stop_flushed": trace_stop_flushed,
        "tracking_trace_transport_error": trace_transport_error,
        "tracking_trace_record_ids_contiguous": trace_record_ids_contiguous,
        "tracking_trace_sequence_ids_monotonic": trace_sequence_ids_monotonic,
        "tracking_trace_idle_count": idle_trace_count,
        "acquisition_trace_count": len(acquisition_rows),
        "acquisition_trace_dropped_count": acquisition_dropped_count,
        "acquisition_trace_transport_error": acquisition_transport_error,
        "acquisition_trace_record_ids_contiguous":
            acquisition_record_ids_contiguous,
        "acquisition_trace_sequence_ids_monotonic":
            acquisition_sequence_ids_monotonic,
        "raw_input_trace_count": len(raw_input_rows),
        "raw_input_trace_dropped_count": raw_input_dropped_count,
        "raw_input_trace_transport_error": raw_input_transport_error,
        "raw_input_trace_record_ids_contiguous":
            raw_input_record_ids_contiguous,
        "raw_input_qpc_alignment_valid": raw_input_qpc_valid,
        "raw_input_device_count": len({
            str(row.get("raw_input_device", "") or "")
            for row in raw_input_rows
            if str(row.get("raw_input_device", "") or "")
        }),
        "mouse_left_input": left_button_input,
        "tracking_configuration_segments": configuration_segments,
        "mixed_tracking_config": mixed_tracking_config,
        "aim_region_diagnostics": aim_region_diagnostics,
        "effective_config_end": effective_config_end,
        "requested_config_matches_start": requested_match,
        "capture_config_valid": bool(
            effective_config_start.get("capture_config_valid"))
            and bool(effective_config_end.get("capture_config_valid"))
            and bool(configuration_segments)
            and all(bool(segment.get("capture_config_valid"))
                    for segment in configuration_segments),
        "config_valid": config_valid,
        "status": "finalizing",
    })
    session_publish_error = str(
        getattr(session_runtime, "publisher_error", "") or "")
    if session_publish_error:
        end_reason = "benchmark_session_publish_error"
        interrupted = False
        metadata.update({
            "end_reason": end_reason,
            "interrupted": False,
            "benchmark_session_error": session_publish_error,
        })
    session_runtime.update(
        "finalizing",
        progress=0.98,
        elapsed_sec=elapsed,
        distance_counts=session_distance_counts(trace_rows),
        mouse_left_state=current_left_button_state(raw_input_rows),
        counts={
            "metrics_count": len(rows),
            "tracking_trace_count": len(trace_rows),
            "tracking_trace_dropped_count": trace_dropped_count,
            "acquisition_trace_count": len(acquisition_rows),
            "acquisition_trace_dropped_count": acquisition_dropped_count,
            "raw_input_trace_count": len(raw_input_rows),
            "raw_input_trace_dropped_count": raw_input_dropped_count,
            "body_frame_count": aim_region_diagnostics[
                "tracking_body_frame_count"],
            "head_fallback_frame_count": aim_region_diagnostics[
                "tracking_head_fallback_frame_count"],
            "aim_region_switch_count": aim_region_diagnostics[
                "aim_region_switch_count"],
            "ambiguous_pair_count": aim_region_diagnostics[
                "ambiguous_pair_count"],
        },
        result=benchmark_session_terminal_result(
            metadata, run_dir, "finalizing", end_reason),
    )
    failed_end_reasons = {
        "control_unreachable", "tracking_trace_transport_error",
        "acquisition_trace_transport_error", "raw_input_trace_transport_error",
        "benchmark_output_error",
        "benchmark_session_publish_error",
        "tracking_parameter_lock_lost",
    }
    desired_status = (
        "interrupted" if interrupted
        else "failed" if (
            end_reason in failed_end_reasons
            or end_reason.startswith("aimer_exited_")
        )
        else "complete"
    )
    report_ok = finalize_run(
        run_dir, rows, trace_rows, acquisition_rows, metadata,
        desired_status)
    metadata["analysis_package"] = {
        "path": str(run_dir / "analysis_package.zip"),
        "manifest": PACKAGE_MANIFEST_NAME,
    }
    release_parameter_lease()
    if not metadata.get("tracking_parameter_lock", {}).get("release_ok", True):
        report_ok = False
        desired_status = "failed"
        metadata["status"] = "failed"
        metadata["end_reason"] = "tracking_parameter_unlock_failed"
        metadata["report_error"] = str(
            metadata["tracking_parameter_lock"].get("release_error", "")
        )
        write_text_atomic(
            run_dir / "summary.md",
            failure_summary(metadata, metadata["report_error"] or
                            "tracking parameter unlock failed"),
        )
    write_json_atomic(run_dir / "run.json", metadata)
    if managed:
        if not args.leave_running:
            graceful_stop(client, managed)
        else:
            managed.close_log()
    try:
        create_analysis_package(run_dir, metadata)
    except (OSError, ValueError, TrackingProfileError, zipfile.BadZipFile) as exc:
        report_ok = False
        desired_status = "failed"
        metadata.update({
            "status": "failed",
            "end_reason": "analysis_package_failed",
            "report_error": f"{type(exc).__name__}: {exc}",
        })
        write_text_atomic(
            run_dir / "summary.md",
            failure_summary(metadata, metadata["report_error"]),
        )
        write_json_atomic(run_dir / "run.json", metadata)

    session_terminal_state = desired_status if report_ok else "failed"
    session_error = str(metadata.get("report_error", "") or "")
    try:
        session_runtime.finish(
            session_terminal_state,
            result=benchmark_session_terminal_result(
                metadata,
                run_dir,
                session_terminal_state,
                str(metadata.get("end_reason", end_reason)),
            ),
            error=session_error,
        )
    except (BenchmarkSessionError, OSError) as exc:
        session_publish_error = f"{type(exc).__name__}: {exc}"
        metadata.update({
            "status": "failed",
            "benchmark_end_reason_before_session_failure": metadata.get(
                "end_reason", end_reason),
            "end_reason": "benchmark_session_publish_error",
            "benchmark_session_error": session_publish_error,
            "report_error": session_publish_error,
        })
        write_text_atomic(
            run_dir / "summary.md",
            failure_summary(metadata, session_publish_error),
        )
        write_json_atomic(run_dir / "run.json", metadata)
        print(session_publish_error, file=sys.stderr)
        report_ok = False

        try:
            create_analysis_package(run_dir, metadata)
        except (OSError, ValueError, TrackingProfileError, zipfile.BadZipFile) as exc:
            package_error = f"{type(exc).__name__}: {exc}"
            metadata["analysis_package_error"] = package_error
            metadata["report_error"] = (
                f"{session_publish_error}; analysis package rebuild failed: "
                f"{package_error}"
            )
            write_text_atomic(
                run_dir / "summary.md",
                failure_summary(metadata, metadata["report_error"]),
            )
            write_json_atomic(run_dir / "run.json", metadata)
            try:
                (run_dir / "analysis_package.zip").unlink()
            except FileNotFoundError:
                pass

    mirror_latest(run_dir, latest_dir)

    print(f"Benchmark finished: {end_reason}")
    print(f"Summary: {run_dir / 'summary.md'}")
    return 0 if rows and report_ok and desired_status == "complete" else 3


if __name__ == "__main__":
    raise SystemExit(main())
