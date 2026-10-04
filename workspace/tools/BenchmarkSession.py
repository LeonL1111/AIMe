from __future__ import annotations

import atexit
import ctypes
import ctypes.wintypes as wintypes
import json
import os
import sys
import threading
import time
import uuid
from datetime import datetime, timezone
from pathlib import Path
from typing import Any, Callable, Mapping


SESSION_SCHEMA = "aimer.v1.23.benchmark-session.v1"
COMMAND_SCHEMA = "aimer.v1.23.benchmark-command.v1"
PANEL_AUTHORIZATION_SCHEMA = "aimer.v1.23.benchmark-panel-authorization.v1"
from AIMePaths import DATA_DIR as SESSION_DATA_DIR
import AIMePaths
_WORKER = getattr(AIMePaths, 'WORKER_LAUNCH', None)
SESSION_PATH = SESSION_DATA_DIR / "benchmark-session.json"
COMMAND_PATH = SESSION_DATA_DIR / "benchmark-command.json"
PROCESS_LOG_PATH = SESSION_DATA_DIR / "benchmark-process.log"
PANEL_AUTHORIZATION_PATH = (
    SESSION_DATA_DIR / "benchmark-panel-authorization.json")
SESSION_MUTEX_NAME = r"Local\AIMeV123BenchmarkSession"
SESSION_UPDATE_INTERVAL_SEC = 0.5
_active_runtime = None
if _WORKER is not None:
    import RuntimeContext
    import WorkerControl
    SESSION_SCHEMA = 'aime.v2.benchmark-session.v1'
    COMMAND_SCHEMA = 'aime.v2.benchmark-command.v1'
    PANEL_AUTHORIZATION_SCHEMA = 'aime.v2.benchmark-authorization.v1'
    SESSION_MUTEX_NAME = WorkerControl.mutex_name(_WORKER['context']['namespace_id'])
    PROCESS_LOG_PATH = SESSION_DATA_DIR / 'process.log'


def session_identity():
    if _WORKER is None:
        return {}
    return {key: _WORKER['launch'][key] for key in ('session_id', 'owner', 'namespace_id', 'instance_id', 'producer_id')}


def require_identity(value):
    if _WORKER is not None and any(value.get(key) != wanted for key, wanted in session_identity().items()):
        raise BenchmarkSessionError('WORKER_SESSION_IDENTITY')


def fail_active_session(reason):
    if _active_runtime is not None and not _active_runtime._finished:
        _active_runtime.finish('failed', error=reason)

SESSION_STATES = {
    "starting", "preflight", "warmup", "recording", "finalizing",
    "complete", "interrupted", "failed",
}
ACTIVE_STATES = {
    "starting", "preflight", "warmup", "recording", "finalizing",
}
TERMINAL_STATES = {"complete", "interrupted", "failed"}
OWNERS = {"external", "control_panel"}
MOUSE_LEFT_STATES = {"unknown", "pressed", "released"}
DISTANCE_COUNT_KEYS = ("far", "medium", "near")
AIM_REGION_COUNT_KEYS = (
    "body_frame_count",
    "head_fallback_frame_count",
    "aim_region_switch_count",
    "ambiguous_pair_count",
)
AIM_REGION_RESULT_COUNT_KEYS = (
    "tracking_body_frame_count",
    "tracking_head_fallback_frame_count",
    "acquisition_body_frame_count",
    "acquisition_head_fallback_frame_count",
    "aim_region_switch_count",
    "ambiguous_pair_count",
    "ambiguous_pair_frame_count",
)

_PROCESS_MUTEX_LOCK = threading.Lock()
_PROCESS_MUTEX_NAMES: set[str] = set()


class BenchmarkSessionError(RuntimeError):
    pass


def validate_nonnegative_integer_fields(
    payload: Mapping[str, Any],
    fields: tuple[str, ...],
    context: str,
) -> None:
    for field in fields:
        if field not in payload:
            continue
        value = payload[field]
        if isinstance(value, bool) or not isinstance(value, int) or value < 0:
            raise BenchmarkSessionError(
                f"{context} {field} must be a non-negative integer")


