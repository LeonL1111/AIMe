# Required Notice: Copyright (c) 2026 AIMe
# Full license: PolyForm Noncommercial License 1.0.0
# Complete license text located at repository root LICENSE file
# https://polyformproject.org/licenses/noncommercial/1.0.0

from __future__ import annotations

import json
import math
import os
import queue
import re
import socket
import subprocess
import sys
import threading
import time
import ctypes
import unicodedata
import uuid
from dataclasses import dataclass, asdict, field
from pathlib import Path
from tkinter import BooleanVar, DoubleVar, StringVar, TclError, Tk, Toplevel, filedialog, messagebox
from tkinter import scrolledtext, ttk
from typing import Any, Iterable

from BenchmarkSession import (
    ACTIVE_STATES as BENCHMARK_ACTIVE_STATES,
    BenchmarkSessionError,
    PROCESS_LOG_PATH as BENCHMARK_PROCESS_LOG_PATH,
    is_pid_running as benchmark_pid_is_running,
    load_panel_authorization,
    load_session_snapshot,
    panel_authorization_matches,
    request_stop as request_benchmark_session_stop,
    write_panel_authorization,
)

from V123RuntimeContract import (
    DATA_DIR as FIXED_DATA_DIR,
    MODEL_PATH as FIXED_MODEL_PATH,
    RUNTIME_CACHE_PATH as FIXED_RUNTIME_CACHE_PATH,
    VERSION_ID as FIXED_VERSION_ID,
    build_fixed_runtime_env,
    validate_fixed_model_file,
    validate_runtime_status,
)
from TrackingProfile import (
    TrackingParameterManifest,
    TrackingProfileError,
    ValidatedTrackingProfile,
    apply_tracking_profile_to_runtime,
    atomic_write_text as tracking_atomic_write_text,
    build_default_tracking_profile,
    import_tracking_profile_transaction,
    load_v122_tracking_manifest,
    load_v122_tracking_profile,
    load_tracking_manifest,
    load_tracking_profile,
    migrate_v122_tracking_profile,
    parse_json_bytes,
    persist_tracking_profile_settings_transaction,
    resolve_tracking_manifest_path,
    tracking_profile_sha256,
    validate_tracking_profile_document,
)

from AIMePaths import ROOT, RUNTIME_ROOT, VERSION_ROOT, EXECUTABLE, BENCHMARK_ROOT

CONTROL_PORT = 47639
V122_DATA_DIR = ROOT / "versions" / "v1.22" / "data"
V122_SETTINGS_PATH = V122_DATA_DIR / "settings.json"
V122_ACTIVE_PROFILE_PATH = V122_DATA_DIR / "AIMeTrackingProfile.json"
V122_TRACKING_MANIFEST_PATH = ROOT / "workspace" / "tests" / "fixtures" / "v1.22" / "TRACKING_PARAMETERS.json"
VISIBLE_POLL_INTERVAL_MS = 1000
MINIMIZED_POLL_INTERVAL_MS = 5000
BENCHMARK_POLL_INTERVAL_MS = 10000
ACTIVE_QUEUE_INTERVAL_MS = 50
IDLE_QUEUE_INTERVAL_MS = 250
BENCHMARK_SESSION_POLL_INTERVAL_MS = 500
SETTINGS_DEBOUNCE_MS = 300
TRACKING_PARAMETER_POLL_INTERVAL_MS = 2000
MAX_VISIBLE_LOG_LINES = 1000
SOCKET_TIMEOUT_SEC = 0.35
MAX_CONTROL_REQUEST_BYTES = 65_536
MAX_CONTROL_RESPONSE_BYTES = 1_048_576
BENCHMARK_REPORT_ROOT = BENCHMARK_ROOT
BENCHMARK_VERSION_ROOT = BENCHMARK_ROOT
BENCHMARK_WARMUP_SEC = 10
MAX_BENCHMARK_SCENARIO_LENGTH = 256

BENCHMARK_TARGET_OPTIONS = (
    ("CT Head", "ct_head"),
    ("T Head", "t_head"),
)
BENCHMARK_MSAA_OPTIONS = (
    ("关闭", "disabled"),
    ("2x", "2x"),
    ("4x", "4x"),
    ("8x", "8x"),
)
BENCHMARK_FSR_OPTIONS = (
    ("关闭", "disabled"),
    ("超高质量", "ultra_quality"),
    ("质量", "quality"),
    ("平衡", "balanced"),
    ("性能", "performance"),
)

BENCHMARK_TARGET_BY_LABEL = dict(BENCHMARK_TARGET_OPTIONS)
BENCHMARK_MSAA_BY_LABEL = dict(BENCHMARK_MSAA_OPTIONS)
BENCHMARK_FSR_BY_LABEL = dict(BENCHMARK_FSR_OPTIONS)

BENCHMARK_PHASE_LABELS = {
    "starting": "正在启动",
    "preflight": "环境检查",
    "warmup": "预热",
    "recording": "采集中",
    "finalizing": "正在收尾",
    "complete": "完成",
    "interrupted": "已提前结束",
    "failed": "失败",
}
BENCHMARK_MOUSE_LEFT_LABELS = {
    "unknown": "未知",
    "pressed": "按下",
    "released": "松开",
}
BENCHMARK_VERDICT_LABELS = {
    "PASS": "通过",
    "FAIL": "失败",
    "INCONCLUSIVE": "数据不足",
    "NOT_REQUESTED": "未启用",
}

TARGET_OPTIONS = ("ct", "ct_head", "t", "t_head")
HEAD_BODY_ADAPTIVE_PARAMETER = (
    "selection.body_first_head_fallback_enabled")
