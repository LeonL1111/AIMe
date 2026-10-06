"""Exercise the actual unsigned ZIP and test-only Qt harness copies with read-only payloads."""
from __future__ import annotations

import argparse
from contextlib import contextmanager
from datetime import datetime, timezone
import json
import os
from pathlib import Path
import shutil
import socket
import subprocess
import sys
import time
import uuid

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import aime


def clean_environment(temporary):
    result = {key: os.environ[key] for key in ('SystemRoot', 'WINDIR', 'USERPROFILE', 'LOCALAPPDATA') if key in os.environ}
    result.update(PATH=str(Path(os.environ['SystemRoot']) / 'System32'), TEMP=str(temporary), TMP=str(temporary))
    return result


@contextmanager
def readonly_package(package):
    """Temporarily grant only read/execute on this new owned verification tree."""
    system = Path(os.environ['SystemRoot']) / 'System32'
    import csv
    sid = next(csv.reader([aime.run([system / 'whoami.exe', '/user', '/fo', 'csv', '/nh'])]))[1]
    if not sid.startswith('S-1-') or not package.is_relative_to(ROOT / 'build/verification'):
        raise ValueError('INTERNAL_ZIP_ACL_BOUNDARY')
    backup = package.parent / (package.name + '-' + uuid.uuid4().hex + '.acl')
    aime.run([system / 'icacls.exe', package, '/save', backup, '/T', '/Q'])
    try:
        aime.run([system / 'icacls.exe', package, '/inheritance:r', '/grant:r', '*' + sid + ':(OI)(CI)(RX)', '/Q'])
        for file in (package / 'write-probe.tmp', package / 'AIMe.exe'):
            try:
                descriptor = os.open(file, os.O_WRONLY | (os.O_CREAT | os.O_EXCL if file.suffix == '.tmp' else 0))
            except PermissionError:
                continue
            else:
                os.close(descriptor)
                raise RuntimeError('INTERNAL_ZIP_READONLY_NOT_ENFORCED')
        yield
    finally:
        aime.run([system / 'icacls.exe', package.parent, '/restore', backup, '/Q'])


