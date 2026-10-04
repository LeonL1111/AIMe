"""Authenticated attach-only control and lifetime-bound Windows process identity."""
from __future__ import annotations

import ctypes
import base64
from ctypes import wintypes
import hashlib
import json
import logging
from logging.handlers import RotatingFileHandler
import math
import os
from pathlib import Path
import re
import socket
import subprocess
import sys
import threading
import time
import traceback
import uuid

import RuntimeContext

PROTOCOL = 'aime.v2.control.v1'
REQUEST_LIMIT = 64 * 1024
RESPONSE_LIMIT = 8 * 1024 * 1024
INTERACTIVE_LIMIT = 1024 * 1024
TRACE_COMMANDS = frozenset(('drain_tracking_trace', 'drain_acquisition_trace', 'drain_raw_input_trace'))
_active = None


class WorkerControlError(RuntimeError):
    pass


def require(condition, code):
    if not condition:
        raise WorkerControlError(code)


def canonical_uuid(value):
    require(isinstance(value, str), 'WORKER_UUID')
    try:
        parsed = uuid.UUID(value)
    except ValueError as error:
        raise WorkerControlError('WORKER_UUID') from error
    require(str(parsed) == value, 'WORKER_UUID')
    return value


def same_path(left, right):
    return RuntimeContext.checked_absolute(left) == RuntimeContext.checked_absolute(right)


class MemoryCounters(ctypes.Structure):
    _fields_ = [('cb', wintypes.DWORD), ('PageFaultCount', wintypes.DWORD),
                ('PeakWorkingSetSize', ctypes.c_size_t), ('WorkingSetSize', ctypes.c_size_t),
                ('QuotaPeakPagedPoolUsage', ctypes.c_size_t), ('QuotaPagedPoolUsage', ctypes.c_size_t),
                ('QuotaPeakNonPagedPoolUsage', ctypes.c_size_t), ('QuotaNonPagedPoolUsage', ctypes.c_size_t),
                ('PagefileUsage', ctypes.c_size_t), ('PeakPagefileUsage', ctypes.c_size_t)]


class NativeProcess:
    """One real HANDLE, never reopened by PID while a worker is running."""
    def __init__(self, identity, *, sample_resources=False):
        self.handle = None
        pid = identity.get('core_pid')
        require(type(pid) is int and 0 < pid <= 0xffffffff, 'WORKER_CORE_PID')
        creation = identity.get('process_creation_filetime')
        require(isinstance(creation, str) and re.fullmatch('[1-9][0-9]{0,19}', creation) is not None,
                'WORKER_CORE_CREATION_TIME')
        self.pid, self.creation = pid, creation
        self.image = RuntimeContext.checked_absolute(identity['core_exe'])
        self.kernel = ctypes.WinDLL('kernel32', use_last_error=True)
        self.kernel.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
        self.kernel.OpenProcess.restype = wintypes.HANDLE
        self.kernel.CloseHandle.argtypes = [wintypes.HANDLE]
        self.kernel.WaitForSingleObject.argtypes = [wintypes.HANDLE, wintypes.DWORD]
        self.kernel.WaitForSingleObject.restype = wintypes.DWORD
        self.kernel.GetProcessTimes.argtypes = [wintypes.HANDLE, *([ctypes.POINTER(wintypes.FILETIME)] * 4)]
        self.kernel.GetProcessTimes.restype = wintypes.BOOL
        self.kernel.QueryFullProcessImageNameW.argtypes = [wintypes.HANDLE, wintypes.DWORD,
                                                          wintypes.LPWSTR, ctypes.POINTER(wintypes.DWORD)]
        self.kernel.QueryFullProcessImageNameW.restype = wintypes.BOOL
        self.psapi = ctypes.WinDLL('psapi', use_last_error=True)
        self.psapi.GetProcessMemoryInfo.argtypes = [wintypes.HANDLE, ctypes.POINTER(MemoryCounters), wintypes.DWORD]
        self.psapi.GetProcessMemoryInfo.restype = wintypes.BOOL
        access = 0x00101000 | (0x0010 if sample_resources else 0)
        self.handle = self.kernel.OpenProcess(access, False, pid)
        require(bool(self.handle), 'WORKER_CORE_PROCESS_OPEN')
        try:
            self.verify()
        except (OSError, ValueError, WorkerControlError):
            self.close()
            raise

    @staticmethod
    def ticks(value):
        return (value.dwHighDateTime << 32) | value.dwLowDateTime

    def times(self):
        values = [wintypes.FILETIME() for _ in range(4)]
        require(bool(self.handle) and self.kernel.GetProcessTimes(self.handle, *[ctypes.byref(v) for v in values]),
                'WORKER_CORE_PROCESS_TIMES')
        require(str(self.ticks(values[0])) == self.creation, 'WORKER_CORE_PID_REUSED')
        return values

    def verify(self):
        require(bool(self.handle) and self.kernel.WaitForSingleObject(self.handle, 0) == 258,
                'WORKER_CORE_PROCESS_EXITED')
        self.times()
        image = ctypes.create_unicode_buffer(32768)
        size = wintypes.DWORD(len(image))
        require(self.kernel.QueryFullProcessImageNameW(self.handle, 0, image, ctypes.byref(size)),
                'WORKER_CORE_PROCESS_IMAGE')
        require(same_path(image.value, self.image), 'WORKER_CORE_PROCESS_IMAGE')

    def resource_values(self):
        self.verify()
        times = self.times()
        memory = MemoryCounters()
        memory.cb = ctypes.sizeof(memory)
        require(self.psapi.GetProcessMemoryInfo(self.handle, ctypes.byref(memory), memory.cb),
                'WORKER_CORE_PROCESS_MEMORY')
        self.verify()
        return ((self.ticks(times[2]) + self.ticks(times[3])) / 10_000_000.0,
                memory.WorkingSetSize / (1024.0 * 1024.0))

    def close(self):
        if self.handle:
            require(self.kernel.CloseHandle(self.handle), 'WORKER_PROCESS_CLOSE')
            self.handle = None