def validate_aim_region_result(result: Mapping[str, Any]) -> None:
    if "aim_region" not in result:
        return
    aim_region = result["aim_region"]
    if not isinstance(aim_region, Mapping):
        raise BenchmarkSessionError(
            "Benchmark session result aim_region must be a JSON object")
    validate_nonnegative_integer_fields(
        aim_region,
        AIM_REGION_RESULT_COUNT_KEYS,
        "Benchmark session aim_region",
    )


def utc_now() -> str:
    return datetime.now(timezone.utc).isoformat(timespec="milliseconds")


def new_session_id() -> str:
    return str(uuid.uuid4())


def validate_session_id(value: str) -> str:
    try:
        parsed = uuid.UUID(str(value))
    except (ValueError, AttributeError, TypeError) as exc:
        raise BenchmarkSessionError(
            f"invalid Benchmark session UUID: {value!r}") from exc
    return str(parsed)


def read_json_object(path: Path) -> dict[str, Any] | None:
    if _WORKER is not None:
        if not RuntimeContext.checked_absolute(path).exists():
            return None
        try:
            return RuntimeContext.read_json(path)
        except (OSError, ValueError) as error:
            raise BenchmarkSessionError('WORKER_SESSION_DOCUMENT') from error
    try:
        payload = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, UnicodeDecodeError, json.JSONDecodeError):
        return None
    return payload if isinstance(payload, dict) else None


def write_json_atomic(path: Path, payload: Mapping[str, Any]) -> None:
    if _WORKER is not None:
        path = RuntimeContext.checked_absolute(path)
        RuntimeContext.require_writable(_WORKER['context'], path)
        if not RuntimeContext.within(path, _WORKER['session_root']):
            raise BenchmarkSessionError('WORKER_SESSION_WRITE_SCOPE')
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary = path.with_name(
        f"{path.name}.tmp.{os.getpid()}.{threading.get_ident()}")
    try:
        temporary.write_text(
            json.dumps(payload, ensure_ascii=False, indent=2),
            encoding="utf-8",
        )
        replace_deadline = time.monotonic() + 1.0
        while True:
            try:
                os.replace(temporary, path)
                break
            except PermissionError:
                if time.monotonic() >= replace_deadline:
                    raise
                time.sleep(0.005)
    finally:
        try:
            temporary.unlink(missing_ok=True)
        except OSError:
            pass


def is_pid_running(pid: int) -> bool:
    if pid <= 0:
        return False
    if pid == os.getpid():
        return True
    if os.name != "nt":
        try:
            os.kill(pid, 0)
            return True
        except OSError:
            return False

    synchronize = 0x00100000
    wait_timeout = 0x00000102
    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    open_process = kernel32.OpenProcess
    open_process.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
    open_process.restype = wintypes.HANDLE
    wait_for_single_object = kernel32.WaitForSingleObject
    wait_for_single_object.argtypes = [wintypes.HANDLE, wintypes.DWORD]
    wait_for_single_object.restype = wintypes.DWORD
    close_handle = kernel32.CloseHandle
    close_handle.argtypes = [wintypes.HANDLE]
    close_handle.restype = wintypes.BOOL
    handle = open_process(synchronize, False, pid)
    if not handle:
        return False
    try:
        return wait_for_single_object(handle, 0) == wait_timeout
    finally:
        close_handle(handle)


