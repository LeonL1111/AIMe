"""Exercise development runtime reuse, supplier repair and Windows copy protection."""
from __future__ import annotations

import ctypes
from ctypes import wintypes
import argparse
from datetime import datetime
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
from types import SimpleNamespace
from unittest.mock import MagicMock, patch
import uuid

sys.path.insert(0, str(Path(__file__).resolve().parent))
import aime


def rejected(action, message):
    try:
        action()
    except (ValueError, RuntimeError) as error:
        assert message in str(error), str(error)
    else:
        raise AssertionError('Invalid development operation was accepted')


def main():
    # The same queried HANDLE, rather than a PID or query error, proves exit.
    kernel = SimpleNamespace(**{name: MagicMock() for name in ('OpenProcess', 'CloseHandle',
        'WaitForSingleObject', 'GetProcessTimes', 'QueryFullProcessImageNameW')})
    kernel.OpenProcess.return_value = 123
    kernel.GetProcessTimes.return_value = 1
    kernel.QueryFullProcessImageNameW.return_value = 0
    with patch('ctypes.WinDLL', return_value=kernel):
        kernel.WaitForSingleObject.side_effect = [258, 0]
        assert aime.process_info(123) is None
        kernel.WaitForSingleObject.assert_called_with(123, 100)
        kernel.CloseHandle.assert_called_with(123)
        kernel.WaitForSingleObject.side_effect = [258, 258]
        rejected(lambda: aime.process_info(123), 'process image')
        kernel.WaitForSingleObject.side_effect = [0xffffffff]
        rejected(lambda: aime.process_info(123), 'wait state')
    artifacts = aime.dev_artifacts()
    assert 'desktop' in artifacts, 'Build AIMeDesktop before this check'
    with tempfile.TemporaryDirectory(prefix='dev-workflow-check-', dir=aime.BUILD) as temporary:
        with patch.object(aime, 'BUILD', Path(temporary)), \
                patch.object(aime, 'dev_artifacts', return_value=artifacts):
            first = aime.dev_prepare('check')
            assert first['collector_called'] and first['copied_runtime_files'] > 0
            package = Path(first['package'])
            preparation = aime.read(package / 'dev-preparation.json')
            cache = aime.BUILD / 'prepare-cache' / preparation['lock_id']
            original_collect = aime.collect_dev_runtime
            with patch.object(aime, 'collect_dev_runtime', side_effect=AssertionError('Unexpected runtime collection')):
                second = aime.dev_prepare('check')
                assert second['copied_runtime_files'] == second['repaired_cache_files'] == 0
                other = aime.dev_prepare('other-channel')
                assert not other['collector_called'] and other['copied_runtime_files'] == first['copied_runtime_files']
                untouched = {name: (package / name).stat().st_mtime_ns for name in preparation['files']}
                qwindows = cache / 'platforms/qwindows.dll'
                original = qwindows.read_bytes()
                qwindows.write_bytes(b'corrupt plugin')
                repaired = aime.dev_prepare('check')
                assert repaired['repaired_cache_files'] == 1 and repaired['copied_runtime_files'] == 0
                assert qwindows.read_bytes() == original
                assert all((package / name).stat().st_mtime_ns == stamp for name, stamp in untouched.items())
                qwindows.unlink()
                assert aime.dev_prepare('check')['repaired_cache_files'] == 1
                (package / 'Qt6Core.dll').write_bytes(b'corrupt deployed library')
                repaired = aime.dev_prepare('check')
                assert repaired['copied_runtime_files'] == 1 and repaired['repaired_cache_files'] == 0
                assert aime.sha(package / 'Qt6Core.dll') == preparation['files']['Qt6Core.dll']['sha256']
                supplier = Path(preparation['files']['platforms/qwindows.dll']['source'])
                real_sha = aime.sha
                qwindows.write_bytes(b'corrupt plugin')
                with patch.object(aime, 'sha', side_effect=lambda p: '0' * 64 if Path(p) == supplier else real_sha(p)):
                    rejected(lambda: aime.dev_prepare('check'), 'repair source changed')
                assert qwindows.read_bytes() == b'corrupt plugin'
                assert aime.dev_prepare('check')['repaired_cache_files'] == 1
            translation = cache / 'translations/qt_zh_CN.qm'
            translation.write_bytes(b'corrupt generated translation')
            with patch.object(aime, 'collect_dev_runtime', wraps=original_collect) as collect:
                repaired = aime.dev_prepare('check')
                assert repaired['collector_called'] and repaired['repaired_cache_files'] == 1
                collect.assert_called_once()
            assert aime.sha(translation) == preparation['files']['translations/qt_zh_CN.qm']['sha256']
            manifest = cache / 'runtime-files.json'
            manifest_bytes = manifest.read_bytes()
            manifest.write_bytes(manifest_bytes + b' ')
            rejected(lambda: aime.dev_prepare('check'), 'source manifest changed')
            manifest.write_bytes(manifest_bytes)
            tools = aime.read(aime.ROOT / 'shared/toolchain.lock.json')
            for relative in ('../x.dll', 'core/../x.dll', 'C:/x.dll', 'core\\x.dll'):
                rejected(lambda: aime.runtime_origin(relative, tools), 'relative path')
            # A later locked destination must prevent every earlier file replacement.
            core = package / 'Qt6Core.dll'
            locked = package / 'platforms/qwindows.dll'
            core.write_bytes(b'old core'); locked.write_bytes(b'old plugin')
            kernel = ctypes.WinDLL('kernel32', use_last_error=True)
            kernel.CreateFileW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD,
                                          ctypes.c_void_p, wintypes.DWORD, wintypes.DWORD, wintypes.HANDLE]
            kernel.CreateFileW.restype = wintypes.HANDLE
            kernel.CloseHandle.argtypes = [wintypes.HANDLE]
            handle = kernel.CreateFileW(str(locked), 0x80000000, 1, None, 3, 0, None)
            assert handle != ctypes.c_void_p(-1).value
            try:
                rejected(lambda: aime.dev_prepare('check'), 'cannot be replaced')
                assert core.read_bytes() == b'old core' and locked.read_bytes() == b'old plugin'
            finally:
                kernel.CloseHandle(handle)
            assert aime.dev_prepare('check')['copied_runtime_files'] == 2
            assert aime.dev_prepare('check')['copied_runtime_files'] == 0
            aime.dev_sync('check')
            old_manifest = (package / 'dev-manifest.json').read_bytes()
            changed = {role: dict(record) for role, record in artifacts.items()}
            for role in ('desktop', 'core'):
                file = aime.BUILD / (role + '-new.bin')
                file.write_bytes(('changed ' + role).encode())
                changed[role].update(file=str(file), component_id=('1' if role == 'desktop' else '2') * 64,
                                     artifact_sha256=aime.sha(file))
            real_copy = aime.copy_changed
            def interrupted_copy(source, target):
                if target == package / 'core/AIMeCore.exe':
                    raise OSError('simulated sync interruption')
                return real_copy(source, target)
            with patch.object(aime, 'dev_artifacts', return_value=changed):
                with patch.object(aime, 'copy_changed', side_effect=interrupted_copy):
                    rejected(lambda: aime.dev_sync('check'), 'Running instances retain their recorded component identity')
                status = aime.read(package / 'dev-sync-status.json')
                assert status['result'] == 'failed'
                assert status['actual_artifacts']['desktop'] == changed['desktop']['artifact_sha256']
                assert status['actual_artifacts']['core'] == artifacts['core']['artifact_sha256']
                assert (package / 'dev-manifest.json').read_bytes() == old_manifest
                rejected(lambda: aime.dev_context('check', 'desktop'), 'synchronization is incomplete')
                retry = aime.dev_sync('check')
                assert retry['copied_first_party_files'] == 1
                assert aime.read(package / 'dev-sync-status.json')['result'] == 'synchronized'
                assert aime.read(package / 'dev-manifest.json')['components']['core']['component_id'] == '2' * 64
    print(json.dumps({'result': 'passed', 'checks': ['first collection', 'reuse', 'cross-channel cache',
                     'corrupt/missing cache repair', 'single deployed file repair', 'supplier mismatch rejection',
                     'generated translation repair', 'manifest mutation rejection', 'path validation',
                     'Windows locked-file preflight', 'retry', 'interrupted sync identity/status',
                     'incomplete sync launch refusal', 'sync retry', 'same-handle exit race',
                     'live query error rejection', 'failed wait rejection']}))