class ProcessEntry(ctypes.Structure):
    _fields_ = [('size', wintypes.DWORD), ('usage', wintypes.DWORD), ('pid', wintypes.DWORD),
                ('heap', ctypes.c_size_t), ('module', wintypes.DWORD), ('threads', wintypes.DWORD),
                ('parent', wintypes.DWORD), ('priority', wintypes.LONG), ('flags', wintypes.DWORD),
                ('image', wintypes.WCHAR * 260)]


def is_image_running(image_name):
    """Toolhelp snapshot for game presence, independent of localized tasklist output."""
    require(isinstance(image_name, str) and re.fullmatch('[A-Za-z0-9_.-]{1,260}', image_name),
            'WORKER_GAME_IMAGE')
    kernel = ctypes.WinDLL('kernel32', use_last_error=True)
    kernel.CreateToolhelp32Snapshot.argtypes = [wintypes.DWORD, wintypes.DWORD]
    kernel.CreateToolhelp32Snapshot.restype = wintypes.HANDLE
    kernel.Process32FirstW.argtypes = [wintypes.HANDLE, ctypes.POINTER(ProcessEntry)]
    kernel.Process32NextW.argtypes = kernel.Process32FirstW.argtypes
    kernel.CloseHandle.argtypes = [wintypes.HANDLE]
    handle = kernel.CreateToolhelp32Snapshot(2, 0)
    require(handle and handle != ctypes.c_void_p(-1).value, 'WORKER_PROCESS_SNAPSHOT')
    try:
        entry = ProcessEntry()
        entry.size = ctypes.sizeof(entry)
        present = kernel.Process32FirstW(handle, ctypes.byref(entry))
        while present:
            if entry.image.casefold() == image_name.casefold():
                return True
            present = kernel.Process32NextW(handle, ctypes.byref(entry))
        require(ctypes.get_last_error() == 18, 'WORKER_PROCESS_ENUMERATION')
        return False
    finally:
        require(kernel.CloseHandle(handle), 'WORKER_PROCESS_CLOSE')