def validate_session_snapshot(
    payload: Mapping[str, Any],
    *,
    require_active_pid: bool = True,
    pid_checker: Callable[[int], bool] | None = None,
) -> dict[str, Any]:
    if not isinstance(payload, Mapping):
        raise BenchmarkSessionError(
            "Benchmark session payload must be a JSON object")
    if payload.get("schema") != SESSION_SCHEMA:
        raise BenchmarkSessionError("Benchmark session schema does not match")
    require_identity(payload)

    session_id = validate_session_id(str(payload.get("session_id", "")))
    owner = str(payload.get("owner", ""))
    if owner not in OWNERS:
        raise BenchmarkSessionError(
            f"invalid Benchmark session owner: {owner!r}")
    state = str(payload.get("state", ""))
    if state not in SESSION_STATES:
        raise BenchmarkSessionError(
            f"invalid Benchmark session state: {state!r}")
    raw_pid = payload.get("pid")
    if isinstance(raw_pid, bool) or (_WORKER is not None and type(raw_pid) is not int):
        raise BenchmarkSessionError("Benchmark session PID must be an integer")
    try:
        pid = int(raw_pid)
    except (TypeError, ValueError) as exc:
        raise BenchmarkSessionError(
            "Benchmark session PID must be an integer") from exc
    if pid <= 0:
        raise BenchmarkSessionError("Benchmark session PID must be positive")

    for field in (
        "configuration", "counts", "timing", "distance_counts", "result",
    ):
        value = payload.get(field, {})
        if not isinstance(value, Mapping):
            raise BenchmarkSessionError(
                f"Benchmark session {field} must be a JSON object")
    validate_nonnegative_integer_fields(
        payload.get("counts", {}),
        AIM_REGION_COUNT_KEYS,
        "Benchmark session counts",
    )
    validate_aim_region_result(payload.get("result", {}))

    if require_active_pid and state in ACTIVE_STATES:
        if _WORKER is not None:
            process = WorkerControl.NativeProcess({'core_pid': pid,
                'process_creation_filetime': payload.get('process_creation_filetime'),
                'core_exe': payload.get('python_exe')})
            process.close()
        checker = pid_checker or is_pid_running
        if not checker(pid):
            raise BenchmarkSessionError(
                f"active Benchmark session PID is not running: {pid}")

    normalized = dict(payload)
    normalized["session_id"] = session_id
    normalized["owner"] = owner
    normalized["state"] = state
    normalized["phase"] = state
    normalized["pid"] = pid
    return normalized


def load_session_snapshot(
    *,
    data_dir: Path = SESSION_DATA_DIR,
    require_active_pid: bool = True,
    pid_checker: Callable[[int], bool] | None = None,
) -> dict[str, Any] | None:
    path = Path(data_dir) / SESSION_PATH.name
    try:
        text = path.read_text(encoding="utf-8")
    except FileNotFoundError:
        return None
    except (OSError, UnicodeDecodeError):
        raise
    try:
        payload = json.loads(text)
    except json.JSONDecodeError as exc:
        raise BenchmarkSessionError(
            f"Benchmark session JSON is invalid: {exc}") from exc
    return validate_session_snapshot(
        payload,
        require_active_pid=require_active_pid,
        pid_checker=pid_checker,
    )


def write_panel_authorization(
    session_id: str,
    *,
    data_dir: Path = SESSION_DATA_DIR,
) -> dict[str, Any]:
    normalized_session_id = validate_session_id(session_id)
    if _WORKER is not None and normalized_session_id != session_identity()['session_id']:
        raise BenchmarkSessionError('WORKER_SESSION_IDENTITY')
    payload = {
        "schema": PANEL_AUTHORIZATION_SCHEMA,
        "session_id": normalized_session_id,
        "created_at": utc_now(),
        "created_epoch_ms": int(time.time() * 1000.0),
    }
    payload.update(session_identity())
    write_json_atomic(
        Path(data_dir) / PANEL_AUTHORIZATION_PATH.name, payload)
    return payload


def load_panel_authorization(
    *,
    data_dir: Path = SESSION_DATA_DIR,
) -> dict[str, Any] | None:
    path = Path(data_dir) / PANEL_AUTHORIZATION_PATH.name
    if _WORKER is not None:
        payload = read_json_object(path)
        if payload is None:
            return None
        require_identity(payload)
        if payload.get('schema') != PANEL_AUTHORIZATION_SCHEMA:
            raise BenchmarkSessionError('WORKER_SESSION_AUTHORIZATION')
        return payload
    try:
        text = path.read_text(encoding="utf-8")
    except FileNotFoundError:
        return None
    except (OSError, UnicodeDecodeError):
        raise
    try:
        payload = json.loads(text)
    except json.JSONDecodeError as exc:
        raise BenchmarkSessionError(
            f"Benchmark panel authorization JSON is invalid: {exc}") from exc
    if not isinstance(payload, Mapping):
        raise BenchmarkSessionError(
            "Benchmark panel authorization must be a JSON object")
    if payload.get("schema") != PANEL_AUTHORIZATION_SCHEMA:
        raise BenchmarkSessionError(
            "Benchmark panel authorization schema does not match")
    normalized = dict(payload)
    normalized["session_id"] = validate_session_id(
        str(payload.get("session_id", "")))
    return normalized


