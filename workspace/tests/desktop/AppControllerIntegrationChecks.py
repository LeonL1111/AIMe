"""Verify the actual Qt window/controller and owned, continuously paused Core lifecycle."""
from __future__ import annotations
import argparse
import ast
import time
import hashlib
import json
import os
from pathlib import Path
import shutil
import socket
import subprocess
import sys
import uuid

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tools'))
import aime


def cleanup(channel: str) -> None:
    """Authenticate only still-live instances created inside this unique test namespace."""
    owner = aime.read(ROOT / 'AIMe.json')
    data = aime.BUILD / 'dev-data' / owner['workspace_id'] / channel
    for file in (data / 'state/instances').glob('*/instance.json'):
        identity = aime.read(file)
        actual = aime.process_info(identity['core_pid'])
        if actual is None:
            continue
        expected_image = str((aime.BUILD / 'run' / ('dev-' + channel) / 'AIMe/core/AIMeCore.exe').resolve())
        if (actual['executable'] != expected_image
                or str(actual['creation_filetime']) != identity['process_creation_filetime']
                or identity['namespace_id'] != 'dev:' + owner['workspace_id'] + ':' + channel
                or identity['stage'] != 'ready'):
            raise RuntimeError('Cannot authenticate cleanup of the exact test Core')
        credentials = aime.read(file.with_name('credentials.json'))
        packet = {'protocol_schema': 'aime.v2.control.v1', 'instance_id': identity['instance_id'],
                  'request_id': 'a14-cleanup-' + uuid.uuid4().hex, 'auth_token': credentials['auth_token'], 'command': 'shutdown'}
        with socket.create_connection(('127.0.0.1', identity['control_port']), timeout=5) as connection:
            connection.sendall(json.dumps(packet).encode('utf-8') + b'\n')
            reply = json.loads(connection.makefile('rb').readline(1048577))
            if reply.get('ok') is not True:
                raise RuntimeError('Exact test Core refused cleanup')
        deadline = time.monotonic() + 10
        while True:
            remaining = aime.process_info(identity['core_pid'])
            if remaining is None or str(remaining['creation_filetime']) != identity['process_creation_filetime']:
                break
            if remaining['executable'] != expected_image:
                raise RuntimeError('Exact test Core changed during cleanup')
            if time.monotonic() >= deadline:
                raise RuntimeError('Exact test Core did not exit after authenticated cleanup')
            time.sleep(.05)


