"""Exercise development runtime reuse, supplier repair and Windows copy protection."""
from __future__ import annotations

import ctypes
from ctypes import wintypes
import json
from pathlib import Path
import sys
import tempfile
from types import SimpleNamespace
from unittest.mock import MagicMock, patch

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


if __name__ == '__main__':
    main()
