"""Validate an actual frozen candidate with isolated test data and clean loading."""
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

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import aime


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--package', type=Path, required=True)
    args = parser.parse_args()
    package = args.package
    before = aime.inventory(package, include_bytecode=True)
    run_id = 'a29-' + uuid.uuid4().hex
    instance = str(uuid.uuid4())
    core_file, context, core = aime.candidate_test_context(package, 'core', run_id, instance)
    desktop_file, _, desktop = aime.candidate_test_context(package, 'desktop', run_id, instance)
    benchmark_file, _, _ = aime.candidate_test_context(package, 'benchmark', run_id, instance)
    temporary = Path(context['paths']['temp_root'])
    temporary.mkdir(parents=True)
    logs = Path(context['paths']['logs_root'])
    logs.mkdir(parents=True)
    environment = {key: os.environ[key] for key in ('SystemRoot', 'WINDIR', 'USERPROFILE', 'LOCALAPPDATA') if key in os.environ}
    environment.update(PATH=str(Path(os.environ['SystemRoot']) / 'System32'), TEMP=str(temporary), TMP=str(temporary),
                       QT_PLUGIN_PATH=str(temporary / 'external-plugins'), QT_QPA_PLATFORM='invalid-a29-platform',
                       QT_QPA_PLATFORM_PLUGIN_PATH=str(temporary / 'external-platforms'),
                       PYTHONPATH=str(temporary), PYTHONHOME=str(temporary))
    def launch(command, timeout=30):
        return subprocess.run([str(x) for x in command], cwd=temporary, env=environment, capture_output=True,
                              timeout=timeout, creationflags=subprocess.CREATE_NO_WINDOW)
    result = launch([desktop, '--context', desktop_file, '--workspace', ROOT, '--smoke-test'])
    if result.returncode:
        raise RuntimeError('CANDIDATE_GUI_SMOKE: ' + str(result.returncode))
    payload = package / 'tools/benchmark/payload'
    python = Path(context['paths']['runtime_root']) / 'python/python.exe'
    result = launch([python, '-I', '-B', '-X', 'utf8', '-X', 'pycache_prefix=' + str(payload / '.bytecode'),
                     payload / 'benchmark/WorkerBootstrap.py', '--context', benchmark_file, '--developer-root', ROOT])
    if result.returncode:
        raise RuntimeError('CANDIDATE_WORKER_PROBE: ' + result.stderr.decode('utf-8', errors='replace'))
    probe = json.loads(result.stdout)
    if probe['producer_id'] != context['build_snapshot']['components']['benchmark'] or probe['site_loaded']:
        raise RuntimeError('CANDIDATE_WORKER_IDENTITY')
    report = {'result': 'in-progress', 'package': str(package), 'test_run_id': run_id,
              'gui_clean_environment': True, 'worker_isolated': True, 'supplier_inputs_unchanged': False}
    output = ROOT / 'build/verification' / ('A29-runtime-' + run_id + '.json')
    with (logs / 'core.stdout.log').open('wb') as stdout, (logs / 'core.stderr.log').open('wb') as stderr:
        child = subprocess.Popen([str(core), '--context', str(core_file), '--workspace', str(ROOT),
                                  '--name', 'cs2', '--target', 'ct_head'], cwd=temporary, env=environment,
                                 stdin=subprocess.DEVNULL, stdout=stdout, stderr=stderr, creationflags=subprocess.CREATE_NO_WINDOW)
        state = Path(context['paths']['state_root']) / 'instance.json'
        credentials = None
        identity = None
        try:
            deadline = time.monotonic() + 120
            while time.monotonic() < deadline:
                if child.poll() is not None:
                    raise RuntimeError('CANDIDATE_CORE_EXIT: ' + str(child.returncode) + '; logs=' + str(logs))
                identity = aime.read(state) if state.is_file() else {}
                if identity.get('stage') == 'ready':
                    break
                time.sleep(0.1)
            else:
                raise RuntimeError('CANDIDATE_CORE_READY_TIMEOUT')
            if identity['core_pid'] != child.pid or identity['instance_id'] != instance:
                raise RuntimeError('CANDIDATE_CORE_IDENTITY')
            credentials = aime.read(context['paths']['credentials_file'])
            powershell = Path(os.environ['SystemRoot']) / 'System32/WindowsPowerShell/v1.0/powershell.exe'
            result = launch([powershell, '-NoProfile', '-NonInteractive', '-Command',
                '[Console]::OutputEncoding=[System.Text.UTF8Encoding]::new($false); '
                '(Get-Process -Id ' + str(child.pid) + ' -ErrorAction Stop).Modules | ForEach-Object { $_.FileName } | ConvertTo-Json -Compress'])
            if result.returncode:
                raise RuntimeError('CANDIDATE_MODULE_ENUMERATION')
            modules = json.loads(result.stdout.decode('utf-8-sig'))
            _, checked = aime.dev_paths('default')
            for file in modules:
                path = Path(file).resolve(strict=True)
                # Windows servicing uses legitimate hardlinks for system DLLs.
                # Payload files still pass the stricter project path validator.
                if path.is_relative_to(Path(os.environ['SystemRoot']).resolve(strict=True)):
                    continue
                if not checked.within(path, package):
                    raise RuntimeError('CANDIDATE_EXTERNAL_LOADED_MODULE: ' + file)
            loaded = {Path(file).name.lower() for file in modules}
            if not {'onnxruntime.dll', 'onnxruntime_providers_nv_tensorrt_rtx.dll', 'ibinputsimulator.dll'} <= loaded:
                raise RuntimeError('CANDIDATE_DYNAMIC_MODULE_MISSING')
            report['loaded_module_origins'] = modules
            control_report = logs / 'desktop-control.json'
            result = launch([desktop, '--context', desktop_file, '--workspace', ROOT, '--control-smoke',
                             '--control-smoke-output', control_report])
            check = aime.read(control_report)
            if result.returncode or check['result'] != 'passed' or not check['status']['paused']:
                raise RuntimeError('CANDIDATE_CONTROL_SMOKE: ' + str(check.get('error_code')))
            if len(check['parameters']['parameters']) != 129:
                raise RuntimeError('CANDIDATE_PARAMETER_COUNT')
            report.update(core_ready=True, core_paused=True, control_and_parameters=True,
                          parameter_count=129, control_report=str(control_report))
        finally:
            try:
                if child.poll() is None and credentials and identity:
                    packet = {'protocol_schema': 'aime.v2.control.v1', 'instance_id': instance,
                              'request_id': 'a29-' + uuid.uuid4().hex, 'auth_token': credentials['auth_token'], 'command': 'shutdown'}
                    with socket.create_connection(('127.0.0.1', identity['control_port']), timeout=5) as connection:
                        connection.sendall(json.dumps(packet).encode('utf-8') + b'\n')
                        reply = json.loads(connection.makefile('rb').readline(1048577))
                        if not reply.get('ok'):
                            raise RuntimeError('CANDIDATE_SHUTDOWN')
                    if child.wait(timeout=20):
                        raise RuntimeError('CANDIDATE_CORE_EXIT_CODE')
            finally:
                if child.poll() is None:
                    child.terminate()
                    child.wait(timeout=10)
    if aime.inventory(package, include_bytecode=True) != before:
        raise RuntimeError('CANDIDATE_PAYLOAD_CHANGED_DURING_SMOKE')
    report.update(result='passed', supplier_inputs_unchanged=True, owned_core_exit_code=child.returncode)
    aime.write(output, report)
    print(json.dumps({'result': 'passed', 'evidence': str(output)}))


if __name__ == '__main__':
    main()