def verify_identity(identity, context, manifest):
    require(isinstance(identity, dict) and identity.get('schema') == 'aime.v2.instance.v1'
            and identity.get('protocol_schema') == PROTOCOL and 'auth_token' not in identity
            and identity.get('ready') is True and identity.get('stage') == 'ready', 'WORKER_CORE_IDENTITY')
    for key in ('application_id', 'app_version', 'runtime_id', 'mode', 'artifact_origin', 'workspace_id',
                'dev_channel', 'release_id', 'test_run_id', 'namespace_id', 'instance_id', 'settings_schema'):
        require(identity.get(key) == (context[key] if context[key] is not None else ''), 'WORKER_CORE_IDENTITY')
    port = identity.get('control_port')
    require(identity.get('control_host') == '127.0.0.1' and type(port) is int
            and 0 < port <= 65535 and port != 47639, 'WORKER_CORE_PORT')
    core = manifest['components']['core']
    snapshot = context['build_snapshot']
    require(identity.get('component_ids', {}).get('core') == core['component_id']
            and identity.get('core_artifact_sha256') == core['artifact_sha256']
            and identity.get('model_sha256') == snapshot['model_sha256']
            and identity.get('model_contract_sha256') == snapshot['contracts']['model']
            and identity.get('parameter_manifest_sha256') == snapshot['contracts']['parameters'],
            'WORKER_CORE_CONTRACT')
    require(same_path(identity['core_exe'], context['paths']['core_exe'])
            and same_path(identity['package_root'], context['package_root']), 'WORKER_CORE_IMAGE')
    if context['artifact_origin'] != 'dev':
        require(identity.get('build_id') == context['build_id']
                and identity.get('component_ids') == snapshot['components'], 'WORKER_CORE_FROZEN_BUILD')


def current():
    return _active


def load_launch(file, context, producer_id, *, process_factory=NativeProcess):
    global _active
    require(_active is None, 'WORKER_SESSION_ALREADY_CONFIGURED')
    launch = RuntimeContext.read_json(file)
    require(set(launch) == {'schema', 'session_id', 'owner', 'namespace_id', 'instance_id',
                            'producer_id', 'core_identity', 'output_dir'}, 'WORKER_CONTEXT_FIELDS')
    require(launch['schema'] == 'aime.v2.worker-context.v1', 'WORKER_CONTEXT_SCHEMA')
    session_id = canonical_uuid(launch['session_id'])
    require(launch['owner'] in ('external', 'control_panel'), 'WORKER_SESSION_OWNER')
    require(launch['namespace_id'] == context['namespace_id']
            and launch['instance_id'] == context['instance_id'] and launch['producer_id'] == producer_id,
            'WORKER_CONTEXT_IDENTITY')
    session_root = Path(context['paths']['data_root']) / 'state/benchmarks' / session_id
    require(same_path(file, session_root / 'worker-context.json'), 'WORKER_CONTEXT_LOCATION')
    output = Path(context['paths']['benchmark_root']) / session_id
    require(same_path(launch['output_dir'], output), 'WORKER_OUTPUT_LOCATION')
    RuntimeContext.require_writable(context, session_root)
    RuntimeContext.require_writable(context, output)
    manifest = RuntimeContext.read_json(context['manifest_file'])
    verify_identity(launch['core_identity'], context, manifest)
    credentials = RuntimeContext.read_json(context['paths']['credentials_file'])
    require(set(credentials) == {'schema', 'instance_id', 'namespace_id', 'auth_token'}
            and credentials['schema'] == 'aime.v2.credentials.v1'
            and credentials['instance_id'] == context['instance_id']
            and credentials['namespace_id'] == context['namespace_id']
            and isinstance(credentials['auth_token'], str)
            and re.fullmatch('[A-Za-z0-9_-]{43}', credentials['auth_token']) is not None,
            'WORKER_CREDENTIALS')
    decoded = base64.urlsafe_b64decode(credentials['auth_token'] + '=')
    require(len(decoded) == 32 and base64.urlsafe_b64encode(decoded).decode().rstrip('=') == credentials['auth_token'],
            'WORKER_CREDENTIALS')
    process = process_factory(launch['core_identity'], sample_resources=True)
    value = {'launch': launch, 'context': context, 'manifest': manifest, 'session_root': session_root,
             'output_dir': output, 'auth_token': credentials['auth_token'], 'process': process}
    try:
        client = ControlClient(value)
        response = client.request('get_identity', timeout=2.0)
        require(response is not None and response.get('ok') is True, 'WORKER_CORE_HANDSHAKE')
        identity = response.get('identity')
        verify_identity(identity, context, manifest)
        for key in ('core_pid', 'process_creation_filetime', 'control_port', 'instance_id', 'core_exe'):
            require(identity[key] == launch['core_identity'][key], 'WORKER_CORE_HANDSHAKE_IDENTITY')
        status = client.request('get_status', timeout=2.0)
        require(status is not None and status.get('ok') is True, 'WORKER_CORE_STATUS')
        value['runtime_cache_path'] = verify_runtime_cache(status, context)
    except (OSError, ValueError, KeyError, TypeError, WorkerControlError):
        process.close()
        raise
    _active = value
    return value