def run_case(channel: str, cancellation: bool, observe_ui: bool, preview: bool = False, background: bool = False) -> dict:
    aime.dev_prepare(channel)
    aime.dev_sync(channel)
    package, _ = aime.dev_paths(channel)
    harness = aime.BUILD / 'test-release/tests/AppControllerHarness.exe'
    if not harness.is_file():
        raise RuntimeError('Build AppControllerHarness before integration testing')
    # This unique test package adopts the harness as its desktop component; no shared SDK/source is edited.
    shutil.copyfile(harness, package / 'AIMe.exe')
    qt = aime.read(ROOT / 'shared/toolchain.lock.json')['tools']['qt']
    qt_test = Path(qt['root']) / 'bin/Qt6Test.dll'
    shutil.copyfile(qt_test, package / 'Qt6Test.dll')
    if aime.sha(package / 'Qt6Test.dll') != aime.sha(qt_test):
        raise RuntimeError('Test-only Qt runtime copy differs from the selected SDK')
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
    env = {key: os.environ[key] for key in ('SystemRoot', 'WINDIR', 'USERPROFILE', 'LOCALAPPDATA') if key in os.environ}
    env.update(PATH=str(Path(os.environ['SystemRoot']) / 'System32'), TEMP=str(temporary), TMP=str(temporary))
    command = [str(executable), '--context', str(file), '--workspace', str(ROOT)]
    if cancellation:
        command.append('--cancel-start')
    if preview:
        command.append('--preview-check')
    if background:
        command.append('--background-close')
    if observe_ui:
        command.append('--observe-ui')
    try:
        result = subprocess.run(command, cwd=package, env=env, stdin=subprocess.DEVNULL,
                                capture_output=True, timeout=145, creationflags=subprocess.CREATE_NO_WINDOW)
        (aime.BUILD / 'verification' / (channel + '.stderr.log')).write_bytes(result.stderr)
        if not result.stdout:
            raise RuntimeError(f'Controller harness failed before its report: exit {result.returncode:#x}')
        report = json.loads(result.stdout)
        report_file = aime.BUILD / 'verification' / (channel + '.json')
        aime.write(report_file, report)
        if result.returncode != 0 or report['result'] != 'passed':
            raise RuntimeError(f'Controller lifecycle check exited {result.returncode}; see {report_file}')
        instances = report['instances']
        assert len(instances) == (1 if cancellation or preview else 2)
        assert len(set(instances)) == len(instances) and context['instance_id'] not in instances
        for index, instance in enumerate(instances):
            uuid.UUID(instance)
            state = Path(context['paths']['data_root']) / 'state/instances' / instance / 'instance.json'
            if state.is_file():
                identity = aime.read(state)
                actual = aime.process_info(identity['core_pid'])
                if background and index == len(instances) - 1:
                    assert actual is not None and actual['creation_filetime'] == identity['process_creation_filetime']
                    assert Path(actual['executable']) == package / 'core/AIMeCore.exe'
                else:
                    assert actual is None, 'Test Core remains live after confirmed exit'
        if background:
            assert report['ui_ready'] and report['draft_preserved'] and report['explicit_background_close']
            assert all(ack['accepted'] and ack['paused'] for ack in report['acks'])
            assert [ack['command'] for ack in report['acks']].count('shutdown') == 1
            reopened_file, _, reopened = aime.dev_context(channel, 'desktop', instances[-1])
            attached = subprocess.run([str(reopened), '--context', str(reopened_file), '--workspace', str(ROOT), '--attach-only'],
                                      cwd=package, env=env, stdin=subprocess.DEVNULL, capture_output=True,
                                      timeout=20, creationflags=subprocess.CREATE_NO_WINDOW)
            reopened_report = json.loads(attached.stdout)
            assert attached.returncode == 0 and reopened_report['attached_peer'] and reopened_report['closed_attached_window']
            report['background_reconnected'] = True
            aime.write(report_file, report)
        elif preview:
            assert len(report['preview_checks']) == 18
            assert all(item['ui_confirmed'] and type(item['value']) is bool for item in report['preview_checks'])
            assert all(ack['accepted'] and ack['paused'] for ack in report['acks'])
            assert not report['forced'] and report['exit_code'] == 0
            assert 0 <= report['shutdown_ack_ms'] <= report['shutdown_to_exit_ms'] < 4500
            assert report['native_user_close_confirmed'] and report['native_reopen_confirmed']
            assert report['native_window']['width'] > 0 and report['native_window']['dpi'] > 0
            assert [ack['command'] for ack in report['acks']].count('shutdown') == 1
        elif not cancellation:
            assert report['ui_ready'] and report['draft_preserved'] and not report['forced']
            assert all(ack['accepted'] and ack['paused'] for ack in report['acks'])
            assert [ack['command'] for ack in report['acks']].count('shutdown') == 2
        return {'channel': channel, 'report': str(report_file), 'result': report['result']}
    finally:
        cleanup(channel)


