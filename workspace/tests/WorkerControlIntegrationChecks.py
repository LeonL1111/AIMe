"""Exercise the frozen worker against an owned paused Core without enabling input."""
from __future__ import annotations

import json
import hashlib
import zipfile
import os
from pathlib import Path
import subprocess
import sys
import time
import uuid

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
sys.path.insert(0, str(ROOT / 'workspace/benchmark'))
sys.path.insert(0, str(ROOT / 'workspace/tools'))
import aime
import WorkerRuntime
import WorkerControl


def main():
    channel = 'a25-integration-' + uuid.uuid4().hex[:12]
    aime.dev_prepare(channel)
    aime.dev_sync(channel)
    file, context, executable = aime.dev_context(channel, 'core')
    temporary = Path(context['paths']['temp_root'])
    temporary.mkdir(parents=True, exist_ok=True)
    environment = {key: os.environ[key] for key in ('SystemRoot', 'WINDIR', 'USERPROFILE', 'LOCALAPPDATA')
                   if key in os.environ}
    environment.update(PATH=str(Path(os.environ['SystemRoot']) / 'System32'), TEMP=str(temporary), TMP=str(temporary))
    child = subprocess.Popen([str(executable), '--context', str(file), '--workspace', str(ROOT),
                              '--name', 'cs2', '--target', 'ct_head'], cwd=executable.parent,
                             env=environment, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                             stderr=subprocess.DEVNULL, close_fds=True, creationflags=subprocess.CREATE_NO_WINDOW)
    state = Path(context['paths']['state_root']) / 'instance.json'
    value = None
    try:
        deadline = time.monotonic() + 120
        while time.monotonic() < deadline:
            if child.poll() is not None:
                raise RuntimeError('Owned Core exited before readiness')
            identity = aime.read(state) if state.is_file() else {}
            if identity.get('stage') == 'ready':
                break
            if identity.get('stage') == 'failed':
                raise RuntimeError('Owned Core initialization failed')
            time.sleep(.2)
        else:
            raise RuntimeError('Core readiness timeout')
        assert identity['core_pid'] == child.pid and identity['control_port'] not in (0, 47639)
        prepared = WorkerRuntime.prepare_dev(channel, context['instance_id'])
        context = aime.read(prepared['context'])
        session_id = str(uuid.uuid4())
        session_root = Path(context['paths']['data_root']) / 'state/benchmarks' / session_id
        launch_file = session_root / 'worker-context.json'
        launch = {'schema': 'aime.v2.worker-context.v1', 'session_id': session_id, 'owner': 'external',
                  'namespace_id': context['namespace_id'], 'instance_id': context['instance_id'],
                  'producer_id': prepared['producer_id'], 'core_identity': identity,
                  'output_dir': str(Path(context['paths']['benchmark_root']) / session_id)}
        aime.write(launch_file, launch)
        command = [*prepared['command'], '--worker-context', str(launch_file)]
        result = subprocess.run(command, cwd=temporary, env=environment, capture_output=True,
                                text=True, encoding='utf-8', timeout=30, creationflags=subprocess.CREATE_NO_WINDOW)
        assert result.returncode == 0, result.stderr
        probe = json.loads(result.stdout)
        assert probe['producer_id'] == prepared['producer_id'] and probe['isolated'] == 1
        assert probe['attachment']['runtime_contract_verified'] is True
        credentials = aime.read(context['paths']['credentials_file'])
        assert credentials['auth_token'] not in result.stdout + result.stderr
        assert child.poll() is None, 'Worker exit must preserve attached Core'
        value = WorkerControl.load_launch(launch_file, context, prepared['producer_id'])
        client = WorkerControl.ControlClient(value)
        status = client.request('get_status', timeout=3)
        assert status['ok'] is True and status['paused'] is True
        cpu, memory = value['process'].resource_values()
        assert cpu >= 0 and memory > 0
        lock = client.request_payload({'command': 'lock_tracking_parameters', 'session_id': session_id,
                                       'owner_pid': os.getpid(), 'lease_ms': 1000}, timeout=3)
        assert lock['ok'] and lock['locked']
        snapshot = client.request('get_tracking_parameters', timeout=3)
        assert snapshot['ok'] and len(snapshot['parameters']) == 129
        # Let the shortest supported lease expire; do not send keepalive or change parameters.
        time.sleep(1.3)
        expired = client.request_payload({'command': 'heartbeat_tracking_parameters_lock',
                                          'session_id': session_id}, timeout=3)
        assert not expired['ok'], 'Expired lease must fail explicitly'
        assert client.request('get_status', timeout=3)['paused'] is True
        result = subprocess.run([*command, '--run', '--', '--duration-sec', '1', '--warmup-sec', '0',
                                 '--poll-sec', '0.2', '--no-stop-on-cs2-exit'], cwd=temporary,
                                env=environment, capture_output=True, text=True, encoding='utf-8',
                                timeout=30, creationflags=subprocess.CREATE_NO_WINDOW)
        assert result.returncode in (0, 3), 'Worker exit ' + str(result.returncode) + ': ' + result.stderr
        session = aime.read(session_root / 'benchmark-session.json')
        assert session['state'] in ('complete', 'failed')
        assert session['session_id'] == session_id and session['instance_id'] == context['instance_id']
        assert session['core_pid'] == child.pid
        runs = [file for file in Path(launch['output_dir']).glob('*/run.json') if file.parent.name != 'latest']
        assert len(runs) == 1
        run = aime.read(runs[0])
        legacy = run['legacy_payload']
        assert legacy['attached_existing'] is True and legacy['tracking_parameter_lock']['release_ok'] is True
        assert run['schema'] == 'aime.benchmark.result' and run['state'] in ('complete', 'failed')
        assert run['source']['session_id'] == session_id and run['source']['instance_id'] == context['instance_id']
        assert legacy['collection_preflight']['schema'] == 'aime.v2.benchmark-collection.v1'
        directory = runs[0].parent
        package = aime.read(directory / 'package.json')
        assert package['benchmark_versions'] == run['benchmark_versions'] and package['source'] == run['source']
        assert len(package['members']) == 19
        with zipfile.ZipFile(directory / 'analysis_package.zip') as archive:
            assert len(archive.infolist()) == 20
            for member in package['members']:
                raw = (directory / member['path']).read_bytes()
                assert len(raw) == member['size'] and hashlib.sha256(raw).hexdigest() == member['sha256']
                assert archive.read(member['path']) == raw
        for stream, fields in run['collection']['fields'].items():
            name = 'metrics.csv' if stream == 'metrics' else stream + '.csv'
            sidecar = aime.read(directory / (name + '.meta.json'))
            assert sidecar['fields'] == fields and sidecar['source'] == run['source']
            assert sidecar['benchmark_versions'] == run['benchmark_versions']
            assert sidecar['csv_sha256'] == hashlib.sha256((directory / name).read_bytes()).hexdigest()
        assert run['source']['profile_document_sha256'] == hashlib.sha256((directory / 'parameter_profile.json').read_bytes()).hexdigest()
        assert hashlib.sha256(runs[0].read_bytes()).hexdigest() in (directory / 'summary.md').read_text(encoding='utf-8')
        assert child.poll() is None and client.request('get_status', timeout=3)['paused'] is True
        for output in [*session_root.glob('*.json'), *session_root.glob('process.log*'), *runs]:
            assert credentials['auth_token'] not in output.read_text(encoding='utf-8')
        # A worker cannot reuse a terminal session UUID.
        repeated = subprocess.run([*command, '--run', '--', '--duration-sec', '1', '--warmup-sec', '0'],
                                  cwd=temporary, env=environment, capture_output=True, text=True,
                                  encoding='utf-8', timeout=30, creationflags=subprocess.CREATE_NO_WINDOW)
        assert repeated.returncode == 2
        assert aime.read(session_root / 'benchmark-session.json') == session
        terminal_cases = {}
        for case in ('cancelled_warmup', 'trace_busy_failure'):
            next_id = str(uuid.uuid4())
            next_root = Path(context['paths']['data_root']) / 'state/benchmarks' / next_id
            next_launch = dict(launch, session_id=next_id, owner='control_panel',
                               output_dir=str(Path(context['paths']['benchmark_root']) / next_id))
            next_file = next_root / 'worker-context.json'
            aime.write(next_file, next_launch)
            authorization = {'schema': 'aime.v2.benchmark-authorization.v1',
                             'created_epoch_ms': int(time.time() * 1000)}
            authorization.update({key: next_launch[key] for key in
                ('session_id', 'owner', 'namespace_id', 'instance_id', 'producer_id')})
            aime.write(next_root / 'benchmark-panel-authorization.json', authorization)
            busy = case == 'trace_busy_failure'
            if busy:
                assert client.request('start_tracking_trace', timeout=3)['ok']
            next_command = [*prepared['command'], '--worker-context', str(next_file), '--run', '--',
                            '--duration-sec', '1', '--warmup-sec', '0' if busy else '10',
                            '--game-sensitivity', '1.234', '--tracking-strength', '1.123',
                            '--no-stop-on-cs2-exit']
            process = subprocess.Popen(next_command, cwd=temporary, env=environment,
                                       stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                       text=True, encoding='utf-8', creationflags=subprocess.CREATE_NO_WINDOW)
            try:
                if not busy:
                    deadline = time.monotonic() + 15
                    while time.monotonic() < deadline:
                        current = aime.read(next_root / 'benchmark-session.json') if (next_root / 'benchmark-session.json').exists() else {}
                        if current.get('state') == 'warmup':
                            break
                        if process.poll() is not None:
                            raise RuntimeError('Worker exited before cancellation: ' + str(process.communicate()))
                        time.sleep(.05)
                    else:
                        raise RuntimeError('Worker warmup timeout')
                    command_value = {'schema': 'aime.v2.benchmark-command.v1', 'command': 'stop',
                                     'command_id': str(uuid.uuid4()), 'requested_by': 'control_panel',
                                     'created_at': current['updated_at'], 'created_epoch_ms': int(time.time() * 1000)}
                    command_value.update({key: current[key] for key in
                        ('session_id', 'owner', 'namespace_id', 'instance_id', 'producer_id', 'pid', 'process_creation_filetime')})
                    aime.write(next_root / 'benchmark-command.json', command_value)
                stdout, stderr = process.communicate(timeout=30)
                assert process.returncode == (2 if busy else 130), (case, process.returncode, stdout, stderr)
                assert credentials['auth_token'] not in stdout + stderr
                next_session = aime.read(next_root / 'benchmark-session.json')
                assert next_session['state'] == ('failed' if busy else 'interrupted')
                files = list(Path(next_launch['output_dir']).glob('*/run.json'))
                files = [file for file in files if file.parent.name != 'latest']
                assert len(files) == 1
                terminal = aime.read(files[0])
                assert terminal['state'] == next_session['state']
                assert terminal['source']['session_id'] == next_id
                assert terminal['source']['profile_canonical_sha256'] == run['source']['profile_canonical_sha256']
                assert terminal['benchmark_versions'] == run['benchmark_versions']
                assert all(metric['value'] is None and metric['status'] == 'unavailable' for metric in terminal['metrics'].values())
                terminal_package = aime.read(files[0].parent / 'package.json')
                assert terminal_package['source'] == terminal['source'] and terminal_package['state'] == terminal['state']
                with zipfile.ZipFile(files[0].parent / 'analysis_package.zip') as archive:
                    assert len(archive.infolist()) == 20
                    for member in terminal_package['members']:
                        assert hashlib.sha256(archive.read(member['path'])).hexdigest() == member['sha256']
                terminal_cases[case] = next_session['state']
            finally:
                if process.poll() is None:
                    process.terminate()
                    process.wait(timeout=10)
                if busy:
                    assert client.request('stop_tracking_trace', timeout=3)['ok']
            assert child.poll() is None and client.request('get_status', timeout=3)['paused'] is True
        summary = {'result': 'passed', 'channel': channel, 'instance_id': context['instance_id'],
                   'session_id': session_id, 'producer_id': prepared['producer_id'],
                   'isolated_bootstrap': True, 'attached_core_preserved': True,
                   'lease_expiry_rejected': True, 'parameter_count': 129,
                   'cache_path': status['model_runtime_cache_path'],
                   'cache_compatibility_id': status['cache_compatibility_id'],
                   'business_exit_code': result.returncode, 'business_terminal_state': session['state'],
                   'attached_business_completed': True, 'terminal_uuid_reuse_rejected': True,
                   'versioned_result_package_verified': True, 'package_member_count': 20,
                   'terminal_cases': terminal_cases}
    finally:
        try:
            if value is not None and child.poll() is None:
                response = WorkerControl.ControlClient(value).request('shutdown', timeout=5)
                assert response['ok']
                assert child.wait(timeout=15) == 0
        finally:
            WorkerControl.close_launch()
            if child.poll() is None:
                child.terminate()
                child.wait(timeout=10)
    summary['owned_core_exit_code'] = child.returncode
    evidence = ROOT / 'build/verification/A25-integration.json'
    aime.write(evidence, summary)
    print(json.dumps({'result': 'passed', 'evidence': str(evidence)}))


if __name__ == '__main__':
    main()