def incremental_matrix():
    """Use real source changes, Ninja builds and copy counters; restore every input."""
    output = aime.BUILD / 'verification/A35' / ('matrix-' + uuid.uuid4().hex[:8])
    output.mkdir(parents=True)
    report = {'status': 'incomplete', 'date': datetime.now().strftime('%Y/%m/%d'),
              'time': datetime.now().strftime('%H:%M'), 'channel': 'a35-' + uuid.uuid4().hex[:8], 'cases': {}}
    files = {'ui': 'workspace/desktop/app/MainWindow.cpp', 'core': 'workspace/src/RuntimeControl.cpp',
             'python': 'workspace/tools/AIMeBenchmark.py', 'shared': 'workspace/common/RuntimeContext.hpp'}
    dirty = aime.run(['git', 'diff', '--name-only', 'HEAD', '--', *files.values()])
    if dirty:
        raise RuntimeError('A35_MATRIX_INPUT_ALREADY_MODIFIED: ' + dirty)
    for file in files.values():
        if not (aime.ROOT / file).resolve(strict=True).is_relative_to(aime.ROOT.resolve(strict=True)):
            raise RuntimeError('A35_MATRIX_PATH_ESCAPES_PROJECT: ' + file)
    originals = {label: (aime.ROOT / file).read_bytes() for label, file in files.items()}
    for label, data in originals.items():
        (output / (label + '.original')).write_bytes(data)

    def require(condition, code):
        if not condition:
            raise RuntimeError(code)

    def snapshot():
        return {role: {'component_id': item['component_id'], 'artifact_sha256': aime.sha(item['file'])}
                for role, item in aime.dev_artifacts().items()}

    def build(label, target='affected'):
        result = aime.dev_build(target, explain=True)
        for record in result.get('logs', []):
            source = Path(record['path'])
            destination = output / (label + '-' + source.name)
            shutil.copyfile(source, destination)
            record['path'] = str(destination)
        report['cases'][label] = result
        aime.write(output / 'result.json', report)
        print(label + ': built', file=sys.stderr, flush=True)
        return result

    try:
        build('adopt-current')
        for role in ('desktop', 'core'):
            for attempt in (1, 2):
                result = build(role + '-unchanged-' + str(attempt), role)
                require(all(log['no_work'] and log['compiled_objects'] == 0 for log in result['logs']),
                        'A35_UNCHANGED_BUILD_RECOMPILED: ' + role)
        channel = report['channel']
        report['first_prepare'] = aime.dev_prepare(channel)
        aime.dev_sync(channel)
        _, context, _ = aime.dev_context(channel, 'core')
        data_root = Path(context['paths']['data_root'])
        sentinel = data_root / 'a35-persistence.json'
        aime.write(sentinel, {'schema': 'aime.acceptance-persistence.v1', 'value': 129})
        sentinel_hash = aime.sha(sentinel)
        require(aime.dev_prepare(channel)['copied_runtime_files'] == 0, 'A35_RUNTIME_RECOPIED')
        for label, expected in (('ui', {'desktop'}), ('core', {'core'}), ('python', set()),
                                ('shared', {'desktop', 'core'})):
            path = aime.ROOT / files[label]
            original = originals[label]
            marker = b'\n# AIMe incremental verification\n' if label == 'python' else b'\n// AIMe incremental verification\n'
            before = snapshot()
            mutated = False
            try:
                path.write_bytes(original + marker)
                mutated = True
                result = build(label)
                after = snapshot()
                changed = {role for role in ('desktop', 'core') if after[role] != before[role]}
                require(changed == expected, 'A35_TARGET_DEPENDENCY_MATRIX: ' + label)
                require(result['cmake_called'] == bool(expected), 'A35_UNEXPECTED_CMAKE: ' + label)
                require((after['benchmark'] != before['benchmark']) == (label == 'python'), 'A35_WORKER_IDENTITY')
                for log in result.get('logs', []):
                    require(log['compiled_objects'] > 0, 'A35_MODIFIED_SOURCE_NOT_COMPILED')
                preparation = aime.dev_prepare(channel)
                require(preparation['copied_runtime_files'] == 0 and not preparation['collector_called'],
                        'A35_COMPONENT_CHANGE_RECOLLECTED_RUNTIME')
                synchronization = aime.dev_sync(channel)
                require(synchronization['copied_first_party_files'] == (len(expected) or 1), 'A35_COPY_COUNT')
                _, current, _ = aime.dev_context(channel, 'core')
                require(Path(current['paths']['data_root']) == data_root and aime.sha(sentinel) == sentinel_hash,
                        'A35_BUILD_CHANGED_PERSISTENT_DATA')
                require(current['paths']['cache_root'] == context['paths']['cache_root'], 'A35_BUILD_CHANGED_CACHE_DOMAIN')
                result.update(changed_native_roles=sorted(changed), preparation=preparation,
                              synchronization=synchronization, data_preserved=True, cache_domain_preserved=True)
            finally:
                if mutated:
                    require(path.read_bytes() == original + marker, 'A35_CONCURRENT_SOURCE_EDIT: ' + str(path))
                    path.write_bytes(original)
                    build(label + '-restore')
                    aime.dev_sync(channel)
            require({role: item['component_id'] for role, item in snapshot().items()} ==
                    {role: item['component_id'] for role, item in before.items()}, 'A35_COMPONENT_ID_NOT_RESTORED')
            aime.write(output / 'result.json', report)
        require(all((aime.ROOT / files[label]).read_bytes() == data for label, data in originals.items()),
                'A35_SOURCE_NOT_RESTORED')
        require(aime.dev_sync(channel)['copied_first_party_files'] == 0, 'A35_UNCHANGED_SYNC_COPIED')
        report.update(status='complete', source_restored=True, persistent_migration_count=0,
                      source_sha256={files[label]: hashlib.sha256(data).hexdigest() for label, data in originals.items()})
    except (OSError, ValueError, RuntimeError, subprocess.SubprocessError) as error:
        report['error'] = type(error).__name__ + ': ' + str(error)
        raise
    finally:
        aime.write(output / 'result.json', report)
        aime.write(aime.BUILD / 'verification/A35/incremental.json', {**report, 'run_evidence': str(output / 'result.json')})
    return {'status': report['status'], 'evidence': str(output / 'result.json')}