BODY_ANCHOR_OFFSET_PARAMETER = "control.body_anchor_offset_ratio"
BODY_AIM_HEIGHT_MIN_PERCENT = 10
BODY_AIM_HEIGHT_MAX_PERCENT = 90
BODY_AIM_HEIGHT_DEFAULT_PERCENT = 28
HOTKEY_NONE = "none"
HOTKEY_FIELDS = (
    ("hotkey_pause", "暂停", "set_hotkey_pause"),
    ("hotkey_resume", "恢复", "set_hotkey_resume"),
    ("hotkey_ct_head", "ct_head", "set_hotkey_ct_head"),
    ("hotkey_t_head", "t_head", "set_hotkey_t_head"),
)
HOTKEY_MODIFIERS = ((0x11, "Ctrl"), (0x12, "Alt"), (0x10, "Shift"))
TRACKING_MODULES = (
    ("detection", "检测门限"),
    ("lifecycle", "轨迹生命周期"),
    ("association", "数据关联"),
    ("selection", "目标选择"),
    ("occlusion", "遮挡继任"),
    ("motion", "运动预测"),
    ("observer", "状态观察器"),
    ("gmc", "全局运动补偿"),
    ("control", "预测伺服控制"),
    ("fire", "开火增益"),
    ("fixed_contract", "固定契约"),
)
TRACKING_MODULE_LABELS = dict(TRACKING_MODULES)
TRACKING_PARAMETER_TOKEN_LABELS = {
    "acceleration": "加速度",
    "actuation": "执行",
    "ambiguous": "歧义",
    "anchor": "锚点",
    "area": "面积",
    "backward": "反向",
    "band": "带宽",
    "bandwidth": "带宽",
    "base": "基础",
    "body": "身体",
    "box": "框",
    "burst": "爆发",
    "calibration": "校准",
    "cap": "上限",
    "capacity": "容量",
    "cell": "网格单元",
    "cells": "网格单元",
    "center": "中心",
    "change": "变化",
    "coefficient": "系数",
    "command": "命令",
    "confidence": "置信度",
    "confirm": "确认",
    "cooldown": "冷却",
    "cost": "代价",
    "covered": "覆盖",
    "cpu": "CPU",
    "crowd": "拥挤",
    "cs2": "CS2",
    "damping": "阻尼",
    "decode": "解码",
    "delay": "延迟",
    "delta": "增量",
    "density": "密度",
    "desktop": "桌面",
    "diagonal": "对角线",
    "direction": "方向",
    "distance": "距离",
    "duration": "持续",
    "edge": "边缘",
    "error": "误差",
    "expansion": "扩展",
    "external": "外部",
    "extrapolation": "外推",
    "fade": "淡出",
    "fast": "快速",
    "features": "特征",
    "floor": "下限",
    "forward": "正向",
    "frames": "帧",
    "full": "完整",
    "gap": "间隔",
    "gate": "门限",
    "gpu": "GPU",
    "grid": "网格",
    "height": "高度",
    "high": "高",
    "history": "历史",
    "hold": "保持",
    "horizon": "时域",
    "identity": "身份",
    "initial": "初始",
    "inlier": "内点",
    "inliers": "内点",
    "innovation": "创新",
    "interval": "间隔",
    "invalid": "非法",
    "iou": "IoU",
    "jacobian": "Jacobian",
    "limit": "限值",
    "lock": "锁定",
    "low": "低",
    "maneuver": "机动",
    "margin": "边际",
    "max": "最大",
    "maximum": "最大",
    "median": "中位",
    "min": "最小",
    "minimum": "最小",
    "missed": "漏检",
    "missing": "缺失",
    "motion": "运动",
    "nis": "NIS",
    "nms": "NMS",
    "normal": "正常",
    "observer": "观察器",
    "ocm": "OCM",
    "offset": "偏移",
    "oru": "ORU",
    "out": "输出",
    "p90": "P90",
    "pair": "配对",
    "penalty": "惩罚",
    "per": "每",
    "prediction": "预测",
    "process": "处理",
    "ransac": "RANSAC",
    "ratio": "比例",
    "rate": "速率",
    "reacquire": "重捕获",
    "recovery": "恢复",
    "reference": "参考",
    "release": "释放",
    "reprojection": "重投影",
    "residual": "残差",
    "retain": "保留",
    "retained": "保留",
    "robust": "鲁棒",
    "rotation": "旋转",
    "scale": "缩放",
    "score": "评分",
    "selected": "已选",
    "severe": "严重",
    "shadow": "影子",
    "size": "尺寸",
    "source": "源",
    "spectral": "谱",
    "speed": "速度",
    "stale": "陈旧",
    "std": "标准差",
    "steps": "步数",
    "strength": "强度",
    "successor": "继任",
    "target": "目标",
    "threshold": "阈值",
    "tie": "平局",
    "to": "至",
    "tracking": "跟踪",
    "unmatched": "未匹配",
    "variance": "方差",
    "velocity": "速度",
    "weight": "权重",
    "width": "宽度",
    "x": "X",
    "y": "Y",
    "zero": "零",
}
TRACKING_PROFILE_ERROR_LABELS = {
    "runtime_locked": "Benchmark 已锁定跟踪参数。",
    "runtime_transport_error": "无法连接跟踪参数服务。",
    "runtime_rejected": "运行时拒绝了参数事务。",
    "runtime_result_mismatch": "运行时返回的参数哈希不一致。",
    "runtime_manifest_mismatch": "运行时参数清单与当前版本不一致。",
    "runtime_invalid_response": "运行时返回的参数数据无效。",
    "revision_conflict": "参数 revision 已变化，请刷新后重试。",
    "constraint_violation": "参数组合不满足跨字段约束。",
    "out_of_range": "参数值超出允许范围。",
    "type_mismatch": "参数值类型不正确。",
    "invalid_draft": "存在尚未修正的参数值。",
    "persistence_prepare_failed": "无法准备参数包持久化。",
    "persistence_failed": "参数已拒绝或无法安全保存。",
    "transaction_rollback_failed": "参数事务回滚未完整完成。",
    "profile_unreadable": "无法读取所选参数文件。",
    "zip_unreadable": "无法读取所选分析包。",
    "schema_mismatch": "参数包格式与当前版本不兼容。",
    "version_mismatch": "参数包版本与当前版本不兼容。",
    "manifest_hash_mismatch": "参数包清单哈希与当前版本不一致。",
    "profile_hash_mismatch": "参数包内容哈希校验失败。",
}
PREVIEW_COMMANDS = {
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
PREVIEW_OPTION_LABELS = {
    "enabled": "预览窗口",
    "show_detections": "检测框",
    "show_active_track": "当前轨迹",
    "show_raw_aim": "原始瞄准向量",
    "show_estimated_aim": "估计瞄准向量",
    "show_predicted_aim": "预测瞄准向量",
    "show_acquisition_range": "目标获取范围",
    "show_performance": "性能遥测",
    "show_benchmark_timestamp": "Benchmark 时间戳",
}
LOCK_STATE_LABELS = {
    "searching": "搜索中",
    "locked": "已锁定",
    "lost": "已丢失",
}
PREVIEW_STATE_LABELS = {
    "disabled": "已关闭",
    "opening": "正在打开",
    "waiting_frame": "等待首帧",
    "rendering": "正在渲染",
    "error": "错误",
}
CAPTURE_FALLBACK_LABELS = {
    "none": "无",
    "cs2_window_not_found_or_invalid": "CS2 窗口未找到或客户区无效",
    "cs2_window_off_selected_output": "CS2 窗口不在所选输出",
}
COMMAND_LABELS = {
    "pause": "暂停",
    "resume": "恢复",
    "shutdown": "关闭",
    "set_target": "目标类型",
    "set_game_sensitivity": "游戏灵敏度",
    "set_tracking_strength": "跟踪强度",
    "set_hotkey_pause": "暂停热键",
    "set_hotkey_resume": "恢复热键",
    "set_hotkey_ct_head": "CT 头部热键",
    "set_hotkey_t_head": "T 头部热键",
    **{command: PREVIEW_OPTION_LABELS[option]
       for option, command in PREVIEW_COMMANDS.items()},
}


def body_aim_height_percent_from_offset(value: Any) -> int:
    try:
        offset = float(value)
    except (TypeError, ValueError, OverflowError) as exc:
        raise ValueError("身体瞄点偏移必须是有限数字") from exc
    if not math.isfinite(offset) or not -0.40 <= offset <= 0.40:
        raise ValueError("身体瞄点偏移必须在 -0.40～0.40 之间")
    percent = int(round((0.5 - offset) * 100.0))
    if not BODY_AIM_HEIGHT_MIN_PERCENT <= percent <= BODY_AIM_HEIGHT_MAX_PERCENT:
        raise ValueError("身体瞄点高度必须在 10%～90% 之间")
    return percent


def body_anchor_offset_from_height_percent(value: Any) -> float:
    text = str(value).strip()
    if re.fullmatch(r"[+-]?\d+", text) is None:
        raise ValueError("身体瞄点高度必须是完整整数")
    percent = int(text, 10)
    if not BODY_AIM_HEIGHT_MIN_PERCENT <= percent <= BODY_AIM_HEIGHT_MAX_PERCENT:
        raise ValueError("身体瞄点高度必须在 10%～90% 之间")
    return round(0.5 - percent / 100.0, 2)


def current_aim_point_label(status: dict[str, Any]) -> str:
    region = str(status.get("active_aim_region", "") or "").casefold()
    try:
        selected_class_id = int(status.get("selected_class_id", -1))
    except (TypeError, ValueError, OverflowError):
        selected_class_id = -1
    if region == "searching" or selected_class_id < 0:
        return "未锁定"
    adaptive = bool(status.get("head_body_adaptive_enabled", False))
    if adaptive:
        return "头部回退" if region == "head_fallback" else "身体优先"
    try:
        body_class_id = int(status.get("body_class_id", -2))
        head_class_id = int(status.get("head_class_id", -3))
    except (TypeError, ValueError, OverflowError):
        body_class_id, head_class_id = -2, -3
    if selected_class_id == head_class_id or region == "head_fallback":
        return "精确头部"
    if selected_class_id == body_class_id or region == "body":
        return "精确身体"
    return "未锁定"


def preview_command_for(option: str) -> str:
    try:
        return PREVIEW_COMMANDS[option]
    except KeyError as exc:
        raise KeyError(f"unknown preview option: {option}") from exc


def lock_state_label(value: str) -> str:
    normalized = str(value or "").casefold()
    return LOCK_STATE_LABELS.get(normalized, str(value or "-"))


def format_preview_telemetry(status: dict[str, Any],
                             default_enabled: bool = False) -> str:
    enabled = bool(status.get("preview_enabled", default_enabled))
    state = str(status.get(
        "preview_state", "opening" if enabled else "disabled") or "").casefold()
    state_label = PREVIEW_STATE_LABELS.get(state, state or "未知")
    fps = float(status.get("preview_fps", 0) or 0)
    published = int(status.get("preview_publish_count", 0) or 0)
    overwritten = int(status.get("preview_overwrite_count", 0) or 0)
    clones = int(status.get("preview_clone_count", 0) or 0)
    error = str(status.get("preview_error", "") or "")
    text = (
        f"状态 {state_label} | 开关 {'已启用' if enabled else '已关闭'}"
        f" | 帧率 {fps:.1f} | 已发布 {published}"
        f" | 已覆盖 {overwritten} | 图像副本 {clones}"
    )
    if error:
        text += f" | 错误 {error}"
    return text


def format_capture_status(status: dict[str, Any]) -> str:
    effective = str(
        status.get("capture_effective_mode")
        or status.get("capture_mode")
        or "-")
    requested = str(status.get("capture_requested_mode") or effective)
    window_found = bool(status.get(
        "capture_window_found", effective == "cs2-window"))
    window_pid = int(status.get("capture_window_pid", 0) or 0)
    output_match = bool(status.get(
        "capture_output_match",
        effective == "cs2-window" or requested == "primary-center"))
    fallback_reason = str(status.get("capture_fallback_reason", "none") or "none")
    config_valid = bool(status.get(
        "capture_config_valid", requested == effective))
    crop_width = int(status.get("capture_crop_width", 0) or 0)
    crop_height = int(status.get("capture_crop_height", 0) or 0)
    output_index = int(status.get("output_index", 0) or 0)
    mailbox_overwrites = int(status.get("mailbox_overwrite_count", 0) or 0)
    dxgi_drops = int(status.get("dxgi_accumulated_drop_count", 0) or 0)
    text = (
        f"{requested} → {effective} · 窗口 "
        f"{'已找到' if window_found else '未找到或无效'} · PID {window_pid}"
        f" · 输出 {'匹配' if output_match else '不匹配'}"
        f" · 配置 {'有效' if config_valid else '无效'}"
    )
    if fallback_reason != "none":
        text += " · 回退 " + CAPTURE_FALLBACK_LABELS.get(
            fallback_reason, fallback_reason)
    return (
        text
        + f" · {crop_width}×{crop_height} · 输出 {output_index}"
        + f" · 覆盖/丢帧 {mailbox_overwrites}/{dxgi_drops}"
    )


def command_label(value: str) -> str:
    return COMMAND_LABELS.get(value, value)


def build_hotkey_triggers() -> tuple[tuple[int, str, bool], ...]:
    keys: list[tuple[int, str, bool]] = [
        (0x04, "Mouse3", True),
        (0x05, "Mouse4", True),
        (0x06, "Mouse5", True),
    ]
    keys.extend((0x70 + index - 1, f"F{index}", True) for index in range(1, 25))
    keys.extend((ord(letter), letter, False) for letter in "ABCDEFGHIJKLMNOPQRSTUVWXYZ")
    keys.extend((ord(number), number, False) for number in "0123456789")
    keys.extend((0x60 + index, f"Numpad{index}", True) for index in range(10))
    keys.extend((
        (0x6B, "NumpadAdd", True),
        (0x6D, "NumpadSubtract", True),
        (0x6A, "NumpadMultiply", True),
        (0x6F, "NumpadDivide", True),
        (0x6E, "NumpadDecimal", True),
        (0x20, "Space", False),
        (0x09, "Tab", False),
        (0x0D, "Enter", False),
        (0x08, "Backspace", False),
        (0x2D, "Insert", False),
        (0x2E, "Delete", False),
        (0x24, "Home", False),
        (0x23, "End", False),
        (0x21, "PageUp", False),
        (0x22, "PageDown", False),
        (0x26, "Up", False),
        (0x28, "Down", False),
        (0x25, "Left", False),
        (0x27, "Right", False),
        (0x14, "CapsLock", False),
    ))
    return tuple(keys)


HOTKEY_TRIGGERS = build_hotkey_triggers()
HOTKEY_TRIGGER_BY_NAME = {
    name.upper(): (virtual_key, name, standalone)
    for virtual_key, name, standalone in HOTKEY_TRIGGERS
}


def filter_hotkey_capture_triggers(
        pressed: list[tuple[int, str, bool]],
        ignored_keys: set[int]) -> list[tuple[int, str, bool]]:
    pressed_keys = {item[0] for item in pressed}
    ignored_keys.intersection_update(pressed_keys)
    return [item for item in pressed if item[0] not in ignored_keys]


def normalize_hotkey(value: str) -> str:
    raw = str(value or "").strip()
    if not raw or raw.lower() == HOTKEY_NONE or raw == "未设置":
        return HOTKEY_NONE
    parts = [part.strip() for part in raw.split("+")]
    if any(not part for part in parts):
        raise ValueError("组合键包含空按键")

    ctrl = alt = shift = False
    trigger: tuple[int, str, bool] | None = None
    seen: set[str] = set()
    for part in parts:
        token = part.upper()
        if token in seen:
            raise ValueError("组合键包含重复按键")
        seen.add(token)
        if token in ("CTRL", "CONTROL"):
            ctrl = True
        elif token == "ALT":
            alt = True
        elif token == "SHIFT":
            shift = True
        elif token in ("WIN", "WINDOWS", "META"):
            raise ValueError("不支持 Windows 键组合")
        elif token in ("MOUSE1", "LBUTTON", "MOUSE2", "RBUTTON"):
            raise ValueError("鼠标左键和右键不能设为热键")
        elif token in ("ESC", "ESCAPE"):
            raise ValueError("Escape 用于取消录制")
        else:
            if trigger is not None:
                raise ValueError("组合键只能有一个非修饰主键")
            trigger = HOTKEY_TRIGGER_BY_NAME.get(token)
            if trigger is None:
                raise ValueError(f"不支持的按键：{part}")
    if trigger is None:
        raise ValueError("必须包含一个非修饰主键")
    virtual_key, name, standalone = trigger
    if not standalone and not (ctrl or alt or shift):
        raise ValueError("字母、数字和导航键必须搭配 Ctrl、Alt 或 Shift")
    if ((alt and virtual_key in (0x09, 0x73)) or
            (ctrl and virtual_key == 0x1B) or
            (ctrl and shift and virtual_key == 0x1B) or
            (ctrl and alt and virtual_key == 0x2E)):
        raise ValueError("该组合键被 Windows 保留")
    prefix = [name for enabled, name in (
        (ctrl, "Ctrl"), (alt, "Alt"), (shift, "Shift")) if enabled]
    return "+".join([*prefix, name])


def validate_hotkey_set(values: dict[str, str]) -> dict[str, str]:
    normalized = {field: normalize_hotkey(values.get(field, HOTKEY_NONE))
                  for field, _, _ in HOTKEY_FIELDS}
    main_keys: dict[str, str] = {}
    for field, label, _ in HOTKEY_FIELDS:
        binding = normalized[field]
        if binding == HOTKEY_NONE:
            continue
        main_key = binding.rsplit("+", 1)[-1].upper()
        if main_key in main_keys:
            raise ValueError(f"{label} 与 {main_keys[main_key]} 使用了相同主键")
        main_keys[main_key] = label
    return normalized


def display_hotkey(value: str) -> str:
    return "未设置" if value == HOTKEY_NONE else value


BENCHMARK_DRAFT_FIELDS = (
    "scenario",
    "target",
    "duration_minutes",
    "map_name",
    "weapon",
    "distance_m",
    "game_fps_cap",
    "resolution",
    "msaa",
    "fsr_profile",
)


def default_benchmark_draft(target: str = "ct_head") -> dict[str, str]:
    target_label = next(
        (label for label, value in BENCHMARK_TARGET_OPTIONS if value == target),
        "CT Head",
    )
    return {
        "scenario": "实战观察",
        "target": target_label,
        "duration_minutes": "30",
        "map_name": "",
        "weapon": "",
        "distance_m": "",
        "game_fps_cap": "100",
        "resolution": "2048x1536",
        "msaa": "4x",
        "fsr_profile": "关闭",
    }


def normalize_benchmark_draft(
    value: Any,
    *,
    target: str = "ct_head",
) -> dict[str, str]:
    result = default_benchmark_draft(target)
    if not isinstance(value, dict):
        return result
    for key in BENCHMARK_DRAFT_FIELDS:
        candidate = value.get(key)
        if isinstance(candidate, str) and len(candidate) <= 256:
            result[key] = candidate
    return result


@dataclass
class PanelSettings:
    target: str = "ct_head"
    game_sensitivity: float = 1.0
    tracking_strength: float = 1.0
    hotkey_pause: str = HOTKEY_NONE
    hotkey_resume: str = HOTKEY_NONE
    hotkey_ct_head: str = HOTKEY_NONE
    hotkey_t_head: str = HOTKEY_NONE
    tracking_profile_path: str = ""
    tracking_profile_sha256: str = ""
    tracking_profile_name: str = "默认参数"
    benchmark_draft: dict[str, str] = field(default_factory=default_benchmark_draft)

    def validate(self) -> "PanelSettings":
        if self.target not in TARGET_OPTIONS:
            self.target = "ct_head"
        self.game_sensitivity = max(0.001, float(self.game_sensitivity))
        self.tracking_strength = min(
            1.5, max(0.5, float(self.tracking_strength)))
        try:
            normalized = validate_hotkey_set({
                field: str(getattr(self, field)) for field, _, _ in HOTKEY_FIELDS
            })
        except ValueError:
            normalized = {field: HOTKEY_NONE for field, _, _ in HOTKEY_FIELDS}
        for field, value in normalized.items():
            setattr(self, field, value)
        self.tracking_profile_path = str(self.tracking_profile_path or "").strip()
        self.tracking_profile_sha256 = str(
            self.tracking_profile_sha256 or "").strip().upper()
        self.tracking_profile_name = str(
            self.tracking_profile_name or "默认参数").strip()[:128]
        if (not self.tracking_profile_name or
                any(ord(character) < 32
                    for character in self.tracking_profile_name)):
            self.tracking_profile_name = "默认参数"
        self.benchmark_draft = normalize_benchmark_draft(
            self.benchmark_draft, target=self.target)
        return self


@dataclass(frozen=True)
class BenchmarkConfiguration:
    scenario: str
    target: str
    duration_sec: int
    map_name: str
    weapon: str
    distance_m: float | None
    game_fps_cap: int
    resolution: str
    msaa: str
    fsr_profile: str
    warmup_sec: int = BENCHMARK_WARMUP_SEC
    game_sensitivity: float = 1.0
    tracking_strength: float = 1.0


def benchmark_choice_value(
    field_name: str,
    raw: str,
    choices: dict[str, str],
) -> str:
    value = str(raw or "").strip()
    if value in choices:
        return choices[value]
    if value in choices.values():
        return value
    raise ValueError(f"{field_name}选项无效：{raw}")


def normalize_benchmark_text(field_name: str, raw: str) -> str:
    original = str(raw or "")
    if any(unicodedata.category(character) == "Cc"
           for character in original):
        raise ValueError(f"{field_name}不能包含控制字符")
    value = original.strip()
    if len(value) > 64:
        raise ValueError(f"{field_name}最多允许64个字符")
    return value


def normalize_benchmark_scenario(raw: str) -> str:
    original = str(raw or "")
    if any(
        unicodedata.category(character) in {"Cc", "Cs"}
        for character in original
    ):
        raise ValueError("测试场景不能包含控制字符")
    value = original.strip()
    if not value:
        raise ValueError("测试场景不能为空")
    if len(value) > MAX_BENCHMARK_SCENARIO_LENGTH:
        raise ValueError(
            f"测试场景最多允许{MAX_BENCHMARK_SCENARIO_LENGTH}个字符"
        )
    return value


def parse_benchmark_int(
    field_name: str,
    raw: str,
    minimum: int,
    maximum: int,
) -> int:
    value = str(raw or "").strip()
    if not re.fullmatch(r"[+-]?\d+", value):
        raise ValueError(f"{field_name}必须为整数")
    parsed = int(value)
    if not minimum <= parsed <= maximum:
        raise ValueError(
            f"{field_name}必须在{minimum}～{maximum}之间")
    return parsed


def parse_benchmark_distance(raw: str) -> float | None:
    value = str(raw or "").strip()
    if not value:
        return None
    try:
        parsed = float(value)
    except ValueError as exc:
        raise ValueError("实际距离必须为数字或留空") from exc
    if not math.isfinite(parsed) or not 0.1 <= parsed <= 500.0:
        raise ValueError("实际距离必须在0.1～500.0 m之间")
    return parsed


def normalize_benchmark_resolution(raw: str) -> str:
    match = re.fullmatch(
        r"\s*(\d+)\s*[xX×]\s*(\d+)\s*", str(raw or ""))
    if match is None:
        raise ValueError("分辨率必须使用宽x高格式")
    width, height = (int(value) for value in match.groups())
    if not 640 <= width <= 7680:
        raise ValueError("分辨率宽度必须在640～7680之间")
    if not 480 <= height <= 4320:
        raise ValueError("分辨率高度必须在480～4320之间")
    return f"{width}x{height}"


def build_benchmark_configuration(
    *,
    scenario: str,
    target: str,
    duration_minutes: str,
    map_name: str,
    weapon: str,
    distance_m: str,
    game_fps_cap: str,
    resolution: str,
    msaa: str,
    fsr_profile: str,
) -> BenchmarkConfiguration:
    duration = parse_benchmark_int(
        "测试时长", duration_minutes, 1, 30)
    return BenchmarkConfiguration(
        scenario=normalize_benchmark_scenario(scenario),
        target=benchmark_choice_value(
            "目标阵营", target, BENCHMARK_TARGET_BY_LABEL),
        duration_sec=duration * 60,
        map_name=normalize_benchmark_text("地图", map_name),
        weapon=normalize_benchmark_text("武器", weapon),
        distance_m=parse_benchmark_distance(distance_m),
        game_fps_cap=parse_benchmark_int(
            "游戏FPS上限", game_fps_cap, 30, 1000),
        resolution=normalize_benchmark_resolution(resolution),
        msaa=benchmark_choice_value(
            "MSAA", msaa, BENCHMARK_MSAA_BY_LABEL),
        fsr_profile=benchmark_choice_value(
            "FSR", fsr_profile, BENCHMARK_FSR_BY_LABEL),
    )


def validate_benchmark_result_directory(
    raw_path: str | os.PathLike[str],
    version_root: Path | None = None,
) -> Path:
    value = str(raw_path or "").strip()
    if not value or value == "-":
        raise ValueError("当前没有可打开的 Benchmark 结果目录")
    root = Path(
        version_root if version_root is not None else BENCHMARK_VERSION_ROOT
    ).expanduser().resolve(strict=True)
    candidate = Path(value).expanduser().resolve(strict=True)
    if not candidate.is_dir():
        raise ValueError(f"Benchmark 结果路径不是目录：{candidate}")
    try:
        candidate.relative_to(root)
    except ValueError as exc:
        raise ValueError(
            f"Benchmark 结果目录必须位于 {root} 内") from exc
    if candidate == root:
        raise ValueError("必须选择具体的 Benchmark 运行目录")
    return candidate


def validate_benchmark_runtime_status(status: dict[str, Any]) -> None:
    validate_runtime_status(status)
    if not status.get("ok") or not status.get("running"):
        raise RuntimeError("AIMe尚未处于可用运行状态")
    if status.get("paused"):
        raise RuntimeError("AIMe处于暂停状态")
    if status.get("tracking_trace_recording"):
        raise RuntimeError("已有Trace或Benchmark正在运行")
    game_sensitivity = float(status.get("game_sensitivity", 0.0) or 0.0)
    tracking_strength = float(status.get("tracking_strength", 0.0) or 0.0)
    if abs(game_sensitivity - 1.0) > 1e-4:
        raise RuntimeError(
            f"游戏灵敏度必须为1.000，当前为{game_sensitivity:.3f}")
    if abs(tracking_strength - 1.0) > 1e-4:
        raise RuntimeError(
            f"跟踪强度必须为1.000，当前为{tracking_strength:.3f}")


def build_benchmark_command(
    python_executable: Path,
    benchmark_script: Path,
    configuration: BenchmarkConfiguration,
    session_id: str,
    report_root: Path = BENCHMARK_REPORT_ROOT,
) -> list[str]:
    command = [
        str(python_executable),
        str(benchmark_script),
        "--scenario", configuration.scenario,
        "--target", configuration.target,
        "--duration-sec", str(configuration.duration_sec),
        "--warmup-sec", str(configuration.warmup_sec),
        "--map-name", configuration.map_name,
        "--weapon", configuration.weapon,
        "--game-fps-cap", str(configuration.game_fps_cap),
        "--resolution", configuration.resolution,
        "--msaa", configuration.msaa,
        "--fsr-profile", configuration.fsr_profile,
        "--game-sensitivity", f"{configuration.game_sensitivity:.3f}",
        "--tracking-strength", f"{configuration.tracking_strength:.3f}",
        "--distance", "unspecified",
        "--fire-state", "unspecified",
        "--benchmark-session-owner", "control_panel",
        "--benchmark-session-id", session_id,
        "--report-root", str(report_root),
    ]
    if configuration.distance_m is not None:
        command.extend(("--distance-m", f"{configuration.distance_m:g}"))
    return command


def benchmark_option_label(
    options: tuple[tuple[str, str], ...],
    value: Any,
) -> str:
    normalized = str(value or "")
    return next(
        (label for label, option_value in options
         if option_value == normalized),
        normalized,
    )


def format_benchmark_running_configuration(
    configuration: dict[str, Any],
) -> str:
    scenario = str(configuration.get("scenario", "") or "-")
    target = str(
        configuration.get("resolved_target")
        or configuration.get("target")
        or "-"
    )
    try:
        duration_sec = max(
            0.0, float(configuration.get("duration_sec", 0.0) or 0.0)
        )
        duration = (
            f"{duration_sec / 60.0:g} 分钟"
            if duration_sec > 0.0 else "-"
        )
    except (TypeError, ValueError, OverflowError):
        duration = "-"
    map_name = str(configuration.get("map_name", "") or "-")
    weapon = str(configuration.get("weapon", "") or "-")
    distance_m = configuration.get("distance_m")
    distance = "-" if distance_m is None else f"{distance_m} m"
    return (
        f"场景 {scenario} | 目标 {target} | 时长 {duration} | "
        f"地图 {map_name} | 武器 {weapon} | 距离 {distance}"
    )


def benchmark_nonnegative_int(value: Any) -> int:
    try:
        return max(0, int(value or 0))
    except (TypeError, ValueError, OverflowError):
        return 0


def format_benchmark_duration(value: Any) -> str:
    try:
        seconds = max(0.0, float(value or 0.0))
    except (TypeError, ValueError, OverflowError):
        return "-"
    rounded = int(round(seconds))
    minutes, remainder = divmod(rounded, 60)
    if minutes and remainder:
        return f"{minutes} 分 {remainder} 秒"
    if minutes:
        return f"{minutes} 分"
    return f"{remainder} 秒"


def benchmark_verdict_label(value: Any) -> str:
    normalized = str(value or "").upper()
    if not normalized:
        return "-"
    return BENCHMARK_VERDICT_LABELS.get(normalized, str(value))


def benchmark_result_label(value: Any) -> str:
    if not isinstance(value, dict):
        return "-"
    label = benchmark_verdict_label(value.get("status"))
    errors = value.get("errors", [])
    if label == "失败" and isinstance(errors, list) and errors:
        return f"{label}：{errors[0]}"
    return label


@dataclass
class NumericEditState:
    confirmed_value: float
    minimum: float
    maximum: float | None = None
    editing: bool = False
    revision: int = 0
    pending_revision: int | None = None
    pending_value: float | None = None

    def begin_edit(self) -> None:
        if self.pending_revision is not None:
            self.revision += 1
            self.pending_revision = None
            self.pending_value = None
        self.editing = True

    def prepare_commit(self, raw: str) -> tuple[int, float]:
        try:
            value = float(raw)
        except ValueError as exc:
            raise ValueError("请输入完整的数字") from exc
        if value < self.minimum or (
                self.maximum is not None and value > self.maximum):
            if self.maximum is None:
                raise ValueError(f"数值必须不小于 {self.minimum:g}")
            raise ValueError(
                f"数值必须在 {self.minimum:g}～{self.maximum:g} 之间")
        self.revision += 1
        self.pending_revision = self.revision
        self.pending_value = value
        self.editing = False
        return self.revision, value

    def accept(self, revision: int, value: float) -> bool:
        if revision != self.revision or revision != self.pending_revision:
            return False
        self.confirmed_value = value
        self.pending_revision = None
        self.pending_value = None
        self.editing = False
        return True

    def reject(self, revision: int) -> bool:
        if revision != self.revision or revision != self.pending_revision:
            return False
        self.pending_revision = None
        self.pending_value = None
        self.editing = False
        return True

    def cancel(self) -> float:
        self.revision += 1
        self.pending_revision = None
        self.pending_value = None
        self.editing = False
        return self.confirmed_value

    def sync_runtime(self, value: float) -> bool:
        if self.editing or self.pending_revision is not None:
            return False
        self.confirmed_value = value
        return True

    def force_confirm(self, value: float) -> None:
        self.revision += 1
        self.confirmed_value = value
        self.pending_revision = None
        self.pending_value = None
        self.editing = False


PanelTrackingValue = bool | int | float


def tracking_effective_module(definition: dict[str, Any]) -> str:
    if bool(definition.get("read_only")):
        return "fixed_contract"
    return str(definition.get("module", ""))


def tracking_parameter_value_text(
    definition: dict[str, Any], value: PanelTrackingValue,
) -> str:
    parameter_type = str(definition.get("type", ""))
    if parameter_type == "boolean":
        return "开启" if bool(value) else "关闭"
    if parameter_type == "integer":
        return str(int(value))
    return format(float(value), ".12g")


TRACKING_UNIT_LABELS = {
    "probability": "概率",
    "normalized_cost": "归一化代价",
    "px": "像素",
    "ratio": "比例",
    "px^2/s^3": "像素²/秒³",
    "ms": "毫秒",
    "observations": "次观测",
    "steps": "步",
    "px/s": "像素/秒",
    "rad/s": "弧度/秒",
    "counts/s": "计数/秒",
    "counts/s^2": "计数/秒²",
    "commands": "条命令",
    "reference_px": "参考像素",
    "desktop_px/model_px": "桌面像素/模型像素",
    "boolean": "布尔",
    "process_px": "处理像素",
    "features": "特征点",
    "cells": "网格单元",
    "cells_per_axis": "每轴网格数",
    "features_per_cell": "每格特征数",
    "degrees": "度",
    "frames": "帧",
    "nis": "NIS",
    "(px/s)^2": "（像素/秒）²",
}


def tracking_unit_text(definition: dict[str, Any]) -> str:
    raw_unit = str(definition.get("unit", "") or "")
    return TRACKING_UNIT_LABELS.get(raw_unit, raw_unit or "-")


def parse_tracking_parameter_text(
    definition: dict[str, Any], raw: str,
) -> PanelTrackingValue:
    text = str(raw).strip()
    if not text or any(ord(character) < 32 for character in text):
        raise ValueError("参数值不能为空或包含控制字符")
    parameter_type = str(definition.get("type", ""))
    if parameter_type == "boolean":
        normalized = text.casefold()
        if normalized in {"开启", "true", "1"}:
            value: PanelTrackingValue = True
        elif normalized in {"关闭", "false", "0"}:
            value = False
        else:
            raise ValueError("布尔参数只能为开启或关闭")
    elif parameter_type == "integer":
        if re.fullmatch(r"[+-]?\d+", text) is None:
            raise ValueError("请输入完整的整数")
        value = int(text, 10)
    elif parameter_type == "float":
        try:
            value = float(text)
        except ValueError as exc:
            raise ValueError("请输入完整的数字") from exc
        if not math.isfinite(value):
            raise ValueError("参数值必须是有限数字")
    else:
        raise ValueError("参数类型不受支持")

    if parameter_type != "boolean":
        minimum = definition.get("min")
        maximum = definition.get("max")
        if minimum is not None and value < minimum:
            raise ValueError(f"参数值不能小于 {minimum:g}")
        if maximum is not None and value > maximum:
            raise ValueError(f"参数值不能大于 {maximum:g}")
    return value


def tracking_profile_from_parameters(
    manifest: TrackingParameterManifest,
    parameters: dict[str, PanelTrackingValue],
    *,
    source_name: str,
) -> ValidatedTrackingProfile:
    template = build_default_tracking_profile(manifest)
    document = template.document()
    document["parameters"] = dict(parameters)
    document["profile_sha256"] = tracking_profile_sha256(
        document["parameters"], manifest)
    return validate_tracking_profile_document(
        document, manifest, source_name=source_name)


@dataclass
class TrackingParameterEditModel:
    manifest: TrackingParameterManifest
    runtime_revision: int = 0
    runtime_profile_sha256: str = ""
    runtime_parameters: dict[str, PanelTrackingValue] = field(
        default_factory=dict)
    draft_parameters: dict[str, PanelTrackingValue] = field(
        default_factory=dict)
    dirty_names: set[str] = field(default_factory=set)
    invalid_values: dict[str, str] = field(default_factory=dict)
    locked: bool = False
    lock: dict[str, Any] | None = None
    definitions_by_name: dict[str, dict[str, Any]] = field(
        init=False, default_factory=dict)

    def __post_init__(self) -> None:
        self.definitions_by_name = {
            str(definition["name"]): definition
            for definition in self.manifest.definitions
        }
        defaults = build_default_tracking_profile(self.manifest).parameters
        self.runtime_parameters = dict(defaults)
        self.draft_parameters = dict(defaults)
        self.runtime_profile_sha256 = tracking_profile_sha256(
            defaults, self.manifest)

    @property
    def pending_names(self) -> set[str]:
        return self.dirty_names | set(self.invalid_values)

    @property
    def pending_count(self) -> int:
        return len(self.pending_names)

    def _refresh_dirty(self) -> None:
        self.dirty_names = {
            name for name, value in self.draft_parameters.items()
            if value != self.runtime_parameters.get(name)
        }

    @staticmethod
    def _recalculate_derived(
        parameters: dict[str, PanelTrackingValue],
    ) -> None:
        if {
            "gmc.grid_size", "gmc.features_per_cell", "gmc.max_features",
        }.issubset(parameters):
            grid_size = int(parameters["gmc.grid_size"])
            features_per_cell = int(parameters["gmc.features_per_cell"])
            parameters["gmc.max_features"] = (
                grid_size * grid_size * features_per_cell)

    def load_runtime_response(
        self,
        response: dict[str, Any],
        *,
        preserve_pending: bool = True,
    ) -> None:
        if response.get("ok") is not True:
            raise TrackingProfileError(
                "runtime_rejected", "运行时拒绝读取跟踪参数")
        if response.get("manifest_sha256") != self.manifest.sha256:
            raise TrackingProfileError(
                "runtime_manifest_mismatch", "运行时参数清单不匹配")
        revision = response.get("revision")
        parameters = response.get("parameters")
        if type(revision) is not int or revision < 1 or not isinstance(
            parameters, dict
        ):
            raise TrackingProfileError(
                "runtime_invalid_response", "运行时参数快照缺失")
        profile = tracking_profile_from_parameters(
            self.manifest,
            dict(parameters),
            source_name="运行时参数",
        )
        if response.get("profile_sha256") != profile.profile_sha256:
            raise TrackingProfileError(
                "runtime_invalid_response", "运行时参数哈希不一致")

        pending = self.pending_names if preserve_pending else set()
        if not preserve_pending:
            self.dirty_names.clear()
            self.invalid_values.clear()
        self.runtime_revision = revision
        self.runtime_profile_sha256 = profile.profile_sha256
        self.runtime_parameters = dict(profile.parameters)
        for name, value in profile.parameters.items():
            if name not in pending:
                self.draft_parameters[name] = value
        self.locked = bool(response.get("locked"))
        lock = response.get("lock")
        self.lock = dict(lock) if isinstance(lock, dict) else None
        self._refresh_dirty()

    def set_parameter_text(self, name: str, raw: str) -> None:
        definition = self.definitions_by_name[name]
        if bool(definition.get("read_only")):
            raise ValueError("固定契约参数不可修改")
        try:
            value = parse_tracking_parameter_text(definition, raw)
        except ValueError:
            self.invalid_values[name] = str(raw)
            raise
        self.invalid_values.pop(name, None)
        self.draft_parameters[name] = value
        self._recalculate_derived(self.draft_parameters)
        self._refresh_dirty()

    def display_text(self, name: str) -> str:
        if name in self.invalid_values:
            return self.invalid_values[name]
        return tracking_parameter_value_text(
            self.definitions_by_name[name], self.draft_parameters[name])

    def status_text(self, name: str) -> str:
        if bool(self.definitions_by_name[name].get("read_only")):
            return "只读"
        if name in self.invalid_values:
            return "错误"
        if name in self.dirty_names:
            return "待应用"
        return "已应用"

    def cancel(self) -> None:
        self.draft_parameters = dict(self.runtime_parameters)
        self.dirty_names.clear()
        self.invalid_values.clear()

    def profile(self, *, source_name: str) -> ValidatedTrackingProfile:
        if self.invalid_values:
            raise TrackingProfileError(
                "invalid_draft", "存在尚未修正的参数值")
        return tracking_profile_from_parameters(
            self.manifest,
            self.draft_parameters,
            source_name=source_name,
        )

    def runtime_profile(self, *, source_name: str) -> ValidatedTrackingProfile:
        return tracking_profile_from_parameters(
            self.manifest,
            self.runtime_parameters,
            source_name=source_name,
        )

    def parameters_for_reset(
        self, module: str | None,
    ) -> dict[str, PanelTrackingValue]:
        defaults = build_default_tracking_profile(self.manifest).parameters
        result = dict(self.draft_parameters)
        for definition in self.manifest.definitions:
            name = str(definition["name"])
            if bool(definition.get("read_only")):
                continue
            if module is None or tracking_effective_module(definition) == module:
                result[name] = defaults[name]
        self._recalculate_derived(result)
        return result


def panel_settings_from_dict(data: dict[str, Any]) -> PanelSettings:
    migrated = dict(data)
    if ("hotkey_pause" not in migrated and
            "hotkey_pause_toggle" in migrated):
        migrated["hotkey_pause"] = migrated["hotkey_pause_toggle"]
    return PanelSettings(**{
        key: migrated[key]
        for key in asdict(PanelSettings()) if key in migrated
    }).validate()


@dataclass(frozen=True)
class SettingsInitializationResult:
    settings: PanelSettings
    migrated: bool
    used_default_fallback: bool
    notice: str
    error: str


def _strict_v122_settings_document(
    settings_path: Path,
    expected_profile_path: Path,
) -> dict[str, Any]:
    try:
        document = parse_json_bytes(
            settings_path.read_bytes(), settings_path.name
        )
    except OSError as exc:
        raise TrackingProfileError(
            "migration_settings_unreadable",
            f"V1.22 settings.json cannot be read: {exc}",
        ) from exc
    if not isinstance(document, dict):
        raise TrackingProfileError(
            "migration_settings_invalid", "V1.22 settings.json must be an object"
        )
    required = {
        "target", "game_sensitivity", "tracking_strength",
        "hotkey_pause", "hotkey_resume", "hotkey_ct_head", "hotkey_t_head",
        "tracking_profile_path", "tracking_profile_sha256",
        "tracking_profile_name", "benchmark_draft",
    }
    missing = sorted(required - set(document))
    if missing:
        raise TrackingProfileError(
            "migration_settings_missing",
            f"V1.22 settings.json is missing: {missing[0]}",
        )
    target = document["target"]
    if type(target) is not str or target not in TARGET_OPTIONS:
        raise TrackingProfileError(
            "migration_settings_invalid", "V1.22 target is invalid"
        )
    for name in ("game_sensitivity", "tracking_strength"):
        value = document[name]
        if type(value) not in (int, float) or not math.isfinite(float(value)):
            raise TrackingProfileError(
                "migration_settings_invalid", f"V1.22 {name} is invalid"
            )
    game_sensitivity = float(document["game_sensitivity"])
    tracking_strength = float(document["tracking_strength"])
    if game_sensitivity < 0.001 or not 0.5 <= tracking_strength <= 1.5:
        raise TrackingProfileError(
            "migration_settings_invalid",
            "V1.22 sensitivity/tracking strength is outside its range",
        )
    try:
        hotkeys = validate_hotkey_set({
            field: str(document[field]) for field, _label, _command in HOTKEY_FIELDS
        })
    except ValueError as exc:
        raise TrackingProfileError(
            "migration_settings_invalid", f"V1.22 hotkeys are invalid: {exc}"
        ) from exc
    benchmark_draft = document["benchmark_draft"]
    if not isinstance(benchmark_draft, dict) or any(
        field not in benchmark_draft or type(benchmark_draft[field]) is not str
        or len(benchmark_draft[field]) > 256
        for field in BENCHMARK_DRAFT_FIELDS
    ):
        raise TrackingProfileError(
            "migration_settings_invalid", "V1.22 benchmark_draft is incomplete"
        )
    raw_profile_path = document["tracking_profile_path"]
    if type(raw_profile_path) is not str or not raw_profile_path.strip():
        raise TrackingProfileError(
            "migration_settings_invalid", "V1.22 tracking profile path is invalid"
        )
    actual_profile_path = os.path.normcase(os.path.abspath(raw_profile_path))
    expected_path = os.path.normcase(os.path.abspath(expected_profile_path))
    if actual_profile_path != expected_path:
        raise TrackingProfileError(
            "migration_profile_path_mismatch",
            "V1.22 settings.json does not point to the approved active profile",
        )
    profile_sha256 = document["tracking_profile_sha256"]
    if type(profile_sha256) is not str or re.fullmatch(
        r"[0-9A-Fa-f]{64}", profile_sha256
    ) is None:
        raise TrackingProfileError(
            "migration_settings_invalid", "V1.22 profile SHA-256 is invalid"
        )
    profile_name = document["tracking_profile_name"]
    if (type(profile_name) is not str or not profile_name.strip()
            or len(profile_name.strip()) > 128
            or any(ord(character) < 32 for character in profile_name)):
        raise TrackingProfileError(
            "migration_settings_invalid", "V1.22 profile name is invalid"
        )
    return {
        "target": target,
        "game_sensitivity": game_sensitivity,
        "tracking_strength": tracking_strength,
        **hotkeys,
        "tracking_profile_path": raw_profile_path,
        "tracking_profile_sha256": profile_sha256.upper(),
        "tracking_profile_name": profile_name.strip(),
        "benchmark_draft": dict(benchmark_draft),
    }


def initialize_v123_settings(
    *,
    settings_path: Path,
    active_profile_path: Path,
    v123_manifest: TrackingParameterManifest,
    v122_settings_path: Path = V122_SETTINGS_PATH,
    v122_profile_path: Path = V122_ACTIVE_PROFILE_PATH,
    v122_manifest_path: Path = V122_TRACKING_MANIFEST_PATH,
) -> SettingsInitializationResult:
    if settings_path.exists():
        try:
            document = parse_json_bytes(settings_path.read_bytes(), settings_path.name)
            if not isinstance(document, dict):
                raise TrackingProfileError(
                    "settings_invalid", "V1.23 settings.json must be an object"
                )
            return SettingsInitializationResult(
                panel_settings_from_dict(document), False, False, "", ""
            )
        except (OSError, TrackingProfileError, TypeError, ValueError) as exc:
            return SettingsInitializationResult(
                PanelSettings().validate(), False, False, "",
                f"V1.23 settings.json 无法读取，且不会重复迁移 V1.22：{exc}",
            )

    if not v122_settings_path.exists() and not v122_profile_path.exists():
        default_profile = build_default_tracking_profile(v123_manifest)
        next_settings = persist_tracking_profile_settings_transaction(
            default_profile,
            active_profile_path=active_profile_path,
            settings_path=settings_path,
            settings_document=asdict(PanelSettings().validate()),
            profile_name="默认参数",
        )
        return SettingsInitializationResult(
            panel_settings_from_dict(next_settings), False, False, "", ""
        )

    try:
        source_settings = _strict_v122_settings_document(
            v122_settings_path, v122_profile_path
        )
        v122_manifest = load_v122_tracking_manifest(v122_manifest_path)
        v122_profile = load_v122_tracking_profile(
            v122_profile_path, v122_manifest
        )
        if source_settings["tracking_profile_sha256"] != v122_profile.profile_sha256:
            raise TrackingProfileError(
                "migration_profile_hash_mismatch",
                "V1.22 settings/profile SHA-256 does not match",
            )
        migrated_profile = migrate_v122_tracking_profile(
            v122_profile_path, v122_manifest_path, v123_manifest
        )
        inherited = {
            key: source_settings[key]
            for key in (
                "target", "game_sensitivity", "tracking_strength",
                "hotkey_pause", "hotkey_resume", "hotkey_ct_head",
                "hotkey_t_head", "benchmark_draft",
            )
        }
        suffix = "（V1.23迁移）"
        source_name = source_settings["tracking_profile_name"]
        migrated_name = source_name[:128 - len(suffix)] + suffix
        next_settings = persist_tracking_profile_settings_transaction(
            migrated_profile,
            active_profile_path=active_profile_path,
            settings_path=settings_path,
            settings_document=inherited,
            profile_name=migrated_name,
        )
        return SettingsInitializationResult(
            panel_settings_from_dict(next_settings), True, False,
            "已从 V1.22 当前活动 Profile 完成一次性 V1.23 迁移。", "",
        )
    except (OSError, TrackingProfileError, TypeError, ValueError) as exc:
        migration_error = f"V1.22 Profile 迁移失败：{exc}"
        try:
            default_profile = build_default_tracking_profile(v123_manifest)
            fallback = asdict(PanelSettings().validate())
            next_settings = persist_tracking_profile_settings_transaction(
                default_profile,
                active_profile_path=active_profile_path,
                settings_path=settings_path,
                settings_document=fallback,
                profile_name="默认参数",
            )
            return SettingsInitializationResult(
                panel_settings_from_dict(next_settings), False, True, "",
                migration_error + "；已完整写入 V1.23 默认 Profile。",
            )
        except (OSError, TrackingProfileError, TypeError, ValueError) as fallback_exc:
            return SettingsInitializationResult(
                PanelSettings().validate(), False, True, "",
                migration_error + f"；默认 Profile 写入也失败：{fallback_exc}",
            )


def select_poll_interval_ms(benchmark_mode: bool, window_state: str) -> int:
    if benchmark_mode:
        return BENCHMARK_POLL_INTERVAL_MS
    if window_state == "iconic":
        return MINIMIZED_POLL_INTERVAL_MS
    return VISIBLE_POLL_INTERVAL_MS


@dataclass(frozen=True)
class RuntimePaths:
    tool_dir: Path
    root_dir: Path
    shared_dir: Path
    executable: Path
    version_id: str
    data_dir: Path


class ControlClient:
    def __init__(self, port: int = CONTROL_PORT) -> None:
        self.port = port

    def request_payload(
        self,
        payload: dict[str, Any],
        timeout: float = SOCKET_TIMEOUT_SEC,
    ) -> tuple[dict[str, Any] | None, str | None]:
        if not isinstance(payload, dict):
            return None, "控制请求不是 JSON 对象"
        try:
            encoded = (
                json.dumps(
                    payload,
                    ensure_ascii=False,
                    separators=(",", ":"),
                    allow_nan=False,
                ) + "\n"
            ).encode("utf-8")
        except (TypeError, ValueError) as exc:
            return None, f"控制请求无法序列化: {exc}"
        if len(encoded) - 1 > MAX_CONTROL_REQUEST_BYTES:
            return None, "控制请求超过大小限制"
        try:
            with socket.create_connection(("127.0.0.1", self.port), timeout=timeout) as sock:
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
                        return None, "控制响应超过大小限制"
                    if b"\n" in chunk:
                        break
            raw = b"".join(chunks).split(b"\n", 1)[0].decode("utf-8")
            response = json.loads(raw or "{}")
            if not isinstance(response, dict):
                return None, "控制响应不是 JSON 对象"
            return response, None
        except OSError as exc:
            return None, str(exc)
        except (UnicodeDecodeError, json.JSONDecodeError) as exc:
            return None, f"非法控制响应: {exc}"

    def request(self, command: str, value: Any = None, timeout: float = SOCKET_TIMEOUT_SEC) -> tuple[dict[str, Any] | None, str | None]:
        payload: dict[str, Any] = {"command": command}
        if value is not None:
            payload["value"] = value
        return self.request_payload(payload, timeout)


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
    if os.environ.get("AIME_VERSION"):
        return sanitize_version_id(os.environ["AIME_VERSION"])
    for directory in ancestors_inclusive(tool_dir):
        version_file = directory / "VERSION.json"
        if version_file.exists():
            try:
                value = str(json.loads(version_file.read_text(encoding="utf-8")).get("version", "")).strip()
                if value:
                    return sanitize_version_id(value)
            except (OSError, json.JSONDecodeError):
                pass
        if directory.name.lower().startswith("v") and any(ch.isdigit() for ch in directory.name):
            return sanitize_version_id(directory.name)
    return sanitize_version_id(tool_dir.parent.name)


def find_executable(candidates: Iterable[Path]) -> Path | None:
    if os.environ.get("AIME_EXE"):
        explicit = Path(os.environ["AIME_EXE"]).expanduser().resolve()
        if explicit.is_file():
            return explicit
    relatives = (
        Path("AIMe.exe"), Path("bin/AIMe.exe"), Path("Release/AIMe.exe"),
        Path("x64/Release/AIMe.exe"), Path("build/Release/AIMe.exe"),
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
        for relative in relatives:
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


def write_text_atomic(path: Path, text: str) -> None:
    tracking_atomic_write_text(path, text)


class AIMeControlPanel:
    def __init__(self) -> None:
        self.paths = resolve_paths()
        self.settings_path = self.paths.data_dir / "settings.json"
        self.log_path = self.paths.data_dir / "panel.log"
        self.tracking_manifest: TrackingParameterManifest = load_tracking_manifest(
            resolve_tracking_manifest_path(self.paths.tool_dir))
        self.tracking_edits = TrackingParameterEditModel(
            self.tracking_manifest)
        self.tracking_definitions_by_module = {
            module: tuple(
                definition for definition in self.tracking_manifest.definitions
                if tracking_effective_module(definition) == module
            )
            for module, _label in TRACKING_MODULES
        }
        self.active_tracking_profile_path = (
            self.paths.data_dir / "AIMeTrackingProfile.json")
        self.startup_settings_notice = ""
        self.startup_settings_error = ""
        self.settings = self.load_settings()
        self.client = ControlClient()
        self.process: subprocess.Popen[str] | None = None
        self.benchmark_process: subprocess.Popen[Any] | None = None
        self.benchmark_operation_inflight = False
        self.benchmark_session_id: str | None = None
        self.benchmark_session_active = False
        self.benchmark_session_owner = ""
        self.benchmark_session_pid = 0
        self.benchmark_session_authorized = False
        self.benchmark_session_poll_inflight = False
        self.benchmark_session_read_error = ""
        self.benchmark_authorization_error = ""
        self.benchmark_last_session_snapshot: dict[str, Any] | None = None
        self.benchmark_projected_configuration = ""
        self.benchmark_stop_request_pending = False
        self.benchmark_target_touched = False
        self.owns_process = False
        self.connected = False
        self.paused = False
        self.closing = False
        self.poll_inflight = False
        self.operation_inflight = False
        self.tracking_poll_inflight = False
        self.tracking_operation_inflight = False
        self.tracking_selected_module = TRACKING_MODULES[0][0]
        self.tracking_selected_parameter = ""
        self.tracking_programmatic_module_selection = ""
        self.tracking_programmatic_parameter_selection = ""
        self.tracking_tree_refreshing = False
        self.tracking_editor_loading = False
        self.other_features_syncing = False
        self.body_height_editing = False
        self.tracking_reset_window: Toplevel | None = None
        self.benchmark_mode = False
        self.status_syncing = False
        self.numeric_edits = {
            "game_sensitivity": NumericEditState(
                self.settings.game_sensitivity, 0.001),
            "tracking_strength": NumericEditState(
                self.settings.tracking_strength, 0.5, 1.5),
        }
        self.ui_queue: queue.Queue[tuple[str, Any]] = queue.Queue()
        self.debounce_ids: dict[str, str] = {}
        self.hotkey_capture_window: Toplevel | None = None
        self.hotkey_capture_after: str | None = None
        self.hotkey_capture_field: str | None = None
        self.hotkey_capture_ready = False
        self.hotkey_capture_ignored_keys: set[int] = set()
        self.hotkey_capture_text: StringVar | None = None

        self.root = Tk()
        self.root.title(f"AIMe 控制面板 · {self.paths.version_id}")
        self.root.geometry("1120x860")
        self.root.minsize(900, 720)
        self.root.protocol("WM_DELETE_WINDOW", self.on_close)
        self.hotkey_capture_text = StringVar(master=self.root, value="")

        self.connection_text = StringVar(value="未连接")
        self.runtime_text = StringVar(value="-")
        self.performance_text = StringVar(value="-")
        self.tracking_text = StringVar(value="-")
        self.latency_text = StringVar(value="-")
        self.capture_text = StringVar(value="-")
        self.optimization_text = StringVar(value="-")
        self.error_text = StringVar(value="-")
        self.pause_text = StringVar(value="暂停")
        self.tracking_revision_text = StringVar(value="-")
        self.tracking_profile_text = StringVar(
            value=self.settings.tracking_profile_name or "默认参数")
        self.tracking_lock_text = StringVar(value="未连接")
        self.tracking_pending_text = StringVar(value="0")
        self.tracking_operation_text = StringVar(value="等待连接")
        self.tracking_selected_parameter_text = StringVar(value="未选择参数")
        self.tracking_editor_value_var = StringVar(value="")
        default_body_height = body_aim_height_percent_from_offset(
            self.tracking_edits.runtime_parameters[BODY_ANCHOR_OFFSET_PARAMETER])
        self.head_body_adaptive_var = BooleanVar(
            value=bool(self.tracking_edits.runtime_parameters[
                HEAD_BODY_ADAPTIVE_PARAMETER]))
        self.body_aim_height_var = StringVar(value=str(default_body_height))
        self.body_aim_height_scale_var = DoubleVar(value=default_body_height)
        self.current_aim_point_text = StringVar(value="未锁定")

        self.target_var = StringVar(value=self.settings.target)
        self.game_sensitivity_var = StringVar(
            value=f"{self.settings.game_sensitivity:.3f}")
        self.tracking_strength_var = StringVar(
            value=f"{self.settings.tracking_strength:.3f}")
        self.conf_text = StringVar(value="解码 0.25 / 低置信度 0.30 / 高置信度 0.60")
        self.nms_text = StringVar(value="关闭（端到端模型）")
        self.preview_vars = {
            option: BooleanVar(value=(option != "enabled"))
            for option in PREVIEW_COMMANDS
        }
        self.preview_vars["enabled"].set(False)
        self.preview_vars["show_benchmark_timestamp"].set(False)
        self.preview_telemetry_text = StringVar(
            value=format_preview_telemetry({"preview_state": "disabled"}))
        self.hotkey_vars = {
            field: StringVar(value=display_hotkey(str(getattr(self.settings, field))))
            for field, _, _ in HOTKEY_FIELDS
        }
        benchmark_draft = normalize_benchmark_draft(
            self.settings.benchmark_draft, target=self.settings.target)
        self.benchmark_scenario_var = StringVar(
            value=benchmark_draft["scenario"])
        self.benchmark_target_var = StringVar(value=benchmark_draft["target"])
        self.benchmark_duration_var = StringVar(
            value=benchmark_draft["duration_minutes"])
        self.benchmark_map_var = StringVar(value=benchmark_draft["map_name"])
        self.benchmark_weapon_var = StringVar(value=benchmark_draft["weapon"])
        self.benchmark_distance_var = StringVar(value=benchmark_draft["distance_m"])
        self.benchmark_fps_var = StringVar(value=benchmark_draft["game_fps_cap"])
        self.benchmark_resolution_var = StringVar(
            value=benchmark_draft["resolution"])
        self.benchmark_msaa_var = StringVar(value=benchmark_draft["msaa"])
        self.benchmark_fsr_var = StringVar(value=benchmark_draft["fsr_profile"])
        self.benchmark_stage_text = StringVar(value="空闲")
        self.benchmark_progress_text = StringVar(value="0.0%")
        self.benchmark_elapsed_text = StringVar(value="0 秒")
        self.benchmark_remaining_text = StringVar(value="-")
        self.benchmark_output_text = StringVar(value="-")
        self.benchmark_running_configuration_text = StringVar(value="-")
        self.benchmark_trace_count_text = StringVar(value="0")
        self.benchmark_raw_input_count_text = StringVar(value="0")
        self.benchmark_acquisition_count_text = StringVar(value="0")
        self.benchmark_distance_count_text = StringVar(
            value="远 0 / 中 0 / 近 0")
        self.benchmark_mouse_left_text = StringVar(value="未知")
        self.benchmark_result_status_text = StringVar(value="-")
        self.benchmark_result_config_text = StringVar(value="-")
        self.benchmark_result_data_text = StringVar(value="-")
        self.benchmark_result_performance_text = StringVar(value="-")
        self.benchmark_result_tracking_text = StringVar(value="-")

        self.build_ui()
        self.bind_events()
        self.append_log(f"工具目录: {self.paths.tool_dir}")
        self.append_log(f"AIMe.exe: {self.paths.executable}")
        self.append_log(f"共享目录: {self.paths.shared_dir}")
        self.append_log(f"数据目录: {self.paths.data_dir}")
        if self.startup_settings_notice:
            self.append_log(self.startup_settings_notice)
        if self.startup_settings_error:
            self.append_log(self.startup_settings_error)
            error_text = self.startup_settings_error
            self.root.after(
                0,
                lambda: messagebox.showerror("V1.23 配置迁移", error_text),
            )

        self.root.after(100, self.drain_queue)
        self.root.after(25, self.poll_benchmark_session)
        self.root.after(150, self.attach_or_start)
        self.root.after(300, self.poll_tracking_parameters)
        self.root.after(VISIBLE_POLL_INTERVAL_MS, self.poll_status)

    def build_ui(self) -> None:
        self.root.columnconfigure(0, weight=1)
        self.root.rowconfigure(1, weight=1)

        status = ttk.LabelFrame(self.root, text="状态概览", padding=12)
        status.grid(row=0, column=0, sticky="ew", padx=12, pady=(12, 6))
        status.columnconfigure(1, weight=1)
        status.columnconfigure(3, weight=1)
        labels = [
            ("连接", self.connection_text), ("运行环境", self.runtime_text),
            ("性能", self.performance_text), ("跟踪", self.tracking_text),
            ("时延", self.latency_text), ("采集", self.capture_text),
            ("GPU 优化", self.optimization_text), ("错误", self.error_text),
        ]
        for index, (name, variable) in enumerate(labels):
            row = index // 2
            column = (index % 2) * 2
            ttk.Label(status, text=name).grid(
                row=row, column=column, sticky="nw", padx=(0, 8), pady=2)
            ttk.Label(status, textvariable=variable, wraplength=340).grid(
                row=row, column=column + 1, sticky="w", pady=2)

        notebook = ttk.Notebook(self.root)
        notebook.grid(row=1, column=0, sticky="nsew", padx=12, pady=(6, 12))
        self.notebook = notebook
        page_names = (
            "运行与状态", "实时预览", "跟踪诊断", "Benchmark", "热键与日志")
        pages = {name: ttk.Frame(notebook, padding=8) for name in page_names}
        for name, page in pages.items():
            page.columnconfigure(0, weight=1)
            page.rowconfigure(0, weight=1)
            notebook.add(page, text=name)

        pages["运行与状态"].rowconfigure(0, weight=0)
        pages["运行与状态"].rowconfigure(1, weight=1)
        controls = ttk.LabelFrame(pages["运行与状态"], text="运行控制", padding=12)
        controls.grid(row=0, column=0, sticky="ew")
        for column in range(7):
            controls.columnconfigure(column, weight=1)
        self.start_button = ttk.Button(controls, text="启动", command=self.start_aimer)
        self.stop_button = ttk.Button(controls, text="停止", command=self.stop_aimer)
        self.pause_button = ttk.Button(controls, textvariable=self.pause_text, command=self.toggle_pause)
        self.restart_button = ttk.Button(controls, text="重新启动", command=self.restart_aimer)
        self.refresh_button = ttk.Button(controls, text="刷新", command=lambda: self.request_status(force=True))
        self.default_button = ttk.Button(controls, text="恢复默认值", command=self.restore_defaults)
        for index, button in enumerate((self.start_button, self.stop_button, self.pause_button,
                                        self.restart_button, self.refresh_button, self.default_button)):
            button.grid(row=0, column=index, sticky="ew", padx=3, pady=(0, 10))
        ttk.Label(controls, text="目标类型").grid(row=1, column=0, sticky="w")
        self.target_combo = ttk.Combobox(
            controls, state="readonly", values=TARGET_OPTIONS, textvariable=self.target_var)
        self.target_combo.grid(row=1, column=1, sticky="ew", padx=(0, 8))
        ttk.Label(controls, text="游戏灵敏度").grid(row=1, column=2, sticky="w")
        self.game_sensitivity_entry = ttk.Entry(controls, textvariable=self.game_sensitivity_var)
        self.game_sensitivity_entry.grid(row=1, column=3, sticky="ew", padx=(0, 8))
        ttk.Label(controls, text="推理后端").grid(row=1, column=4, sticky="w")
        ttk.Label(controls, text="TensorRT RTX 混合 FP16/FP32（固定）").grid(
            row=1, column=5, sticky="w")
        ttk.Label(controls, text="跟踪强度").grid(row=2, column=0, sticky="w", pady=(10, 0))
        self.tracking_strength_entry = ttk.Entry(controls, textvariable=self.tracking_strength_var)
        self.tracking_strength_entry.grid(row=2, column=1, sticky="ew", padx=(0, 8), pady=(10, 0))
        self.build_other_features(pages["运行与状态"])
        self.build_preview_page(pages["实时预览"])
        self.build_diagnostics_page(pages["跟踪诊断"])
        self.build_benchmark_page(pages["Benchmark"])
        pages["热键与日志"].rowconfigure(1, weight=1)
        self.build_hotkeys_page(pages["热键与日志"])
        self.build_logs_page(pages["热键与日志"])
        self.update_buttons()

    def build_other_features(self, parent: ttk.Frame) -> None:
        features = ttk.LabelFrame(parent, text="其它功能", padding=12)
        features.grid(row=1, column=0, sticky="new", pady=(8, 0))
        features.columnconfigure(1, weight=1)
        self.other_features_frame = features

        self.head_body_adaptive_checkbutton = ttk.Checkbutton(
            features,
            text="头身自适应",
            variable=self.head_body_adaptive_var,
            command=self.commit_head_body_adaptive,
        )
        self.head_body_adaptive_checkbutton.grid(
            row=0, column=0, sticky="w", padx=(0, 12))
        ttk.Label(
            features,
            text="身体框优先；同一目标身体框不可用时切换到头框",
        ).grid(row=0, column=1, columnspan=3, sticky="w")

        ttk.Label(features, text="身体瞄点高度（自上而下）").grid(
            row=1, column=0, sticky="w", pady=(14, 0))
        self.body_aim_height_scale = ttk.Scale(
            features,
            from_=BODY_AIM_HEIGHT_MIN_PERCENT,
            to=BODY_AIM_HEIGHT_MAX_PERCENT,
            orient="horizontal",
            variable=self.body_aim_height_scale_var,
            command=self.on_body_height_scale_changed,
        )
        self.body_aim_height_scale.grid(
            row=1, column=1, sticky="ew", padx=(0, 10), pady=(14, 0))
        self.body_aim_height_spinbox = ttk.Spinbox(
            features,
            from_=BODY_AIM_HEIGHT_MIN_PERCENT,
            to=BODY_AIM_HEIGHT_MAX_PERCENT,
            increment=1,
            textvariable=self.body_aim_height_var,
            width=5,
        )
        self.body_aim_height_spinbox.grid(
            row=1, column=2, sticky="e", pady=(14, 0))
        ttk.Label(features, text="%").grid(
            row=1, column=3, sticky="w", padx=(4, 0), pady=(14, 0))
        ttk.Label(
            features,
            text="默认 28%：胸部偏上，不到脖子；仅作用于身体框",
        ).grid(row=2, column=1, columnspan=3, sticky="w", pady=(4, 0))
        ttk.Separator(features, orient="horizontal").grid(
            row=3, column=0, columnspan=4, sticky="ew", pady=(14, 10))
        ttk.Label(features, text="当前瞄点").grid(row=4, column=0, sticky="w")
        ttk.Label(features, textvariable=self.current_aim_point_text).grid(
            row=4, column=1, columnspan=3, sticky="w")

        self.body_aim_height_scale.bind(
            "<ButtonPress-1>", self.begin_body_height_scale_drag)
        self.body_aim_height_scale.bind(
            "<ButtonRelease-1>", self.commit_body_height_scale_drag)
        self.body_aim_height_spinbox.bind(
            "<FocusIn>", self.begin_body_height_spinbox_edit)
        self.body_aim_height_spinbox.bind(
            "<Return>", self.commit_body_height_spinbox_edit)
        self.body_aim_height_spinbox.bind(
            "<FocusOut>", self.commit_body_height_spinbox_edit)
        self.body_aim_height_spinbox.bind(
            "<Escape>", self.cancel_body_height_edit)

    def build_preview_page(self, parent: ttk.Frame) -> None:
        parent.columnconfigure(0, weight=1)
        parent.rowconfigure(1, weight=1)
        options = ttk.LabelFrame(parent, text="实时检测与跟踪预览", padding=12)
        options.grid(row=0, column=0, sticky="ew", pady=(0, 8))
        labels = (
            ("enabled", "启用预览窗口"),
            ("show_detections", "显示检测框"),
            ("show_active_track", "显示当前轨迹"),
            ("show_raw_aim", "显示原始瞄准向量"),
            ("show_estimated_aim", "显示估计瞄准向量"),
            ("show_predicted_aim", "显示预测瞄准向量"),
            ("show_acquisition_range", "显示目标获取范围"),
            ("show_performance", "显示性能遥测"),
            ("show_benchmark_timestamp", "显示 Benchmark 时间戳"),
        )
        self.preview_checkbuttons: list[ttk.Checkbutton] = []
        for row, (option, label) in enumerate(labels):
            button = ttk.Checkbutton(
                options, text=label, variable=self.preview_vars[option],
                command=lambda selected=option: self.on_preview_option_changed(selected),
            )
            button.grid(row=row, column=0, sticky="w", pady=2)
            self.preview_checkbuttons.append(button)
        telemetry = ttk.LabelFrame(parent, text="预览遥测", padding=12)
        telemetry.grid(row=1, column=0, sticky="nsew")
        telemetry.columnconfigure(0, weight=1)
        ttk.Label(telemetry, textvariable=self.preview_telemetry_text,
                  justify="left", anchor="nw", wraplength=760).grid(
                      row=0, column=0, sticky="nw")

    def build_hotkeys_page(self, parent: ttk.Frame) -> None:
        hotkeys = ttk.LabelFrame(parent, text="全局热键", padding=12)
        hotkeys.grid(row=0, column=0, sticky="nsew")
        for column in range(4):
            hotkeys.columnconfigure(column, weight=1, uniform="hotkey")
        self.hotkey_action_buttons = []
        for column, (field, label, _command) in enumerate(HOTKEY_FIELDS):
            card = ttk.Frame(hotkeys, padding=(6, 2))
            card.grid(row=0, column=column, sticky="nsew", padx=3)
            card.columnconfigure(0, weight=1)
            card.columnconfigure(1, weight=1)
            ttk.Label(card, text=label, anchor="center").grid(
                row=0, column=0, columnspan=2, sticky="ew", pady=(0, 4))
            ttk.Entry(card, textvariable=self.hotkey_vars[field], state="readonly",
                      justify="center").grid(row=1, column=0, columnspan=2,
                                              sticky="ew", pady=(0, 5))
            record_button = ttk.Button(
                card, text="录制",
                command=lambda selected=field: self.begin_hotkey_capture(selected))
            record_button.grid(row=2, column=0, sticky="ew", padx=(0, 3))
            clear_button = ttk.Button(
                card, text="清除",
                command=lambda selected=field: self.set_hotkey_value(selected, HOTKEY_NONE))
            clear_button.grid(row=2, column=1, sticky="ew", padx=(3, 0))
            self.hotkey_action_buttons.extend((record_button, clear_button))

    def build_diagnostics_page(self, parent: ttk.Frame) -> None:
        parent.columnconfigure(0, weight=1)
        # The notebook gives every page row 0 a grow weight before this page
        # is built. Keep the status header compact and give the table the
        # available vertical space instead.
        parent.rowconfigure(0, weight=0)
        parent.rowconfigure(1, weight=1)

        header = ttk.LabelFrame(parent, text="跟踪参数状态", padding=10)
        header.grid(row=0, column=0, sticky="ew", pady=(0, 8))
        for column in range(4):
            header.columnconfigure(column, weight=1 if column % 2 else 0)
        status_fields = (
            ("当前版本号", self.tracking_revision_text),
            ("当前参数包", self.tracking_profile_text),
            ("锁定状态", self.tracking_lock_text),
            ("待应用数量", self.tracking_pending_text),
        )
        for index, (label, variable) in enumerate(status_fields):
            row = index // 2
            column = (index % 2) * 2
            ttk.Label(header, text=label).grid(
                row=row, column=column, sticky="w", padx=(0, 6))
            ttk.Label(header, textvariable=variable).grid(
                row=row, column=column + 1, sticky="w", padx=(0, 12))

        actions = ttk.Frame(header)
        actions.grid(row=2, column=0, columnspan=4, sticky="ew", pady=(8, 0))
        for column in range(3):
            actions.columnconfigure(column, weight=0, uniform="tracking-action")
        self.tracking_import_button = ttk.Button(
            actions, text="导入参数",
            command=lambda: self.select_tracking_import(False))
        self.tracking_import_analysis_button = ttk.Button(
            actions, text="导入分析包",
            command=lambda: self.select_tracking_import(True))
        self.tracking_export_button = ttk.Button(
            actions, text="导出参数", command=self.export_tracking_parameters)
        self.tracking_apply_button = ttk.Button(
            actions, text="应用更改", command=self.apply_tracking_changes)
        self.tracking_cancel_button = ttk.Button(
            actions, text="取消更改", command=self.cancel_tracking_changes)
        self.tracking_reset_button = ttk.Button(
            actions, text="恢复默认", command=self.show_tracking_reset_dialog)
        self.tracking_action_buttons = (
            self.tracking_import_button,
            self.tracking_import_analysis_button,
            self.tracking_export_button,
            self.tracking_apply_button,
            self.tracking_cancel_button,
            self.tracking_reset_button,
        )
        self.tracking_action_frame = actions
        self.tracking_action_columns = 0
        actions.bind("<Configure>", self.reflow_tracking_actions, add="+")
        self.reflow_tracking_actions()
        ttk.Label(header, text="置信度（只读）").grid(
            row=3, column=0, sticky="w", pady=(8, 0), padx=(0, 6))
        ttk.Label(header, textvariable=self.conf_text).grid(
            row=3, column=1, columnspan=3, sticky="w", pady=(8, 0))
        ttk.Label(header, text="外部 NMS（只读）").grid(
            row=4, column=0, sticky="w", pady=(4, 0), padx=(0, 6))
        ttk.Label(header, textvariable=self.nms_text).grid(
            row=4, column=1, columnspan=3, sticky="w", pady=(4, 0))

        content = ttk.Panedwindow(parent, orient="horizontal")
        content.grid(row=1, column=0, sticky="nsew")
        navigation = ttk.Frame(content, padding=(0, 0, 8, 0))
        parameters = ttk.Frame(content)
        content.add(navigation, weight=0)
        content.add(parameters, weight=1)

        navigation.columnconfigure(0, weight=1)
        navigation.columnconfigure(1, weight=0)
        navigation.rowconfigure(1, weight=1)
        ttk.Label(navigation, text="参数模块").grid(
            row=0, column=0, sticky="w", pady=(0, 6))
        self.tracking_module_tree = ttk.Treeview(
            navigation, show="tree", selectmode="browse", height=18)
        self.tracking_module_tree.grid(row=1, column=0, sticky="nsew")
        self.tracking_module_tree.column("#0", width=150, minwidth=130)
        module_scrollbar = ttk.Scrollbar(
            navigation, orient="vertical", command=self.tracking_module_tree.yview)
        module_scrollbar.grid(row=1, column=1, sticky="ns")
        self.tracking_module_tree.configure(yscrollcommand=module_scrollbar.set)
        for module, label in TRACKING_MODULES:
            count = len(self.tracking_definitions_by_module[module])
            self.tracking_module_tree.insert(
                "", "end", iid=module, text=f"{label}  {count}")

        parameters.columnconfigure(0, weight=1)
        parameters.rowconfigure(0, weight=1)
        self.tracking_parameter_tree = ttk.Treeview(
            parameters,
            columns=("parameter", "value", "unit", "status"),
            show="headings",
            selectmode="browse",
        )
        self.tracking_parameter_tree.heading("parameter", text="参数")
        self.tracking_parameter_tree.heading("value", text="当前值")
        self.tracking_parameter_tree.heading("unit", text="单位")
        self.tracking_parameter_tree.heading("status", text="状态")
        self.tracking_parameter_tree.column(
            "parameter", width=190, minwidth=150, stretch=True)
        self.tracking_parameter_tree.column(
            "value", width=80, minwidth=65, stretch=True)
        self.tracking_parameter_tree.column(
            "unit", width=65, minwidth=50, stretch=True)
        self.tracking_parameter_tree.column(
            "status", width=60, minwidth=55, stretch=False, anchor="center")
        self.tracking_parameter_tree.tag_configure(
            "pending", foreground="#9A6700")
        self.tracking_parameter_tree.tag_configure(
            "error", foreground="#B42318")
        self.tracking_parameter_tree.tag_configure(
            "readonly", foreground="#667085")
        parameter_scrollbar = ttk.Scrollbar(
            parameters, orient="vertical",
            command=self.tracking_parameter_tree.yview)
        self.tracking_parameter_tree.configure(
            yscrollcommand=parameter_scrollbar.set)
        self.tracking_parameter_tree.grid(row=0, column=0, sticky="nsew")
        parameter_scrollbar.grid(row=0, column=1, sticky="ns")

        editor = ttk.Frame(parameters, padding=(0, 8, 0, 0))
        editor.grid(row=1, column=0, columnspan=2, sticky="ew")
        editor.columnconfigure(1, weight=1)
        ttk.Label(
            editor,
            textvariable=self.tracking_selected_parameter_text,
            width=26,
            wraplength=220,
            justify="left",
            anchor="w",
        ).grid(row=0, column=0, sticky="ew", padx=(0, 8))
        self.tracking_editor_entry = ttk.Entry(
            editor, textvariable=self.tracking_editor_value_var)
        self.tracking_editor_entry.grid(
            row=0, column=1, sticky="ew", padx=(0, 8))
        self.tracking_stage_button = ttk.Button(
            editor, text="暂存修改", command=self.commit_tracking_editor)
        self.tracking_stage_button.grid(row=0, column=2, sticky="e")
        ttk.Label(
            editor,
            textvariable=self.tracking_operation_text,
            anchor="w",
            wraplength=480,
        ).grid(row=1, column=0, columnspan=3, sticky="ew", pady=(6, 0))

        self.tracking_module_tree.bind(
            "<<TreeviewSelect>>", self.on_tracking_module_selected)
        self.tracking_parameter_tree.bind(
            "<<TreeviewSelect>>", self.on_tracking_parameter_selected)
        self.tracking_editor_entry.bind(
            "<Return>", lambda _event: self.commit_tracking_editor())
        self.tracking_editor_entry.bind(
            "<Escape>", lambda _event: self.load_tracking_editor())
        first_module = TRACKING_MODULES[0][0]
        self.select_tracking_module_programmatically(first_module)
        self.refresh_tracking_parameter_table()

    def reflow_tracking_actions(self, _event: Any = None) -> None:
        """Keep the six actions reachable at the minimum size and compact at wide sizes."""
        actions = getattr(self, "tracking_action_frame", None)
        buttons = getattr(self, "tracking_action_buttons", ())
        if actions is None or not buttons:
            return
        available_width = actions.winfo_width()
        columns = 3 if available_width >= 960 else 2
        if available_width <= 1 and self.tracking_action_columns:
            return
        if columns == self.tracking_action_columns:
            return
        self.tracking_action_columns = columns
        for column in range(3):
            actions.columnconfigure(
                column,
                weight=1 if column < columns else 0,
                uniform="tracking-action",
            )
        row_count = (len(buttons) + columns - 1) // columns
        for index, button in enumerate(buttons):
            row = index // columns
            button.grid(
                row=row,
                column=index % columns,
                sticky="ew",
                padx=3,
                pady=(0, 4 if row < row_count - 1 else 0),
            )

    def tracking_display_label(self, definition: dict[str, Any]) -> str:
        name = str(definition.get("name", ""))
        suffix = name.split(".", 1)[-1]
        tokens = suffix.split("_")
        translated = [
            TRACKING_PARAMETER_TOKEN_LABELS.get(token, token)
            for token in tokens
        ]
        if all(token in TRACKING_PARAMETER_TOKEN_LABELS for token in tokens):
            module = tracking_effective_module(definition)
            return f"{TRACKING_MODULE_LABELS.get(module, '参数')}：{'·'.join(translated)}"
        label = str(definition.get("label_zh", "") or "").strip()
        return label or "参数"

    def select_tracking_module_programmatically(self, module: str) -> None:
        selection = self.tracking_module_tree.selection()
        if selection and str(selection[0]) == module:
            self.tracking_programmatic_module_selection = ""
        else:
            self.tracking_programmatic_module_selection = module
            self.tracking_module_tree.selection_set(module)
        self.tracking_module_tree.focus(module)

    def select_tracking_parameter_programmatically(self, name: str) -> None:
        selection = self.tracking_parameter_tree.selection()
        if selection and str(selection[0]) == name:
            self.tracking_programmatic_parameter_selection = ""
        else:
            self.tracking_programmatic_parameter_selection = name
            self.tracking_parameter_tree.selection_set(name)
        self.tracking_parameter_tree.focus(name)

    def consume_programmatic_tracking_selection(
        self,
        attribute: str,
        selected: str,
    ) -> bool:
        expected = str(getattr(self, attribute, "") or "")
        if not expected:
            return False
        setattr(self, attribute, "")
        return expected == selected

    def update_tracking_parameter_row(self, name: str) -> None:
        if not hasattr(self, "tracking_parameter_tree"):
            return
        definition = self.tracking_edits.definitions_by_name.get(name)
        if definition is None or not self.tracking_parameter_tree.exists(name):
            return
        status = self.tracking_edits.status_text(name)
        tag = {
            "待应用": "pending",
            "错误": "error",
            "只读": "readonly",
        }.get(status, "")
        self.tracking_parameter_tree.item(
            name,
            values=(
                self.tracking_display_label(definition),
                self.tracking_edits.display_text(name),
                tracking_unit_text(definition),
                status,
            ),
            tags=((tag,) if tag else ()),
        )
        self.update_tracking_parameter_status()

    def refresh_tracking_parameter_table(self) -> None:
        if not hasattr(self, "tracking_parameter_tree"):
            return
        selected = self.tracking_selected_parameter
        self.tracking_tree_refreshing = True
        try:
            for item in self.tracking_parameter_tree.get_children():
                self.tracking_parameter_tree.delete(item)
            definitions = self.tracking_definitions_by_module.get(
                self.tracking_selected_module, ())
            for definition in definitions:
                name = str(definition["name"])
                status = self.tracking_edits.status_text(name)
                tag = {
                    "待应用": "pending",
                    "错误": "error",
                    "只读": "readonly",
                }.get(status, "")
                tags = (tag,) if tag else ()
                self.tracking_parameter_tree.insert(
                    "", "end", iid=name,
                    values=(
                        self.tracking_display_label(definition),
                        self.tracking_edits.display_text(name),
                        tracking_unit_text(definition),
                        status,
                    ),
                    tags=tags,
                )
            if selected in {
                str(definition["name"]) for definition in definitions
            }:
                self.tracking_selected_parameter = selected
                self.select_tracking_parameter_programmatically(selected)
            elif definitions:
                self.tracking_selected_parameter = str(definitions[0]["name"])
                self.select_tracking_parameter_programmatically(
                    self.tracking_selected_parameter)
            else:
                self.tracking_selected_parameter = ""
        finally:
            self.tracking_tree_refreshing = False
        self.load_tracking_editor()
        self.update_tracking_parameter_status()

    def update_tracking_parameter_status(self) -> None:
        self.tracking_revision_text.set(
            str(self.tracking_edits.runtime_revision)
            if self.tracking_edits.runtime_revision > 0 else "-")
        profile_name = self.settings.tracking_profile_name or "默认参数"
        if self.tracking_edits.runtime_profile_sha256:
            if self.tracking_edits.runtime_profile_sha256 == (
                build_default_tracking_profile(
                    self.tracking_manifest).profile_sha256
            ):
                profile_name = "默认参数"
        self.tracking_profile_text.set(profile_name)
        if not self.connected:
            self.tracking_lock_text.set("未连接")
        elif self.tracking_edits.locked or self.benchmark_controls_locked():
            self.tracking_lock_text.set("已锁定")
        else:
            self.tracking_lock_text.set("未锁定")
        self.tracking_pending_text.set(str(self.tracking_edits.pending_count))

    def on_tracking_module_selected(self, _event: Any = None) -> None:
        if self.tracking_tree_refreshing:
            return
        selection = self.tracking_module_tree.selection()
        if not selection:
            return
        selected = str(selection[0])
        current = self.tracking_selected_module
        if selected == current:
            self.consume_programmatic_tracking_selection(
                "tracking_programmatic_module_selection", selected)
            return
        if self.consume_programmatic_tracking_selection(
            "tracking_programmatic_module_selection", selected
        ):
            return
        if not self.commit_tracking_editor(silent=True):
            self.select_tracking_module_programmatically(current)
            self.tracking_editor_entry.focus_set()
            return
        self.tracking_selected_module = selected
        self.refresh_tracking_parameter_table()

    def on_tracking_parameter_selected(self, _event: Any = None) -> None:
        if self.tracking_tree_refreshing:
            return
        selection = self.tracking_parameter_tree.selection()
        if not selection:
            return
        selected = str(selection[0])
        current = self.tracking_selected_parameter
        if selected == current:
            self.consume_programmatic_tracking_selection(
                "tracking_programmatic_parameter_selection", selected)
            return
        if self.consume_programmatic_tracking_selection(
            "tracking_programmatic_parameter_selection", selected
        ):
            return
        if not self.commit_tracking_editor(silent=True):
            self.select_tracking_parameter_programmatically(current)
            self.tracking_editor_entry.focus_set()
            return
        self.tracking_selected_parameter = selected
        self.load_tracking_editor()

    def load_tracking_editor(self) -> None:
        name = self.tracking_selected_parameter
        definition = self.tracking_edits.definitions_by_name.get(name)
        self.tracking_editor_loading = True
        try:
            if definition is None:
                self.tracking_selected_parameter_text.set("未选择参数")
                self.tracking_editor_value_var.set("")
                self.tracking_editor_entry.configure(state="disabled")
                return
            self.tracking_selected_parameter_text.set(
                self.tracking_display_label(definition))
            self.tracking_editor_value_var.set(
                self.tracking_edits.display_text(name))
            if bool(definition.get("read_only")):
                self.tracking_editor_entry.configure(state="readonly")
            else:
                self.tracking_editor_entry.configure(
                    state="normal" if self.tracking_editing_allowed()
                    else "disabled")
        finally:
            self.tracking_editor_loading = False

    def tracking_editing_allowed(self) -> bool:
        return bool(
            self.connected
            and not self.benchmark_controls_locked()
            and not self.tracking_edits.locked
            and not self.tracking_operation_inflight
        )

    def commit_tracking_editor(self, silent: bool = False) -> bool:
        if self.tracking_editor_loading:
            return True
        name = self.tracking_selected_parameter
        definition = self.tracking_edits.definitions_by_name.get(name)
        if definition is None or bool(definition.get("read_only")):
            return True
        raw = self.tracking_editor_value_var.get()
        try:
            normalized = parse_tracking_parameter_text(definition, raw)
        except ValueError:
            if not self.tracking_editing_allowed():
                return False
            try:
                self.tracking_edits.set_parameter_text(name, raw)
            except ValueError as exc:
                self.tracking_operation_text.set(f"参数错误：{exc}")
                self.update_tracking_parameter_row(name)
                self.update_buttons()
                self.tracking_editor_entry.focus_set()
                return False
            raise AssertionError("invalid tracking value unexpectedly accepted")
        if (
            name not in self.tracking_edits.invalid_values
            and normalized == self.tracking_edits.draft_parameters.get(name)
        ):
            return True
        if not self.tracking_editing_allowed():
            return False
        try:
            self.tracking_edits.set_parameter_text(name, raw)
        except ValueError as exc:
            self.tracking_operation_text.set(f"参数错误：{exc}")
            self.update_tracking_parameter_row(name)
            self.update_buttons()
            self.tracking_editor_entry.focus_set()
            return False
        self.tracking_operation_text.set("修改已暂存，应用更改后写入运行时。")
        self.update_tracking_parameter_row(name)
        self.update_buttons()
        return True

    def cancel_tracking_changes(self) -> None:
        if self.benchmark_controls_locked() or self.tracking_edits.locked:
            return
        self.tracking_edits.cancel()
        self.tracking_operation_text.set("已取消未应用的修改。")
        self.refresh_tracking_parameter_table()
        self.update_buttons()

    def tracking_error_text(self, error: BaseException) -> str:
        code = str(getattr(error, "code", "") or "")
        return TRACKING_PROFILE_ERROR_LABELS.get(
            code, "参数操作失败，请检查运行状态和参数包。")

    def tracking_runtime_snapshot_payload(
        self,
        response: dict[str, Any],
        profile: ValidatedTrackingProfile,
    ) -> dict[str, Any]:
        snapshot = dict(response)
        snapshot["parameters"] = dict(profile.parameters)
        snapshot["profile_sha256"] = profile.profile_sha256
        snapshot["manifest_sha256"] = profile.manifest_sha256
        return snapshot

    def build_benchmark_page(self, parent: ttk.Frame) -> None:
        parent.columnconfigure(0, weight=1, uniform="benchmark")
        parent.columnconfigure(1, weight=1, uniform="benchmark")
        parent.rowconfigure(0, weight=1)

        left = ttk.Frame(parent)
        right = ttk.Frame(parent)
        left.grid(row=0, column=0, sticky="nsew", padx=(0, 4))
        right.grid(row=0, column=1, sticky="nsew", padx=(4, 0))
        left.columnconfigure(0, weight=1)
        right.columnconfigure(0, weight=1)
        right.rowconfigure(0, weight=1)

        settings = ttk.LabelFrame(left, text="测试设置", padding=10)
        settings.grid(row=0, column=0, sticky="nsew")
        settings.columnconfigure(1, weight=1)
        self.benchmark_input_widgets: list[Any] = []

        def add_field(row: int, label: str, widget: Any) -> None:
            ttk.Label(settings, text=label).grid(
                row=row, column=0, sticky="w", padx=(0, 8), pady=2)
            widget.grid(row=row, column=1, sticky="ew", pady=2)
            self.benchmark_input_widgets.append(widget)

        self.benchmark_scenario_entry = ttk.Entry(
            settings, textvariable=self.benchmark_scenario_var)
        add_field(0, "测试场景", self.benchmark_scenario_entry)
        self.benchmark_target_combo = ttk.Combobox(
            settings,
            state="readonly",
            values=tuple(label for label, _ in BENCHMARK_TARGET_OPTIONS),
            textvariable=self.benchmark_target_var,
        )
        add_field(1, "目标阵营", self.benchmark_target_combo)
        self.benchmark_duration_spinbox = ttk.Spinbox(
            settings,
            from_=1,
            to=30,
            increment=1,
            textvariable=self.benchmark_duration_var,
        )
        add_field(2, "测试时长（分钟）", self.benchmark_duration_spinbox)
        ttk.Label(settings, text="预热时间").grid(
            row=3, column=0, sticky="w", padx=(0, 8), pady=2)
        ttk.Label(settings, text="10 秒（固定）").grid(
            row=3, column=1, sticky="w", pady=2)
        self.benchmark_map_entry = ttk.Entry(
            settings, textvariable=self.benchmark_map_var)
        add_field(4, "地图", self.benchmark_map_entry)
        self.benchmark_weapon_entry = ttk.Entry(
            settings, textvariable=self.benchmark_weapon_var)
        add_field(5, "武器", self.benchmark_weapon_entry)
        self.benchmark_distance_spinbox = ttk.Spinbox(
            settings,
            from_=0.1,
            to=500.0,
            increment=0.1,
            textvariable=self.benchmark_distance_var,
        )
        add_field(6, "实际距离（m，可空）", self.benchmark_distance_spinbox)
        self.benchmark_fps_spinbox = ttk.Spinbox(
            settings,
            from_=30,
            to=1000,
            increment=1,
            textvariable=self.benchmark_fps_var,
        )
        add_field(7, "游戏FPS上限", self.benchmark_fps_spinbox)
        self.benchmark_resolution_entry = ttk.Entry(
            settings, textvariable=self.benchmark_resolution_var)
        add_field(8, "分辨率", self.benchmark_resolution_entry)
        self.benchmark_msaa_combo = ttk.Combobox(
            settings,
            state="readonly",
            values=tuple(label for label, _ in BENCHMARK_MSAA_OPTIONS),
            textvariable=self.benchmark_msaa_var,
        )
        add_field(9, "MSAA", self.benchmark_msaa_combo)
        self.benchmark_fsr_combo = ttk.Combobox(
            settings,
            state="readonly",
            values=tuple(label for label, _ in BENCHMARK_FSR_OPTIONS),
            textvariable=self.benchmark_fsr_var,
        )
        add_field(10, "FSR", self.benchmark_fsr_combo)
        ttk.Label(settings, text="游戏灵敏度").grid(
            row=11, column=0, sticky="w", padx=(0, 8), pady=2)
        ttk.Label(settings, text="1.000（固定）").grid(
            row=11, column=1, sticky="w", pady=2)
        ttk.Label(settings, text="跟踪强度").grid(
            row=12, column=0, sticky="w", padx=(0, 8), pady=2)
        ttk.Label(settings, text="1.000（固定）").grid(
            row=12, column=1, sticky="w", pady=2)

        status = ttk.LabelFrame(right, text="运行状态", padding=10)
        status.grid(row=0, column=0, sticky="nsew")
        status.columnconfigure(1, weight=1)
        controls = ttk.Frame(status)
        controls.grid(row=0, column=0, columnspan=2, sticky="ew", pady=(0, 8))
        controls.columnconfigure(0, weight=1)
        controls.columnconfigure(1, weight=1)
        self.benchmark_start_button = ttk.Button(
            controls, text="开始 Benchmark", command=self.start_benchmark)
        self.benchmark_stop_button = ttk.Button(
            controls, text="停止并生成报告", command=self.stop_benchmark)
        self.benchmark_start_button.grid(
            row=0, column=0, sticky="ew", padx=(0, 3))
        self.benchmark_stop_button.grid(
            row=0, column=1, sticky="ew", padx=(3, 0))

        status_rows = (
            ("阶段", self.benchmark_stage_text),
            ("进度", self.benchmark_progress_text),
            ("已用时间", self.benchmark_elapsed_text),
            ("剩余时间", self.benchmark_remaining_text),
            ("输出目录", self.benchmark_output_text),
            ("当前运行配置", self.benchmark_running_configuration_text),
            ("Tracking Trace", self.benchmark_trace_count_text),
            ("Acquisition Trace", self.benchmark_acquisition_count_text),
            ("Raw Input", self.benchmark_raw_input_count_text),
            ("距离计数", self.benchmark_distance_count_text),
            ("鼠标左键", self.benchmark_mouse_left_text),
        )
        for row, (label, variable) in enumerate(status_rows, start=1):
            ttk.Label(status, text=label).grid(
                row=row, column=0, sticky="nw", padx=(0, 8), pady=2)
            ttk.Label(
                status,
                textvariable=variable,
                wraplength=330,
                justify="left",
            ).grid(row=row, column=1, sticky="w", pady=2)
        self.benchmark_progress_bar = ttk.Progressbar(
            status, mode="determinate", maximum=100.0, value=0.0)
        self.benchmark_progress_bar.grid(
            row=len(status_rows) + 1, column=0, columnspan=2,
            sticky="ew", pady=(6, 0))

        results = ttk.LabelFrame(right, text="测试结果", padding=10)
        results.grid(row=1, column=0, sticky="ew", pady=(8, 0))
        results.columnconfigure(1, weight=1)
        result_rows = (
            ("最终状态", self.benchmark_result_status_text),
            ("配置一致性", self.benchmark_result_config_text),
            ("数据充分性", self.benchmark_result_data_text),
            ("性能", self.benchmark_result_performance_text),
            ("跟踪质量", self.benchmark_result_tracking_text),
        )
        for row, (label, variable) in enumerate(result_rows):
            ttk.Label(results, text=label).grid(
                row=row, column=0, sticky="w", padx=(0, 8), pady=2)
            ttk.Label(results, textvariable=variable).grid(
                row=row, column=1, sticky="w", pady=2)
        actions = ttk.Frame(results)
        actions.grid(
            row=len(result_rows), column=0, columnspan=2,
            sticky="ew", pady=(8, 0))
        actions.columnconfigure(0, weight=1)
        actions.columnconfigure(1, weight=1)
        self.benchmark_open_dir_button = ttk.Button(
            actions, text="打开结果目录", command=self.open_benchmark_directory)
        self.benchmark_open_summary_button = ttk.Button(
            actions, text="打开 summary.md", command=self.open_benchmark_summary)
        self.benchmark_open_dir_button.grid(
            row=0, column=0, sticky="ew", padx=(0, 3))
        self.benchmark_open_summary_button.grid(
            row=0, column=1, sticky="ew", padx=(3, 0))

    def build_logs_page(self, parent: ttk.Frame) -> None:
        logs = ttk.LabelFrame(parent, text="日志", padding=12)
        logs.grid(row=1, column=0, sticky="nsew", pady=(8, 0))
        logs.columnconfigure(0, weight=1)
        logs.rowconfigure(0, weight=1)
        self.log_widget = scrolledtext.ScrolledText(logs, wrap="word", height=18)
        self.log_widget.grid(row=0, column=0, sticky="nsew")

    def bind_events(self) -> None:
        self.target_combo.bind("<<ComboboxSelected>>", lambda _event: self.schedule_live("target", "set_target", self.target_var.get()))
        self.benchmark_target_combo.bind(
            "<<ComboboxSelected>>", self.on_benchmark_target_selected)
        self.game_sensitivity_var.trace_add(
            "write", lambda *_: self.mark_numeric_draft("game_sensitivity"))
        self.tracking_strength_var.trace_add(
            "write", lambda *_: self.mark_numeric_draft("tracking_strength"))
        self.bind_numeric_entry(self.game_sensitivity_entry, "game_sensitivity")
        self.bind_numeric_entry(self.tracking_strength_entry, "tracking_strength")
        self.tracking_editor_value_var.trace_add(
            "write", lambda *_: self.update_other_features_control_state())

    def bind_numeric_entry(self, entry: ttk.Entry, key: str) -> None:
        entry.bind("<FocusIn>", lambda _event: self.begin_numeric_edit(key))
        entry.bind("<Return>", lambda _event: self.commit_numeric_edit(key))
        entry.bind("<FocusOut>", lambda _event: self.commit_numeric_edit(key))
        entry.bind("<Escape>", lambda _event: self.cancel_numeric_edit(key))

    def other_features_editing_allowed(self) -> bool:
        return bool(
            self.connected
            and not self.operation_inflight
            and not self.tracking_operation_inflight
            and not self.benchmark_controls_locked()
            and not self.tracking_edits.locked
            and self.tracking_edits.pending_count == 0
            and not self.tracking_editor_has_uncommitted_draft()
        )

    def tracking_editor_has_uncommitted_draft(self) -> bool:
        if self.tracking_editor_loading:
            return False
        name = self.tracking_selected_parameter
        definition = self.tracking_edits.definitions_by_name.get(name)
        if definition is None or bool(definition.get("read_only")):
            return False
        raw = self.tracking_editor_value_var.get()
        try:
            normalized = parse_tracking_parameter_text(definition, raw)
        except ValueError:
            return raw != self.tracking_edits.display_text(name)
        return normalized != self.tracking_edits.draft_parameters.get(name)

    def update_other_features_control_state(self) -> None:
        if not hasattr(self, "head_body_adaptive_checkbutton"):
            return
        state = "normal" if self.other_features_editing_allowed() else "disabled"
        self.head_body_adaptive_checkbutton.configure(state=state)
        self.body_aim_height_scale.configure(state=state)
        self.body_aim_height_spinbox.configure(state=state)
        if hasattr(self, "default_button"):
            self.default_button.configure(state=state)

    def other_features_block_message(self) -> str:
        if not self.connected:
            return "未连接到 AIMe，无法修改其它功能。"
        if self.benchmark_controls_locked() or self.tracking_edits.locked:
            return "Benchmark 运行期间其它功能已锁定。"
        if (self.tracking_edits.pending_count or
                self.tracking_editor_has_uncommitted_draft()):
            return "存在跟踪诊断草稿，请先应用或取消更改。"
        return "参数事务正在执行，请稍候。"

    def sync_other_features_from_tracking_snapshot(
        self, *, force: bool = False,
    ) -> None:
        parameters = self.tracking_edits.runtime_parameters
        if not {
            HEAD_BODY_ADAPTIVE_PARAMETER,
            BODY_ANCHOR_OFFSET_PARAMETER,
        }.issubset(parameters):
            return
        try:
            height = body_aim_height_percent_from_offset(
                parameters[BODY_ANCHOR_OFFSET_PARAMETER])
        except ValueError:
            return
        self.other_features_syncing = True
        try:
            self.head_body_adaptive_var.set(
                bool(parameters[HEAD_BODY_ADAPTIVE_PARAMETER]))
            if force or not self.body_height_editing:
                self.body_aim_height_var.set(str(height))
                self.body_aim_height_scale_var.set(float(height))
        finally:
            self.other_features_syncing = False

    def commit_head_body_adaptive(self) -> None:
        if self.other_features_syncing:
            return
        if not self.other_features_editing_allowed():
            self.tracking_operation_text.set(
                self.other_features_block_message())
            self.sync_other_features_from_tracking_snapshot(force=True)
            return
        value = bool(self.head_body_adaptive_var.get())
        if value == bool(self.tracking_edits.runtime_parameters[
                HEAD_BODY_ADAPTIVE_PARAMETER]):
            return
        self.begin_other_feature_transaction(
            {HEAD_BODY_ADAPTIVE_PARAMETER: value},
            success_message="头身自适应设置已应用。",
        )

    def begin_body_height_scale_drag(self, _event: Any = None) -> None:
        if not self.other_features_editing_allowed():
            self.body_height_editing = False
            self.sync_other_features_from_tracking_snapshot(force=True)
            return
        self.body_height_editing = True

    def on_body_height_scale_changed(self, raw: str) -> None:
        if self.other_features_syncing:
            return
        try:
            height = min(
                BODY_AIM_HEIGHT_MAX_PERCENT,
                max(BODY_AIM_HEIGHT_MIN_PERCENT, int(round(float(raw)))),
            )
        except (TypeError, ValueError, OverflowError):
            return
        self.body_aim_height_var.set(str(height))

    def commit_body_height_scale_drag(self, _event: Any = None) -> None:
        if not self.body_height_editing:
            self.sync_other_features_from_tracking_snapshot(force=True)
            return
        self.body_height_editing = False
        self.commit_body_height_value()

    def begin_body_height_spinbox_edit(self, _event: Any = None) -> None:
        if not self.other_features_editing_allowed():
            self.body_height_editing = False
            self.sync_other_features_from_tracking_snapshot(force=True)
            return
        self.body_height_editing = True

    def commit_body_height_spinbox_edit(self, _event: Any = None) -> None:
        if not self.body_height_editing:
            return
        self.body_height_editing = False
        self.commit_body_height_value()

    def cancel_body_height_edit(self, _event: Any = None) -> None:
        self.body_height_editing = False
        self.sync_other_features_from_tracking_snapshot(force=True)

    def commit_body_height_value(self) -> None:
        if not self.other_features_editing_allowed():
            self.tracking_operation_text.set(
                self.other_features_block_message())
            self.sync_other_features_from_tracking_snapshot(force=True)
            return
        try:
            offset = body_anchor_offset_from_height_percent(
                self.body_aim_height_var.get())
        except ValueError as exc:
            self.tracking_operation_text.set(f"参数错误：{exc}")
            self.sync_other_features_from_tracking_snapshot(force=True)
            return
        runtime_offset = float(self.tracking_edits.runtime_parameters[
            BODY_ANCHOR_OFFSET_PARAMETER])
        if math.isclose(offset, runtime_offset, rel_tol=0.0, abs_tol=1e-12):
            self.sync_other_features_from_tracking_snapshot(force=True)
            return
        self.body_aim_height_scale_var.set(
            float(body_aim_height_percent_from_offset(offset)))
        self.begin_other_feature_transaction(
            {BODY_ANCHOR_OFFSET_PARAMETER: offset},
            success_message="身体瞄点高度已应用。",
        )

    def begin_numeric_edit(self, key: str) -> None:
        if self.benchmark_controls_locked() or self.status_syncing:
            return
        self.numeric_edits[key].begin_edit()

    def mark_numeric_draft(self, key: str) -> None:
        if self.benchmark_controls_locked() or self.status_syncing:
            return
        state = self.numeric_edits[key]
        if not state.editing:
            state.begin_edit()

    def load_settings(self) -> PanelSettings:
        result = initialize_v123_settings(
            settings_path=self.settings_path,
            active_profile_path=self.active_tracking_profile_path,
            v123_manifest=self.tracking_manifest,
        )
        self.startup_settings_notice = result.notice
        self.startup_settings_error = result.error
        return result.settings

    def current_settings(self) -> PanelSettings:
        game_sensitivity = self.numeric_edits[
            "game_sensitivity"].confirmed_value
        tracking_strength = self.numeric_edits[
            "tracking_strength"].confirmed_value
        hotkeys = validate_hotkey_set({
            field: self.hotkey_vars[field].get() for field, _, _ in HOTKEY_FIELDS
        })
        return PanelSettings(
            target=self.target_var.get(),
            game_sensitivity=game_sensitivity,
            tracking_strength=tracking_strength,
            hotkey_pause=hotkeys["hotkey_pause"],
            hotkey_resume=hotkeys["hotkey_resume"],
            hotkey_ct_head=hotkeys["hotkey_ct_head"],
            hotkey_t_head=hotkeys["hotkey_t_head"],
            tracking_profile_path=self.settings.tracking_profile_path,
            tracking_profile_sha256=self.settings.tracking_profile_sha256,
            tracking_profile_name=self.settings.tracking_profile_name,
            benchmark_draft=self.current_benchmark_draft(),
        ).validate()

    def current_benchmark_draft(self) -> dict[str, str]:
        return {
            "scenario": self.benchmark_scenario_var.get(),
            "target": self.benchmark_target_var.get(),
            "duration_minutes": self.benchmark_duration_var.get(),
            "map_name": self.benchmark_map_var.get(),
            "weapon": self.benchmark_weapon_var.get(),
            "distance_m": self.benchmark_distance_var.get(),
            "game_fps_cap": self.benchmark_fps_var.get(),
            "resolution": self.benchmark_resolution_var.get(),
            "msaa": self.benchmark_msaa_var.get(),
            "fsr_profile": self.benchmark_fsr_var.get(),
        }

    def save_settings(self) -> None:
        self.settings = self.current_settings()
        serialized = json.dumps(
            asdict(self.settings), ensure_ascii=False, indent=2,
            allow_nan=False) + "\n"
        try:
            if self.settings_path.read_text(encoding="utf-8") == serialized:
                return
        except OSError:
            pass
        write_text_atomic(self.settings_path, serialized)

    def restore_tracking_profile_sync(self) -> dict[str, Any] | None:
        profile_path = self.settings.tracking_profile_path
        if not profile_path:
            return None
        profile = load_tracking_profile(
            Path(profile_path), self.tracking_manifest)
        if profile.profile_sha256 != self.settings.tracking_profile_sha256:
            raise TrackingProfileError(
                "saved_profile_hash_mismatch",
                "已保存参数包与 settings.json 中的 SHA-256 不一致",
            )
        result = apply_tracking_profile_to_runtime(
            self.client.request_payload,
            profile,
            source="panel-restart",
        )
        return result.response

    def poll_tracking_parameters(self) -> None:
        if self.closing:
            return
        if self.connected and not self.tracking_poll_inflight:
            self.tracking_poll_inflight = True
            threading.Thread(
                target=self.tracking_parameters_worker,
                daemon=True,
            ).start()
        if not self.closing:
            interval = (
                BENCHMARK_POLL_INTERVAL_MS
                if self.benchmark_controls_locked()
                else TRACKING_PARAMETER_POLL_INTERVAL_MS
            )
            self.root.after(interval, self.poll_tracking_parameters)

    def tracking_parameters_worker(self) -> None:
        response, error = self.client.request(
            "get_tracking_parameters", timeout=1.2)
        self.ui_queue.put((
            "tracking_parameters",
            {"response": response, "error": error},
        ))

    def begin_other_feature_transaction(
        self,
        changes: dict[str, PanelTrackingValue],
        *,
        success_message: str,
    ) -> None:
        if not self.other_features_editing_allowed():
            self.tracking_operation_text.set(
                self.other_features_block_message())
            self.sync_other_features_from_tracking_snapshot(force=True)
            return
        allowed_names = {
            HEAD_BODY_ADAPTIVE_PARAMETER,
            BODY_ANCHOR_OFFSET_PARAMETER,
        }
        if not changes or not set(changes).issubset(allowed_names):
            self.tracking_operation_text.set("其它功能参数请求无效。")
            self.sync_other_features_from_tracking_snapshot(force=True)
            return
        try:
            settings_document = asdict(self.current_settings())
        except (OSError, ValueError, TypeError) as exc:
            self.tracking_operation_text.set(f"无法保存面板设置：{exc}")
            self.sync_other_features_from_tracking_snapshot(force=True)
            return
        self.tracking_operation_inflight = True
        self.tracking_operation_text.set("正在提交其它功能参数事务……")
        threading.Thread(
            target=self.other_feature_transaction_worker,
            args=(dict(changes), success_message, settings_document),
            daemon=True,
        ).start()
        self.update_buttons()

    def other_feature_transaction_worker(
        self,
        changes: dict[str, PanelTrackingValue],
        success_message: str,
        settings_document: dict[str, Any],
    ) -> None:
        temporary_path: Path | None = None
        try:
            current_response, current_error = self.client.request_payload(
                {"command": "get_tracking_parameters"}, 1.5)
            if current_error:
                raise TrackingProfileError(
                    "runtime_transport_error", current_error)
            if not isinstance(current_response, dict):
                raise TrackingProfileError(
                    "runtime_invalid_response", "运行时参数快照缺失")
            runtime_model = TrackingParameterEditModel(self.tracking_manifest)
            runtime_model.load_runtime_response(
                current_response, preserve_pending=False)
            if runtime_model.locked:
                raise TrackingProfileError(
                    "runtime_locked", "Benchmark 已锁定跟踪参数")

            parameters = dict(runtime_model.runtime_parameters)
            parameters.update(changes)
            profile = tracking_profile_from_parameters(
                self.tracking_manifest,
                parameters,
                source_name="其它功能快捷控件",
            )
            expected_revision = runtime_model.runtime_revision
            temporary_path = self.active_tracking_profile_path.with_name(
                f".other-features-{uuid.uuid4().hex}.json")
            tracking_atomic_write_text(
                temporary_path, profile.encoded().decode("utf-8"))

            first_snapshot = True

            def guarded_request(
                payload: dict[str, Any], timeout: float,
            ) -> tuple[dict[str, Any] | None, str | None]:
                nonlocal first_snapshot
                response, error = self.client.request_payload(payload, timeout)
                command = str(payload.get("command", ""))
                if command == "get_tracking_parameters" and first_snapshot:
                    first_snapshot = False
                    if (error is None and isinstance(response, dict) and
                            response.get("revision") != expected_revision):
                        raise TrackingProfileError(
                            "revision_conflict",
                            "参数 revision 在事务提交前发生变化",
                        )
                if (command == "apply_tracking_parameters" and
                        error is None and isinstance(response, dict) and
                        response.get("ok") is not True):
                    failure_text = json.dumps(
                        response, ensure_ascii=False, sort_keys=True)
                    if "revision" in failure_text.casefold():
                        raise TrackingProfileError(
                            "revision_conflict", failure_text)
                return response, error

            result = import_tracking_profile_transaction(
                guarded_request,
                temporary_path,
                manifest=self.tracking_manifest,
                active_profile_path=self.active_tracking_profile_path,
                settings_path=self.settings_path,
                settings_document=settings_document,
                profile_name="自定义参数",
            )
            snapshot = self.tracking_runtime_snapshot_payload(
                result.runtime_response, result.profile)
            self.ui_queue.put((
                "tracking_operation_success",
                {
                    "snapshot": snapshot,
                    "settings": result.settings,
                    "message": success_message,
                },
            ))
        except (TrackingProfileError, OSError, ValueError) as exc:
            snapshot = None
            try:
                snapshot, _error = self.client.request_payload(
                    {"command": "get_tracking_parameters"}, 1.2)
                if not isinstance(snapshot, dict) or snapshot.get("ok") is not True:
                    snapshot = None
            except (TrackingProfileError, OSError, ValueError):
                snapshot = None
            self.ui_queue.put((
                "tracking_operation_error",
                {
                    "message": self.tracking_error_text(exc),
                    "detail": str(exc),
                    "snapshot": snapshot,
                },
            ))
        finally:
            if temporary_path is not None:
                try:
                    temporary_path.unlink()
                except OSError:
                    pass

    def begin_tracking_profile_transaction(
        self,
        *,
        source_path: Path | None = None,
        profile: ValidatedTrackingProfile | None = None,
        profile_name: str | None = None,
        success_message: str,
    ) -> None:
        if not self.connected:
            self.tracking_operation_text.set("未连接到 AIMe，无法修改跟踪参数。")
            return
        if self.benchmark_controls_locked() or self.tracking_edits.locked:
            self.tracking_operation_text.set("Benchmark 运行期间跟踪参数已锁定。")
            return
        if self.tracking_operation_inflight:
            return
        try:
            settings_document = asdict(self.current_settings())
        except (OSError, ValueError, TypeError) as exc:
            self.tracking_operation_text.set(f"无法保存面板设置：{exc}")
            return
        self.tracking_operation_inflight = True
        self.tracking_operation_text.set("正在提交参数事务……")
        threading.Thread(
            target=self.tracking_profile_transaction_worker,
            args=(source_path, profile, profile_name, success_message,
                  settings_document),
            daemon=True,
        ).start()
        self.update_buttons()

    def tracking_profile_transaction_worker(
        self,
        source_path: Path | None,
        profile: ValidatedTrackingProfile | None,
        profile_name: str | None,
        success_message: str,
        settings_document: dict[str, Any],
    ) -> None:
        temporary_path: Path | None = None
        try:
            active_source = source_path
            if profile is not None:
                temporary_path = self.active_tracking_profile_path.with_name(
                    f".panel-transaction-{uuid.uuid4().hex}.json")
                tracking_atomic_write_text(
                    temporary_path,
                    profile.encoded().decode("utf-8"),
                )
                active_source = temporary_path
            if active_source is None:
                raise TrackingProfileError(
                    "profile_unreadable", "未选择参数包")
            result = import_tracking_profile_transaction(
                self.client.request_payload,
                active_source,
                manifest=self.tracking_manifest,
                active_profile_path=self.active_tracking_profile_path,
                settings_path=self.settings_path,
                settings_document=settings_document,
                profile_name=profile_name,
            )
            snapshot = self.tracking_runtime_snapshot_payload(
                result.runtime_response, result.profile)
            self.ui_queue.put((
                "tracking_operation_success",
                {
                    "snapshot": snapshot,
                    "settings": result.settings,
                    "message": success_message,
                },
            ))
        except (TrackingProfileError, OSError, ValueError) as exc:
            self.ui_queue.put((
                "tracking_operation_error",
                {"message": self.tracking_error_text(exc), "detail": str(exc)},
            ))
        finally:
            if temporary_path is not None:
                try:
                    temporary_path.unlink()
                except OSError:
                    pass

    def select_tracking_import(self, analysis_package: bool) -> None:
        if self.benchmark_controls_locked() or self.tracking_edits.locked:
            self.tracking_operation_text.set("Benchmark 运行期间跟踪参数已锁定。")
            return
        filetypes = (
            (("分析包", "*.zip"), ("所有文件", "*.*"))
            if analysis_package
            else (("参数 JSON", "*.json"), ("所有文件", "*.*"))
        )
        source = filedialog.askopenfilename(
            parent=self.root,
            title="导入分析包" if analysis_package else "导入参数",
            filetypes=filetypes,
        )
        if not source:
            return
        self.begin_tracking_profile_transaction(
            source_path=Path(source),
            success_message="分析包已导入并应用。"
            if analysis_package else "参数包已导入并应用。",
        )

    def apply_tracking_changes(self) -> None:
        if not self.commit_tracking_editor():
            return
        if self.tracking_edits.pending_count == 0:
            self.tracking_operation_text.set("没有待应用的修改。")
            return
        try:
            profile = self.tracking_edits.profile(source_name="自定义参数")
        except (TrackingProfileError, ValueError) as exc:
            self.tracking_operation_text.set(self.tracking_error_text(exc))
            self.update_tracking_parameter_status()
            return
        self.begin_tracking_profile_transaction(
            profile=profile,
            profile_name="自定义参数",
            success_message="参数更改已应用。",
        )

    def export_tracking_parameters(self) -> None:
        if self.benchmark_controls_locked() or self.tracking_edits.locked:
            self.tracking_operation_text.set("Benchmark 运行期间跟踪参数已锁定。")
            return
        if not self.commit_tracking_editor():
            return
        try:
            profile = self.tracking_edits.profile(source_name="导出参数")
        except (TrackingProfileError, ValueError) as exc:
            self.tracking_operation_text.set(self.tracking_error_text(exc))
            return
        destination = filedialog.asksaveasfilename(
            parent=self.root,
            title="导出参数",
            defaultextension=".json",
            initialfile="AIMeTrackingProfile.json",
            filetypes=(("参数 JSON", "*.json"), ("所有文件", "*.*")),
        )
        if not destination:
            return
        if self.tracking_operation_inflight:
            return
        self.tracking_operation_inflight = True
        self.tracking_operation_text.set("正在导出参数……")
        threading.Thread(
            target=self.export_tracking_worker,
            args=(Path(destination), profile),
            daemon=True,
        ).start()
        self.update_buttons()

    def export_tracking_worker(
        self, destination: Path, profile: ValidatedTrackingProfile,
    ) -> None:
        try:
            tracking_atomic_write_text(
                destination, profile.encoded().decode("utf-8"))
        except (OSError, ValueError) as exc:
            self.ui_queue.put((
                "tracking_operation_error",
                {"message": "参数导出失败。", "detail": str(exc)},
            ))
            return
        self.ui_queue.put((
            "tracking_export_success",
            {"path": str(destination), "message": "参数已导出。"},
        ))

    def show_tracking_reset_dialog(self) -> None:
        if self.benchmark_controls_locked() or self.tracking_edits.locked:
            self.tracking_operation_text.set("Benchmark 运行期间跟踪参数已锁定。")
            return
        if self.tracking_reset_window is not None:
            try:
                self.tracking_reset_window.lift()
            except TclError:
                self.tracking_reset_window = None
            if self.tracking_reset_window is not None:
                return
        window = Toplevel(self.root)
        self.tracking_reset_window = window
        window.title("恢复默认")
        window.transient(self.root)
        window.resizable(False, False)
        ttk.Label(window, text="选择恢复范围").grid(
            row=0, column=0, columnspan=3, padx=18, pady=(16, 12))

        def choose(scope: str | None) -> None:
            try:
                window.grab_release()
            except TclError:
                pass
            window.destroy()
            self.tracking_reset_window = None
            if scope is not None:
                self.confirm_tracking_reset(None if scope == "" else scope)

        def cancel() -> None:
            try:
                window.grab_release()
            except TclError:
                pass
            window.destroy()
            self.tracking_reset_window = None

        ttk.Button(window, text="当前模块",
                   command=lambda: choose(self.tracking_selected_module)).grid(
                       row=1, column=0, padx=(16, 4), pady=(0, 16))
        ttk.Button(window, text="全部参数",
                   command=lambda: choose("")).grid(
                       row=1, column=1, padx=4, pady=(0, 16))
        ttk.Button(window, text="取消",
                   command=cancel).grid(
                       row=1, column=2, padx=(4, 16), pady=(0, 16))
        window.protocol("WM_DELETE_WINDOW", cancel)
        window.grab_set()

    def confirm_tracking_reset(self, module: str | None) -> None:
        if module == "fixed_contract":
            messagebox.showinfo("恢复默认", "固定契约参数不可修改。", parent=self.root)
            return
        scope_label = "全部参数" if module is None else TRACKING_MODULE_LABELS[module]
        if not messagebox.askyesno(
            "恢复默认",
            f"确认恢复{scope_label}并立即应用？",
            parent=self.root,
        ):
            return
        try:
            parameters = self.tracking_edits.parameters_for_reset(module)
            profile = tracking_profile_from_parameters(
                self.tracking_manifest,
                parameters,
                source_name="默认参数" if module is None else "模块默认参数",
            )
        except (TrackingProfileError, ValueError) as exc:
            self.tracking_operation_text.set(self.tracking_error_text(exc))
            return
        self.begin_tracking_profile_transaction(
            profile=profile,
            profile_name="默认参数" if module is None else "模块默认参数",
            success_message="默认参数已恢复并应用。",
        )

    def import_tracking_profile_sync(
        self,
        source_path: Path,
        *,
        profile_name: str | None = None,
    ) -> dict[str, Any]:
        if self.benchmark_controls_locked():
            raise TrackingProfileError(
                "runtime_locked", "Benchmark 运行期间不能导入跟踪参数"
            )
        current = self.current_settings()
        result = import_tracking_profile_transaction(
            self.client.request_payload,
            source_path,
            manifest=self.tracking_manifest,
            active_profile_path=self.active_tracking_profile_path,
            settings_path=self.settings_path,
            settings_document=asdict(current),
            profile_name=profile_name,
        )
        self.settings = panel_settings_from_dict(result.settings)
        return result.runtime_response

    def append_log(self, message: str) -> None:
        self.append_logs((message,))

    def append_logs(self, messages: Iterable[str]) -> None:
        timestamp = time.strftime('%Y-%m-%d %H:%M:%S')
        lines = "".join(f"[{timestamp}] {message}\n" for message in messages)
        if not lines:
            return
        self.log_widget.insert("end", lines)
        line_count = int(self.log_widget.index("end-1c").split(".")[0])
        excess = line_count - MAX_VISIBLE_LOG_LINES
        if excess > 0:
            self.log_widget.delete("1.0", f"{excess + 1}.0")
        self.log_widget.see("end")
        try:
            with self.log_path.open("a", encoding="utf-8") as handle:
                handle.write(lines)
        except OSError:
            pass

    def on_benchmark_target_selected(self, _event: Any = None) -> None:
        self.benchmark_target_touched = True

    def current_benchmark_configuration(self) -> BenchmarkConfiguration:
        return build_benchmark_configuration(
            scenario=self.benchmark_scenario_var.get(),
            target=self.benchmark_target_var.get(),
            duration_minutes=self.benchmark_duration_var.get(),
            map_name=self.benchmark_map_var.get(),
            weapon=self.benchmark_weapon_var.get(),
            distance_m=self.benchmark_distance_var.get(),
            game_fps_cap=self.benchmark_fps_var.get(),
            resolution=self.benchmark_resolution_var.get(),
            msaa=self.benchmark_msaa_var.get(),
            fsr_profile=self.benchmark_fsr_var.get(),
        )

    def benchmark_process_running(self) -> bool:
        process = self.benchmark_process
        return bool(process is not None and process.poll() is None)

    def benchmark_controls_locked(self) -> bool:
        return bool(
            self.benchmark_session_active
            or self.benchmark_mode
            or self.benchmark_process_running()
            or self.benchmark_operation_inflight
        )

    def project_benchmark_configuration(
        self,
        configuration: dict[str, Any],
    ) -> None:
        marker = json.dumps(
            configuration, ensure_ascii=False, sort_keys=True, default=str)
        if marker == self.benchmark_projected_configuration:
            return
        self.benchmark_projected_configuration = marker
        self.benchmark_running_configuration_text.set(
            format_benchmark_running_configuration(configuration)
        )

    def project_benchmark_session(self, snapshot: dict[str, Any]) -> None:
        state = str(snapshot.get("state", "") or "")
        self.benchmark_stage_text.set(
            BENCHMARK_PHASE_LABELS.get(state, state or "-"))
        try:
            progress = max(
                0.0, min(float(snapshot.get("progress", 0.0) or 0.0), 1.0))
        except (TypeError, ValueError, OverflowError):
            progress = 0.0
        self.benchmark_progress_text.set(f"{progress * 100.0:.1f}%")
        self.benchmark_progress_bar.configure(value=progress * 100.0)

        timing = snapshot.get("timing", {})
        if not isinstance(timing, dict):
            timing = {}
        self.benchmark_elapsed_text.set(format_benchmark_duration(
            timing.get("elapsed_sec")))
        self.benchmark_remaining_text.set(format_benchmark_duration(
            timing.get("remaining_sec")))
        self.benchmark_output_text.set(
            str(snapshot.get("run_dir", "") or "-"))

        counts = snapshot.get("counts", {})
        if not isinstance(counts, dict):
            counts = {}
        tracking_count = benchmark_nonnegative_int(
            counts.get("tracking_trace_count"))
        tracking_dropped = benchmark_nonnegative_int(
            counts.get("tracking_trace_dropped_count"))
        acquisition_count = benchmark_nonnegative_int(
            counts.get("acquisition_trace_count"))
        acquisition_dropped = benchmark_nonnegative_int(
            counts.get("acquisition_trace_dropped_count"))
        raw_input_count = benchmark_nonnegative_int(
            counts.get("raw_input_trace_count"))
        raw_input_dropped = benchmark_nonnegative_int(
            counts.get("raw_input_trace_dropped_count"))
        self.benchmark_trace_count_text.set(
            f"{tracking_count}（丢弃 {tracking_dropped}）")
        self.benchmark_acquisition_count_text.set(
            f"{acquisition_count}（丢弃 {acquisition_dropped}）")
        self.benchmark_raw_input_count_text.set(
            f"{raw_input_count}（丢弃 {raw_input_dropped}）")

        distance_counts = snapshot.get("distance_counts", {})
        if not isinstance(distance_counts, dict):
            distance_counts = {}
        self.benchmark_distance_count_text.set(
            f"远 {benchmark_nonnegative_int(distance_counts.get('far'))} / "
            f"中 {benchmark_nonnegative_int(distance_counts.get('medium'))} / "
            f"近 {benchmark_nonnegative_int(distance_counts.get('near'))}")
        mouse_left = str(snapshot.get("mouse_left_state", "unknown") or
                         "unknown")
        self.benchmark_mouse_left_text.set(
            BENCHMARK_MOUSE_LEFT_LABELS.get(mouse_left, "未知"))

        result = snapshot.get("result", {})
        if not isinstance(result, dict):
            result = {}
        if state in BENCHMARK_ACTIVE_STATES and not result:
            self.benchmark_result_status_text.set("-")
        else:
            final_status = result.get("final_status", {})
            end_reason = str(result.get("end_reason", "") or "")
            status_label = BENCHMARK_PHASE_LABELS.get(state, state or "-")
            if isinstance(final_status, dict):
                final_state = str(final_status.get("status", "") or "")
                status_label = BENCHMARK_PHASE_LABELS.get(
                    final_state, status_label)
            self.benchmark_result_status_text.set(
                status_label + (f"（{end_reason}）" if end_reason else ""))
        self.benchmark_result_config_text.set(benchmark_result_label(
            result.get("configuration_consistency")))
        self.benchmark_result_data_text.set(benchmark_result_label(
            result.get("data_sufficiency")))
        self.benchmark_result_performance_text.set(benchmark_result_label(
            result.get("performance")))
        self.benchmark_result_tracking_text.set(benchmark_result_label(
            result.get("tracking_quality")))

    def poll_benchmark_session(self) -> None:
        if not self.benchmark_session_poll_inflight:
            self.benchmark_session_poll_inflight = True
            threading.Thread(
                target=self.benchmark_session_worker,
                daemon=True,
            ).start()
        if not self.closing:
            self.root.after(
                BENCHMARK_SESSION_POLL_INTERVAL_MS,
                self.poll_benchmark_session,
            )

    def benchmark_session_worker(self) -> None:
        snapshot: dict[str, Any] | None = None
        authorization: dict[str, Any] | None = None
        session_error = ""
        authorization_error = ""
        transient = False
        try:
            snapshot = load_session_snapshot(data_dir=self.paths.data_dir)
        except OSError:
            transient = True
        except BenchmarkSessionError as exc:
            session_error = str(exc)
        try:
            authorization = load_panel_authorization(
                data_dir=self.paths.data_dir)
        except OSError:
            transient = True
        except BenchmarkSessionError as exc:
            authorization_error = str(exc)
        self.ui_queue.put(("benchmark_session", {
            "snapshot": snapshot,
            "authorization": authorization,
            "session_error": session_error,
            "authorization_error": authorization_error,
            "transient": transient,
        }))

    def apply_benchmark_session_poll(self, payload: dict[str, Any]) -> None:
        self.benchmark_session_poll_inflight = False
        if payload.get("transient"):
            return
        session_error = str(payload.get("session_error", "") or "")
        if session_error:
            if session_error != self.benchmark_session_read_error:
                self.append_log(f"Benchmark 会话状态无效：{session_error}")
            self.benchmark_session_read_error = session_error
            last_pid_running = bool(
                self.benchmark_session_pid > 0
                and benchmark_pid_is_running(self.benchmark_session_pid))
            self.benchmark_session_active = bool(
                (self.benchmark_session_active and last_pid_running)
                or self.benchmark_process_running())
            self.benchmark_session_authorized = False
            self.benchmark_stage_text.set("失败")
            self.benchmark_result_status_text.set(
                f"失败（会话状态无效：{session_error}）")
            self.update_buttons()
            return

        self.benchmark_session_read_error = ""
        snapshot = payload.get("snapshot")
        if snapshot is None:
            was_active = self.benchmark_session_active
            self.benchmark_session_active = False
            self.benchmark_session_authorized = False
            self.benchmark_session_owner = ""
            self.benchmark_session_pid = 0
            self.benchmark_running_configuration_text.set("-")
            if self.benchmark_process_running():
                self.benchmark_stage_text.set("正在启动")
            self.update_buttons()
            return

        if not isinstance(snapshot, dict):
            return
        previous_id = self.benchmark_session_id
        was_active = self.benchmark_session_active
        state = str(snapshot.get("state", "") or "")
        session_id = str(snapshot.get("session_id", "") or "")
        self.benchmark_session_id = session_id
        self.benchmark_session_owner = str(
            snapshot.get("owner", "") or "")
        self.benchmark_session_pid = benchmark_nonnegative_int(
            snapshot.get("pid"))
        self.benchmark_session_active = state in BENCHMARK_ACTIVE_STATES
        self.benchmark_session_authorized = bool(
            self.benchmark_session_active
            and not payload.get("authorization_error")
            and panel_authorization_matches(
                snapshot, payload.get("authorization")))
        if previous_id != session_id:
            self.benchmark_stop_request_pending = False
            self.benchmark_projected_configuration = ""
        if snapshot.get("stop_requested"):
            self.benchmark_stop_request_pending = True
        if not self.benchmark_session_active:
            self.benchmark_stop_request_pending = False
        self.benchmark_last_session_snapshot = snapshot

        if self.benchmark_session_active:
            if not was_active:
                try:
                    self.save_settings()
                except OSError as exc:
                    self.append_log(f"Benchmark 草稿保存失败：{exc}")
                self.cancel_hotkey_capture()
            configuration = snapshot.get("configuration", {})
            if isinstance(configuration, dict):
                self.project_benchmark_configuration(configuration)

        authorization_error = str(
            payload.get("authorization_error", "") or "")
        if (authorization_error and
                authorization_error != self.benchmark_authorization_error):
            self.append_log(
                f"Benchmark 停止授权无效，当前会话只读："
                f"{authorization_error}")
        self.benchmark_authorization_error = authorization_error
        self.project_benchmark_session(snapshot)
        self.update_buttons()

    def start_benchmark(self) -> None:
        if self.closing or self.benchmark_controls_locked():
            return
        try:
            configuration = self.current_benchmark_configuration()
            self.save_settings()
        except (OSError, RuntimeError, ValueError) as exc:
            self.append_log(f"Benchmark 配置无效：{exc}")
            messagebox.showerror("Benchmark", str(exc))
            return

        session_id = str(uuid.uuid4())
        try:
            write_panel_authorization(
                session_id, data_dir=self.paths.data_dir)
        except (BenchmarkSessionError, OSError) as exc:
            self.append_log(f"Benchmark 启动授权写入失败：{exc}")
            messagebox.showerror("Benchmark", str(exc))
            return
        self.benchmark_session_id = session_id
        self.benchmark_session_authorized = False
        self.benchmark_stop_request_pending = False
        self.benchmark_operation_inflight = True
        self.update_buttons()
        threading.Thread(
            target=self.start_benchmark_worker,
            args=(configuration, session_id),
            daemon=True,
        ).start()

    def start_benchmark_worker(
        self,
        configuration: BenchmarkConfiguration,
        session_id: str,
    ) -> None:
        try:
            benchmark_script = self.paths.tool_dir / "AIMeBenchmark.py"
            if not benchmark_script.is_file():
                raise FileNotFoundError(
                    f"AIMeBenchmark.py 不存在：{benchmark_script}")
            status, error = self.client.request("get_status", timeout=0.7)
            if error:
                raise RuntimeError(f"读取 AIMe 运行状态失败：{error}")
            if not status:
                raise RuntimeError("AIMe 控制端口不可用")
            validate_benchmark_runtime_status(status)

            command = build_benchmark_command(
                Path(sys.executable), benchmark_script,
                configuration, session_id)
            creationflags = 0
            startupinfo = None
            if os.name == "nt":
                creationflags = (
                    getattr(subprocess, "CREATE_NEW_PROCESS_GROUP", 0) |
                    getattr(subprocess, "CREATE_NO_WINDOW", 0)
                )
                startupinfo = subprocess.STARTUPINFO()
                startupinfo.dwFlags |= subprocess.STARTF_USESHOWWINDOW
            BENCHMARK_PROCESS_LOG_PATH.parent.mkdir(
                parents=True, exist_ok=True)
            with BENCHMARK_PROCESS_LOG_PATH.open(
                    "a", encoding="utf-8") as log_handle:
                log_handle.write(
                    "\n" + time.strftime("[%Y-%m-%d %H:%M:%S] ") +
                    f"启动 Benchmark session={session_id}\n")
                log_handle.flush()
                process = subprocess.Popen(
                    command,
                    cwd=benchmark_script.parent,
                    env=self.build_env(),
                    stdin=subprocess.DEVNULL,
                    stdout=log_handle,
                    stderr=subprocess.STDOUT,
                    startupinfo=startupinfo,
                    creationflags=creationflags,
                )
            self.benchmark_process = process
            self.ui_queue.put(("benchmark_started", {
                "pid": process.pid,
                "session_id": session_id,
                "command": command,
                "configuration": asdict(configuration),
            }))
            threading.Thread(
                target=self.benchmark_process_wait_worker,
                args=(process, session_id),
                daemon=True,
            ).start()
        except Exception as exc:  # noqa: BLE001
            self.ui_queue.put((
                "benchmark_operation_error",
                f"启动 Benchmark 失败：{exc}"))

    def benchmark_process_wait_worker(
        self,
        process: subprocess.Popen[Any],
        session_id: str,
    ) -> None:
        return_code = process.wait()
        self.ui_queue.put(("benchmark_process_exit", {
            "process": process,
            "session_id": session_id,
            "return_code": return_code,
        }))

    def stop_benchmark(self) -> None:
        if (
            self.benchmark_operation_inflight
            or self.benchmark_stop_request_pending
            or not self.benchmark_session_active
            or not self.benchmark_session_authorized
            or not self.benchmark_session_id
        ):
            return
        self.benchmark_operation_inflight = True
        self.benchmark_stop_request_pending = True
        self.update_buttons()
        threading.Thread(
            target=self.stop_benchmark_worker,
            args=(self.benchmark_session_id,),
            daemon=True,
        ).start()

    def stop_benchmark_worker(self, session_id: str) -> None:
        try:
            request_benchmark_session_stop(
                session_id, data_dir=self.paths.data_dir)
            self.ui_queue.put(("benchmark_stop_requested", {
                "session_id": session_id,
            }))
        except (BenchmarkSessionError, OSError, ValueError) as exc:
            self.ui_queue.put((
                "benchmark_operation_error",
                f"停止 Benchmark 失败：{exc}"))

    @staticmethod
    def open_local_path(path: Path) -> None:
        if os.name == "nt":
            os.startfile(str(path))
            return
        subprocess.Popen([str(path)], close_fds=True)

    def open_benchmark_directory(self) -> None:
        try:
            directory = validate_benchmark_result_directory(
                self.benchmark_output_text.get())
            self.open_local_path(directory)
        except (OSError, RuntimeError, ValueError) as exc:
            messagebox.showerror("Benchmark", str(exc))

    def open_benchmark_summary(self) -> None:
        try:
            directory = validate_benchmark_result_directory(
                self.benchmark_output_text.get())
            summary = (directory / "summary.md").resolve(strict=True)
            if not summary.is_file() or summary.parent != directory:
                raise ValueError(f"summary.md 不存在：{summary}")
            self.open_local_path(summary)
        except (OSError, RuntimeError, ValueError) as exc:
            messagebox.showerror("Benchmark", str(exc))

    def build_env(self) -> dict[str, str]:
        env = build_fixed_runtime_env(os.environ)
        env["AIME_ROOT"] = str(self.paths.root_dir)
        env["AIME_SHARED_ROOT"] = str(self.paths.shared_dir)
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
            str(self.paths.executable.parent),
            str(self.paths.shared_dir),
            str(ort_root / "lib"),
            str(provider_root),
            str(cuda_root / "bin"),
            env.get("PATH", ""),
        ])
        return env

    def model_path(self) -> Path:
        return FIXED_MODEL_PATH

    def build_command(self) -> list[str]:
        settings = self.current_settings()
        command = [
            str(self.paths.executable), "-n", "cs2", "-t", settings.target,
            "--game-sensitivity", f"{settings.game_sensitivity:.4f}",
            "--tracking-strength", f"{settings.tracking_strength:.4f}",
            "-m", str(self.model_path()),
            "--control-port", str(CONTROL_PORT),
            "--output-index", "0", "--capture-mode", "cs2-window",
            "--aim-mapping", "adaptive_resolution",
            "--settings-source", f"panel:{self.paths.version_id}",
            "--hotkey-pause", settings.hotkey_pause,
            "--hotkey-resume", settings.hotkey_resume,
            "--hotkey-ct-head", settings.hotkey_ct_head,
            "--hotkey-t-head", settings.hotkey_t_head,
        ]
        return command

    def validate_launch(self) -> None:
        settings = self.current_settings()
        if not self.paths.executable.is_file():
            raise FileNotFoundError(f"AIMe.exe 不存在: {self.paths.executable}")
        validate_fixed_model_file(self.model_path())
        build_fixed_runtime_env(os.environ)

    def attach_or_start(self) -> None:
        self.request_status(force=True, start_if_missing=True)

    def start_aimer(self) -> None:
        if (self.operation_inflight or self.connected or
                self.benchmark_controls_locked()):
            return
        self.save_settings()
        self.operation_inflight = True
        self.update_buttons()
        threading.Thread(target=self.start_worker, daemon=True).start()

    def start_worker(self) -> None:
        try:
            self.validate_launch()
            startupinfo = None
            creationflags = 0
            if os.name == "nt":
                startupinfo = subprocess.STARTUPINFO()
                startupinfo.dwFlags |= subprocess.STARTF_USESHOWWINDOW
                creationflags = getattr(subprocess, "CREATE_NO_WINDOW", 0)
            process = subprocess.Popen(
                self.build_command(), cwd=self.paths.executable.parent, env=self.build_env(),
                stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                text=True, encoding="utf-8", errors="replace", bufsize=1,
                startupinfo=startupinfo, creationflags=creationflags,
            )
            self.process = process
            self.owns_process = True
            for stream, prefix in ((process.stdout, "标准输出"), (process.stderr, "标准错误")):
                if stream is not None:
                    threading.Thread(target=self.stream_worker, args=(stream, prefix), daemon=True).start()
            deadline = time.monotonic() + 45.0
            status = None
            while time.monotonic() < deadline and process.poll() is None:
                status, _ = self.client.request("get_status", timeout=0.4)
                if status and status.get("ok"):
                    validate_runtime_status(status)
                    break
                time.sleep(0.2)
            if not status:
                raise RuntimeError(f"控制端口启动超时，进程返回码: {process.poll()}")
            self.apply_live_settings_sync()
            self.ui_queue.put(("started", status))
        except Exception as exc:  # noqa: BLE001
            process = self.process
            if self.owns_process and process and process.poll() is None:
                try:
                    if os.name == "nt":
                        subprocess.run(
                            ["taskkill", "/PID", str(process.pid), "/T", "/F"],
                            stdout=subprocess.DEVNULL,
                            stderr=subprocess.DEVNULL,
                            timeout=3.0,
                            check=False,
                        )
                    else:
                        process.kill()
                except (OSError, subprocess.TimeoutExpired):
                    pass
            self.process = None
            self.owns_process = False
            self.ui_queue.put(("operation_error", f"启动失败: {exc}"))

    def stream_worker(self, stream: Any, prefix: str) -> None:
        try:
            for line in iter(stream.readline, ""):
                clean = line.rstrip()
                if clean:
                    self.ui_queue.put(("log", f"[{prefix}] {clean}"))
        finally:
            try:
                stream.close()
            except OSError:
                pass

    def stop_aimer(self) -> None:
        if (self.operation_inflight or self.benchmark_controls_locked() or
                not (self.connected or self.process)):
            return
        self.operation_inflight = True
        self.update_buttons()
        threading.Thread(target=self.stop_worker, args=(False,), daemon=True).start()

    def stop_worker(self, restart: bool) -> None:
        errors: list[str] = []
        response, error = self.client.request("shutdown", timeout=0.6)
        if error and self.connected:
            errors.append(f"发送关闭命令失败：{error}")
        deadline = time.monotonic() + 3.0
        while time.monotonic() < deadline:
            status, _ = self.client.request("get_status", timeout=0.2)
            if not status:
                break
            time.sleep(0.15)

        process = self.process
        forced = False
        if self.owns_process and process and process.poll() is None:
            try:
                process.wait(timeout=0.8)
            except subprocess.TimeoutExpired:
                forced = True
                if os.name == "nt":
                    subprocess.run(["taskkill", "/PID", str(process.pid), "/T", "/F"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=3.0, check=False)
                else:
                    process.kill()
        self.ui_queue.put(("stopped", {"restart": restart, "forced": forced, "errors": errors}))

    def restart_aimer(self) -> None:
        if self.operation_inflight or self.benchmark_controls_locked():
            return
        self.save_settings()
        if self.connected or self.process:
            self.operation_inflight = True
            self.update_buttons()
            threading.Thread(target=self.stop_worker, args=(True,), daemon=True).start()
        else:
            self.start_aimer()

    def toggle_pause(self) -> None:
        if self.benchmark_controls_locked():
            return
        self.submit_command("resume" if self.paused else "pause")

    def submit_command(self, command: str, value: Any = None) -> None:
        threading.Thread(target=self.command_worker, args=(command, value), daemon=True).start()

    def command_worker(self, command: str, value: Any) -> None:
        response, error = self.client.request(command, value, timeout=0.6)
        if error:
            self.ui_queue.put((
                "command_error", f"{command_label(command)}：{error}"))
        elif response:
            self.ui_queue.put(("status", response))

    def submit_numeric_command(
            self, key: str, command: str, revision: int, value: float) -> None:
        threading.Thread(
            target=self.numeric_command_worker,
            args=(key, command, revision, value), daemon=True).start()

    def numeric_command_worker(
            self, key: str, command: str, revision: int, value: float) -> None:
        response, error = self.client.request(command, value, timeout=0.6)
        self.ui_queue.put(("numeric_command_result", {
            "key": key,
            "revision": revision,
            "value": value,
            "response": response,
            "error": error,
        }))

    def apply_live_settings_sync(self) -> None:
        if self.benchmark_controls_locked():
            return
        self.restore_tracking_profile_sync()
        settings = self.current_settings()
        for command, value in (
            ("set_target", settings.target),
            ("set_game_sensitivity", settings.game_sensitivity),
            ("set_tracking_strength", settings.tracking_strength),
            ("set_hotkey_pause", settings.hotkey_pause),
            ("set_hotkey_resume", settings.hotkey_resume),
            ("set_hotkey_ct_head", settings.hotkey_ct_head),
            ("set_hotkey_t_head", settings.hotkey_t_head),
            *((preview_command_for(option), bool(variable.get()))
              for option, variable in self.preview_vars.items()),
        ):
            if self.benchmark_controls_locked():
                return
            response, error = self.client.request(command, value, timeout=0.7)
            if error or not response or not response.get("ok"):
                raise RuntimeError(
                    f"{command_label(command)}应用失败：{error or response}")

    def schedule_live(self, key: str, command: str, value: Any) -> None:
        if self.benchmark_controls_locked() or self.status_syncing:
            return
        existing = self.debounce_ids.pop(key, None)
        if existing:
            self.root.after_cancel(existing)
        self.debounce_ids[key] = self.root.after(
            SETTINGS_DEBOUNCE_MS,
            lambda: self.run_scheduled(key, command, value))

    def run_scheduled(self, key: str, command: str, value: Any) -> None:
        self.debounce_ids.pop(key, None)
        if self.benchmark_controls_locked():
            return
        self.save_settings()
        if self.connected:
            self.submit_command(command, value)

    def numeric_variable(self, key: str) -> StringVar:
        if key == "game_sensitivity":
            return self.game_sensitivity_var
        if key == "tracking_strength":
            return self.tracking_strength_var
        raise KeyError(key)

    @staticmethod
    def numeric_command(key: str) -> str:
        if key == "game_sensitivity":
            return "set_game_sensitivity"
        if key == "tracking_strength":
            return "set_tracking_strength"
        raise KeyError(key)

    def set_numeric_text(self, key: str, value: float) -> None:
        was_syncing = self.status_syncing
        self.status_syncing = True
        try:
            self.set_if_changed(self.numeric_variable(key), f"{value:.3f}")
        finally:
            self.status_syncing = was_syncing

    def commit_numeric_edit(self, key: str) -> str:
        if self.benchmark_controls_locked():
            return "break"
        state = self.numeric_edits[key]
        if not state.editing:
            return "break"
        try:
            revision, value = state.prepare_commit(
                self.numeric_variable(key).get())
        except ValueError as exc:
            restored = state.cancel()
            self.set_numeric_text(key, restored)
            self.append_log(f"参数提交失败：{exc}")
            messagebox.showerror("AIMe", str(exc))
            return "break"

        if not self.connected:
            state.accept(revision, value)
            self.set_numeric_text(key, value)
            self.save_settings()
            return "break"

        self.submit_numeric_command(
            key, self.numeric_command(key), revision, round(value, 4))
        return "break"

    def cancel_numeric_edit(self, key: str) -> str:
        restored = self.numeric_edits[key].cancel()
        self.set_numeric_text(key, restored)
        return "break"

    def apply_numeric_command_result(self, payload: dict[str, Any]) -> None:
        key = str(payload["key"])
        revision = int(payload["revision"])
        value = float(payload["value"])
        state = self.numeric_edits[key]
        response = payload.get("response")
        error = payload.get("error")
        if not error and response and response.get("ok"):
            runtime_value = float(response.get(key, value) or value)
            if not state.accept(revision, runtime_value):
                return
            self.set_numeric_text(key, runtime_value)
            self.save_settings()
            self.apply_status(response)
            return
        if not state.reject(revision):
            return
        self.set_numeric_text(key, state.confirmed_value)
        detail = error or response or "未知错误"
        self.append_log(f"参数提交失败：{self.numeric_command(key)}: {detail}")
        messagebox.showerror("AIMe", f"参数提交失败：{detail}")

    def on_preview_option_changed(self, option: str) -> None:
        if self.status_syncing or self.benchmark_controls_locked():
            return
        command = preview_command_for(option)
        value = bool(self.preview_vars[option].get())
        if self.connected:
            self.submit_command(command, value)
        if option == "enabled":
            state = "opening" if value else "disabled"
            self.preview_telemetry_text.set(format_preview_telemetry({
                "preview_enabled": value,
                "preview_state": state,
            }))

    def startup_setting_changed(self) -> None:
        if self.benchmark_controls_locked():
            return
        self.save_settings()

    @staticmethod
    def key_is_down(virtual_key: int) -> bool:
        if os.name != "nt":
            return False
        return bool(ctypes.windll.user32.GetAsyncKeyState(virtual_key) & 0x8000)

    def begin_hotkey_capture(self, field: str) -> None:
        if self.benchmark_controls_locked():
            return
        if os.name != "nt":
            messagebox.showerror("AIMe", "全局热键录制仅支持 Windows。")
            return
        self.cancel_hotkey_capture()
        label = next(label for current, label, _ in HOTKEY_FIELDS if current == field)
        self.hotkey_capture_field = field
        self.hotkey_capture_ready = False
        self.hotkey_capture_ignored_keys = {
            virtual_key for virtual_key, _name, _standalone in HOTKEY_TRIGGERS
            if self.key_is_down(virtual_key)
        }
        if self.hotkey_capture_text is not None:
            self.hotkey_capture_text.set(
                f"正在设置：{label}\n请先松开按键，再按下组合键。\n"
                "支持 Ctrl / Alt / Shift + 键盘主键或 Mouse3/4/5。"
            )

        window = Toplevel(self.root)
        self.hotkey_capture_window = window
        window.title("录制全局热键")
        window.resizable(False, False)
        window.transient(self.root)
        window.protocol("WM_DELETE_WINDOW", self.cancel_hotkey_capture)
        window.bind("<Escape>", lambda _event: self.cancel_hotkey_capture())
        ttk.Label(
            window, textvariable=self.hotkey_capture_text,
            justify="center", padding=18,
        ).grid(row=0, column=0, sticky="nsew")
        ttk.Button(
            window, text="取消", command=self.cancel_hotkey_capture,
        ).grid(row=1, column=0, pady=(0, 14))
        window.grab_set()
        window.focus_force()
        self.hotkey_capture_after = self.root.after(25, self.poll_hotkey_capture)

    def poll_hotkey_capture(self) -> None:
        self.hotkey_capture_after = None
        if self.hotkey_capture_window is None or self.hotkey_capture_field is None:
            return
        pressed = [item for item in HOTKEY_TRIGGERS if self.key_is_down(item[0])]
        pressed = filter_hotkey_capture_triggers(
            pressed, self.hotkey_capture_ignored_keys)
        if not self.hotkey_capture_ready:
            if not pressed:
                self.hotkey_capture_ready = True
                if self.hotkey_capture_text is not None:
                    self.hotkey_capture_text.set("请按下新的组合键；按 Escape 取消。")
            self.hotkey_capture_after = self.root.after(10, self.poll_hotkey_capture)
            return
        if not pressed:
            self.hotkey_capture_after = self.root.after(10, self.poll_hotkey_capture)
            return

        _virtual_key, trigger_name, _standalone = pressed[0]
        modifiers = [name for virtual_key, name in HOTKEY_MODIFIERS
                     if self.key_is_down(virtual_key)]
        candidate = "+".join([*modifiers, trigger_name])
        if self.set_hotkey_value(self.hotkey_capture_field, candidate, show_error=False):
            self.cancel_hotkey_capture()
            return
        self.hotkey_capture_ready = False
        if self.hotkey_capture_text is not None:
            self.hotkey_capture_text.set(
                "该组合无效或与其他动作冲突。\n请松开后重新输入，或按 Escape 取消。"
            )
        self.hotkey_capture_after = self.root.after(10, self.poll_hotkey_capture)

    def cancel_hotkey_capture(self) -> None:
        if self.hotkey_capture_after is not None:
            try:
                self.root.after_cancel(self.hotkey_capture_after)
            except Exception:
                pass
            self.hotkey_capture_after = None
        window = self.hotkey_capture_window
        self.hotkey_capture_window = None
        self.hotkey_capture_field = None
        self.hotkey_capture_ready = False
        self.hotkey_capture_ignored_keys.clear()
        if window is not None:
            try:
                window.grab_release()
                window.destroy()
            except Exception:
                pass

    def set_hotkey_value(self, field: str, value: str,
                         show_error: bool = True) -> bool:
        if self.benchmark_controls_locked():
            return False
        proposed = {
            current: self.hotkey_vars[current].get()
            for current, _, _ in HOTKEY_FIELDS
        }
        proposed[field] = value
        try:
            normalized = validate_hotkey_set(proposed)
        except ValueError as exc:
            if show_error:
                messagebox.showerror("热键冲突", str(exc))
            return False

        for current, normalized_value in normalized.items():
            self.hotkey_vars[current].set(display_hotkey(normalized_value))
        self.save_settings()
        command = next(command for current, _label, command in HOTKEY_FIELDS
                       if current == field)
        if self.connected:
            self.submit_command(command, normalized[field])
        label = next(label for current, label, _command in HOTKEY_FIELDS
                     if current == field)
        self.append_log(f"热键已更新：{label} = {display_hotkey(normalized[field])}")
        return True

    def restore_defaults(self) -> None:
        if not self.other_features_editing_allowed():
            self.tracking_operation_text.set(
                self.other_features_block_message())
            self.sync_other_features_from_tracking_snapshot(force=True)
            return
        defaults = PanelSettings()
        self.target_var.set(defaults.target)
        self.numeric_edits["game_sensitivity"].force_confirm(
            defaults.game_sensitivity)
        self.numeric_edits["tracking_strength"].force_confirm(
            defaults.tracking_strength)
        self.set_numeric_text("game_sensitivity", defaults.game_sensitivity)
        self.set_numeric_text("tracking_strength", defaults.tracking_strength)
        self.preview_vars["enabled"].set(False)
        for option in PREVIEW_COMMANDS:
            if option != "enabled":
                self.preview_vars[option].set(
                    option != "show_benchmark_timestamp")
        for field, _, _ in HOTKEY_FIELDS:
            self.hotkey_vars[field].set(display_hotkey(str(getattr(defaults, field))))
        self.other_features_syncing = True
        try:
            self.head_body_adaptive_var.set(False)
            self.body_aim_height_var.set(
                str(BODY_AIM_HEIGHT_DEFAULT_PERCENT))
            self.body_aim_height_scale_var.set(
                float(BODY_AIM_HEIGHT_DEFAULT_PERCENT))
        finally:
            self.other_features_syncing = False
        self.save_settings()
        if self.connected:
            for command, value in (
                ("set_target", defaults.target),
                ("set_game_sensitivity", defaults.game_sensitivity),
                ("set_tracking_strength", defaults.tracking_strength),
                ("set_hotkey_pause", defaults.hotkey_pause),
                ("set_hotkey_resume", defaults.hotkey_resume),
                ("set_hotkey_ct_head", defaults.hotkey_ct_head),
                ("set_hotkey_t_head", defaults.hotkey_t_head),
                *((preview_command_for(option), bool(variable.get()))
                  for option, variable in self.preview_vars.items()),
            ):
                self.submit_command(command, value)
        self.begin_other_feature_transaction(
            {
                HEAD_BODY_ADAPTIVE_PARAMETER: False,
                BODY_ANCHOR_OFFSET_PARAMETER: 0.22,
            },
            success_message="默认参数已恢复并应用。",
        )
        self.append_log("已提交默认参数恢复。")

    def status_poll_interval_ms(self) -> int:
        try:
            window_state = self.root.state()
        except Exception:
            window_state = "normal"
        return select_poll_interval_ms(
            self.benchmark_mode or self.benchmark_session_active,
            window_state,
        )

    def poll_status(self) -> None:
        self.request_status(force=False)
        if not self.closing:
            self.root.after(self.status_poll_interval_ms(), self.poll_status)

    def request_status(self, force: bool, start_if_missing: bool = False) -> None:
        if self.poll_inflight:
            return
        self.poll_inflight = True
        threading.Thread(target=self.status_worker, args=(start_if_missing,), daemon=True).start()

    def status_worker(self, start_if_missing: bool) -> None:
        response, error = self.client.request("get_status", timeout=SOCKET_TIMEOUT_SEC)
        self.ui_queue.put(("poll", {"response": response, "error": error, "start_if_missing": start_if_missing}))

    @staticmethod
    def set_if_changed(variable: StringVar, value: str) -> None:
        if variable.get() != value:
            variable.set(value)

    def apply_status(self, status: dict[str, Any]) -> None:
        was_benchmark_mode = self.benchmark_mode
        self.connected = bool(status.get("running", False))
        self.paused = bool(status.get("paused", False))
        self.benchmark_mode = bool(status.get("tracking_trace_recording", False))
        if self.benchmark_mode and not was_benchmark_mode:
            self.cancel_hotkey_capture()
        if self.connected:
            self.status_syncing = True
            try:
                runtime_target = str(status.get("target", "") or "")
                if runtime_target in TARGET_OPTIONS:
                    self.set_if_changed(self.target_var, runtime_target)
                game_sensitivity = float(status.get("game_sensitivity", 0) or 0)
                if (game_sensitivity > 0.0 and
                        self.numeric_edits["game_sensitivity"].sync_runtime(
                            game_sensitivity)):
                    self.set_if_changed(
                        self.game_sensitivity_var, f"{game_sensitivity:.3f}")
                tracking_strength = float(status.get("tracking_strength", 0) or 0)
                if (0.5 <= tracking_strength <= 1.5 and
                        self.numeric_edits["tracking_strength"].sync_runtime(
                            tracking_strength)):
                    self.set_if_changed(
                        self.tracking_strength_var, f"{tracking_strength:.3f}")
                confidence = float(status.get("conf_threshold", -1) or 0)
                if 0.0 <= confidence <= 1.0:
                    self.set_if_changed(
                        self.conf_text,
                        f"解码 0.25 / 低置信度 0.30 / 高置信度 {confidence:.2f}")
                nms = float(status.get("nms_threshold", -1) or 0)
                if 0.0 <= nms <= 1.0:
                    self.set_if_changed(self.nms_text, "关闭（端到端模型）")
                for option, variable in self.preview_vars.items():
                    field = "preview_enabled" if option == "enabled" else f"preview_{option}"
                    if field in status:
                        variable.set(bool(status[field]))
                for field, _, _ in HOTKEY_FIELDS:
                    if field in status:
                        try:
                            self.set_if_changed(
                                self.hotkey_vars[field],
                                display_hotkey(normalize_hotkey(str(status[field]))))
                        except ValueError:
                            pass
            finally:
                self.status_syncing = False
        self.set_if_changed(
            self.connection_text, "已连接" if self.connected else "未连接")
        if hasattr(self, "current_aim_point_text"):
            self.set_if_changed(
                self.current_aim_point_text, current_aim_point_label(status))
        self.set_if_changed(self.pause_text, "恢复" if self.paused else "暂停")
        self.set_if_changed(
            self.runtime_text,
            f"TensorRT RTX 混合 FP16/FP32 · {status.get('driver', '-')} · "
            f"运行 {int(status.get('uptime', 0) or 0)} 秒")
        self.set_if_changed(
            self.performance_text,
            f"采集 {float(status.get('capture_fps', 0) or 0):.1f} · 实际推理 {float(status.get('infer_fps', 0) or 0):.1f} · 推理容量 {float(status.get('infer_capacity_fps', 0) or 0):.1f} · 控制 {float(status.get('control_hz', 0) or 0):.1f}")
        lock_state = str(status.get("lock_state", "-") or "-")
        reported_track = int(status.get("track_id", 0) or 0)
        active_track = (
            0 if lock_state.casefold() in {"searching", "lost"}
            else reported_track
        )
        last_track = reported_track if active_track == 0 and reported_track > 0 else 0
        tracking_detail = (
            f"{lock_state_label(lock_state)} | 目标 {status.get('target', '-')}"
            f" | 当前轨迹 {active_track}"
            + (f" | 上一轨迹 {last_track}" if last_track else "")
            + f" | 候选 {int(status.get('candidate_count', 0) or 0)}"
            + f" | 切换 {int(status.get('track_switch_count', 0) or 0)}"
            + f" | 游戏灵敏度 {float(status.get('game_sensitivity', 0) or 0):.3f}"
            + f" | 跟踪强度 {float(status.get('tracking_strength', 0) or 0):.2f}"
            + f" | 置信度/NMS {float(status.get('conf_threshold', 0) or 0):.2f}"
            + f"/{float(status.get('nms_threshold', 0) or 0):.2f}"
        )
        self.set_if_changed(self.tracking_text, tracking_detail)
        self.set_if_changed(
            self.latency_text,
            f"目标年龄 {float(status.get('target_age_ms', 0) or 0):.1f} ms · 流水线 P95 {float(status.get('infer_pipeline_ms_p95', 0) or 0):.2f} ms · 抖动 {float(status.get('near_target_jitter_rms_px', 0) or 0):.2f} px")
        self.set_if_changed(
            self.capture_text,
            format_capture_status(status))
        requested_mode = str(status.get("requested_gpu_mode", "-") or "-")
        active_mode = str(status.get("active_gpu_mode", "-") or "-")
        self_test = "通过" if status.get("gpu_mode_self_test_passed") else "失败"
        fallback = str(status.get("gpu_mode_fallback_reason", "") or "")
        self.set_if_changed(self.optimization_text,
            f"GPU {requested_mode} → {active_mode} · 自检 {self_test}"
            + (f" · 回退原因 {fallback}" if fallback else "")
        )
        self.set_if_changed(
            self.error_text, str(status.get("last_error", "") or "-"))
        self.set_if_changed(
            self.preview_telemetry_text,
            format_preview_telemetry(
                status, bool(self.preview_vars["enabled"].get())))
        self.update_buttons()

    def drain_queue(self) -> None:
        processed = 0
        log_messages: list[str] = []
        while True:
            try:
                kind, payload = self.ui_queue.get_nowait()
            except queue.Empty:
                break
            processed += 1
            if kind == "log":
                log_messages.append(str(payload))
            elif kind == "poll":
                self.poll_inflight = False
                response = payload.get("response")
                if response:
                    try:
                        validate_runtime_status(response)
                    except ValueError as exc:
                        response = None
                        self.append_log(f"拒绝连接不匹配的运行实例：{exc}")
                if response:
                    if not self.connected:
                        self.append_log("已连接到 AIMe 控制端口。")
                    self.apply_status(response)
                    if payload.get("start_if_missing"):
                        self.owns_process = False
                        if not self.benchmark_controls_locked():
                            self.apply_live_settings_async()
                else:
                    was_connected = self.connected
                    self.connected = False
                    self.connection_text.set("未连接")
                    self.update_buttons()
                    if was_connected:
                        self.append_log("控制端口断开。")
                    if payload.get("start_if_missing"):
                        self.start_aimer()
            elif kind == "tracking_parameters":
                self.tracking_poll_inflight = False
                response = payload.get("response")
                if response:
                    try:
                        self.tracking_edits.load_runtime_response(
                            response, preserve_pending=True)
                        self.sync_other_features_from_tracking_snapshot()
                        self.update_tracking_parameter_status()
                        self.refresh_tracking_parameter_table()
                    except (TrackingProfileError, ValueError) as exc:
                        self.tracking_operation_text.set(
                            self.tracking_error_text(exc))
                        self.append_log(
                            f"跟踪参数轮询失败：{type(exc).__name__}: {exc}")
                elif payload.get("error") and self.connected:
                    self.tracking_operation_text.set("跟踪参数暂时无法读取。")
                self.update_buttons()
            elif kind == "status":
                self.apply_status(payload)
            elif kind == "benchmark_session":
                self.apply_benchmark_session_poll(payload)
            elif kind == "numeric_command_result":
                self.apply_numeric_command_result(payload)
            elif kind == "started":
                self.operation_inflight = False
                self.append_log("AIMe 启动完成。")
                self.apply_status(payload)
            elif kind == "stopped":
                self.operation_inflight = False
                self.connected = False
                self.paused = False
                self.process = None
                self.owns_process = False
                if payload.get("forced"):
                    self.append_log("自启动进程未正常退出，已按 PID 强制结束。")
                for error in payload.get("errors", []):
                    self.append_log(error)
                self.connection_text.set("未连接")
                self.update_buttons()
                if payload.get("restart") and not self.closing:
                    self.root.after(200, self.start_aimer)
                elif self.closing:
                    self.root.destroy()
            elif kind == "benchmark_started":
                self.benchmark_operation_inflight = False
                self.benchmark_session_id = str(payload["session_id"])
                self.benchmark_stage_text.set("正在启动")
                self.append_log(
                    "Benchmark 子进程已启动："
                    f"PID {payload['pid']}，会话 {payload['session_id']}")
                self.update_buttons()
            elif kind == "benchmark_stop_requested":
                self.benchmark_operation_inflight = False
                self.benchmark_stop_request_pending = True
                self.append_log("已请求 Benchmark 停止并生成报告。")
                self.update_buttons()
            elif kind == "benchmark_process_exit":
                process = payload.get("process")
                if self.benchmark_process is process:
                    self.benchmark_process = None
                self.benchmark_operation_inflight = False
                self.append_log(
                    "Benchmark 子进程已退出："
                    f"返回码 {payload.get('return_code')}")
                if not self.benchmark_session_active:
                    return_code = payload.get("return_code")
                    if return_code not in (0, 130):
                        self.benchmark_stage_text.set("失败")
                        self.benchmark_result_status_text.set(
                            f"失败（子进程返回码 {return_code}）")
                self.update_buttons()
            elif kind == "benchmark_operation_error":
                self.benchmark_operation_inflight = False
                self.benchmark_stop_request_pending = False
                if (not self.benchmark_process_running() and
                        not self.benchmark_session_active):
                    self.benchmark_session_id = None
                self.append_log(str(payload))
                self.update_buttons()
                messagebox.showerror("Benchmark", str(payload))
            elif kind == "tracking_operation_success":
                self.tracking_operation_inflight = False
                try:
                    self.tracking_edits.load_runtime_response(
                        payload["snapshot"], preserve_pending=False)
                    self.settings = panel_settings_from_dict(
                        dict(payload["settings"]))
                    self.sync_other_features_from_tracking_snapshot(force=True)
                    self.tracking_operation_text.set(str(payload["message"]))
                    self.refresh_tracking_parameter_table()
                except (TrackingProfileError, ValueError, TypeError) as exc:
                    self.tracking_operation_text.set(self.tracking_error_text(exc))
                    self.append_log(
                        f"参数事务结果读取失败：{type(exc).__name__}: {exc}")
                self.update_buttons()
            elif kind == "tracking_export_success":
                self.tracking_operation_inflight = False
                self.tracking_operation_text.set(str(payload["message"]))
                self.append_log(f"参数已导出：{payload['path']}")
                self.update_buttons()
            elif kind == "tracking_operation_error":
                self.tracking_operation_inflight = False
                snapshot = payload.get("snapshot")
                if isinstance(snapshot, dict):
                    try:
                        self.tracking_edits.load_runtime_response(
                            snapshot, preserve_pending=True)
                    except (TrackingProfileError, ValueError):
                        pass
                self.body_height_editing = False
                self.sync_other_features_from_tracking_snapshot(force=True)
                self.tracking_operation_text.set(str(payload["message"]))
                self.append_log(f"参数事务失败：{payload.get('detail', '')}")
                self.update_buttons()
            elif kind in ("operation_error", "command_error"):
                self.operation_inflight = False
                self.append_log(str(payload))
                self.update_buttons()
                if kind == "operation_error":
                    messagebox.showerror("AIMe", str(payload))
        if log_messages:
            self.append_logs(log_messages)
        if not self.closing:
            interval = (ACTIVE_QUEUE_INTERVAL_MS
                        if processed or self.operation_inflight or
                        self.hotkey_capture_window is not None
                        else IDLE_QUEUE_INTERVAL_MS)
            self.root.after(interval, self.drain_queue)

    def apply_live_settings_async(self) -> None:
        threading.Thread(target=self.live_settings_worker, daemon=True).start()

    def live_settings_worker(self) -> None:
        try:
            self.apply_live_settings_sync()
        except Exception as exc:  # noqa: BLE001
            self.ui_queue.put(("command_error", f"应用设置失败: {exc}"))

    def update_buttons(self) -> None:
        busy = self.operation_inflight or self.tracking_operation_inflight
        protected = self.benchmark_controls_locked()
        self.start_button.configure(
            state="disabled" if protected or busy or self.connected else "normal")
        self.stop_button.configure(
            state="normal" if not protected and not busy and
            (self.connected or self.process) else "disabled")
        self.pause_button.configure(
            state="normal" if not protected and not busy and self.connected
            else "disabled")
        self.restart_button.configure(
            state="normal" if not protected and not busy else "disabled")
        self.default_button.configure(
            state="normal" if self.other_features_editing_allowed()
            else "disabled")
        self.target_combo.configure(state="disabled" if protected else "readonly")
        mutable_state = "disabled" if protected else "normal"
        self.game_sensitivity_entry.configure(state=mutable_state)
        self.tracking_strength_entry.configure(state=mutable_state)
        for button in self.hotkey_action_buttons:
            button.configure(state=mutable_state)
        for button in self.preview_checkbuttons:
            button.configure(state=mutable_state)
        other_features_state = (
            "normal" if self.other_features_editing_allowed() else "disabled")
        self.head_body_adaptive_checkbutton.configure(
            state=other_features_state)
        self.body_aim_height_scale.configure(state=other_features_state)
        self.body_aim_height_spinbox.configure(state=other_features_state)
        benchmark_input_state = "disabled" if protected else "normal"
        for widget in self.benchmark_input_widgets:
            if isinstance(widget, ttk.Combobox):
                widget.configure(
                    state="disabled" if protected else "readonly")
            else:
                widget.configure(state=benchmark_input_state)
        self.benchmark_start_button.configure(
            state=("normal" if self.connected and not busy and not protected
                   else "disabled"))
        self.benchmark_stop_button.configure(
            state=("normal" if self.benchmark_session_active and
                   self.benchmark_session_authorized and
                   not self.benchmark_stop_request_pending and
                   not self.benchmark_operation_inflight else "disabled"))
        try:
            result_directory = validate_benchmark_result_directory(
                self.benchmark_output_text.get())
        except (OSError, ValueError):
            result_directory = None
        self.benchmark_open_dir_button.configure(
            state="normal" if result_directory is not None else "disabled")
        summary_available = bool(
            result_directory is not None and
            (result_directory / "summary.md").is_file())
        self.benchmark_open_summary_button.configure(
            state="normal" if summary_available else "disabled")
        tracking_locked = bool(protected or self.tracking_edits.locked)
        tracking_editable = bool(
            self.connected and not tracking_locked
            and not self.tracking_operation_inflight)
        for button in (
            self.tracking_import_button,
            self.tracking_import_analysis_button,
            self.tracking_export_button,
            self.tracking_apply_button,
            self.tracking_reset_button,
        ):
            button.configure(
                state="normal" if tracking_editable else "disabled")
        self.tracking_cancel_button.configure(
            state=("normal" if tracking_editable
                   and self.tracking_edits.pending_count > 0
                   else "disabled"))
        self.tracking_stage_button.configure(
            state="normal" if self.tracking_editing_allowed() else "disabled")
        selected_definition = self.tracking_edits.definitions_by_name.get(
            self.tracking_selected_parameter)
        if selected_definition is not None:
            if bool(selected_definition.get("read_only")):
                self.tracking_editor_entry.configure(state="readonly")
            else:
                self.tracking_editor_entry.configure(
                    state="normal" if self.tracking_editing_allowed()
                    else "disabled")
        self.update_tracking_parameter_status()

    def on_close(self) -> None:
        if self.closing:
            return
        self.closing = True
        self.cancel_hotkey_capture()
        benchmark_protected = self.benchmark_controls_locked()
        if not benchmark_protected and not self.status_syncing:
            try:
                self.save_settings()
            except OSError:
                pass
        if benchmark_protected:
            self.owns_process = False
            self.root.destroy()
            return
        if self.connected or self.process:
            self.operation_inflight = True
            threading.Thread(target=self.stop_worker, args=(False,), daemon=True).start()
            self.root.after(3500, self.force_close)
        else:
            self.root.destroy()

    def force_close(self) -> None:
        try:
            self.root.destroy()
        except Exception:
            pass

    def run(self) -> None:
        self.root.mainloop()


def main() -> None:
    AIMeControlPanel().run()


if __name__ == "__main__":
    main()