def run_peer(channel: str) -> dict:
    # Prepare a separate harness package through the same fixture producer as run_case.
    run_case(channel, True, False)
    package, _ = aime.dev_paths(channel)
    file, context, executable = aime.dev_context(channel, 'core')
    temporary = Path(context['paths']['temp_root'])
    temporary.mkdir(parents=True, exist_ok=True)
    env = {key: os.environ[key] for key in ('SystemRoot', 'WINDIR', 'USERPROFILE', 'LOCALAPPDATA') if key in os.environ}
    env.update(PATH=str(Path(os.environ['SystemRoot']) / 'System32'), TEMP=str(temporary), TMP=str(temporary))
    child = subprocess.Popen([str(executable), '--context', str(file), '--workspace', str(ROOT), '--name', 'cs2', '--target', 'ct_head'],
                             cwd=package, env=env, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                             stderr=subprocess.DEVNULL, creationflags=subprocess.CREATE_NO_WINDOW)
    try:
        state = Path(context['paths']['state_root']) / 'instance.json'
        deadline = time.monotonic() + 120
        while time.monotonic() < deadline:
            if child.poll() is not None:
                raise RuntimeError('Owned peer fixture exited before readiness')
            if state.is_file() and aime.read(state).get('stage') == 'ready':
                break
            time.sleep(.2)
        else:
            raise RuntimeError('Owned peer fixture exceeded readiness budget')
        original_identity = aime.process_info(child.pid)
        reports = []
        for mode in ('attach-only', 'stop-peer'):
            desktop_file, _, harness = aime.dev_context(channel, 'desktop', context['instance_id'])
            result = subprocess.run([str(harness), '--context', str(desktop_file), '--workspace', str(ROOT), '--' + mode],
                                    cwd=package, env=env, stdin=subprocess.DEVNULL, capture_output=True,
                                    timeout=20, creationflags=subprocess.CREATE_NO_WINDOW)
            report = json.loads(result.stdout)
            assert result.returncode == 0 and report['result'] == 'passed' and report['attached_peer']
            if mode == 'attach-only':
                assert child.poll() is None and aime.process_info(child.pid) == original_identity
                log = Path(context['paths']['logs_root']) / ('core-' + context['instance_id'] + '.log')
                before = log.stat().st_size
                identity = aime.read(state)
                credentials = aime.read(state.with_name('credentials.json'))
                for index in range(6):
                    packet = {'protocol_schema': 'aime.v2.control.v1', 'instance_id': context['instance_id'],
                              'request_id': 'log-' + uuid.uuid4().hex, 'auth_token': credentials['auth_token'], 'command': 'get_status'}
                    with socket.create_connection(('127.0.0.1', identity['control_port']), timeout=5) as connection:
                        connection.sendall(json.dumps(packet).encode('utf-8') + b'\n')
                        status = json.loads(connection.makefile('rb').readline(1048577))
                        assert status['ok'] and status['running'] and status['paused']
                        assert type(status['runtime_log_overrun_count']) is int
                        assert type(status['runtime_log_error_count']) is int and status['runtime_log_error_count'] == 0
                    time.sleep(.05)
                time.sleep(.5)
                assert log.stat().st_size == before, 'Normal status polling must not produce per-request records'
                packet['command'] = 'pause'
                packet['request_id'] = 'control-' + uuid.uuid4().hex
                with socket.create_connection(('127.0.0.1', identity['control_port']), timeout=5) as connection:
                    connection.sendall(json.dumps(packet).encode('utf-8') + b'\n')
                    paused = json.loads(connection.makefile('rb').readline(1048577))
                    assert paused['ok'] and paused['paused'], 'No-op pause must preserve the safe independent Core state'
                deadline = time.monotonic() + 5
                while log.stat().st_size <= before and time.monotonic() < deadline:
                    time.sleep(.05)
                assert log.stat().st_size > before, 'Core must independently log after the actual GUI has closed'
                assert child.poll() is None and aime.process_info(child.pid) == original_identity
                logs = list(Path(context['paths']['logs_root']).glob('*.log'))
                assert any(file.name.startswith('desktop-') for file in logs), 'Actual GUI must own its log producer'
                for file in logs:
                    assert credentials['auth_token'].encode('utf-8') not in file.read_bytes(), 'Credential leaked to a producer log'
                report['independent_log_after_gui_close'] = {'before_bytes': before, 'after_bytes': log.stat().st_size,
                    'requests': 6, 'io_errors': status['runtime_log_error_count'], 'producer_logs_scanned': len(logs)}
            else:
                assert child.wait(timeout=10) == 0 and not report['forced']
            reports.append(report)
        output = aime.BUILD / 'verification' / (channel + '-peer.json')
        aime.write(output, {'result': 'passed', 'checks': reports})
        return {'channel': channel, 'report': str(output), 'result': 'passed'}
    finally:
        cleanup(channel)
        if child.poll() is None:
            child.wait(timeout=15)


