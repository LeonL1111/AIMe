"""Read the AIMe v2 runtime-context contract without discovering legacy paths or writing data."""
from __future__ import annotations

import ctypes
from ctypes import wintypes
import hashlib
import json
import math
import os
from pathlib import Path
import re
import uuid

DOCUMENT_LIMIT = 1024 * 1024
ARTIFACT_LIMIT = 64 * 1024 * 1024
PROTECTED_ROOTS = (Path("D:/AIMe"),)
_CONTEXT_KEYS = {
    "schema", "mode", "artifact_origin", "application_id", "app_version", "runtime_id",
    "workspace_id", "dev_channel", "test_run_id", "release_id", "build_id", "build_snapshot",
    "namespace_id", "instance_id", "manifest_file", "package_root", "paths", "cache_policy",
    "settings_schema", "start_paused", "launch_parameters",
}
_kernel = ctypes.WinDLL("kernel32", use_last_error=True)
_kernel.GetFileAttributesW.argtypes = [wintypes.LPCWSTR]
_kernel.GetFileAttributesW.restype = wintypes.DWORD
_kernel.CreateFileW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD,
                               ctypes.c_void_p, wintypes.DWORD, wintypes.DWORD, wintypes.HANDLE]
_kernel.CreateFileW.restype = wintypes.HANDLE
_kernel.GetFinalPathNameByHandleW.argtypes = [wintypes.HANDLE, wintypes.LPWSTR, wintypes.DWORD, wintypes.DWORD]
_kernel.GetFinalPathNameByHandleW.restype = wintypes.DWORD
_kernel.CloseHandle.argtypes = [wintypes.HANDLE]
_kernel.CloseHandle.restype = wintypes.BOOL
class _FileInfo(ctypes.Structure):
    _fields_ = [("attributes", wintypes.DWORD), ("creation", wintypes.FILETIME),
                ("access", wintypes.FILETIME), ("write", wintypes.FILETIME),
                ("volume", wintypes.DWORD), ("size_high", wintypes.DWORD),
                ("size_low", wintypes.DWORD), ("links", wintypes.DWORD),
                ("index_high", wintypes.DWORD), ("index_low", wintypes.DWORD)]
_kernel.GetFileInformationByHandle.argtypes = [wintypes.HANDLE, ctypes.POINTER(_FileInfo)]
_kernel.GetFileInformationByHandle.restype = wintypes.BOOL
_kernel.CompareStringOrdinal.argtypes = [wintypes.LPCWSTR, ctypes.c_int,
                                         wintypes.LPCWSTR, ctypes.c_int, wintypes.BOOL]
_kernel.CompareStringOrdinal.restype = ctypes.c_int


def fail(code):
    raise ValueError(code)


def _part(value):
    if (not value or value in (".", "..") or value.endswith((".", " "))
            or any(ord(c) < 32 or c in '<>:"|?*' for c in value)):
        fail("CTX_PATH_COMPONENT")
    stem = value.split(".", 1)[0].upper()
    if stem in ("CON", "PRN", "AUX", "NUL") or re.fullmatch(r"(COM|LPT)[1-9¹²³]", stem):
        fail("CTX_PATH_COMPONENT")


def _api_path(value):
    value = str(value).replace('/', '\\')
    return '\\\\?\\UNC\\' + value[2:] if value.startswith('\\\\') else '\\\\?\\' + value