def verify_runtime_cache(status, context):
    """Resolve the authenticated Core's D01 generation using its recorded compatibility ID."""
    identity = status.get('cache_compatibility_id')
    require(isinstance(identity, str) and re.fullmatch('[0-9a-f]{64}', identity) is not None,
            'WORKER_CACHE_IDENTITY')
    slot = RuntimeContext.checked_absolute(Path(context['paths']['cache_root']) / identity)
    record = RuntimeContext.read_json(slot / 'descriptor.json')
    require(set(record) == {'schema', 'cache_compatibility_id', 'descriptor'}
            and record['schema'] == 'aime.v2.cache-record.v1'
            and record['cache_compatibility_id'] == identity and isinstance(record['descriptor'], dict),
            'WORKER_CACHE_DESCRIPTOR')
    descriptor = record['descriptor']
    encoded = json.dumps(descriptor, sort_keys=True, ensure_ascii=False, allow_nan=False,
                         separators=(',', ':')).encode('utf-8')
    require(hashlib.sha256(encoded).hexdigest() == identity
            and descriptor.get('runtime_id') == context['runtime_id']
            and str(descriptor.get('model_sha256', '')).lower() == context['build_snapshot']['model_sha256'],
            'WORKER_CACHE_DESCRIPTOR')
    state = RuntimeContext.read_json(slot / 'status.json')
    require(set(state) == {'schema', 'cache_compatibility_id', 'initialized', 'generation', 'artifact_count'}
            and state['schema'] == 'aime.v2.cache-status.v1' and state['cache_compatibility_id'] == identity
            and type(state['initialized']) is bool and type(state['artifact_count']) is int
            and state['artifact_count'] >= 0, 'WORKER_CACHE_STATUS')
    generation = canonical_uuid(state['generation'])
    expected = slot / 'generations' / generation / 'rtx'
    require(same_path(status.get('model_runtime_cache_path', ''), expected), 'WORKER_CACHE_PATH')
    RuntimeContext.require_writable(context, expected)
    return expected


def close_launch():
    global _active
    if _active is not None:
        _active['process'].close()
        _active['auth_token'] = ''
        _active = None


def sid_digest():
    kernel = ctypes.WinDLL('kernel32', use_last_error=True)
    security = ctypes.WinDLL('advapi32', use_last_error=True)
    kernel.GetCurrentProcess.restype = wintypes.HANDLE
    kernel.CloseHandle.argtypes = [wintypes.HANDLE]
    kernel.LocalFree.argtypes = [ctypes.c_void_p]
    security.OpenProcessToken.argtypes = [wintypes.HANDLE, wintypes.DWORD, ctypes.POINTER(wintypes.HANDLE)]
    security.GetTokenInformation.argtypes = [wintypes.HANDLE, ctypes.c_int, ctypes.c_void_p,
                                            wintypes.DWORD, ctypes.POINTER(wintypes.DWORD)]
    security.ConvertSidToStringSidW.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_void_p)]
    token = wintypes.HANDLE()
    require(security.OpenProcessToken(kernel.GetCurrentProcess(), 8, ctypes.byref(token)), 'WORKER_USER_SID')
    try:
        size = wintypes.DWORD()
        security.GetTokenInformation(token, 1, None, 0, ctypes.byref(size))
        require(0 < size.value <= 65536, 'WORKER_USER_SID')
        buffer = ctypes.create_string_buffer(size.value)
        require(security.GetTokenInformation(token, 1, buffer, len(buffer), ctypes.byref(size)), 'WORKER_USER_SID')
        sid = ctypes.cast(buffer, ctypes.POINTER(ctypes.c_void_p)).contents.value
        text = ctypes.c_void_p()
        require(security.ConvertSidToStringSidW(sid, ctypes.byref(text)), 'WORKER_USER_SID')
        try:
            return hashlib.sha256(ctypes.wstring_at(text).encode('utf-8')).hexdigest()[:32]
        finally:
            kernel.LocalFree(text)
    finally:
        kernel.CloseHandle(token)


