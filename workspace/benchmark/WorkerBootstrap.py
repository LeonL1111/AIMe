"""Verify the declared producer before loading any first-party worker modules."""
from __future__ import annotations

import argparse
import ctypes
from ctypes import wintypes
import hashlib
import importlib.abc
import importlib.util
import json
import math
import msvcrt
import os
from pathlib import Path
import re
import sys

MODULES = {
    'AIMeBenchmark': 'tools/AIMeBenchmark.py',
    'BenchmarkSession': 'tools/BenchmarkSession.py',
    'TrackingProfile': 'tools/TrackingProfile.py',
    'V123RuntimeContract': 'tools/V123RuntimeContract.py',
    'RuntimeContext': 'tools/RuntimeContext.py',
    'WorkerContext': 'benchmark/WorkerContext.py',
    'WorkerControl': 'benchmark/WorkerControl.py',
    'WorkerBootstrap': 'benchmark/WorkerBootstrap.py',
    'BenchmarkContracts': 'benchmark/BenchmarkContracts.py',
    'BenchmarkResult': 'benchmark/BenchmarkResult.py',
    'BenchmarkHistory': 'benchmark/BenchmarkHistory.py',
}
CONTRACTS = {'version_policy.json', 'support_matrix.json', 'registry.json',
             'legacy/v1.23-a01.json', 'common/1.0.0.json'}
CONTRACTS |= {f'{family}/1.0.0/{kind}.json' for family in ('samples', 'result', 'metrics_spec', 'package')
              for kind in ('schema', 'definition')}
FILES = {*MODULES.values(), 'tools/AIMePaths.py', 'benchmark/python314._pth',
         'contracts/MODEL_CONTRACT.json', 'contracts/TRACKING_PARAMETERS.json',
         *('benchmark/contracts/' + name for name in CONTRACTS)}
LIMIT = 1024 * 1024


def canonical(value):
    return json.dumps(value, ensure_ascii=False, sort_keys=True, separators=(',', ':')).encode('utf-8')


def checked(path):
    raw = os.fspath(path)
    raw.encode('utf-8', errors='strict')
    if not raw or len(raw) > 32760 or '\0' in raw:
        raise ValueError('WORKER_PATH')
    path = Path(path)
    if not path.is_absolute() or '..' in path.parts:
        raise ValueError('WORKER_PATH')
    if str(path).startswith(('\\\\?\\', '\\\\.\\')):
        raise ValueError('WORKER_DEVICE_PATH')
    for part in path.parts[1:]:
        if (part.endswith(('.', ' ')) or any(ord(c) < 32 or c in '<>:"|?*' for c in part)
                or part == '.' or re.fullmatch(r'(?i)(CON|PRN|AUX|NUL|COM[1-9¹²³]|LPT[1-9¹²³])(?:\..*)?', part)):
            raise ValueError('WORKER_PATH_COMPONENT')
    for parent in (path, *path.parents):
        if parent.exists() and (parent.is_symlink() or parent.is_junction()
                                or parent.stat().st_file_attributes & 0x400):
            raise ValueError('WORKER_LINK')
    if path.is_relative_to(Path('D:/AIMe')):
        raise ValueError('WORKER_PROTECTED_ROOT')
    return path