def panel_authorization_matches(
    session: Mapping[str, Any] | None,
    authorization: Mapping[str, Any] | None,
) -> bool:
    if not session or not authorization:
        return False
    if _WORKER is not None:
        try:
            require_identity(session)
            require_identity(authorization)
        except BenchmarkSessionError:
            return False
    return (
        session.get("schema") == SESSION_SCHEMA
        and str(session.get("owner", "")) == "control_panel"
        and authorization.get("schema") == PANEL_AUTHORIZATION_SCHEMA
        and str(session.get("session_id", ""))
        == str(authorization.get("session_id", ""))
    )


class _NamedMutex:
    def __init__(self, name: str) -> None:
        self.name = name
        self.handle: int | None = None
        self.acquired = False

    def acquire(self) -> None:
        with _PROCESS_MUTEX_LOCK:
            if self.name in _PROCESS_MUTEX_NAMES:
                raise BenchmarkSessionError(
                    "another Benchmark session is already active")
            _PROCESS_MUTEX_NAMES.add(self.name)
        try:
            if os.name == "nt":
                kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
                create_mutex = kernel32.CreateMutexW
                create_mutex.argtypes = [
                    ctypes.c_void_p, wintypes.BOOL, wintypes.LPCWSTR]
                create_mutex.restype = wintypes.HANDLE
                wait_for_single_object = kernel32.WaitForSingleObject
                wait_for_single_object.argtypes = [
                    wintypes.HANDLE, wintypes.DWORD]
                wait_for_single_object.restype = wintypes.DWORD
                handle = create_mutex(None, False, self.name)
                if not handle:
                    raise BenchmarkSessionError(
                        f"failed to create Benchmark session mutex: "
                        f"WinError {ctypes.get_last_error()}")
                self.handle = int(handle)
                wait_result = wait_for_single_object(handle, 0)
                if wait_result not in {0x00000000, 0x00000080}:
                    kernel32.CloseHandle(handle)
                    self.handle = None
                    raise BenchmarkSessionError(
                        "another Benchmark session is already active")
            self.acquired = True
        except Exception:
            with _PROCESS_MUTEX_LOCK:
                _PROCESS_MUTEX_NAMES.discard(self.name)
            raise

    def release(self) -> None:
        if not self.acquired:
            return
        try:
            if os.name == "nt" and self.handle is not None:
                kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
                kernel32.ReleaseMutex(wintypes.HANDLE(self.handle))
                kernel32.CloseHandle(wintypes.HANDLE(self.handle))
        finally:
            self.handle = None
            self.acquired = False
            with _PROCESS_MUTEX_LOCK:
                _PROCESS_MUTEX_NAMES.discard(self.name)