def mutex_name(namespace):
    require(isinstance(namespace, str) and 0 < len(namespace) <= 256, 'WORKER_NAMESPACE')
    return 'Local\\AIMe2.Benchmark.' + sid_digest() + '.' + hashlib.sha256(namespace.encode()).hexdigest()[:32]


def own_identity():
    kernel = ctypes.WinDLL('kernel32', use_last_error=True)
    kernel.GetCurrentProcess.restype = wintypes.HANDLE
    kernel.GetCurrentProcessId.restype = wintypes.DWORD
    kernel.GetProcessTimes.argtypes = [wintypes.HANDLE, *([ctypes.POINTER(wintypes.FILETIME)] * 4)]
    times = [wintypes.FILETIME() for _ in range(4)]
    require(kernel.GetProcessTimes(kernel.GetCurrentProcess(), *[ctypes.byref(v) for v in times]), 'WORKER_PROCESS_TIMES')
    return {'pid': kernel.GetCurrentProcessId(), 'process_creation_filetime': str(NativeProcess.ticks(times[0])),
            'python_exe': str(RuntimeContext.checked_absolute(sys.executable))}


class Guid(ctypes.Structure):
    _fields_ = [('a', wintypes.DWORD), ('b', wintypes.WORD), ('c', wintypes.WORD), ('d', ctypes.c_ubyte * 8)]


class TrustFile(ctypes.Structure):
    _fields_ = [('size', wintypes.DWORD), ('path', wintypes.LPCWSTR), ('handle', wintypes.HANDLE),
                ('subject', ctypes.c_void_p)]


class TrustData(ctypes.Structure):
    _fields_ = [('size', wintypes.DWORD), ('policy', ctypes.c_void_p), ('sip', ctypes.c_void_p),
                ('ui', wintypes.DWORD), ('revocation', wintypes.DWORD), ('choice', wintypes.DWORD),
                ('file', ctypes.POINTER(TrustFile)), ('action', wintypes.DWORD), ('state', wintypes.HANDLE),
                ('url', wintypes.LPWSTR), ('flags', wintypes.DWORD), ('ui_context', wintypes.DWORD),
                ('settings', ctypes.c_void_p)]


class SignerHead(ctypes.Structure):
    _fields_ = [('size', wintypes.DWORD), ('time', wintypes.FILETIME), ('count', wintypes.DWORD),
                ('certificates', ctypes.c_void_p)]


class CertificateHead(ctypes.Structure):
    _fields_ = [('size', wintypes.DWORD), ('certificate', ctypes.c_void_p)]