class FrozenFiles:
    """Pin verified inputs against writes/deletion for the lifetime of this process."""
    def __init__(self):
        self.handles = []
        self.kernel = ctypes.WinDLL('kernel32', use_last_error=True)
        self.kernel.CreateFileW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD,
                                           ctypes.c_void_p, wintypes.DWORD, wintypes.DWORD, wintypes.HANDLE]
        self.kernel.CreateFileW.restype = wintypes.HANDLE
        self.kernel.CloseHandle.argtypes = [wintypes.HANDLE]
        self.kernel.GetFinalPathNameByHandleW.argtypes = [wintypes.HANDLE, wintypes.LPWSTR,
                                                         wintypes.DWORD, wintypes.DWORD]
        self.kernel.GetFinalPathNameByHandleW.restype = wintypes.DWORD

    def read(self, path, *, keep=True):
        path = checked(path)
        raw = str(path)
        api_path = '\\\\?\\UNC\\' + raw[2:] if raw.startswith('\\\\') else '\\\\?\\' + raw
        handle = self.kernel.CreateFileW(api_path, 0x80000000, 1, None, 3, 0x80, None)
        if handle == ctypes.c_void_p(-1).value:
            raise OSError(ctypes.get_last_error(), 'WORKER_PIN_INPUT')
        descriptor = None
        try:
            final = ctypes.create_unicode_buffer(32768)
            length = self.kernel.GetFinalPathNameByHandleW(handle, final, len(final), 0)
            if not 0 < length < len(final):
                raise OSError(ctypes.get_last_error(), 'WORKER_FINAL_PATH')
            resolved = final.value
            if resolved.startswith('\\\\?\\UNC\\'):
                resolved = '\\\\' + resolved[8:]
            elif resolved.startswith('\\\\?\\'):
                resolved = resolved[4:]
            if checked(resolved) != path:
                raise ValueError('WORKER_FINAL_PATH')
            descriptor = msvcrt.open_osfhandle(handle, os.O_RDONLY | os.O_BINARY)
        finally:
            if descriptor is None:
                self.kernel.CloseHandle(handle)
        # The stream now owns the native handle; fstat/read use the very same file.
        stream = os.fdopen(descriptor, 'rb')
        self.handles.append(stream)
        stat = os.fstat(stream.fileno())
        if stat.st_nlink != 1 or not 0 < stat.st_size <= LIMIT:
            raise ValueError('WORKER_FILE_SIZE_LINK')
        content = stream.read(LIMIT + 1)
        if len(content) != stat.st_size or len(content) > LIMIT:
            raise ValueError('WORKER_FILE_CHANGED')
        if not keep:
            stream.close()
            self.handles.remove(stream)
        return content

    def close(self):
        for stream in self.handles:
            stream.close()
        self.handles.clear()


def document(content):
    def pairs(items):
        result = {}
        for key, value in items:
            if key in result:
                raise ValueError('WORKER_JSON_DUPLICATE')
            result[key] = value
        return result
    def invalid_constant(value):
        raise ValueError('WORKER_JSON_NUMBER')
    def finite_float(value):
        number = float(value)
        if not math.isfinite(number):
            raise ValueError('WORKER_JSON_NUMBER')
        return number
    value = json.loads(content, object_pairs_hook=pairs, parse_constant=invalid_constant, parse_float=finite_float)
    if not isinstance(value, dict):
        raise ValueError('WORKER_JSON_OBJECT')
    pending = [(value, 0)]
    while pending:
        item, depth = pending.pop()
        if depth > 64:
            raise ValueError('WORKER_JSON_DEPTH')
        if isinstance(item, dict):
            pending.extend((child, depth + 1) for child in item.values())
        elif isinstance(item, list):
            pending.extend((child, depth + 1) for child in item)
    return value


class ProducerLoader(importlib.abc.MetaPathFinder, importlib.abc.Loader):
    def __init__(self, payload, contents):
        self.payload, self.contents = payload, contents

    def find_spec(self, fullname, path=None, target=None):
        if fullname in MODULES:
            return importlib.util.spec_from_loader(fullname, self,
                                                  origin=str(self.payload / MODULES[fullname]))
        return None

    def create_module(self, spec):
        return None

    def exec_module(self, module):
        name = MODULES[module.__name__]
        module.__file__ = str(self.payload / name)
        exec(compile(self.contents[name], module.__file__, 'exec'), module.__dict__)