class BenchmarkSessionRuntime:
    def __init__(
        self,
        *,
        owner: str,
        session_id: str | None = None,
        run_dir: Path | None = None,
        data_dir: Path = SESSION_DATA_DIR,
        mutex_name: str = SESSION_MUTEX_NAME,
        update_interval_sec: float = SESSION_UPDATE_INTERVAL_SEC,
        pid: int | None = None,
        monotonic: Callable[[], float] = time.monotonic,
        wall_time: Callable[[], float] = time.time,
        configuration: Mapping[str, Any] | None = None,
        total_duration_sec: float = 0.0,
        atomic_writer: Callable[[Path, Mapping[str, Any]], None] =
            write_json_atomic,
    ) -> None:
        if owner not in OWNERS:
            raise BenchmarkSessionError(
                f"invalid Benchmark session owner: {owner!r}")
        if update_interval_sec <= 0.0:
            raise BenchmarkSessionError(
                "Benchmark session update interval must be positive")
        if total_duration_sec < 0.0:
            raise BenchmarkSessionError(
                "Benchmark total duration must not be negative")
        self.owner = owner
        self.session_id = validate_session_id(
            session_id or new_session_id())
        self.run_dir = Path(run_dir) if run_dir is not None else None
        self.data_dir = Path(data_dir)
        self.session_path = self.data_dir / SESSION_PATH.name
        self.command_path = self.data_dir / COMMAND_PATH.name
        self.process_log_path = self.data_dir / PROCESS_LOG_PATH.name
        self.pid = int(pid if pid is not None else os.getpid())
        self.update_interval_sec = update_interval_sec
        self._monotonic = monotonic
        self._wall_time = wall_time
        self._atomic_writer = atomic_writer
        self._initial_configuration = dict(configuration or {})
        self._total_duration_sec = float(total_duration_sec)
        self._mutex = _NamedMutex(mutex_name)
        self._state_lock = threading.Lock()
        self._stop_thread = threading.Event()
        self._wake_thread = threading.Event()
        self._stop_requested = threading.Event()
        self._thread: threading.Thread | None = None
        self._started = False
        self._finished = False
        self._last_flush = -float("inf")
        self._last_command_id = ""
        self._publisher_error = ""
        self._payload: dict[str, Any] = {}
        if _WORKER is not None:
            require_identity(dict(session_identity(), session_id=self.session_id, owner=self.owner))
            if not RuntimeContext.checked_absolute(self.data_dir) == _WORKER['session_root']:
                raise BenchmarkSessionError('WORKER_SESSION_LOCATION')

    @property
    def stop_requested(self) -> bool:
        return self._stop_requested.is_set()

    @property
    def stop_reason(self) -> str:
        with self._state_lock:
            return str(self._payload.get("stop_reason", "") or "")

    @property
    def publisher_error(self) -> str:
        with self._state_lock:
            return self._publisher_error

    def start(self) -> None:
        global _active_runtime
        if self._started:
            raise BenchmarkSessionError("Benchmark session already started")
        self.data_dir.mkdir(parents=True, exist_ok=True)
        self._mutex.acquire()
        try:
            previous = read_json_object(self.session_path)
            if _WORKER is not None and previous is not None:
                raise BenchmarkSessionError('WORKER_SESSION_UUID_USED')
            stale_recovered = False
            if previous and str(previous.get("state", "")) in ACTIVE_STATES:
                previous_pid = int(previous.get("pid", 0) or 0)
                if is_pid_running(previous_pid):
                    raise BenchmarkSessionError(
                        "another Benchmark session is already active")
                stale_recovered = True
            now_epoch_ms = int(self._wall_time() * 1000.0)
            self._payload = {
                "schema": SESSION_SCHEMA,
                "session_id": self.session_id,
                "owner": self.owner,
                "pid": self.pid,
                "state": "starting",
                "phase": "starting",
                "progress": 0.0,
                "run_dir": str(self.run_dir) if self.run_dir else "",
                "started_at": utc_now(),
                "started_epoch_ms": now_epoch_ms,
                "updated_at": utc_now(),
                "update_sequence": 0,
                "counts": {},
                "configuration": dict(self._initial_configuration),
                "timing": {
                    "total_duration_sec": self._total_duration_sec,
                    "elapsed_sec": 0.0,
                    "remaining_sec": self._total_duration_sec,
                },
                "distance_counts": {
                    key: 0 for key in DISTANCE_COUNT_KEYS
                },
                "mouse_left_state": "unknown",
                "result": {},
                "error": "",
                "publisher_error": "",
                "stop_requested": False,
                "stop_reason": "",
                "last_command_id": "",
                "ignored_command_count": 0,
                "stale_session_recovered": stale_recovered,
            }
            if _WORKER is not None:
                if self.owner == 'control_panel':
                    authorization = load_panel_authorization(data_dir=self.data_dir)
                    if not authorization:
                        raise BenchmarkSessionError('WORKER_SESSION_AUTHORIZATION')
                self._payload.update(session_identity())
                self._payload.update(WorkerControl.own_identity())
                self._payload['core_pid'] = _WORKER['launch']['core_identity']['core_pid']
                self._payload['core_process_creation_filetime'] = _WORKER['launch']['core_identity']['process_creation_filetime']
                _active_runtime = self
            self._started = True
            self._flush(force=True)
            self._thread = threading.Thread(
                target=self._run,
                name="AIMeBenchmarkSession",
                daemon=True,
            )
            self._thread.start()
            atexit.register(self._atexit_close)
        except Exception:
            self._mutex.release()
            raise

    def update(
        self,
        state: str,
        *,
        progress: float | None = None,
        run_dir: Path | None = None,
        counts: Mapping[str, Any] | None = None,
        result: Mapping[str, Any] | None = None,
        configuration: Mapping[str, Any] | None = None,
        total_duration_sec: float | None = None,
        elapsed_sec: float | None = None,
        distance_counts: Mapping[str, Any] | None = None,
        mouse_left_state: str | None = None,
        error: str | None = None,
        force: bool = False,
    ) -> None:
        if state not in SESSION_STATES:
            raise BenchmarkSessionError(
                f"invalid Benchmark session state: {state!r}")
        if not self._started or self._finished:
            raise BenchmarkSessionError("Benchmark session is not active")
        with self._state_lock:
            self._payload["state"] = state
            self._payload["phase"] = state
            if progress is not None:
                self._payload["progress"] = max(
                    0.0, min(float(progress), 1.0))
            if run_dir is not None:
                self.run_dir = Path(run_dir)
                self._payload["run_dir"] = str(self.run_dir)
            if counts is not None:
                validate_nonnegative_integer_fields(
                    counts,
                    AIM_REGION_COUNT_KEYS,
                    "Benchmark session counts",
                )
                self._payload["counts"] = dict(counts)
            if configuration is not None:
                self._payload["configuration"] = dict(configuration)
            timing = dict(self._payload.get("timing", {}))
            if total_duration_sec is not None:
                if total_duration_sec < 0.0:
                    raise BenchmarkSessionError(
                        "Benchmark total duration must not be negative")
                timing["total_duration_sec"] = float(total_duration_sec)
            if elapsed_sec is not None:
                timing["elapsed_sec"] = max(0.0, float(elapsed_sec))
            total = max(0.0, float(timing.get(
                "total_duration_sec", self._total_duration_sec) or 0.0))
            elapsed = max(0.0, float(timing.get("elapsed_sec", 0.0) or 0.0))
            timing["total_duration_sec"] = total
            timing["elapsed_sec"] = elapsed
            timing["remaining_sec"] = max(0.0, total - elapsed)
            self._payload["timing"] = timing
            if distance_counts is not None:
                self._payload["distance_counts"] = {
                    key: max(0, int(distance_counts.get(key, 0) or 0))
                    for key in DISTANCE_COUNT_KEYS
                }
            if mouse_left_state is not None:
                if mouse_left_state not in MOUSE_LEFT_STATES:
                    raise BenchmarkSessionError(
                        f"invalid mouse-left state: {mouse_left_state!r}")
                self._payload["mouse_left_state"] = mouse_left_state
            if result is not None:
                validate_aim_region_result(result)
                self._payload["result"] = dict(result)
            if error is not None:
                self._payload["error"] = str(error)
        if force:
            self._flush(force=True)
        self._wake_thread.set()

    def snapshot(self) -> dict[str, Any]:
        with self._state_lock:
            return json.loads(json.dumps(self._payload, ensure_ascii=False))

    def finish(
        self,
        state: str,
        *,
        result: Mapping[str, Any] | None = None,
        error: str = "",
    ) -> None:
        if self._finished:
            return
        if state not in TERMINAL_STATES:
            raise BenchmarkSessionError(
                f"terminal Benchmark state required, got {state!r}")
        publish_error: Exception | None = None
        try:
            if self._started:
                with self._state_lock:
                    self._payload["state"] = state
                    self._payload["phase"] = state
                    if state == "complete":
                        self._payload["progress"] = 1.0
                    if result is not None:
                        validate_aim_region_result(result)
                        self._payload["result"] = dict(result)
                    self._payload["error"] = str(error)
                self._stop_thread.set()
                self._wake_thread.set()
                if self._thread is not None and self._thread.is_alive():
                    self._thread.join(timeout=2.0)
                try:
                    self._flush(force=True)
                except Exception as exc:
                    publish_error = exc
        finally:
            self._finished = True
            try:
                atexit.unregister(self._atexit_close)
            except Exception:
                pass
            self._mutex.release()
        if publish_error is not None:
            raise publish_error

    def _run(self) -> None:
        try:
            while not self._stop_thread.is_set():
                self._poll_command()
                self._flush(force=False)
                self._wake_thread.wait(timeout=min(
                    0.1, self.update_interval_sec))
                self._wake_thread.clear()
        except Exception as exc:
            self._record_publisher_failure(exc)

    def _poll_command(self) -> None:
        command = read_json_object(self.command_path)
        if not command:
            return
        command_id = str(command.get("command_id", "") or "")
        if not command_id or command_id == self._last_command_id:
            return
        self._last_command_id = command_id
        created = command.get('created_epoch_ms', 0)
        if _WORKER is not None:
            created = created if type(created) is int and 0 <= created < (1 << 63) else -1
        else:
            created = int(created or 0)
        matches = (
            command.get("schema") == COMMAND_SCHEMA
            and command.get("command") == "stop"
            and str(command.get("session_id", "")) == self.session_id
            and created >= int(self._payload.get("started_epoch_ms", 0) or 0)
            and self.owner == "control_panel"
        )
        if _WORKER is not None:
            matches = (matches and command.get('requested_by') == self.owner
                       and all(command.get(key) == wanted for key, wanted in session_identity().items())
                       and command.get('process_creation_filetime') == self._payload.get('process_creation_filetime')
                       and type(command.get('pid')) is int and command.get('pid') == self.pid
                       and self._payload['state'] in ACTIVE_STATES)
        with self._state_lock:
            self._payload["last_command_id"] = command_id
            if matches:
                self._payload["stop_requested"] = True
                self._payload["stop_reason"] = "panel_stop_requested"
                self._stop_requested.set()
            else:
                self._payload["ignored_command_count"] = int(
                    self._payload.get("ignored_command_count", 0) or 0) + 1
        self._flush(force=True)

    def _flush(self, *, force: bool) -> None:
        now = self._monotonic()
        if not force and now - self._last_flush < self.update_interval_sec:
            return
        with self._state_lock:
            self._payload["updated_at"] = utc_now()
            self._payload["update_sequence"] = int(
                self._payload.get("update_sequence", 0) or 0) + 1
            payload = json.loads(json.dumps(
                self._payload, ensure_ascii=False))
        try:
            self._atomic_writer(self.session_path, payload)
        except Exception as exc:
            self._record_publisher_failure(exc)
            raise BenchmarkSessionError(
                f"Benchmark session publish failed: {exc}") from exc
        self._last_flush = now

    def _record_publisher_failure(self, error: BaseException) -> None:
        detail = f"{type(error).__name__}: {error}"
        with self._state_lock:
            if self._publisher_error:
                return
            self._publisher_error = detail
            self._payload["publisher_error"] = detail
            self._payload["error"] = (
                f"Benchmark session publish failed: {detail}")
            self._payload["stop_requested"] = True
            self._payload["stop_reason"] = (
                "benchmark_session_publish_error")
        self._stop_requested.set()
        self._stop_thread.set()
        self._wake_thread.set()
        print(
            f"Benchmark session publish failed: {detail}",
            file=sys.stderr,
            flush=True,
        )

    def _atexit_close(self) -> None:
        if self._started and not self._finished:
            try:
                self.finish(
                    "failed", error="Benchmark process exited before finalization")
            except Exception:
                self._mutex.release()