def verify_nvidia_signature(path, handle):
    """Use the installed Windows SDK's Authenticode ABI with cached trust data only."""
    directory = Path(path).parent
    trust = ctypes.WinDLL(str(directory / 'wintrust.dll'), use_last_error=True)
    crypt = ctypes.WinDLL(str(directory / 'crypt32.dll'), use_last_error=True)
    trust.WinVerifyTrust.argtypes = [wintypes.HWND, ctypes.POINTER(Guid), ctypes.POINTER(TrustData)]
    trust.WinVerifyTrust.restype = wintypes.LONG
    trust.WTHelperProvDataFromStateData.argtypes = [wintypes.HANDLE]
    trust.WTHelperProvDataFromStateData.restype = ctypes.c_void_p
    trust.WTHelperGetProvSignerFromChain.argtypes = [ctypes.c_void_p, wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
    trust.WTHelperGetProvSignerFromChain.restype = ctypes.POINTER(SignerHead)
    crypt.CertGetNameStringW.argtypes = [ctypes.c_void_p, wintypes.DWORD, wintypes.DWORD, ctypes.c_void_p,
                                        wintypes.LPWSTR, wintypes.DWORD]
    crypt.CertGetNameStringW.restype = wintypes.DWORD
    action = Guid.from_buffer_copy(uuid.UUID('00aac56b-cd44-11d0-8cc2-00c04fc295ee').bytes_le)
    file = TrustFile(ctypes.sizeof(TrustFile), str(path), handle, None)
    data = TrustData()
    data.size, data.ui, data.choice, data.action = ctypes.sizeof(TrustData), 2, 1, 1
    data.file, data.flags = ctypes.pointer(file), 0x1010
    try:
        require(trust.WinVerifyTrust(None, ctypes.byref(action), ctypes.byref(data)) == 0, 'GPU_TOOL_SIGNATURE')
        provider = trust.WTHelperProvDataFromStateData(data.state)
        require(bool(provider), 'GPU_TOOL_SIGNER')
        signer = trust.WTHelperGetProvSignerFromChain(provider, 0, False, 0)
        require(bool(signer) and 0 < signer.contents.count <= 64 and signer.contents.certificates, 'GPU_TOOL_SIGNER')
        certificate = ctypes.cast(signer.contents.certificates, ctypes.POINTER(CertificateHead)).contents.certificate
        name = ctypes.create_unicode_buffer(1024)
        count = crypt.CertGetNameStringW(certificate, 4, 0, None, name, len(name))
        require(1 < count < len(name) and name.value == 'NVIDIA Corporation', 'GPU_TOOL_PUBLISHER')
    finally:
        data.action = 2
        trust.WinVerifyTrust(None, ctypes.byref(action), ctypes.byref(data))


def sample_gpu():
    """Device-level optional measurements; unknown values always retain a reason."""
    kernel = ctypes.WinDLL('kernel32', use_last_error=True)
    kernel.GetSystemDirectoryW.argtypes = [wintypes.LPWSTR, wintypes.UINT]
    kernel.GetSystemDirectoryW.restype = wintypes.UINT
    directory = ctypes.create_unicode_buffer(32768)
    handle = None
    try:
        length = kernel.GetSystemDirectoryW(directory, len(directory))
        require(0 < length < len(directory), 'GPU_SYSTEM_DIRECTORY')
        path = Path(directory.value) / 'nvidia-smi.exe'
        require(path.is_file(), 'GPU_TOOL_MISSING')
        for parent in (path, *path.parents):
            require(not parent.is_symlink() and not parent.is_junction(), 'GPU_TOOL_PATH')
        # The driver's System32 binary may legitimately be a DriverStore hardlink.
        # Its installed location, held file HANDLE and NVIDIA Authenticode signer bind the source.
        kernel.CreateFileW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, ctypes.c_void_p,
                                       wintypes.DWORD, wintypes.DWORD, wintypes.HANDLE]
        kernel.CreateFileW.restype = wintypes.HANDLE
        kernel.CloseHandle.argtypes = [wintypes.HANDLE]
        handle = kernel.CreateFileW(str(path), 0x80000000, 1, None, 3, 0x80, None)
        require(handle != ctypes.c_void_p(-1).value, 'GPU_TOOL_OPEN')
        verify_nvidia_signature(path, handle)
        result = subprocess.run([str(path), '--query-gpu=utilization.gpu,memory.used', '--format=csv,noheader,nounits'],
                                stdin=subprocess.DEVNULL, capture_output=True, text=True, encoding='utf-8',
                                timeout=1.5, check=False, creationflags=subprocess.CREATE_NO_WINDOW,
                                env={'SystemRoot': str(Path(directory.value).parent),
                                     'WINDIR': str(Path(directory.value).parent), 'PATH': str(Path(directory.value)),
                                     **{key: os.environ[key] for key in ('USERPROFILE', 'LOCALAPPDATA', 'PROGRAMDATA', 'TEMP', 'TMP',
                                                                       'ProgramFiles', 'ProgramFiles(x86)', 'ALLUSERSPROFILE')
                                        if key in os.environ}},
                                cwd=directory.value, close_fds=True)
        require(result.returncode == 0 and 0 < len(result.stdout) <= 65536, 'GPU_TOOL_QUERY')
        fields = [field.strip() for field in result.stdout.splitlines()[0].split(',')]
        require(len(fields) == 2, 'GPU_TOOL_RESULT')
        values = [float(value) for value in fields]
        require(all(math.isfinite(value) and value >= 0 for value in values)
                and values[0] <= 100, 'GPU_TOOL_RESULT')
        return {'gpu_util_percent': fields[0], 'gpu_memory_mb': fields[1], 'resource_sample_error': ''}
    except (OSError, ValueError, WorkerControlError, subprocess.TimeoutExpired) as error:
        reason = str(error) if isinstance(error, WorkerControlError) else type(error).__name__
        return {'gpu_util_percent': '', 'gpu_memory_mb': '', 'resource_sample_error': reason}
    finally:
        if handle and handle != ctypes.c_void_p(-1).value:
            kernel.CloseHandle(handle)