def cleanup(data, package):
    """Stop only authenticated identities from this unique test data domain."""
    for file in (data / 'state/benchmarks').glob('*/benchmark-session.json'):
        session = aime.read(file)
        actual = aime.process_info(session['pid'])
        if actual is None:
            continue
        authorization = aime.read(file.parent / 'benchmark-panel-authorization.json')
        fields = ('session_id', 'owner', 'namespace_id', 'instance_id', 'producer_id')
        if (any(session[k] != authorization[k] for k in fields)
                or session['namespace_id'].split(':')[-1] != data.name
                or Path(actual['executable']) != package / 'runtime/benchmark/python/python.exe'
                or str(actual['creation_filetime']) != session['process_creation_filetime']):
            raise RuntimeError('INTERNAL_ZIP_WORKER_CLEANUP_IDENTITY')
        command = {k: session[k] for k in fields}
        command.update(schema='aime.v2.benchmark-command.v1', command='stop', command_id=str(uuid.uuid4()),
                       requested_by='control_panel', pid=session['pid'], process_creation_filetime=session['process_creation_filetime'],
                       created_at=datetime.now(timezone.utc).isoformat(), created_epoch_ms=time.time_ns() // 1000000)
        aime.write(file.parent / 'benchmark-command.json', command)
        deadline = time.monotonic() + 30
        while aime.process_info(session['pid']) is not None and time.monotonic() < deadline:
            time.sleep(.1)
        if aime.process_info(session['pid']) is not None:
            raise RuntimeError('INTERNAL_ZIP_WORKER_CLEANUP_TIMEOUT')
    for file in (data / 'state/instances').glob('*/instance.json'):
        identity = aime.read(file)
        actual = aime.process_info(identity['core_pid'])
        if actual is None:
            continue
        if (Path(actual['executable']) != package / 'core/AIMeCore.exe'
                or str(actual['creation_filetime']) != identity['process_creation_filetime']
                or identity['namespace_id'].split(':')[-1] != data.name or identity['stage'] != 'ready'):
            raise RuntimeError('INTERNAL_ZIP_CORE_CLEANUP_IDENTITY')
        credentials = aime.read(file.with_name('credentials.json'))
        request = dict(protocol_schema='aime.v2.control.v1', instance_id=identity['instance_id'],
                       request_id='a30-' + uuid.uuid4().hex, auth_token=credentials['auth_token'], command='shutdown')
        with socket.create_connection(('127.0.0.1', identity['control_port']), timeout=5) as connection:
            connection.sendall(json.dumps(request).encode() + b'\n')
            reply = json.loads(connection.makefile('rb').readline(1048577))
            if not reply.get('ok'):
                raise RuntimeError('INTERNAL_ZIP_CORE_CLEANUP_REFUSED')
        deadline = time.monotonic() + 20
        while aime.process_info(identity['core_pid']) is not None and time.monotonic() < deadline:
            time.sleep(.1)
        if aime.process_info(identity['core_pid']) is not None:
            raise RuntimeError('INTERNAL_ZIP_CORE_CLEANUP_TIMEOUT')


def harness_case(package, root, target, arguments):
    copy = root / target
    shutil.copytree(package, copy)
    harness = ROOT / 'build/test-release/tests' / (target + '.exe')
    shutil.copyfile(harness, copy / 'AIMe.exe')
    qt = Path(aime.read(ROOT / 'shared/toolchain.lock.json')['tools']['qt']['root'])
    shutil.copyfile(qt / 'bin/Qt6Test.dll', copy / 'Qt6Test.dll')
    manifest = aime.read(copy / 'release.json')
    digest = aime.sha(copy / 'AIMe.exe')
    manifest['components']['desktop'].update(component_id=digest, artifact_sha256=digest)
    manifest['build_snapshot']['components']['desktop'] = digest
    import hashlib
    manifest['build_id'] = hashlib.sha256(aime.canonical(manifest['build_snapshot'])).hexdigest()
    manifest['release_id'] = manifest['app_version'] + '-b' + manifest['build_id'][:16]
    aime.write(copy / 'release.json', manifest)
    run_id = 'a30-' + uuid.uuid4().hex
    file, context, executable = aime.candidate_test_context(copy, 'desktop', run_id)
    data = Path(context['paths']['data_root'])
    temporary = Path(context['paths']['temp_root']); temporary.mkdir(parents=True)
    before = aime.inventory(copy, include_bytecode=True)
    try:
        with readonly_package(copy):
            result = subprocess.run([str(executable), '--context', str(file), '--workspace', str(ROOT), *arguments],
                                    cwd=temporary, env=clean_environment(temporary), capture_output=True,
                                    timeout=260, creationflags=subprocess.CREATE_NO_WINDOW)
            (root / (target + '.stderr.log')).write_bytes(result.stderr)
            if not result.stdout:
                raise RuntimeError('INTERNAL_ZIP_HARNESS_START: ' + target + ' ' + str(result.returncode))
            report = json.loads(result.stdout)
            aime.write(root / (target + '.json'), report)
            if result.returncode or report.get('result') != 'passed':
                raise RuntimeError('INTERNAL_ZIP_HARNESS_FAILED: ' + target + ' ' + str(result.returncode))
            if target == 'AppControllerHarness':
                if not report.get('native_user_close_confirmed') or not report.get('native_reopen_confirmed'):
                    raise RuntimeError('INTERNAL_ZIP_PREVIEW_CHECK')
            elif (report.get('state') != 'complete' or not report.get('report_loaded')
                    or not report.get('gui_reopened') or not report.get('settings_preserved')):
                raise RuntimeError('INTERNAL_ZIP_BENCHMARK_CHECK')
        if aime.inventory(copy, include_bytecode=True) != before:
            raise RuntimeError('INTERNAL_ZIP_HARNESS_PAYLOAD_CHANGED')
        return {'result': 'passed', 'target': target, 'test_run_id': run_id,
                'test_only_desktop_sha256': digest, 'core_sha256': manifest['components']['core']['artifact_sha256'],
                'readonly': True, 'sdk_environment_disabled': True}
    finally:
        cleanup(data, copy)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--archive', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    tasklist = Path(os.environ['SystemRoot']) / 'System32/tasklist.exe'
    if 'cs2.exe' in aime.run([tasklist, '/fi', 'IMAGENAME eq cs2.exe', '/fo', 'csv', '/nh']).lower():
        raise RuntimeError('INTERNAL_ZIP_CONTROLLED_RESUME_REQUIRES_CS2_CLOSED')
    root = ROOT / 'build/verification' / ('A30 解压 验证 ' + uuid.uuid4().hex)
    package = aime.extract_internal_archive(args.archive, root / '全新 中文 空格路径')
    before = aime.inventory(package, include_bytecode=True)
    temporary = root / '临时 运行目录'; temporary.mkdir()
    metadata = aime.read(package / 'release.json')
    local = Path(os.environ['LOCALAPPDATA']) / 'AIMe2/releases' / metadata['release_id']
    previous = set((local / 'state/instances').glob('*/context.json'))
    with readonly_package(package):
        environment = clean_environment(temporary)
        environment.update(QT_PLUGIN_PATH=str(temporary), QT_QPA_PLATFORM='invalid-a30-platform',
                           PYTHONHOME=str(temporary), PYTHONPATH=str(temporary))
        result = subprocess.run([str(package / 'AIMe.exe'), '--smoke-test'], cwd=temporary,
                                env=environment, capture_output=True, timeout=30, creationflags=subprocess.CREATE_NO_WINDOW)
        if result.returncode:
            raise RuntimeError('INTERNAL_ZIP_ORDINARY_GUI: ' + str(result.returncode))
        created = set((local / 'state/instances').glob('*/context.json')) - previous
        if len(created) != 1:
            raise RuntimeError('INTERNAL_ZIP_RELEASE_DATA')
        _, checked = aime.dev_paths('default')
        context = checked.read_json(created.pop())
        checked.load_context(Path(context['paths']['state_root']) / 'context.json', consumer_file=package / 'AIMe.exe', consumer='desktop')
        if context['mode'] != 'release' or Path(context['paths']['data_root']) != local:
            raise RuntimeError('INTERNAL_ZIP_RELEASE_CONTEXT')
        aime.run([ROOT / 'shared/runtime/r2/python/python.exe', '-I', '-B', '-X', 'utf8',
                  ROOT / 'workspace/tests/CandidateRuntimeChecks.py', '--package', package], log=root / 'actual-runtime.log')
    if aime.inventory(package, include_bytecode=True) != before:
        raise RuntimeError('INTERNAL_ZIP_EXTRACTED_PAYLOAD_CHANGED')
    preview = harness_case(package, root, 'AppControllerHarness', ['--preview-check'])
    benchmark = harness_case(package, root, 'BenchmarkWorkflowHarness', ['--case', 'complete'])
    aime.internal_archive_members(args.archive)
    report = {'result': 'passed', 'archive_sha256': aime.sha(args.archive), 'members': len(before),
              'ordinary_gui': True, 'release_data_root': str(local), 'independent_test_data': True,
              'actual_gui_core_worker': True, 'readonly_program_directory': True, 'chinese_space_path': True,
              'sdk_environment_disabled': True, 'preview': preview, 'settings_benchmark': benchmark,
              'evidence_root': str(root), 'distribution_status': 'unsigned-internal-candidate'}
    aime.write(args.output, report)
    print(json.dumps({'result': 'passed', 'evidence': str(args.output)}))


if __name__ == '__main__':
    main()