def checked_absolute(value):
    value = os.fspath(value)
    try:
        value.encode("utf-8", errors="strict")
    except UnicodeError:
        fail("CTX_UTF16_PATH")
    if not value or len(value) > 32760 or "\0" in value:
        fail("CTX_UTF16_PATH")
    path = Path(value)
    if not path.is_absolute():
        fail("CTX_ABSOLUTE_PATH")
    for part in re.split(r"[\\/]", value[len(path.anchor):]):
        if part in (".", ".."):
            fail("CTX_PATH_COMPONENT")
    if len(value) > len(path.anchor) and value.endswith(("/", "\\")):
        fail("CTX_PATH_COMPONENT")
    if value.startswith(("\\\\.\\", "\\\\?\\")):
        fail("CTX_DEVICE_PATH")
    for part in path.parts[1:]:
        _part(part)
    existing = path
    missing = []
    while True:
        attrs = _kernel.GetFileAttributesW(_api_path(existing))
        if attrs != 0xFFFFFFFF:
            if attrs & 0x400:
                fail("CTX_REPARSE_POINT")
            if missing and not attrs & 0x10:
                fail("CTX_DIRECTORY_MISSING")
            break
        if ctypes.get_last_error() not in (2, 3):
            fail("CTX_PATH_ACCESS")
        if existing == existing.parent:
            fail("CTX_PATH_ROOT")
        missing.append(existing.name)
        existing = existing.parent
    for parent in (existing, *existing.parents):
        attrs = _kernel.GetFileAttributesW(_api_path(parent))
        if attrs == 0xFFFFFFFF or attrs & 0x400:
            fail("CTX_REPARSE_POINT")
    handle = _kernel.CreateFileW(_api_path(existing), 0x80, 7, None, 3, 0x02000000 | 0x00200000, None)
    if handle in (None, ctypes.c_void_p(-1).value):
        fail("CTX_PATH_ACCESS")
    try:
        info = _FileInfo()
        if not _kernel.GetFileInformationByHandle(handle, ctypes.byref(info)):
            fail("CTX_PATH_INFO")
        if not info.attributes & 0x10 and info.links > 1:
            fail("CTX_HARDLINK")
        needed = _kernel.GetFinalPathNameByHandleW(handle, None, 0, 0)
        if not needed or needed > 32760:
            fail("CTX_PATH_FINAL")
        buffer = ctypes.create_unicode_buffer(needed + 1)
        count = _kernel.GetFinalPathNameByHandleW(handle, buffer, len(buffer), 0)
        if not count or count >= len(buffer):
            fail("CTX_PATH_FINAL")
        final = buffer.value
    finally:
        _kernel.CloseHandle(handle)
    if final.startswith("\\\\?\\UNC\\"):
        final = "\\\\" + final[8:]
    elif final.startswith("\\\\?\\"):
        final = final[4:]
    return Path(final).joinpath(*reversed(missing))


def within(value, root):
    path = str(checked_absolute(value))
    base = str(checked_absolute(root))
    if _kernel.CompareStringOrdinal(path, -1, base, -1, True) == 2:
        return True
    prefix = base.rstrip("\\/") + "\\"
    return len(path) >= len(prefix) and _kernel.CompareStringOrdinal(
        path[:len(prefix)], -1, prefix, -1, True) == 2


def require_unprotected(value, protected_roots=PROTECTED_ROOTS):
    checked_absolute(value)
    for root in protected_roots:
        root = Path(root)
        if not root.is_absolute():
            fail("CTX_ABSOLUTE_PATH")
        if _kernel.GetFileAttributesW(_api_path(root.anchor)) == 0xFFFFFFFF:
            if ctypes.get_last_error() in (2, 3, 15):
                continue
            fail("CTX_PATH_ACCESS")
        if within(value, root):
            fail("CTX_PROTECTED_ROOT")


def require_writable(context, value, protected_roots=PROTECTED_ROOTS):
    require_unprotected(value, protected_roots)
    if not within(value, context["paths"]["data_root"]) or within(value, context["package_root"]):
        fail("CTX_WRITE_BOUNDARY")