class LogHandler(RotatingFileHandler):
    def handleError(self, record):
        raise WorkerControlError('WORKER_LOG_IO')


class LogStream:
    encoding = 'utf-8'
    def __init__(self, logger, level, token):
        self.logger, self.level, self.token = logger, level, token
        self.buffer = ''
        self.lock = threading.RLock()

    def write(self, text):
        text = str(text)
        with self.lock:
            # Bound the adapter buffer even for one large write. Retain potential token prefixes.
            for offset in range(0, len(text), 8192):
                self.buffer += text[offset:offset + 8192]
                self.buffer = self.buffer.replace(self.token, '[redacted]')
                while '\n' in self.buffer or len(self.buffer) > 16384:
                    size = self.buffer.find('\n')
                    if size < 0 or size > 16384:
                        size = min(16384, len(self.buffer) - max(1, len(self.token) - 1))
                    line = self.buffer[:size]
                    consumed = size + (1 if self.buffer[size:size + 1] == '\n' else 0)
                    self.buffer = self.buffer[consumed:]
                    self.logger.log(self.level, line)
        return len(text)

    def flush(self):
        with self.lock:
            if self.buffer:
                keep = 0
                for size in range(1, len(self.token)):
                    if self.buffer.endswith(self.token[:size]):
                        keep = size
                line = self.buffer[:-keep] if keep else self.buffer
                self.buffer = self.buffer[-keep:] if keep else ''
                if line:
                    self.logger.log(self.level, line.replace(self.token, '[redacted]'))
            for handler in self.logger.handlers:
                handler.flush()

    def finish(self):
        self.flush()
        with self.lock:
            if self.buffer:
                self.logger.log(self.level, '[redacted]')
                self.buffer = ''


def run_benchmark(arguments):
    value = current()
    require(value is not None, 'WORKER_CONTEXT_REQUIRED')
    import AIMeBenchmark
    import BenchmarkSession
    file = RuntimeContext.checked_absolute(value['session_root'] / 'process.log')
    RuntimeContext.require_writable(value['context'], file)
    file.parent.mkdir(parents=True, exist_ok=True)
    logger = logging.Logger('AIMeBenchmark', logging.INFO)
    handler = LogHandler(file, maxBytes=10 * 1024 * 1024, backupCount=4, encoding='utf-8')
    handler.setFormatter(logging.Formatter('%(asctime)s %(levelname)s %(message)s'))
    logger.addHandler(handler)
    old = (sys.stdout, sys.stderr, sys.argv)
    output = LogStream(logger, logging.INFO, value['auth_token'])
    error = LogStream(logger, logging.ERROR, value['auth_token'])
    try:
        sys.stdout, sys.stderr = output, error
        sys.argv = [str(Path(AIMeBenchmark.__file__)), *arguments]
        return AIMeBenchmark.main()
    except Exception as failure:
        # The process boundary records unexpected failures before detached stderr is restored.
        error.write(traceback.format_exc())
        BenchmarkSession.fail_active_session(type(failure).__name__)
        raise
    finally:
        sys.stdout, sys.stderr, sys.argv = old
        try:
            output.finish()
            error.finish()
        finally:
            handler.close()


