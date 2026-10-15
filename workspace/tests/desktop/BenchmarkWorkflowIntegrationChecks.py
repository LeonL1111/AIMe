"""Exercise the native Benchmark page, isolated worker and GUI reopen against owned Core instances."""
from __future__ import annotations

import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import uuid

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tools'))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import aime
from AppControllerIntegrationChecks import cleanup


def run_case(case: str) -> dict:
    channel = 'a26-' + case + '-' + uuid.uuid4().hex[:8]
    aime.dev_prepare(channel)
    aime.dev_sync(channel)
    package, _ = aime.dev_paths(channel)
    harness = aime.BUILD / 'test-release/tests/BenchmarkWorkflowHarness.exe'
    if not harness.is_file():
        raise RuntimeError('Build BenchmarkWorkflowHarness before integration testing')
    shutil.copyfile(harness, package / 'AIMe.exe')
    qt = Path(aime.read(ROOT / 'shared/toolchain.lock.json')['tools']['qt']['root'])
    shutil.copyfile(qt / 'bin/Qt6Test.dll', package / 'Qt6Test.dll')
    manifest_file = package / 'dev-manifest.json'
    manifest = aime.read(manifest_file)
    digest = aime.sha(package / 'AIMe.exe')
    manifest['components']['desktop']['component_id'] = digest
    manifest['components']['desktop']['artifact_sha256'] = digest
    manifest['build_snapshot']['components']['desktop'] = digest
    manifest['build_id'] = hashlib.sha256(aime.canonical(manifest['build_snapshot'])).hexdigest()
    aime.write(manifest_file, manifest)
    file, context, executable = aime.dev_context(channel, 'desktop')
    temporary = Path(context['paths']['temp_root'])
    temporary.mkdir(parents=True, exist_ok=True)
    environment = {key: os.environ[key] for key in ('SystemRoot', 'WINDIR', 'USERPROFILE', 'LOCALAPPDATA') if key in os.environ}
    environment.update(PATH=str(Path(os.environ['SystemRoot']) / 'System32'), TEMP=str(temporary), TMP=str(temporary))
    output = aime.BUILD / ('A26-' + case + '-integration.json')
    try:
        result = subprocess.run([str(executable), '--context', str(file), '--workspace', str(ROOT), '--case', case],
                                cwd=package, env=environment, stdin=subprocess.DEVNULL, capture_output=True,
                                timeout=260, creationflags=subprocess.CREATE_NO_WINDOW)
        output.with_suffix('.stderr.log').write_bytes(result.stderr)
        if not result.stdout:
            raise RuntimeError(f'Benchmark harness failed before report: {result.returncode:#x}; {output}')
        report = json.loads(result.stdout)
        aime.write(output, report)
        if result.returncode or report.get('result') != 'passed':
            raise RuntimeError(f'Benchmark harness exited {result.returncode}; {output}')
        assert report['startup_paused']
        assert report['gui_reopened'] == (case != 'close-stop')
        assert report['report_loaded'] and report['settings_preserved']
        assert report['state'] == ('complete' if case == 'complete' else 'interrupted')
        identity_file = Path(context['paths']['data_root']) / 'state/instances' / report['core_instance'] / 'instance.json'
        identity = aime.read(identity_file)
        assert aime.process_info(identity['core_pid']) is None
        credentials = aime.read(identity_file.parent / 'credentials.json')
        assert credentials['auth_token'].encode() not in result.stdout + result.stderr
        session_root = Path(context['paths']['data_root']) / 'state/benchmarks' / report['session_id']
        session = aime.read(session_root / 'benchmark-session.json')
        assert session['state'] == report['state']
        assert aime.process_info(session['pid']) is None
        run = aime.read(Path(report['output']) / 'run.json')
        assert run['source'] == report['source'] and run['benchmark_versions'] == report['versions']
        assert run['legacy_payload']['tracking_parameter_lock']['release_ok']
        return {'result': 'passed', 'case': case, 'channel': channel, 'evidence': str(output)}
    finally:
        # Existing cleanup authenticates each exact test identity and operates only in this channel.
        cleanup(channel)


def main() -> None:
    tasklist = Path(os.environ['SystemRoot']) / 'System32/tasklist.exe'
    processes = subprocess.run([str(tasklist), '/fi', 'IMAGENAME eq cs2.exe', '/fo', 'csv', '/nh'],
                               capture_output=True, check=True, timeout=10, creationflags=subprocess.CREATE_NO_WINDOW)
    if b'cs2.exe' in processes.stdout.lower():
        raise RuntimeError('Controlled resume validation requires CS2 to be closed')
    results = [run_case(case) for case in ('stop', 'complete', 'close-stop')]
    aime.write(ROOT / 'build/A26-workflow-integration.json', {'result': 'passed', 'checks': results})
    print(json.dumps({'result': 'passed', 'checks': results}))


if __name__ == '__main__':
    main()