def verify_legacy_vectors() -> None:
    fixture = aime.read(ROOT / 'workspace/tests/fixtures/v2/basic-control-vectors.json')
    source = ROOT / 'workspace/tools/AIMeControlPanel.pyw'
    assert aime.sha(source) == fixture['source_sha256']
    tree = ast.parse(source.read_text(encoding='utf-8'))
    cls = next(node for node in tree.body if isinstance(node, ast.ClassDef) and node.name == 'ControlClient')
    method = next(node for node in cls.body if isinstance(node, ast.FunctionDef) and node.name == 'request')
    unit = ast.fix_missing_locations(ast.Module(body=[ast.ImportFrom(module='__future__', names=[ast.alias(name='annotations')], level=0), method], type_ignores=[]))
    namespace = {'SOCKET_TIMEOUT_SEC': .6}
    exec(compile(unit, str(source), 'exec'), namespace)
    class Recorder:
        def request_payload(self, payload, timeout):
            return payload
    for vector in fixture['vectors']:
        assert namespace['request'](Recorder(), vector['command'], vector['value']) == vector['payload']


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--channel', default='a14-check-' + uuid.uuid4().hex[:10])
    parser.add_argument('--observe-ui', action='store_true')
    parser.add_argument('--preview-only', action='store_true')
    parser.add_argument('--logs-only', action='store_true')
    args = parser.parse_args()
    verify_legacy_vectors()
    if args.logs_only:
        report = run_peer(args.channel + '-logs')
        context_file, context, executable = aime.dev_context(args.channel + '-logs', 'core')
        temporary = Path(context['paths']['temp_root']); temporary.mkdir(parents=True, exist_ok=True)
        env = {key: os.environ[key] for key in ('SystemRoot', 'WINDIR', 'USERPROFILE', 'LOCALAPPDATA') if key in os.environ}
        env.update(PATH=str(Path(os.environ['SystemRoot']) / 'System32'), TEMP=str(temporary), TMP=str(temporary))
        smoke = subprocess.run([str(executable), '--context', str(context_file), '--workspace', str(ROOT),
                                '--name', 'cs2', '--target', 'ct_head', '--inference-smoke'],
                               cwd=executable.parent, env=env, stdin=subprocess.DEVNULL, capture_output=True,
                               timeout=180, creationflags=subprocess.CREATE_NO_WINDOW)
        assert smoke.returncode == 0, 'Owned Core inference smoke failed'
        lines = smoke.stdout.decode('utf-8').splitlines()
        marker = 'CoreInferenceSmoke:'
        messages = [line for line in lines if line.startswith(marker)]
        assert len(messages) == 1
        payload = json.loads(messages[0][len(marker):])
        assert payload['schema'] == 'aime.v2.inference-smoke.v1' and payload['result'] == 'passed'
        assert payload['instance_id'] == context['instance_id']
        credential_file = Path(context['paths']['state_root']) / 'credentials.json'
        token = aime.read(credential_file)['auth_token'].encode('utf-8')
        producer = Path(context['paths']['logs_root']) / ('core-' + context['instance_id'] + '.log')
        data = producer.read_bytes()
        assert token not in data and token not in smoke.stdout and token not in smoke.stderr
        records = [json.loads(line) for line in data.splitlines() if line]
        assert any(row['message'] == messages[0] for row in records), 'Smoke output must also reach the independent producer'
        output = aime.BUILD / 'verification/A23/log-integration.json'
        aime.write(output, {'result': 'passed', 'check': report, 'resume_sent': False,
                           'inference_stdout_protocol': 'passed', 'stdout_bytes': len(smoke.stdout),
                           'smoke_records': len(records), 'credential_scan': 'passed'})
        print(json.dumps({'result': 'passed', 'evidence': str(output)}))
        return
    if args.preview_only:
        report = run_case(args.channel, False, args.observe_ui, preview=True)
        output = aime.BUILD / 'verification/A21/preview-integration.json'
        aime.write(output, {'result': 'passed', 'check': report, 'resume_sent': False})
        print(json.dumps({'result': 'passed', 'evidence': str(output)}))
        return
    evidence = [run_case(args.channel, False, args.observe_ui), run_case(args.channel + '-background', False, False, background=True),
                run_case(args.channel + '-cancel', True, False),
                run_peer(args.channel + '-peer')]
    output = aime.BUILD / 'verification/A14-controller-integration.json'
    aime.write(output, {'result': 'passed', 'checks': evidence, 'resume_sent': False})
    print(json.dumps({'result': 'passed', 'evidence': str(output)}))


if __name__ == '__main__':
    main()