class ControlClient:
    def __init__(self, value):
        self.value = value
        self.port = value['launch']['core_identity']['control_port']

    def request_payload(self, payload, timeout=0.6):
        require(isinstance(payload, dict) and isinstance(payload.get('command'), str), 'WORKER_REQUEST_FIELDS')
        require(not set(payload) & {'protocol_schema', 'instance_id', 'request_id', 'auth_token'},
                'WORKER_REQUEST_ROUTING')
        require(isinstance(timeout, (int, float)) and not isinstance(timeout, bool)
                and math.isfinite(timeout) and 0 < timeout <= 60, 'WORKER_REQUEST_TIMEOUT')
        request_id = str(uuid.uuid4())
        envelope = dict(payload, protocol_schema=PROTOCOL,
                        instance_id=self.value['context']['instance_id'], request_id=request_id,
                        auth_token=self.value['auth_token'])
        validate_json(envelope)
        encoded = (json.dumps(envelope, ensure_ascii=False, allow_nan=False, separators=(',', ':')) + '\n').encode()
        require(len(encoded) <= REQUEST_LIMIT, 'WORKER_REQUEST_SIZE')
        self.value['process'].verify()
        limit = RESPONSE_LIMIT if payload['command'] in TRACE_COMMANDS else INTERACTIVE_LIMIT
        deadline = time.monotonic() + timeout
        try:
            with socket.create_connection(('127.0.0.1', self.port), timeout=timeout) as stream:
                stream.settimeout(timeout)
                stream.sendall(encoded)
                content = bytearray()
                while b'\n' not in content:
                    remaining = deadline - time.monotonic()
                    if remaining <= 0:
                        return None
                    stream.settimeout(remaining)
                    chunk = stream.recv(min(8192, limit + 1 - len(content)))
                    if not chunk:
                        break
                    content.extend(chunk)
                    require(len(content) <= limit, 'WORKER_RESPONSE_SIZE')
        except (OSError, TimeoutError):
            return None
        self.value['process'].verify()
        require(content.endswith(b'\n') and content.count(b'\n') == 1, 'WORKER_RESPONSE_FRAME')
        # Reuse the strict standard-library JSON parser used by the trusted bootstrap.
        from WorkerBootstrap import document
        try:
            response = document(content[:-1].decode('utf-8', errors='strict'))
        except (ValueError, RecursionError) as error:
            raise WorkerControlError('WORKER_RESPONSE_JSON') from error
        validate_json(response)
        require(response.get('protocol_schema') == PROTOCOL
                and response.get('instance_id') == self.value['context']['instance_id']
                and response.get('request_id') == request_id and 'auth_token' not in response
                and self.value['auth_token'] not in content.decode('utf-8'), 'WORKER_RESPONSE_IDENTITY')
        for key in ('protocol_schema', 'instance_id', 'request_id'):
            response.pop(key)
        return response

    def request(self, command, value=None, timeout=0.6):
        payload = {'command': command}
        if value is not None:
            payload['value'] = value
        return self.request_payload(payload, timeout)


def validate_json(value):
    pending = [(value, 0)]
    while pending:
        item, depth = pending.pop()
        require(depth <= 32, 'WORKER_JSON_DEPTH')
        if isinstance(item, dict):
            require(all(isinstance(key, str) for key in item), 'WORKER_JSON_TYPE')
            pending.extend((key, depth + 1) for key in item)
            pending.extend((child, depth + 1) for child in item.values())
        elif isinstance(item, list):
            pending.extend((child, depth + 1) for child in item)
        elif type(item) is int:
            require(-(1 << 63) <= item < (1 << 64), 'WORKER_JSON_INTEGER')
        elif type(item) is float:
            require(math.isfinite(item), 'WORKER_JSON_NUMBER')
        elif isinstance(item, str):
            try:
                item.encode('utf-8', errors='strict')
            except UnicodeError as error:
                raise WorkerControlError('WORKER_JSON_UTF8') from error
        else:
            require(item is None or type(item) is bool, 'WORKER_JSON_TYPE')