def _pairs(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            fail("CTX_JSON_DUPLICATE_KEY")
        result[key] = value
    return result


def _json_values(value, depth=0):
    if depth > 32:
        fail("CTX_JSON_DEPTH")
    if isinstance(value, str):
        value.encode("utf-8", errors="strict")
    elif isinstance(value, dict):
        for key, child in value.items():
            key.encode("utf-8", errors="strict")
            _json_values(child, depth + 1)
    elif isinstance(value, list):
        for child in value:
            _json_values(child, depth + 1)
    elif isinstance(value, float) and not math.isfinite(value):
        fail("CTX_JSON_INVALID")


def _no_credentials(value):
    if isinstance(value, dict):
        for key, child in value.items():
            if key.lower() in ("auth_token", "private_key", "access_token", "lease_token"):
                fail("CTX_INLINE_CREDENTIAL")
            _no_credentials(child)
    elif isinstance(value, list):
        for child in value:
            _no_credentials(child)


def _bytes(file, limit):
    file = checked_absolute(file)
    try:
        size = file.stat().st_size
        if size > limit:
            fail("CTX_FILE_SIZE")
        with file.open("rb") as stream:
            raw = stream.read(size + 1)
        if len(raw) != size:
            fail("CTX_FILE_CHANGED")
    except OSError:
        fail("CTX_FILE_READ")
    return raw


def read_json(file):
    raw = _bytes(file, DOCUMENT_LIMIT)
    try:
        value = json.loads(raw.decode("utf-8-sig"), object_pairs_hook=_pairs,
                           parse_constant=lambda _: fail("CTX_JSON_INVALID"))
        _json_values(value)
    except (UnicodeError, json.JSONDecodeError, RecursionError):
        fail("CTX_JSON_INVALID")
    if not isinstance(value, dict):
        fail("CTX_JSON_OBJECT")
    return value


def _keys(value, expected):
    if not isinstance(value, dict) or set(value) != set(expected):
        fail("CTX_FIELDS")


def _text(value, key, limit=32760):
    item = value.get(key)
    if not isinstance(item, str):
        fail("CTX_FIELD_TYPE")
    if not item or len(item.encode("utf-8")) > limit or "\0" in item:
        fail("CTX_FIELD_STRING")
    return item


def _hash(value):
    if not isinstance(value, str) or not re.fullmatch("[0-9a-f]{64}", value):
        fail("CTX_HASH")


def _uuid(value):
    if not isinstance(value, str) or not re.fullmatch(
            "[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}", value):
        fail("CTX_UUID")
    if value == "00000000-0000-0000-0000-000000000000":
        fail("CTX_UUID")


def _identifier(value):
    if not isinstance(value, str) or not re.fullmatch("[A-Za-z0-9][A-Za-z0-9._-]{0,63}", value):
        fail("CTX_IDENTIFIER")
    _part(value)


def _child(root, relative):
    path = Path(relative)
    if path.is_absolute() or path.drive:
        fail("CTX_RELATIVE_PATH")
    if any(part in (".", "..") for part in re.split(r"[\\/]", relative)):
        fail("CTX_PATH_COMPONENT")
    for part in path.parts:
        _part(part)
    result = checked_absolute(Path(root) / path)
    if not within(result, root):
        fail("CTX_PATH_ESCAPE")
    return result


def _same(value, expected):
    if not within(value, expected) or not within(expected, value):
        fail("CTX_PATH_MISMATCH")


def _sha_file(file):
    return hashlib.sha256(_bytes(file, ARTIFACT_LIMIT)).hexdigest()


def _known_folder():
    class GUID(ctypes.Structure):
        _fields_ = [("data1", ctypes.c_uint32), ("data2", ctypes.c_uint16),
                    ("data3", ctypes.c_uint16), ("data4", ctypes.c_ubyte * 8)]
    folder = GUID.from_buffer_copy(uuid.UUID("f1b32785-6fba-4fcf-9d55-7b8e7f157091").bytes_le)
    shell = ctypes.WinDLL("shell32")
    shell.SHGetKnownFolderPath.argtypes = [ctypes.POINTER(GUID), wintypes.DWORD,
                                          wintypes.HANDLE, ctypes.POINTER(ctypes.c_void_p)]
    shell.SHGetKnownFolderPath.restype = ctypes.c_long
    value = ctypes.c_void_p()
    status = shell.SHGetKnownFolderPath(ctypes.byref(folder), 0x4000, None, ctypes.byref(value))
    if status < 0 or not value.value:
        fail("CTX_KNOWN_FOLDER")
    ole = ctypes.WinDLL("ole32")
    ole.CoTaskMemFree.argtypes = [ctypes.c_void_p]
    try:
        return checked_absolute(ctypes.wstring_at(value))
    finally:
        ole.CoTaskMemFree(value)


def _load_context(file, *, consumer_file, consumer="desktop", developer_root=None,
                 local_app_data_override=None, protected_roots=PROTECTED_ROOTS):
    source = checked_absolute(file)
    require_unprotected(source, protected_roots)
    if not source.is_file():
        fail("CTX_CONTEXT_MISSING")
    value = read_json(source)
    _keys(value, _CONTEXT_KEYS)
    if _text(value, "schema") != "aime.v2.runtime-context.v1":
        fail("CTX_SCHEMA")
    mode, origin = _text(value, "mode", 16), _text(value, "artifact_origin", 16)
    if (mode not in ("dev", "test", "release") or origin not in ("dev", "candidate")
            or mode == "dev" and origin != "dev" or mode == "release" and origin != "candidate"):
        fail("CTX_MODE")
    if tuple(_text(value, k, 64) for k in ("application_id", "app_version", "runtime_id")) != ("AIMe2", "v2.1.1", "r2"):
        fail("CTX_APPLICATION_IDENTITY")
    _uuid(value["workspace_id"])
    _uuid(value["instance_id"])
    for field in ("dev_channel", "test_run_id", "release_id"):
        if value[field] is not None:
            _text(value, field, 128)
    snapshot = value["build_snapshot"]
    _keys(snapshot, ("components", "contracts", "runtime_lock_sha256", "model_sha256"))
    _keys(snapshot["components"], ("desktop", "core", "benchmark"))
    _keys(snapshot["contracts"], ("model", "parameters", "settings"))
    for item in snapshot["components"].values():
        if item is not None:
            _hash(item)
    for item in (*snapshot["contracts"].values(), snapshot["runtime_lock_sha256"], snapshot["model_sha256"]):
        _hash(item)
    _hash(value["build_id"])
    encoded = json.dumps(snapshot, sort_keys=True, ensure_ascii=False, separators=(",", ":")).encode()
    if hashlib.sha256(encoded).hexdigest() != value["build_id"]:
        fail("CTX_BUILD_IDENTITY")
    if value["settings_schema"] != "aime.v2.desktop-settings.v1":
        fail("CTX_SETTINGS_SCHEMA")
    if value["start_paused"] is not True:
        fail("CTX_START_PAUSED")
    if not isinstance(value["launch_parameters"], dict):
        fail("CTX_LAUNCH_PARAMETERS")
    _no_credentials(value["launch_parameters"])
    package = checked_absolute(value["package_root"])
    require_unprotected(package, protected_roots)
    manifest_file = checked_absolute(value["manifest_file"])
    _same(manifest_file, package / ("dev-manifest.json" if origin == "dev" else "release.json"))
    if not manifest_file.is_file():
        fail("CTX_MANIFEST_MISSING")
    manifest = read_json(manifest_file)
    if any(manifest.get(k) != value[k] for k in (
            "application_id", "app_version", "runtime_id", "workspace_id", "build_id", "release_id", "build_snapshot")):
        fail("CTX_MANIFEST_IDENTITY")
    if origin == "candidate":
        if (manifest.get("layout_schema") != "aime.v2.package.v1"
                or value["release_id"] != value["app_version"] + "-b" + value["build_id"][:16]):
            fail("CTX_RELEASE_IDENTITY")
        if value["dev_channel"] is not None:
            fail("CTX_CHANNEL_MODE")
        if any(item is None for item in snapshot["components"].values()):
            fail("CTX_CANDIDATE_COMPONENT_MISSING")
    else:
        if manifest.get("schema") != "aime.v2.dev-manifest.v1" or value["release_id"] is not None:
            fail("CTX_MANIFEST_SCHEMA")
        _identifier(value["dev_channel"])
    records = manifest["components"]
    _keys(records, ("desktop", "core", "benchmark"))
    for key, record in records.items():
        identity = snapshot["components"][key]
        if identity is None:
            if record is not None:
                fail("CTX_COMPONENT_IDENTITY")
            continue
        _keys(record, ("component_id", "artifact_sha256", "path"))
        if record["component_id"] != identity:
            fail("CTX_COMPONENT_IDENTITY")
        _hash(record["artifact_sha256"])
        if _sha_file(_child(package, _text(record, "path"))) != record["artifact_sha256"]:
            fail("CTX_ARTIFACT_IDENTITY")
    if consumer not in records or records[consumer] is None:
        fail("CTX_CONSUMER_MISSING")
    _same(consumer_file, _child(package, _text(records[consumer], "path")))
    program = manifest["paths"]
    _keys(program, ("core_exe", "runtime_root", "model_file", "contracts_dir"))
    expected = {"core_exe": _child(package, _text(program, "core_exe"))}
    if origin == "dev":
        developer = checked_absolute(developer_root)
        require_unprotected(developer, protected_roots)
        owner = read_json(developer / "AIMe.json")
        if (owner.get("application_id"), owner.get("workspace_id"), owner.get("version"), owner.get("runtime")) != (
                "AIMe2", value["workspace_id"], value["app_version"], "r2"):
            fail("CTX_WORKSPACE_IDENTITY")
        _same(package, developer / "build/run" / ("dev-" + value["dev_channel"]) / "AIMe")
        expected.update(runtime_root=_child(developer / "shared", _text(program, "runtime_root")),
                        model_file=_child(developer / "shared", _text(program, "model_file")),
                        contracts_dir=_child(developer / "workspace", _text(program, "contracts_dir")))
        _same(expected["runtime_root"], developer / "shared/runtime/r2")
        if not within(expected["model_file"], developer / "shared/models"):
            fail("CTX_MODEL_BOUNDARY")
    else:
        expected.update({k: _child(package, _text(program, k)) for k in ("runtime_root", "model_file", "contracts_dir")})
    if not all(path.is_dir() for path in (package, expected["runtime_root"], expected["contracts_dir"])):
        fail("CTX_DIRECTORY_MISSING")
    if not expected["model_file"].is_file():
        fail("CTX_MODEL_MISSING")
    if records["core"] is not None:
        _same(expected["core_exe"], _child(package, _text(records["core"], "path")))
    if mode == "dev":
        if value["test_run_id"] is not None:
            fail("CTX_TEST_RUN_MODE")
        namespace, policy = "dev:" + value["workspace_id"] + ":" + value["dev_channel"], "dev-compatible"
        data = developer / "build/dev-data" / value["workspace_id"] / value["dev_channel"]
    elif mode == "test":
        _identifier(value["test_run_id"])
        developer = checked_absolute(developer_root)
        require_unprotected(developer, protected_roots)
        owner = read_json(developer / "AIMe.json")
        if (owner.get("application_id"), owner.get("workspace_id")) != ("AIMe2", value["workspace_id"]):
            fail("CTX_WORKSPACE_IDENTITY")
        namespace, policy = "test:" + value["workspace_id"] + ":" + value["test_run_id"], "isolated-test"
        data = developer / "build/test-data" / value["test_run_id"]
    else:
        if value["test_run_id"] is not None:
            fail("CTX_TEST_RUN_MODE")
        namespace, policy = "default", "release-isolated"
        data = (checked_absolute(local_app_data_override) if local_app_data_override else _known_folder()) / "AIMe2/releases" / value["release_id"]
    if value["namespace_id"] != namespace or value["cache_policy"] != policy:
        fail("CTX_NAMESPACE")
    data = checked_absolute(data)
    if within(data, package) or within(package, data):
        fail("CTX_PAYLOAD_DATA_OVERLAP")
    state = data / "state/instances" / value["instance_id"]
    cache = data / "cache"
    if mode == "release":
        cache /= Path("r2") / snapshot["model_sha256"]
    expected.update(data_root=data, state_root=state, logs_root=data / "logs", benchmark_root=data / "benchmarks",
                    cache_root=cache, temp_root=data / "temp" / value["instance_id"], credentials_file=state / "credentials.json")
    _keys(value["paths"], expected)
    for key, path in expected.items():
        _same(checked_absolute(_text(value["paths"], key)), path)
    for key in ("data_root", "state_root", "logs_root", "benchmark_root", "cache_root", "temp_root", "credentials_file"):
        require_writable(value, expected[key], protected_roots)
    if not within(source, state):
        fail("CTX_CONTEXT_LOCATION")
    value["package_root"] = str(package)
    value["manifest_file"] = str(manifest_file)
    value["paths"] = {key: str(checked_absolute(path)) for key, path in expected.items()}
    return value


def load_context(file, *, consumer_file, consumer="desktop", developer_root=None,
                 local_app_data_override=None, protected_roots=PROTECTED_ROOTS):
    try:
        return _load_context(file, consumer_file=consumer_file, consumer=consumer,
                             developer_root=developer_root, local_app_data_override=local_app_data_override,
                             protected_roots=protected_roots)
    except (KeyError, TypeError, AttributeError, IndexError, UnicodeError):
        fail("CTX_FIELD_TYPE")
    except OSError:
        fail("CTX_FILE_READ")
