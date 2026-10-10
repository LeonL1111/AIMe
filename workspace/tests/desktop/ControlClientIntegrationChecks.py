"""Run the actual Qt desktop against an owned, paused Core with isolated dev data."""
from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import socket
import subprocess
import sys
import time
import uuid

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tools'))
sys.path.insert(0, str(ROOT / 'workspace/tools'))
import aime


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--channel', default='a12-check-' + uuid.uuid4().hex[:12])
    args = parser.parse_args()
    channel = args.channel
    aime.dev_prepare(channel)
    aime.dev_sync(channel)
    core_context_file, core_context, core_executable = aime.dev_context(channel, 'core')
    core_temporary = Path(core_context['paths']['temp_root'])
    core_temporary.mkdir(parents=True, exist_ok=True)
    environment = {key: os.environ[key] for key in ('SystemRoot', 'WINDIR', 'USERPROFILE', 'LOCALAPPDATA')
                   if key in os.environ}
    environment.update(PATH=str(Path(os.environ['SystemRoot']) / 'System32'), TEMP=str(core_temporary), TMP=str(core_temporary))
    child = subprocess.Popen([str(core_executable), '--context', str(core_context_file), '--workspace', str(ROOT),
                              '--name', 'cs2', '--target', 'ct_head'], cwd=core_executable.parent,
                             env=environment, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                             stderr=subprocess.DEVNULL, close_fds=True, creationflags=subprocess.CREATE_NO_WINDOW)
    record = {'pid': child.pid, 'context_file': str(core_context_file), 'instance_id': core_context['instance_id']}
    state = Path(record['context_file']).parent / 'instance.json'
    credential_file = state.with_name('credentials.json')
    credentials = None
    original_credentials = None
    evidence = []

    def live():
        if child.poll() is not None:
            return None
        actual = aime.process_info(record['pid'])
        if actual and 'creation_filetime' not in record:
            record.update(actual)
        if actual and any(actual[key] != record[key] for key in ('pid', 'creation_filetime', 'executable')):
            raise RuntimeError('Owned Core process identity changed')
        return actual

    def probe(name, success, extra=()):
        file, context, executable = aime.dev_context(channel, 'desktop', record['instance_id'])
        temporary = Path(context['paths']['temp_root'])
        temporary.mkdir(parents=True, exist_ok=True)
        output = Path(context['paths']['logs_root']) / (name + '.json')
        environment = {key: os.environ[key] for key in ('SystemRoot', 'WINDIR', 'USERPROFILE', 'LOCALAPPDATA')
                       if key in os.environ}
        environment.update(PATH=str(Path(os.environ['SystemRoot']) / 'System32'), TEMP=str(temporary), TMP=str(temporary))
        result = subprocess.run([str(executable), '--context', str(file), '--workspace', str(ROOT),
                                 '--control-smoke', '--control-smoke-output', str(output), *extra],
                                cwd=executable.parent, env=environment, stdin=subprocess.DEVNULL,
                                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=15,
                                creationflags=subprocess.CREATE_NO_WINDOW)
        if not output.is_file():
            raise RuntimeError(f'Desktop exited {result.returncode} without its control diagnostic')
        report = aime.read(output)
        assert (result.returncode == 0) == success
        assert report['result'] == ('passed' if success else 'failed')
        encoded = json.dumps(report)
        assert credentials['auth_token'] not in encoded and 'auth_token' not in encoded
        assert live(), 'GUI closure must preserve the observed Core'
        if success:
            assert report['status']['paused'] is True and report['status']['running'] is True
            from TrackingProfile import load_tracking_manifest, build_default_tracking_profile, validate_tracking_profile_document
            snapshot = report['parameters']
            manifest = load_tracking_manifest(ROOT / 'workspace/TRACKING_PARAMETERS.json')
            document = build_default_tracking_profile(manifest).document()
            document['parameters'] = snapshot['parameters']
            document['profile_sha256'] = snapshot['profile_sha256']
            profile = validate_tracking_profile_document(document, manifest, source_name='Core snapshot')
            assert type(snapshot['revision']) is int and snapshot['revision'] >= 1
            assert len(snapshot['parameters']) == 133 and snapshot['manifest_sha256'] == manifest.sha256
            assert snapshot['profile_sha256'] == profile.profile_sha256
        evidence.append({'name': name, 'exit_code': result.returncode, 'report_file': str(output),
                         'result': report['result'], 'error_code': report.get('error_code')})

    try:
        deadline = time.monotonic() + 120
        while time.monotonic() < deadline:
            if not live():
                raise RuntimeError(f'Owned Core exited before readiness: exit_code={child.returncode}')
            identity = aime.read(state) if state.is_file() else {}
            if identity.get('stage') == 'ready':
                break
            if identity.get('stage') == 'failed':
                raise RuntimeError('Owned Core initialization failed')
            time.sleep(.2)
        else:
            raise RuntimeError('Owned Core readiness exceeded 120 seconds')
        original_credentials = credential_file.read_bytes()
        credentials = json.loads(original_credentials)
        probe('a12-current-desktop', True)
        wrong = dict(credentials)
        wrong['auth_token'] = 'x' * 43 if credentials['auth_token'] != 'x' * 43 else 'y' * 43
        aime.write(credential_file, wrong)
        try:
            probe('a12-rejected-credential', False)
        finally:
            credential_file.write_bytes(original_credentials)
        probe('a12-restored-credential', True)
        file, context, executable = aime.dev_context(channel, 'desktop', record['instance_id'])
        invalid = subprocess.run([str(executable), '--context', str(file), '--workspace', str(ROOT),
                                  '--control-smoke-output', str(Path(context['paths']['logs_root']) / 'invalid.json')],
                                 cwd=executable.parent, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                                 stderr=subprocess.DEVNULL, timeout=15, creationflags=subprocess.CREATE_NO_WINDOW)
        assert invalid.returncode == 1, 'An output option requires control-smoke'
        summary = {'result': 'passed', 'channel': channel, 'core_identity': live(), 'checks': evidence,
                   'invalid_options_rejected': True, 'read_only_queries': ['get_identity', 'get_status', 'get_tracking_parameters']}
    finally:
        try:
            if original_credentials is not None:
                credential_file.write_bytes(original_credentials)
            if child.poll() is None and state.is_file() and aime.read(state).get('stage') == 'ready':
                identity = aime.read(state)
                credentials = credentials or aime.read(credential_file)
                packet = {'protocol_schema': 'aime.v2.control.v1', 'instance_id': record['instance_id'],
                          'request_id': 'a12-' + uuid.uuid4().hex, 'auth_token': credentials['auth_token'],
                          'command': 'shutdown'}
                with socket.create_connection(('127.0.0.1', identity['control_port']), timeout=5) as connection:
                    connection.sendall(json.dumps(packet).encode('utf-8') + b'\n')
                    reply = json.loads(connection.makefile('rb').readline(1048577))
                    assert reply['ok']
                assert child.wait(timeout=15) == 0, 'Owned Core shutdown failed'
        finally:
            if child.poll() is None:
                child.terminate()
                child.wait(timeout=10)
    summary['owned_core_exit_code'] = child.returncode
    evidence_file = aime.BUILD / 'verification' / ('A12-' + channel + '-integration.json')
    aime.write(evidence_file, summary)
    print(json.dumps({'result': 'passed', 'evidence': str(evidence_file)}))


if __name__ == '__main__':
    main()