def core_cache():
    """Two serial real GPU starts in one dev data domain, with exact owned processes."""
    channel = 'a35-cache-' + uuid.uuid4().hex[:8]
    output = aime.BUILD / 'verification/A35' / channel
    output.mkdir(parents=True)
    reports = []
    report = {'status': 'incomplete', 'channel': channel, 'reports': reports, 'hardware_execution': 'serial',
              'date': datetime.now().strftime('%Y/%m/%d'), 'time': datetime.now().strftime('%H:%M')}
    try:
        aime.dev_prepare(channel)
        aime.dev_sync(channel)
        for attempt in (1, 2):
            file, context, executable = aime.dev_context(channel, 'core')
            temporary = Path(context['paths']['temp_root'])
            temporary.mkdir(parents=True, exist_ok=True)
            environment = {key: os.environ[key] for key in ('SystemRoot', 'WINDIR', 'USERPROFILE', 'LOCALAPPDATA') if key in os.environ}
            environment.update(PATH=str(Path(os.environ['SystemRoot']) / 'System32'), TEMP=str(temporary), TMP=str(temporary))
            with (output / ('stdout-' + str(attempt) + '.log')).open('wb') as stdout, \
                    (output / ('stderr-' + str(attempt) + '.log')).open('wb') as stderr:
                child = subprocess.Popen([str(executable), '--context', str(file), '--workspace', str(aime.ROOT),
                                          '--name', 'cs2', '--target', 'ct_head', '--inference-smoke'],
                                         cwd=temporary, env=environment, stdin=subprocess.DEVNULL,
                                         stdout=stdout, stderr=stderr, creationflags=subprocess.CREATE_NO_WINDOW)
                try:
                    exit_code = child.wait(timeout=180)
                finally:
                    if child.poll() is None:
                        child.terminate()
                        child.wait(timeout=10)
            if exit_code:
                raise RuntimeError('A35_REAL_CACHE_START_FAILED: ' + str(exit_code))
            messages = (output / ('stdout-' + str(attempt) + '.log')).read_text(encoding='utf-8').splitlines()
            matches = [line[len('CoreInferenceSmoke:'):] for line in messages if line.startswith('CoreInferenceSmoke:')]
            if len(matches) != 1:
                raise RuntimeError('A35_INFERENCE_REPORT')
            value = json.loads(matches[0])
            if value['result'] != 'passed' or value['instance_id'] != context['instance_id'] or child.poll() != 0:
                raise RuntimeError('A35_INFERENCE_IDENTITY')
            reports.append(value)
        if (reports[0]['cache_compatibility_id'] != reports[1]['cache_compatibility_id'] or
                reports[0]['descriptor'] != reports[1]['descriptor'] or
                reports[0]['cache_reused'] is not False or reports[1]['cache_reused'] is not True or
                reports[0]['model_runtime_cache_path'] != reports[1]['model_runtime_cache_path']):
            raise RuntimeError('A35_REAL_WARM_CACHE_MISMATCH')
        report['status'] = 'complete'
    except (OSError, ValueError, KeyError, RuntimeError, subprocess.SubprocessError) as error:
        report['error'] = type(error).__name__ + ': ' + str(error)
        raise
    finally:
        aime.write(output / 'result.json', report)
        aime.write(aime.BUILD / 'verification/A35/core-cache.json', {**report, 'run_evidence': str(output / 'result.json')})
    return {'status': report['status'], 'evidence': str(output / 'result.json')}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    group = parser.add_mutually_exclusive_group()
    group.add_argument('--matrix', action='store_true')
    group.add_argument('--core-cache', action='store_true')
    args = parser.parse_args()
    if args.matrix:
        print(json.dumps(incremental_matrix()))
    elif args.core_cache:
        print(json.dumps(core_cache()))
    else:
        main()
