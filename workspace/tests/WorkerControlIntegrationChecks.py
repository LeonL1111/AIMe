"""Exercise the frozen worker against an owned paused Core without enabling input."""
from __future__ import annotations

import json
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
        assert run['attached_existing'] is True and run['tracking_parameter_lock']['release_ok'] is True
        assert run['status'] != 'initializing'
        assert child.poll() is None and client.request('get_status', timeout=3)['paused'] is True
        for output in [*session_root.glob('*.json'), *session_root.glob('process.log*'), *runs]:
            assert credentials['auth_token'] not in output.read_text(encoding='utf-8')
        # A worker cannot reuse a terminal session UUID.
        repeated = subprocess.run([*command, '--run', '--', '--duration-sec', '1', '--warmup-sec', '0'],
                                  cwd=temporary, env=environment, capture_output=True, text=True,
                                  encoding='utf-8', timeout=30, creationflags=subprocess.CREATE_NO_WINDOW)
        assert repeated.returncode == 2
        assert aime.read(session_root / 'benchmark-session.json') == session
        summary = {'result': 'passed', 'channel': channel, 'instance_id': context['instance_id'],
                   'session_id': session_id, 'producer_id': prepared['producer_id'],
                   'isolated_bootstrap': True, 'attached_core_preserved': True,
                   'lease_expiry_rejected': True, 'parameter_count': 129,
                   'cache_path': status['model_runtime_cache_path'],
                   'cache_compatibility_id': status['cache_compatibility_id'],
                   'business_exit_code': result.returncode, 'business_terminal_state': session['state'],
                   'attached_business_completed': True, 'terminal_uuid_reuse_rejected': True}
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