def load_worker(context_file, frozen, *, developer_root=None, worker_context=None):
    if (sys.version_info[:3] != (3, 14, 3) or not sys.flags.isolated
            or not sys.dont_write_bytecode or 'site' in sys.modules):
        raise ValueError('WORKER_ISOLATION')
    runtime = Path(sys.executable).parent
    if [Path(path) for path in sys.path] != [runtime / 'Lib', runtime / 'DLLs']:
        raise ValueError('WORKER_SEARCH_PATH')
    value = document(frozen.read(context_file, keep=False))
    package = checked(value['package_root'])
    manifest_file = checked(value['manifest_file'])
    if manifest_file.parent != package or manifest_file.name not in ('dev-manifest.json', 'release.json'):
        raise ValueError('WORKER_MANIFEST_LOCATION')
    manifest = document(frozen.read(manifest_file, keep=False))
    record = manifest['components']['benchmark']
    if record['path'] != 'tools/benchmark/source-manifest.json':
        raise ValueError('WORKER_ARTIFACT_PATH')
    artifact = package / record['path']
    descriptor_bytes = frozen.read(artifact, keep=False)
    if hashlib.sha256(descriptor_bytes).hexdigest() != record['artifact_sha256']:
        raise ValueError('WORKER_DESCRIPTOR_HASH')
    descriptor = document(descriptor_bytes)
    if (set(descriptor) != {'schema', 'component_id', 'files'}
            or descriptor['schema'] != 'aime.v2.benchmark-source.v1'
            or not isinstance(descriptor['files'], dict) or set(descriptor['files']) != FILES
            or any(not isinstance(digest, str) or not re.fullmatch('[0-9a-f]{64}', digest)
                   for digest in descriptor['files'].values())):
        raise ValueError('WORKER_DESCRIPTOR')
    producer = hashlib.sha256(canonical(descriptor['files'])).hexdigest()
    if (producer != descriptor['component_id'] or producer != record['component_id']
            or producer != value['build_snapshot']['components']['benchmark']):
        raise ValueError('WORKER_PRODUCER_ID')
    payload = (Path(value['paths']['temp_root']) / 'producer' / producer if value['artifact_origin'] == 'dev'
               else package / 'tools/benchmark/payload')
    payload = checked(payload)
    # -B suppresses writes but ordinarily still reads existing pyc files. This separate,
    # nonexistent prefix also excludes inherited vendor __pycache__ directories.
    if sys.pycache_prefix is None or checked(sys.pycache_prefix) != payload / '.bytecode':
        raise ValueError('WORKER_BYTECODE_PREFIX')
    if Path(sys.pycache_prefix).exists():
        raise ValueError('WORKER_BYTECODE_PREFIX_EXISTS')
    if Path(__file__).resolve() != payload / MODULES['WorkerBootstrap']:
        raise ValueError('WORKER_BOOTSTRAP_LOCATION')
    inventory = {p.relative_to(payload).as_posix() for p in payload.rglob('*') if p.is_file()}
    if inventory != FILES:
        raise ValueError('WORKER_PAYLOAD_INVENTORY')
    contents = {name: frozen.read(payload / name) for name in FILES}
    if any(hashlib.sha256(content).hexdigest() != descriptor['files'][name]
           for name, content in contents.items()):
        raise ValueError('WORKER_PAYLOAD_HASH')
    if frozen.read(runtime / 'python314._pth') != contents['benchmark/python314._pth']:
        raise ValueError('WORKER_PTH_HASH')
    loader = ProducerLoader(payload, contents)
    sys.meta_path.insert(0, loader)
    import RuntimeContext
    developer = (Path(value['paths']['runtime_root']).parents[2]
                 if value['artifact_origin'] == 'dev' else developer_root)
    context = RuntimeContext.load_context(context_file, consumer_file=artifact, consumer='benchmark',
                                          developer_root=developer)
    if Path(context['paths']['runtime_root']) / 'python/python.exe' != Path(sys.executable):
        raise ValueError('WORKER_PYTHON_IDENTITY')
    for key, name in [('model', 'MODEL_CONTRACT.json'), ('parameters', 'TRACKING_PARAMETERS.json')]:
        if hashlib.sha256(contents['contracts/' + name]).hexdigest() != context['build_snapshot']['contracts'][key]:
            raise ValueError('WORKER_CONTRACT_HASH')
    import WorkerContext
    paths = WorkerContext.install_paths(context, payload)
    if worker_context is not None:
        import WorkerControl
        value = WorkerControl.load_launch(worker_context, context, producer)
        WorkerContext.bind_session(value)
    import AIMeBenchmark
    import BenchmarkContracts
    return context, producer, paths, loader


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--context', required=True, type=Path)
    parser.add_argument('--developer-root', type=Path, help='Workspace owner for isolated test contexts')
    parser.add_argument('--worker-context', type=Path)
    parser.add_argument('--run', action='store_true')
    parser.add_argument('--history', choices=('migrate-results', 'reanalyze-results'))
    parser.add_argument('--wait-for-probe', action='store_true', help=argparse.SUPPRESS)
    args, benchmark_arguments = parser.parse_known_args()
    if args.run and args.worker_context is None:
        parser.error('--run requires --worker-context')
    if args.run and args.history:
        parser.error('--run and --history are independent operations')
    if args.history and args.worker_context is not None:
        parser.error('--history does not use an active worker context')
    if not args.run and not args.history and benchmark_arguments:
        parser.error('Benchmark arguments require --run')
    if benchmark_arguments and benchmark_arguments[0] == '--':
        benchmark_arguments = benchmark_arguments[1:]
    frozen = FrozenFiles()
    try:
        context, producer, paths, loader = load_worker(args.context, frozen, developer_root=args.developer_root,
                                                       worker_context=args.worker_context)
        if args.history:
            import BenchmarkHistory
            return BenchmarkHistory.main([args.history, *benchmark_arguments], context=context, producer=producer)
        if args.run:
            import WorkerControl
            return WorkerControl.run_benchmark(benchmark_arguments)
        result = {'schema': 'aime.v2.worker-probe.v1', 'producer_id': producer,
                  'context': context, 'python': sys.executable, 'isolated': sys.flags.isolated,
                  'dont_write_bytecode': sys.dont_write_bytecode, 'site_loaded': 'site' in sys.modules,
                  'pycache_prefix': sys.pycache_prefix,
                  'sys_path': sys.path, 'core_exe': str(paths.EXECUTABLE), 'model_file': str(paths.MODEL_FILE),
                  'contracts_dir': str(paths.CONTRACT_DIR),
                  'module_sha256': {name: hashlib.sha256(loader.contents[file]).hexdigest()
                                    for name, file in MODULES.items()}}
        if args.worker_context is not None:
            import WorkerControl
            import V123RuntimeContract
            status = WorkerControl.ControlClient(WorkerControl.current()).request('get_status', timeout=2.0)
            if status is None or status.get('ok') is not True:
                raise RuntimeError('WORKER_CORE_STATUS')
            V123RuntimeContract.validate_runtime_status(status)
            result['attachment'] = {'session_id': WorkerControl.current()['launch']['session_id'],
                                    'runtime_contract_verified': True,
                                    'cache_path': str(paths.RUNTIME_CACHE_PATH)}
        print(json.dumps(result, ensure_ascii=False), flush=True)
        if args.wait_for_probe:
            if sys.stdin.readline().strip() != 'verify':
                raise ValueError('WORKER_PROBE_COMMAND')
            # Re-import after workspace edits exercises deferred imports using captured bytes.
            sys.modules.pop('TrackingProfile', None)
            import TrackingProfile
            print(json.dumps({'deferred_module_sha256': hashlib.sha256(
                loader.contents[MODULES['TrackingProfile']]).hexdigest()}), flush=True)
    finally:
        if 'WorkerControl' in sys.modules:
            sys.modules['WorkerControl'].close_launch()
        frozen.close()


if __name__ == '__main__':
    try:
        raise SystemExit(main())
    except (OSError, ValueError, KeyError, TypeError, RecursionError, RuntimeError) as error:
        print('Worker bootstrap failed: ' + str(error), file=sys.stderr)
        raise SystemExit(1)