def request_stop(
    session_id: str,
    *,
    data_dir: Path = SESSION_DATA_DIR,
    requested_by: str = "control_panel",
    wall_time: Callable[[], float] = time.time,
) -> dict[str, Any]:
    normalized_session_id = validate_session_id(session_id)
    data_dir = Path(data_dir)
    session_path = data_dir / SESSION_PATH.name
    command_path = data_dir / COMMAND_PATH.name
    session = read_json_object(session_path)
    if not session:
        raise BenchmarkSessionError("no Benchmark session is available")
    if str(session.get("session_id", "")) != normalized_session_id:
        raise BenchmarkSessionError("Benchmark session UUID does not match")
    if str(session.get("owner", "")) != "control_panel":
        raise BenchmarkSessionError(
            "external Benchmark sessions are read-only in the control panel")
    if str(session.get("state", "")) not in ACTIVE_STATES:
        raise BenchmarkSessionError("Benchmark session is not active")
    if _WORKER is not None:
        require_identity(session)
        if requested_by != session['owner']:
            raise BenchmarkSessionError('WORKER_STOP_OWNER')
        validate_session_snapshot(session)
    command = {
        "schema": COMMAND_SCHEMA,
        "command": "stop",
        "command_id": str(uuid.uuid4()),
        "session_id": normalized_session_id,
        "requested_by": requested_by,
        "created_at": utc_now(),
        "created_epoch_ms": int(wall_time() * 1000.0),
    }
    if _WORKER is not None:
        command.update(session_identity())
        command.update(pid=session['pid'], process_creation_filetime=session['process_creation_filetime'])
    write_json_atomic(command_path, command)
    return command
