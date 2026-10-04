"""Verify native configuration confirmation, restart recovery and stale CAS against owned Core instances."""
from __future__ import annotations
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time
import uuid

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tools'))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import aime
from AppControllerIntegrationChecks import cleanup


def run_case(channel: str, conflict: bool, observe: bool, hotkeys: bool = False) -> dict:
    aime.dev_prepare(channel)
    aime.dev_sync(channel)
    package, _ = aime.dev_paths(channel)
    harness = aime.BUILD / 'test-release/tests/ProfileStartupHarness.exe'
    if not harness.is_file():
        raise RuntimeError('Build ProfileStartupHarness before integration testing')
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
    command = [str(executable), '--context', str(file), '--workspace', str(ROOT)]
    if conflict:
        command.append('--conflict')
    if observe:
        command.append('--observe-ui')
    if hotkeys:
        command.append('--hotkeys')
    output = aime.BUILD / 'verification' / (channel + '.json')
    try:
        result = subprocess.run(command, cwd=package, env=environment, stdin=subprocess.DEVNULL,
                                capture_output=True, timeout=345, creationflags=subprocess.CREATE_NO_WINDOW)
        output.with_suffix('.stderr.log').write_bytes(result.stderr)
        if not result.stdout:
            raise RuntimeError(f'Profile harness failed before report: {result.returncode:#x}')
        report = json.loads(result.stdout)
        aime.write(output, report)
        if result.returncode or report.get('result') != 'passed':
            raise RuntimeError(f'Profile integration exited {result.returncode}; see {output}')
        assert len(report['instances']) == (1 if conflict else 2)
        assert not report['forced'] and report['exit_code'] == 0
        assert report.get('stale_cas_rejected') if conflict else report.get('confirmed_paused_profile')
        for instance in report['instances']:
            identity = aime.read(Path(context['paths']['data_root']) / 'state/instances' / instance / 'instance.json')
            assert aime.process_info(identity['core_pid']) is None, 'Owned test Core remains live'
        return {'result': 'passed', 'channel': channel, 'report': str(output), 'conflict': conflict}
    finally:
        try:
            cleanup(channel)
        except ConnectionRefusedError:
            # Server teardown can precede process exit. Do not send another command or kill
            # by name; the existing cleanup already authenticated each exact test identity.
            data = Path(context['paths']['data_root'])
            deadline = time.monotonic() + 5
            while time.monotonic() < deadline:
                live = [aime.read(path) for path in (data / 'state/instances').glob('*/instance.json')]
                if all(aime.process_info(identity['core_pid']) is None for identity in live):
                    break
                time.sleep(.1)
            else:
                raise RuntimeError('Authenticated test Core did not finish server teardown')


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--channel', default='a18-check-' + uuid.uuid4().hex[:10])
    parser.add_argument('--observe-ui', action='store_true')
    parser.add_argument('--hotkeys', action='store_true')
    args = parser.parse_args()
    evidence = ([run_case(args.channel, False, args.observe_ui, True)] if args.hotkeys
                else [run_case(args.channel, False, args.observe_ui), run_case(args.channel + '-conflict', True, False)])
    output = aime.BUILD / ('verification/A22/Core-integration.json' if args.hotkeys else 'verification/A18/Core-integration.json')
    aime.write(output, {'result': 'passed', 'checks': evidence})
    print(json.dumps({'result': 'passed', 'evidence': str(output)}))


if __name__ == '__main__':
    main()
