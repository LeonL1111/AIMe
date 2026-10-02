"""Incremental build, immutable test snapshot and resumable private GitHub sync."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time
import zipfile
import uuid
from datetime import datetime, timezone

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / 'build'
META = ROOT / 'AIMe.json'
CMAKE = Path('D:/VSBuildTools/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe')
NINJA = CMAKE.parents[2] / 'Ninja/ninja.exe'
VCVARS = Path('D:/VSBuildTools/VC/Auxiliary/Build/vcvars64.bat')
SEVENZIP = Path('D:/DevTools/7-Zip/7zr.exe')


def read(path):
    return json.loads(Path(path).read_text(encoding='utf-8-sig'))


def write(path, value):
    _, context = dev_paths('default')
    path = context.checked_absolute(path)
    context.require_unprotected(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary = path.with_name(path.name + '.' + uuid.uuid4().hex + '.tmp')
    try:
        with temporary.open('x', encoding='utf-8', newline='\n') as stream:
            stream.write(json.dumps(value, ensure_ascii=False, indent=2) + '\n')
        temporary.replace(path)
    finally:
        if temporary.exists():
            temporary.unlink()


def sha(path):
    with Path(path).open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def run(args, *, cwd=ROOT, env=None, log=None):
    args = [str(arg) for arg in args]
    if log:
        Path(log).parent.mkdir(parents=True, exist_ok=True)
        with Path(log).open('w', encoding='utf-8') as output:
            result = subprocess.run(args, cwd=cwd, env=env, stdout=output, stderr=subprocess.STDOUT)
        if result.returncode:
            raise RuntimeError(f'{Path(args[0]).name} failed ({result.returncode}); see {log}')
        return ''
    return subprocess.run(args, cwd=cwd, env=env, check=True, capture_output=True,
                          text=True, encoding='utf-8', errors='replace').stdout.strip()


def identifier(value):
    if not re.fullmatch(r'v[0-9]+(?:\.[0-9]+)*(?:-[A-Za-z0-9.-]+)?', value):
        raise ValueError('Invalid version; use v1.23 or v1.24-test1')
    return value


def inventory(directory):
    return {p.relative_to(directory).as_posix(): sha(p)
            for p in sorted(directory.rglob('*')) if p.is_file()
            and '__pycache__' not in p.parts and p.suffix != '.pyc'}


def build():
    return dev_build('affected')


def canonical(value):
    return json.dumps(value, ensure_ascii=False, sort_keys=True, separators=(',', ':')).encode('utf-8')


def python_producer():
    source = ROOT / 'workspace'
    files = ['tools/AIMeBenchmark.py', 'tools/BenchmarkSession.py', 'tools/AIMePaths.py',
             'tools/TrackingProfile.py', 'tools/RuntimeContext.py', 'benchmark/BenchmarkContracts.py']
    files += [path.relative_to(source).as_posix()
              for path in sorted((source / 'benchmark/contracts').rglob('*.json'))]
    inputs = {file: sha(source / file) for file in files}
    component = hashlib.sha256(canonical(inputs)).hexdigest()
    artifact = BUILD / 'metadata/benchmark/source-manifest.json'
    value = {'schema': 'aime.v2.benchmark-source.v1', 'component_id': component, 'files': inputs}
    if not artifact.is_file() or read(artifact) != value:
        write(artifact, value)
    return {'component_id': component, 'artifact_sha256': sha(artifact), 'file': str(artifact)}


def dev_build(target, explain=False):
    if target not in ('desktop', 'core', 'affected', 'python'):
        raise ValueError('Unknown development target')
    records = {}
    if target == 'python':
        records['benchmark'] = python_producer()
        return {'target': target, 'result': 'built', 'components': records, 'cmake_called': False}
    for path in (CMAKE, NINJA):
        if not path.is_file():
            raise FileNotFoundError(path)
    environment = dict(os.environ)
    environment['PATH'] = str(CMAKE.parent) + os.pathsep + environment.get('PATH', '')
    def changed(preset, role):
        manifest = BUILD / preset / 'metadata' / (role + '.inputs.json')
        if not manifest.is_file():
            return True
        inputs = read(manifest)
        tools = read(ROOT / 'shared/toolchain.lock.json')['tools']
        owner = read(META)
        if (inputs['app_version'] != owner['version'] or inputs['runtime'] != owner['runtime']
                or any(tools.get(key) != value for key, value in inputs['toolchain'].items())):
            return True
        if role == 'core':
            headers = [path for pattern in ('*.hpp', '*.h')
                       for path in (ROOT / 'workspace/include').rglob(pattern)]
            if any(path.relative_to(ROOT).as_posix() not in inputs['files'] for path in headers):
                return True
        return any(not (ROOT / file).is_file() or sha(ROOT / file) != expected
                   for file, expected in inputs['files'].items())
    if target == 'desktop':
        tasks = [('gui-dev', ['AIMeDesktop'])]
    elif target == 'core':
        tasks = [('dev', ['AIMeCore'])]
    else:
        tasks = []
        if changed('gui-dev', 'desktop'):
            tasks.append(('gui-dev', ['AIMeDesktop']))
        if changed('dev', 'core'):
            tasks.append(('dev', ['AIMeCore']))
    logs = []
    for preset, targets in tasks:
        tree = BUILD / preset
        if not (tree / 'CMakeCache.txt').is_file():
            run([CMAKE, '--preset', preset], cwd=ROOT / 'workspace', env=environment,
                log=BUILD / f'verification/dev-{preset}-configure.log')
        log = BUILD / f'verification/dev-build-{target}-{preset}.log'
        command = [CMAKE, '--build', '--preset', preset, '--target', *targets]
        if explain:
            command += ['--', '-d', 'explain']
        run(command, cwd=ROOT / 'workspace', env=environment, log=log)
        text = log.read_text(encoding='utf-8', errors='replace')
        logs.append({'path': str(log), 'no_work': 'no work to do' in text,
                     'compiled_objects': sum('Building CXX object' in line or 'Building CUDA object' in line
                                             for line in text.splitlines())})
        for executable in targets:
            role = 'desktop' if executable == 'AIMeDesktop' else 'core'
            record_file = tree / 'bin' / role / (executable + '.build.json')
            record = read(record_file)
            file = record_file.parent / ('AIMe.exe' if role == 'desktop' else 'AIMeCore.exe')
            if sha(file) != record['artifact_sha256']:
                raise RuntimeError('Development artifact differs from its adopted metadata')
            records[role] = {**record, 'file': str(file)}
    if target == 'affected':
        records['benchmark'] = python_producer()
    return {'target': target, 'result': 'built', 'components': records, 'logs': logs, 'cmake_called': bool(tasks)}


def dev_paths(channel):
    if not re.fullmatch(r'[A-Za-z0-9][A-Za-z0-9_-]{0,63}', channel):
        raise ValueError('Invalid development channel')
    sys.path.insert(0, str(ROOT / 'workspace/tools'))
    import RuntimeContext as context
    package = context.checked_absolute(BUILD / 'run' / ('dev-' + channel) / 'AIMe')
    context.require_unprotected(package)
    return package, context


def assert_replaceable(file):
    if not file.exists():
        return
    import ctypes
    from ctypes import wintypes
    kernel = ctypes.WinDLL('kernel32', use_last_error=True)
    kernel.CreateFileW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, ctypes.c_void_p,
                                  wintypes.DWORD, wintypes.DWORD, wintypes.HANDLE]
    kernel.CreateFileW.restype = wintypes.HANDLE
    kernel.CloseHandle.argtypes = [wintypes.HANDLE]
    handle = kernel.CreateFileW(str(file), 0x40000000, 1, None, 3, 0x00200000, None)
    if handle == ctypes.c_void_p(-1).value:
        raise RuntimeError(f'Running or protected development file cannot be replaced: {file}')
    kernel.CloseHandle(handle)


def copy_changed(source, target):
    _, context = dev_paths('default')
    source = context.checked_absolute(source)
    target = context.checked_absolute(target)
    context.require_unprotected(target)
    if target.is_file() and sha(target) == sha(source):
        return 0
    assert_replaceable(target)
    target.parent.mkdir(parents=True, exist_ok=True)
    temporary = target.with_name(target.name + '.' + uuid.uuid4().hex + '.tmp')
    try:
        shutil.copy2(source, temporary)
        if sha(temporary) != sha(source):
            raise RuntimeError('Development copy changed during transfer')
        temporary.replace(target)
    finally:
        if temporary.exists():
            temporary.unlink()
    return 1


def dev_artifacts():
    records = {}
    for role, target, filename, presets in [
            ('desktop', 'AIMeDesktop', 'AIMe.exe', ('gui-dev', 'dev')),
            ('core', 'AIMeCore', 'AIMeCore.exe', ('dev',))]:
        for preset in presets:
            file = BUILD / preset / 'bin' / role / filename
            record_file = file.parent / (target + '.build.json')
            if file.is_file() and record_file.is_file():
                record = read(record_file)
                if sha(file) != record['artifact_sha256']:
                    raise RuntimeError('Built component does not match its artifact record')
                records[role] = {**record, 'file': str(file)}
                break
    records['benchmark'] = python_producer()
    return records


def runtime_origin(relative, tools):
    parts = relative.split('/')
    if not parts or any(not part or part in ('.', '..') or ':' in part or '\\' in part for part in parts):
        raise ValueError('Invalid prepared runtime relative path')
    qt = Path(tools['tools']['qt']['root'])
    if relative == 'translations/qt_zh_CN.qm':
        # windeployqt merges the selected modules; this is not the SDK umbrella QM.
        return None
    if len(parts) == 1 and re.fullmatch(r'Qt6[A-Za-z0-9_]+\.dll', relative):
        return qt / 'bin' / relative
    if len(parts) == 1 or len(parts) == 2 and parts[0] == 'core':
        if not parts[-1].lower().endswith('.dll'):
            raise ValueError('Unsupported prepared CRT file')
        return Path(tools['crt']['root']) / parts[-1]
    if len(parts) == 2 and parts[-1].lower().endswith('.dll'):
        return qt / 'plugins' / relative
    raise ValueError('Unsupported prepared Qt runtime file')


def collect_dev_runtime(directory, desktop, tools):
    sys.path.insert(0, str(ROOT / 'tools'))
    from ToolchainChecks import tree_digest
    # Only initial collection or a damaged generated translation scans SDK trees.
    for root in (tools['tools']['qt']['root'], tools['crt']['root']):
        entry = next((item for item in tools['trees'] if item['path'] == root), None)
        if entry is None or tree_digest(Path(root)) != (entry['file_count'], entry['manifest_sha256']):
            raise RuntimeError(f'Locked runtime source tree changed: {root}')
    gui = directory / 'AIMe.exe'
    shutil.copy2(desktop, gui)
    qt = Path(tools['tools']['qt']['root'])
    run([qt / 'bin/windeployqt.exe', *tools['tools']['qt']['deploy_options'], '--dir', directory, gui],
        log=BUILD / 'verification/dev-prepare-qt.log')
    for file in Path(tools['crt']['root']).glob('*.dll'):
        copy_changed(file, directory / file.name)
        copy_changed(file, directory / 'core' / file.name)
    files = {}
    for file in sorted(directory.rglob('*')):
        if not file.is_file() or file.name == 'AIMe.exe':
            continue
        relative = file.relative_to(directory).as_posix()
        origin = runtime_origin(relative, tools)
        digest = sha(file)
        if origin is not None and sha(origin) != digest:
            raise RuntimeError(f'Deployment changed supplier bytes: {relative}')
        files[relative] = {'sha256': digest, 'source': str(origin) if origin else None}
    if not files or 'platforms/qwindows.dll' not in files:
        raise RuntimeError('Qt runtime collection is incomplete')
    return files


def dev_prepare(channel):
    package, context = dev_paths(channel)
    package.mkdir(parents=True, exist_ok=True)
    context.checked_absolute(package)
    tools = read(ROOT / 'shared/toolchain.lock.json')
    lock_id = hashlib.sha256(canonical({'runtime': sha(ROOT / 'shared/r2.lock.json'),
                                      'tools': sha(ROOT / 'shared/toolchain.lock.json')})).hexdigest()
    preparation = package / 'dev-preparation.json'
    previous = read(preparation) if preparation.is_file() else {}
    cache = BUILD / 'prepare-cache' / lock_id
    context.checked_absolute(cache)
    context.require_unprotected(cache)
    cache.mkdir(parents=True, exist_ok=True)
    cache_manifest = cache / 'runtime-files.json'
    records = dev_artifacts()
    if 'desktop' not in records:
        raise RuntimeError('Build the desktop target before dev-prepare')
    collected = False
    repaired = 0
    if not cache_manifest.is_file():
        with tempfile.TemporaryDirectory(prefix='collect-', dir=cache.parent) as temporary:
            staging = Path(temporary)
            files = collect_dev_runtime(staging, records['desktop']['file'], tools)
            for relative in files:
                repaired += copy_changed(staging / relative, cache / relative)
        write(cache_manifest, {'schema': 'aime.v2.runtime-files.v1', 'lock_id': lock_id, 'files': files})
        collected = True
    manifest = read(cache_manifest)
    if (previous.get('lock_id') == lock_id and previous.get('source_manifest_sha256') is not None
            and previous['source_manifest_sha256'] != sha(cache_manifest)):
        raise RuntimeError('Prepared runtime source manifest changed; explicit lock review is required')
    files = manifest.get('files')
    if (manifest.get('schema') != 'aime.v2.runtime-files.v1' or manifest.get('lock_id') != lock_id
            or not isinstance(files, dict) or not 1 <= len(files) <= 256
            or 'platforms/qwindows.dll' not in files):
        raise RuntimeError('Prepared runtime source manifest is invalid')
    damaged = []
    for relative, entry in files.items():
        origin = runtime_origin(relative, tools)
        if (not isinstance(entry, dict) or entry.get('source') != (str(origin) if origin else None)
                or not isinstance(entry.get('sha256'), str)
                or not re.fullmatch(r'[0-9a-f]{64}', entry['sha256'])):
            raise RuntimeError('Prepared runtime source record is invalid')
        source = context.checked_absolute(cache / relative)
        if not source.is_file() or sha(source) != entry['sha256']:
            if origin is not None and sha(context.checked_absolute(origin)) != entry['sha256']:
                raise RuntimeError(f'Locked runtime repair source changed: {relative}')
            damaged.append((relative, origin))
    if any(origin is None for _, origin in damaged):
        with tempfile.TemporaryDirectory(prefix='repair-', dir=cache.parent) as temporary:
            staging = Path(temporary)
            generated = collect_dev_runtime(staging, records['desktop']['file'], tools)
            for relative, origin in damaged:
                source = origin or staging / relative
                if sha(source) != files[relative]['sha256'] or generated.get(relative) != files[relative]:
                    raise RuntimeError(f'Regenerated runtime does not match its locked source: {relative}')
            for relative, origin in damaged:
                repaired += copy_changed(origin or staging / relative, cache / relative)
        collected = True
    else:
        for relative, origin in damaged:
            repaired += copy_changed(origin, cache / relative)
    # Preflight all changed destinations before copying any runtime file.
    for relative, entry in files.items():
        target = context.checked_absolute(package / relative)
        if not target.is_file() or sha(target) != entry['sha256']:
            assert_replaceable(target)
    copied = sum(copy_changed(cache / relative, package / relative) for relative in files)
    value = {'schema': 'aime.v2.dev-preparation.v1', 'lock_id': lock_id, 'files': files,
             'source_manifest_sha256': sha(cache_manifest)}
    if previous != value:
        write(preparation, value)
    return {'result': 'prepared', 'channel': channel, 'copied_runtime_files': copied,
            'repaired_cache_files': repaired, 'collector_called': collected,
            'lock_changed': previous.get('lock_id') != lock_id, 'package': str(package)}


def dev_sync(channel):
    package, context = dev_paths(channel)
    if not (package / 'dev-preparation.json').is_file():
        raise RuntimeError('Run dev-prepare before synchronizing development artifacts')
    artifacts = dev_artifacts()
    destinations = {'desktop': 'AIMe.exe', 'core': 'core/AIMeCore.exe',
                    'benchmark': 'tools/benchmark/source-manifest.json'}
    status_file = context.checked_absolute(package / 'dev-sync-status.json')
    status = {'schema': 'aime.v2.dev-sync-status.v1', 'result': 'synchronizing',
              'built_components': {role: record['component_id'] for role, record in artifacts.items()}}
    write(status_file, status)
    try:
        result = synchronize_dev_artifacts(channel, artifacts)
    except (OSError, ValueError, RuntimeError) as error:
        status['result'] = 'failed'
        status['error'] = str(error)
        status['actual_artifacts'] = {
            role: sha(context.checked_absolute(package / path)) if (package / path).is_file() else None
            for role, path in destinations.items()}
        write(status_file, status)
        raise RuntimeError('New artifacts are built; development synchronization failed. '
                           'Running instances retain their recorded component identity. '
                           f'Retry dev-sync after resolving the error: {error}') from error
    status.update(result='synchronized', build_id=result['build_id'])
    write(status_file, status)
    return result


def synchronize_dev_artifacts(channel, artifacts):
    package, context = dev_paths(channel)
    if not (package / 'dev-preparation.json').is_file():
        raise RuntimeError('Run dev-prepare before synchronizing development artifacts')
    destinations = {'desktop': 'AIMe.exe', 'core': 'core/AIMeCore.exe',
                    'benchmark': 'tools/benchmark/source-manifest.json'}
    changes = [(Path(record['file']), package / destinations[role])
               for role, record in artifacts.items()]
    for source, target in changes:
        context.checked_absolute(target)
        if not target.is_file() or sha(source) != sha(target):
            assert_replaceable(target)
    copied = sum(copy_changed(source, target) for source, target in changes)
    owner = read(META)
    contract = read(ROOT / 'workspace/contracts/MODEL_CONTRACT.json')
    snapshot = {
        'components': {role: artifacts[role]['component_id'] if role in artifacts else None
                       for role in ('desktop', 'core', 'benchmark')},
        'contracts': {'model': sha(ROOT / 'workspace/contracts/MODEL_CONTRACT.json'),
                      'parameters': sha(ROOT / 'workspace/contracts/TRACKING_PARAMETERS.json'),
                      'settings': sha(ROOT / 'workspace/defaults/settings.template.json')},
        'runtime_lock_sha256': sha(ROOT / 'shared/r2.lock.json'),
        'model_sha256': sha(ROOT / contract['model_path']),
    }
    manifest = {'schema': 'aime.v2.dev-manifest.v1', 'application_id': 'AIMe2', 'app_version': 'v2.0',
                'runtime_id': 'r2', 'workspace_id': owner['workspace_id'], 'release_id': None,
                'build_id': hashlib.sha256(canonical(snapshot)).hexdigest(), 'build_snapshot': snapshot,
                'components': {role: {'component_id': artifacts[role]['component_id'],
                                     'artifact_sha256': sha(package / destinations[role]),
                                     'path': destinations[role]} if role in artifacts else None
                               for role in ('desktop', 'core', 'benchmark')},
                'paths': {'core_exe': 'core/AIMeCore.exe', 'runtime_root': 'runtime/r2',
                          'model_file': contract['model_path'].removeprefix('shared/'),
                          'contracts_dir': 'contracts'},
                'source': {'commit': run(['git', 'rev-parse', 'HEAD']),
                           'dirty': bool(run(['git', 'status', '--porcelain']))}}
    manifest_file = package / 'dev-manifest.json'
    if not manifest_file.is_file() or read(manifest_file) != manifest:
        write(manifest_file, manifest)
    return {'result': 'synchronized', 'copied_first_party_files': copied, 'build_id': manifest['build_id'],
            'components': snapshot['components'], 'channel': channel}


def dev_context(channel, role, instance_id=None):
    package, context = dev_paths(channel)
    if role not in ('desktop', 'core'):
        raise ValueError('Only prepared desktop/Core executables can be launched')
    status_file = package / 'dev-sync-status.json'
    if status_file.is_file() and read(status_file).get('result') != 'synchronized':
        raise RuntimeError('Development synchronization is incomplete; retry dev-sync before launching')
    manifest = read(package / 'dev-manifest.json')
    if manifest['components'][role] is None:
        raise RuntimeError(f'Build and synchronize the {role} component first')
    instance_id = instance_id or str(uuid.uuid4())
    uuid.UUID(instance_id)
    data = BUILD / 'dev-data' / manifest['workspace_id'] / channel
    state = data / 'state/instances' / instance_id
    program = manifest['paths']
    paths = {'core_exe': package / program['core_exe'], 'runtime_root': ROOT / 'shared' / program['runtime_root'],
             'model_file': ROOT / 'shared' / program['model_file'], 'contracts_dir': ROOT / 'workspace' / program['contracts_dir'],
             'data_root': data, 'state_root': state, 'logs_root': data / 'logs', 'benchmark_root': data / 'benchmarks',
             'cache_root': data / 'cache', 'temp_root': data / 'temp' / instance_id,
             'credentials_file': state / 'credentials.json'}
    value = {'schema': 'aime.v2.runtime-context.v1', 'mode': 'dev', 'artifact_origin': 'dev',
             'application_id': 'AIMe2', 'app_version': 'v2.0', 'runtime_id': 'r2',
             'workspace_id': manifest['workspace_id'], 'dev_channel': channel, 'test_run_id': None, 'release_id': None,
             'build_id': manifest['build_id'], 'build_snapshot': manifest['build_snapshot'],
             'namespace_id': 'dev:' + manifest['workspace_id'] + ':' + channel, 'instance_id': instance_id,
             'manifest_file': str(package / 'dev-manifest.json'), 'package_root': str(package),
             'cache_policy': 'dev-compatible', 'settings_schema': 'aime.v2.desktop-settings.v1',
             'start_paused': True, 'launch_parameters': {}, 'paths': {key: str(path) for key, path in paths.items()}}
    file = state / ('launch-' + role + '-context.json')
    context.require_unprotected(file)
    write(file, value)
    executable = package / manifest['components'][role]['path']
    context.load_context(file, consumer_file=executable, consumer=role, developer_root=ROOT)
    return file, value, executable


def process_info(pid):
    if not isinstance(pid, int) or isinstance(pid, bool) or not 0 < pid <= 0xffffffff:
        raise ValueError('Invalid development process PID')
    import ctypes
    from ctypes import wintypes
    kernel = ctypes.WinDLL('kernel32', use_last_error=True)
    kernel.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
    kernel.OpenProcess.restype = wintypes.HANDLE
    kernel.CloseHandle.argtypes = [wintypes.HANDLE]
    kernel.WaitForSingleObject.argtypes = [wintypes.HANDLE, wintypes.DWORD]
    kernel.WaitForSingleObject.restype = wintypes.DWORD
    kernel.GetProcessTimes.argtypes = [wintypes.HANDLE, *([ctypes.POINTER(wintypes.FILETIME)] * 4)]
    kernel.QueryFullProcessImageNameW.argtypes = [wintypes.HANDLE, wintypes.DWORD, wintypes.LPWSTR, ctypes.POINTER(wintypes.DWORD)]
    handle = kernel.OpenProcess(0x00101000, False, int(pid))
    if not handle:
        if ctypes.get_last_error() == 87:
            return None
        raise RuntimeError('Cannot verify development process handle')
    try:
        wait = kernel.WaitForSingleObject(handle, 0)
        if wait == 0:
            return None
        if wait != 258:
            raise RuntimeError('Cannot verify development process wait state')
        created, exited, user, system = (wintypes.FILETIME() for _ in range(4))
        if not kernel.GetProcessTimes(handle, created, exited, user, system):
            if kernel.WaitForSingleObject(handle, 0) == 0:
                return None
            raise RuntimeError('Cannot verify development process creation time')
        image = ctypes.create_unicode_buffer(32768)
        size = wintypes.DWORD(len(image))
        if not kernel.QueryFullProcessImageNameW(handle, 0, image, size):
            if kernel.WaitForSingleObject(handle, 0) == 0:
                return None
            raise RuntimeError('Cannot verify development process image')
        if kernel.WaitForSingleObject(handle, 0) == 0:
            return None
        return {'pid': int(pid), 'creation_filetime': str((created.dwHighDateTime << 32) | created.dwLowDateTime),
                'executable': str(Path(image.value).resolve())}
    finally:
        kernel.CloseHandle(handle)


def stop_owned_gui(record, namespace):
    if record.get('namespace_id') != namespace or record.get('role') != 'desktop':
        raise RuntimeError('Development restart does not own this GUI namespace')
    actual = process_info(record['pid'])
    if actual is None:
        return
    if any(actual[key] != record[key] for key in ('pid', 'creation_filetime', 'executable')):
        raise RuntimeError('Development restart process identity changed')
    if sha(Path(actual['executable'])) != record['artifact_sha256']:
        raise RuntimeError('Development restart executable identity changed')
    import ctypes
    from ctypes import wintypes
    kernel = ctypes.WinDLL('kernel32', use_last_error=True)
    kernel.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
    kernel.OpenProcess.restype = wintypes.HANDLE
    kernel.TerminateProcess.argtypes = [wintypes.HANDLE, wintypes.UINT]
    kernel.WaitForSingleObject.argtypes = [wintypes.HANDLE, wintypes.DWORD]
    kernel.CloseHandle.argtypes = [wintypes.HANDLE]
    handle = kernel.OpenProcess(0x00101001, False, actual['pid'])
    if not handle:
        raise RuntimeError('Cannot open the owned development GUI for restart')
    try:
        verified = process_info(actual['pid'])
        if verified != actual or not kernel.TerminateProcess(handle, 0) or kernel.WaitForSingleObject(handle, 3000) != 0:
            raise RuntimeError('Owned development GUI restart failed')
    finally:
        kernel.CloseHandle(handle)


def dev_run(channel, role, restart_gui=False, smoke=False):
    package, context = dev_paths(channel)
    owner = read(META)
    data = BUILD / 'dev-data' / owner['workspace_id'] / channel
    registry_file = data / 'state/dev-processes.json'
    processes = read(registry_file) if registry_file.is_file() else {}
    namespace = 'dev:' + owner['workspace_id'] + ':' + channel
    live = {}
    for name, record in processes.items():
        expected = package / ('AIMe.exe' if name == 'desktop' else 'core/AIMeCore.exe')
        if (name not in ('desktop', 'core') or record.get('role') != name
                or record.get('namespace_id') != namespace
                or record.get('executable') != str(expected.resolve())):
            raise RuntimeError('Development process registry does not match this namespace')
        actual = process_info(record['pid'])
        if actual and all(actual[key] == record[key] for key in ('pid', 'creation_filetime', 'executable')):
            if sha(expected) != record.get('artifact_sha256'):
                raise RuntimeError('Running development component differs from its recorded artifact')
            live[name] = record
    if restart_gui:
        if role != 'desktop':
            raise ValueError('GUI restart only applies to the desktop role')
        if 'desktop' in live:
            stop_owned_gui(live['desktop'], namespace)
            del live['desktop']
    elif role in live:
        built = dev_artifacts().get(role)
        update = bool(built and (built['component_id'] != live[role]['component_id']
                               or built['artifact_sha256'] != live[role]['artifact_sha256']))
        return {'result': 'already-running-old-artifact' if update else 'already-running',
                'process': live[role], 'core_preserved': 'core' in live, 'update_available': update,
                'built_component_id': built['component_id'] if built else None,
                'message': 'New artifact is built; the running instance still uses its recorded old artifact.'
                           if update else 'The recorded development component is already running.'}
    dev_sync(channel)
    existing_core = live.get('core')
    file, value, executable = dev_context(channel, role, existing_core['instance_id'] if role == 'desktop' and existing_core else None)
    for directory in (value['paths']['temp_root'], value['paths']['logs_root']):
        context.require_unprotected(Path(directory))
        Path(directory).mkdir(parents=True, exist_ok=True)
    command = [str(executable), '--context', str(file), '--workspace', str(ROOT)]
    if role == 'desktop':
        if smoke:
            command.append('--smoke-test')
    else:
        command += ['--name', 'cs2', '--target', 'ct_head']
        if smoke:
            command.append('--inference-smoke')
    environment = {key: os.environ[key] for key in ('SystemRoot', 'WINDIR', 'USERPROFILE', 'LOCALAPPDATA') if key in os.environ}
    environment.update(PATH=str(Path(os.environ['SystemRoot']) / 'System32'),
                       TEMP=value['paths']['temp_root'], TMP=value['paths']['temp_root'])
    child = subprocess.Popen(command, cwd=package, env=environment, stdin=subprocess.DEVNULL,
                             stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                             close_fds=True, creationflags=subprocess.CREATE_NO_WINDOW)
    if smoke:
        try:
            result = child.wait(timeout=180)
        except subprocess.TimeoutExpired:
            child.terminate()
            child.wait(timeout=10)
            raise RuntimeError('Owned development smoke exceeded its deadline')
        if result:
            raise RuntimeError(f'Development {role} smoke failed ({result})')
        write(registry_file, live)
        return {'result': 'smoke-passed', 'role': role, 'build_id': value['build_id'], 'core_preserved': bool(existing_core)}
    try:
        actual = process_info(child.pid)
        if actual is None:
            raise RuntimeError(f'Development {role} exited during launch')
        record = {**actual, 'namespace_id': namespace, 'role': role, 'instance_id': value['instance_id'],
                  'artifact_sha256': sha(executable), 'component_id': value['build_snapshot']['components'][role],
                  'context_file': str(file), 'build_id': value['build_id']}
        live[role] = record
        write(registry_file, live)
    except (OSError, ValueError, RuntimeError):
        if child.poll() is None:
            child.terminate()
            child.wait(timeout=10)
        raise
    return {'result': 'running', 'process': record, 'core_preserved': bool(existing_core)}


def inherit_configuration(source, destination, app):
    destination.mkdir(parents=True, exist_ok=True)
    if source is None:
        return
    settings = read(source / 'settings.json')
    old_profile = Path(settings['tracking_profile_path'])
    # A restored version may retain its previous absolute path; use its own copy.
    candidates = [source / 'AIMeTrackingProfile.json', source / old_profile.name]
    profile = next((p for p in candidates if p.is_file()), None)
    if profile is None:
        raise FileNotFoundError('Inherited active profile is missing')
    sys.path.insert(0, str(app))
    from TrackingProfile import load_tracking_manifest, load_tracking_profile
    manifest = load_tracking_manifest(app / 'TRACKING_PARAMETERS.json')
    parsed = load_tracking_profile(profile, manifest)
    if parsed.profile_sha256.upper() != settings['tracking_profile_sha256'].upper():
        raise ValueError('Inherited profile hash mismatch')
    target = destination / 'AIMeTrackingProfile.json'
    shutil.copy2(profile, target)
    settings['tracking_profile_path'] = str(target)
    write(destination / 'settings.json', settings)


def create_version(version, inherit):
    if read(META).get('application_id') == 'AIMe2':
        raise RuntimeError('Use the v2 release-candidate workflow after A29; legacy snapshots are incompatible')
    target = ROOT / 'versions' / version
    if target.exists():
        raise FileExistsError(f'{target} exists; use sync to retry its upload')
    metadata = read(META)
    metadata['version'] = version
    write(META, metadata)
    before = inventory(ROOT / 'workspace')
    build()
    if inventory(ROOT / 'workspace') != before:
        raise RuntimeError('Source changed during build; retry with a stable workspace')
    stage = BUILD / 'staging' / version
    if stage.exists():
        raise FileExistsError(f'Previous incomplete staging preserved at {stage}; inspect and rename it before retrying')
    app = stage / 'app'
    app.mkdir(parents=True)
    source = ROOT / 'workspace'
    shutil.copytree(source, stage / 'source', ignore=shutil.ignore_patterns('__pycache__', '*.pyc'))
    for path in (source / 'tools').iterdir():
        if path.is_file() and path.suffix != '.pyc':
            shutil.copy2(path, app / path.name)
    for name in ('MODEL_CONTRACT.json', 'TRACKING_PARAMETERS.json', 'LICENSE'):
        shutil.copy2(source / name, app / name)
    shutil.copy2(BUILD / 'bin/Release/AIMe.exe', app / 'AIMe.exe')
    metadata.update(created=datetime.now(timezone.utc).isoformat(), source_tag=version,
                    source_sha256=inventory(stage / 'source'), executable_sha256=sha(app / 'AIMe.exe'))
    write(stage / 'VERSION.json', metadata)
    if inherit is None:
        previous = sorted((ROOT / 'versions').glob('*/VERSION.json'), key=lambda p: read(p).get('created', ''))
        inherit = previous[-1].parent / 'data' if previous else None
    inherit_configuration(inherit, stage / 'data', app)
    original_settings = read(stage / 'data/settings.json') if (stage / 'data/settings.json').exists() else None
    original_profile = (stage / 'data/AIMeTrackingProfile.json').read_bytes() if original_settings else None
    (stage / 'benchmarks').mkdir()
    (stage / 'LaunchAIMe.cmd').write_bytes(b'@echo off\r\ncall "%~dp0app\\LaunchAIMeControlPanel.cmd"\r\n')
    python = ROOT / 'shared/runtime' / metadata['runtime'] / 'python/python.exe'
    print('Checking normal GPU + panel startup, connection and shutdown...', flush=True)
    run([python, '-B', source / 'tests/FinalGpuSmoke.py', '--tool-dir', app,
         '--output', stage / 'verification'], log=BUILD / 'migration/smoke.log')
    # Restore the initial effective configuration after the smoke session.
    if original_settings:
        write(stage / 'data/settings.json', original_settings)
        (stage / 'data/AIMeTrackingProfile.json').write_bytes(original_profile)
    settings = read(stage / 'data/settings.json')
    settings['tracking_profile_path'] = str(target / 'data/AIMeTrackingProfile.json')
    write(stage / 'data/settings.json', settings)
    metadata['verification'] = read(stage / 'verification/result.json')
    write(stage / 'VERSION.json', metadata)
    panel_log = stage / 'data/panel.log'
    if panel_log.exists():
        panel_log.rename(stage / 'verification/panel-smoke.log')
    target.parent.mkdir(exist_ok=True)
    stage.rename(target)
    write(target / 'verification/sync.json', {'state': 'pending'})
    print(f'Local version ready: {target}', flush=True)
    return target


def gh(*args):
    return run(['gh', *args])


def api(path):
    return json.loads(gh('api', path))


def require_private(repo):
    info = json.loads(gh('repo', 'view', repo, '--json', 'isPrivate,defaultBranchRef'))
    if not info['isPrivate'] or info['defaultBranchRef']['name'] != 'main':
        raise RuntimeError('Upload stopped: repository must be private with default branch main')


def release(repo, tag, commit):
    releases = json.loads(gh('release', 'list', '--repo', repo, '--limit', '1000', '--json', 'tagName'))
    if not any(item['tagName'] == tag for item in releases):
        require_private(repo)
        gh('release', 'create', tag, '--repo', repo, '--target', commit, '--prerelease',
           '--title', f'AIMe {tag}', '--notes', 'AIMe test snapshot. Restore with the source tag and the dependency assets referenced in VERSION.json.')
    result = api(f'repos/{repo}/releases/tags/{tag}')
    if not result['prerelease']:
        raise RuntimeError(f'{tag} exists but is not a pre-release; refusing to modify it')
    return result


def upload(repo, tag, paths):
    expected = {p.name: {'sha256': sha(p), 'size': p.stat().st_size} for p in paths}
    current = api(f'repos/{repo}/releases/tags/{tag}')
    assets = {a['name']: a for a in current['assets']}
    for path in paths:
        if path.stat().st_size >= 1024 ** 3:
            raise RuntimeError(f'Asset exceeds 1 GiB: {path.name}')
        if path.name not in assets:
            require_private(repo)
            print(f'Uploading {tag}/{path.name}...', flush=True)
            gh('release', 'upload', tag, str(path), '--repo', repo)
    actual = api(f'repos/{repo}/releases/tags/{tag}')
    assets = {a['name']: a for a in actual['assets']}
    for name, item in expected.items():
        remote = assets.get(name, {})
        if remote.get('size') != item['size'] or remote.get('digest') != 'sha256:' + item['sha256']:
            raise RuntimeError(f'Remote asset digest/size mismatch: {tag}/{name}; existing assets were not overwritten')
    return expected


def shared_assets(runtime):
    lock_path = ROOT / 'shared' / f'{runtime}.json'
    trees = [ROOT / 'shared/runtime' / runtime, ROOT / 'shared/models']
    files = {p.relative_to(ROOT).as_posix(): sha(p) for tree in trees for p in sorted(tree.rglob('*'))
             if p.is_file() and '__pycache__' not in p.parts and p.suffix != '.pyc'}
    lock = {'runtime': runtime, 'files': files}
    if lock_path.exists() and read(lock_path) != lock:
        raise RuntimeError(f'{runtime} dependencies changed; create a new runtime identifier, preserving the old tree')
    if not lock_path.exists():
        write(lock_path, lock)
    lock_hash = sha(lock_path)
    tag = f'shared-{runtime}-{lock_hash[:12]}'
    destination = BUILD / 'artifacts' / tag
    destination.mkdir(parents=True, exist_ok=True)
    marker = destination / 'complete.json'
    if marker.exists():
        saved = read(marker)
        if saved['lock_sha256'] != lock_hash or any(not (destination / n).is_file() or sha(destination / n) != h for n, h in saved['assets'].items()):
            raise RuntimeError('Cached shared archive failed verification')
        return tag, [destination / n for n in saved['assets']]
    if list(destination.glob('*.7z.*')):
        raise RuntimeError(f'Incomplete archive preserved at {destination}; inspect before retrying')
    if not SEVENZIP.is_file():
        raise FileNotFoundError(SEVENZIP)
    print('Archiving shared dependencies once...', flush=True)
    run([SEVENZIP, 'a', '-t7z', '-mx=1', '-mmt=2', '-v900m', '-bd',
         destination / 'AIMe-shared.7z', *[p.relative_to(ROOT) for p in trees],
         '-xr!__pycache__', '-xr!*.pyc'], log=destination / 'archive.log')
    paths = sorted(destination.glob('*.7z.*'))
    if not paths:
        raise RuntimeError('No shared archive volumes produced')
    hashes = {p.name: sha(p) for p in paths}
    write(destination / 'SHA256SUMS.json', hashes)
    paths.append(destination / 'SHA256SUMS.json')
    write(marker, {'lock_sha256': lock_hash, 'assets': {p.name: sha(p) for p in paths}})
    return tag, paths


def audit_source():
    """Reject private email, credentials and unintended first-party attribution."""
    suffixes = {'.py', '.pyw', '.ps1', '.cmd', '.cpp', '.hpp', '.h', '.cu', '.cmake', '.in', '.json', '.md', '.txt'}
    failures = []
    paths = [ROOT / 'README.md', ROOT / 'LICENSE', META, ROOT / '.gitignore']
    paths += [p for tree in ('workspace', 'tools', 'docs') for p in (ROOT / tree).rglob('*') if p.is_file()]
    for path in paths:
        relative = path.relative_to(ROOT)
        if 'deps' in relative.parts or '__pycache__' in relative.parts or path.name == 'LICENSE':
            continue
        if path.suffix not in suffixes:
            continue
        text = path.read_text(encoding='utf-8-sig')
        emails = re.findall(r'[\w.+-]+@[\w.-]+\.[A-Za-z]{2,}', text)
        if any(not address.endswith('@users.noreply.github.com') and address != 'git@github.com' for address in emails):
            failures.append(f'{relative}: email')
        if re.search(r'(?:gh[pousr]_[A-Za-z0-9]{30,}|github_pat_[A-Za-z0-9_]{40,}|-----BEGIN (?:RSA |EC |OPENSSH )?PRIVATE KEY-----)', text):
            failures.append(f'{relative}: credential')
        for owner in re.findall(r'Copyright \(c\) 2026 ([^\r\n]+)', text):
            if owner.strip() != 'AIMe':
                failures.append(f'{relative}: first-party attribution')
    if failures:
        raise RuntimeError('Privacy check failed (contents withheld): ' + '; '.join(failures))


def sync(target):
    repo = read(META).get('repository')
    if not isinstance(repo, str) or not repo.strip():
        raise ValueError('GitHub repository is not configured for this workspace')
    metadata = read(target / 'VERSION.json')
    version = identifier(metadata['version'])
    if metadata.get('repository') != repo:
        raise ValueError('Version repository does not match this workspace')
    require_private(repo)
    origin = run(['git', 'remote', 'get-url', 'origin'])
    if origin not in (f'https://github.com/{repo}.git', f'https://github.com/{repo}', f'git@github.com:{repo}.git'):
        raise RuntimeError('Git origin does not match the private repository in VERSION.json')
    if inventory(ROOT / 'workspace') != metadata['source_sha256']:
        raise RuntimeError('Workspace differs from this snapshot; restore its source before syncing')
    audit_source()
    state_path = target / 'verification/sync.json'
    state = read(state_path)
    shared_tag, shared_paths = shared_assets(metadata['runtime'])
    if not state.get('commit'):
        run(['git', 'fetch', 'origin', 'main'])
        if run(['git', 'branch', '--show-current']) != 'main':
            raise RuntimeError('Sync requires local main')
        run(['git', 'merge-base', '--is-ancestor', 'origin/main', 'HEAD'])
        run(['git', 'config', '--local', 'user.name', 'AIMe'])
        user = api('user')
        run(['git', 'config', '--local', 'user.email', f"{user['id']}+{user['login']}@users.noreply.github.com"])
        if run(['git', 'diff', '--cached', '--name-only']):
            raise RuntimeError('Index already contains staged changes; review before retrying')
        run(['git', 'add', '--', '.gitignore', '.gitattributes', 'AIMe.json', 'README.md', 'LICENSE', 'workspace', 'tools', 'docs', 'shared/third_party', f"shared/{metadata['runtime']}.json"])
        # These three small import libraries are vendored source inputs, not build output.
        run(['git', 'add', '-f', '--', *[f'workspace/deps/onnxruntime/lib/{name}.lib'
             for name in ('onnxruntime', 'onnxruntime_providers_cuda', 'onnxruntime_providers_shared')]])
        for name, expected in metadata['source_sha256'].items():
            staged_bytes = subprocess.run(['git', 'show', ':workspace/' + name], cwd=ROOT,
                                          check=True, capture_output=True).stdout
            if hashlib.sha256(staged_bytes).hexdigest() != expected:
                raise RuntimeError(f'Staged source differs from built snapshot: {name}')
        staged = run(['git', 'diff', '--cached', '--name-only']).splitlines()
        forbidden = [p for p in staged if any(x in p.split('/') for x in ('__pycache__', 'MISSION_CONTROL.md', '.env')) or p.endswith(('.pyc', '.log', '.pdb'))]
        if forbidden:
            raise RuntimeError('Forbidden staged files: ' + ', '.join(forbidden))
        # Preserve inherited source/third-party whitespace; check the new maintenance files.
        run(['git', '-c', 'core.whitespace=cr-at-eol', 'diff', '--cached', '--check', '--', 'tools', 'README.md',
             'docs/MIGRATION.md', 'docs/RESTORE.md', 'AIMe.json', '.gitignore', '.gitattributes'])
        # Save the complete staged diff locally for human review and later audit.
        run(['git', 'diff', '--cached'], log=BUILD / 'migration/staged.diff')
        if staged:
            run(['git', 'commit', '-m', f'AIMe {version}: migrated test snapshot'])
        state.update(commit=run(['git', 'rev-parse', 'HEAD']), state='pending')
        write(state_path, state)
    commit = state['commit']
    if run(['git', 'rev-parse', 'HEAD']) != commit or run(['git', 'branch', '--show-current']) != 'main':
        raise RuntimeError('Retry requires main at the recorded source commit')
    if run(['git', 'tag', '--list', version]):
        if run(['git', 'rev-list', '-n', '1', version]) != commit:
            raise RuntimeError('Existing local version tag conflicts')
    else:
        run(['git', 'tag', version, commit])
    require_private(repo)
    run(['git', 'push', 'origin', 'main', f'refs/tags/{version}'])
    remote = run(['git', 'ls-remote', 'origin', 'refs/heads/main', f'refs/tags/{version}'])
    if not all(line.split()[0] == commit for line in remote.splitlines()) or len(remote.splitlines()) != 2:
        raise RuntimeError('Remote main/tag verification failed')
    release(repo, shared_tag, commit)
    dependencies = upload(repo, shared_tag, shared_paths)
    metadata.update(source_commit=commit, shared_release=shared_tag, shared_assets=dependencies,
                    application_asset=f'AIMe-{version}.zip', checksums_asset='SHA256SUMS.json')
    write(target / 'VERSION.json', metadata)
    artifacts = BUILD / 'artifacts' / version
    artifacts.mkdir(parents=True, exist_ok=True)
    archive = artifacts / f'AIMe-{version}.zip'
    if not archive.exists():
        temporary = archive.with_suffix('.tmp')
        with zipfile.ZipFile(temporary, 'w', zipfile.ZIP_DEFLATED, compresslevel=1) as bundle:
            for path in sorted(target.rglob('*')):
                relative = path.relative_to(target)
                if not path.is_file():
                    continue
                allowed = relative.parts[0] == 'app' or relative.as_posix() in ('VERSION.json', 'LaunchAIMe.cmd', 'data/settings.json', 'data/AIMeTrackingProfile.json', 'verification/result.json')
                if allowed:
                    bundle.write(path, path.relative_to(ROOT))
        temporary.replace(archive)
    with zipfile.ZipFile(archive) as bundle:
        bundled = json.loads(bundle.read(f'versions/{version}/VERSION.json'))
        if bundled != metadata or bundle.testzip() is not None:
            raise RuntimeError('Existing version archive does not match metadata')
    write(artifacts / 'SHA256SUMS.json', {archive.name: sha(archive)})
    release_info = release(repo, version, commit)
    upload(repo, version, [archive, artifacts / 'SHA256SUMS.json'])
    require_private(repo)
    state.update(state='synced', url=release_info['html_url'], shared_release=shared_tag)
    write(state_path, state)
    print(json.dumps(state, ensure_ascii=False, indent=2), flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action', choices=('build', 'version', 'sync', 'dev-build', 'dev-prepare', 'dev-sync', 'dev-run'))
    parser.add_argument('target', nargs='?', choices=('desktop', 'core', 'affected', 'python'), default='affected')
    parser.add_argument('--explain', action='store_true')
    parser.add_argument('--channel', default='default')
    parser.add_argument('--component', choices=('desktop', 'core'), default='desktop')
    parser.add_argument('--restart-gui', action='store_true')
    parser.add_argument('--smoke', action='store_true')
    parser.add_argument('--version')
    parser.add_argument('--inherit', type=Path)
    args = parser.parse_args()
    version = identifier(args.version or read(META)['version'])
    if not re.fullmatch(r'r[0-9]+', read(META)['runtime']):
        raise ValueError('Invalid runtime identifier')
    BUILD.mkdir(exist_ok=True)
    # One writer per checkout; OS releases the lock even after abnormal exit.
    import msvcrt
    with (BUILD / 'workflow.lock').open('a+b') as lock:
        lock.seek(0)
        if not lock.read(1):
            lock.write(b'0')
            lock.flush()
        lock.seek(0)
        msvcrt.locking(lock.fileno(), msvcrt.LK_NBLCK, 1)
        if args.action == 'dev-run':
            print(json.dumps(dev_run(args.channel, args.component, args.restart_gui, args.smoke), ensure_ascii=False))
        elif args.action == 'dev-sync':
            print(json.dumps(dev_sync(args.channel), ensure_ascii=False))
        elif args.action == 'dev-prepare':
            print(json.dumps(dev_prepare(args.channel), ensure_ascii=False))
        elif args.action == 'dev-build':
            print(json.dumps(dev_build(args.target, args.explain), ensure_ascii=False))
        elif args.action == 'build':
            build()
        elif args.action == 'version':
            create_version(version, args.inherit)
        else:
            sync(ROOT / 'versions' / version)


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, RuntimeError, subprocess.CalledProcessError) as error:
        print(f'AIMe operation failed: {error}', file=sys.stderr)
        sys.exit(1)
