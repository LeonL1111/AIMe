"""Exercise the actual Core launch context with isolated development/candidate data."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
from pathlib import Path
import shutil
import socket
import subprocess
import uuid

ROOT = Path(__file__).resolve().parents[2]
WORKSPACE = ROOT / 'workspace'


def sha(path):
    digest = hashlib.sha256()
    with Path(path).open('rb') as stream:
        for block in iter(lambda: stream.read(65536), b''):
            digest.update(block)
    return digest.hexdigest()


def encode(value):
    return json.dumps(value, ensure_ascii=False, sort_keys=True, separators=(',', ':')).encode('utf-8')


def write(path, value):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(encode(value))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build-dir', type=Path, required=True)
    parser.add_argument('--gpu', action='store_true')
    parser.add_argument('--cli-contract', action='store_true')
    parser.add_argument('--channel')
    parser.add_argument('--dev-only', action='store_true')
    args = parser.parse_args()
    build = args.build_dir.resolve()
    assert build.is_relative_to(ROOT / 'build'), 'Build outside project'
    run = uuid.uuid4().hex[:12]
    if args.channel and not re.fullmatch(r'a09-[0-9a-f]{12}', args.channel):
        raise ValueError('Only isolated A09 fixture channels may be reused')
    channel = args.channel or ('a09-' + run)
    evidence = ROOT / 'build/verification/A09' / run
    record = json.loads((build / 'bin/core/AIMeCore.build.json').read_text(encoding='utf-8'))
    owner = json.loads((ROOT / 'AIMe.json').read_text(encoding='utf-8'))
    model_contract = json.loads((WORKSPACE / 'contracts/MODEL_CONTRACT.json').read_text(encoding='utf-8'))
    model_source = ROOT / model_contract['model_path']
    snapshot = {
        'components': {'desktop': None, 'core': record['component_id'], 'benchmark': None},
        'contracts': {'model': sha(WORKSPACE / 'contracts/MODEL_CONTRACT.json'),
                      'parameters': sha(WORKSPACE / 'contracts/TRACKING_PARAMETERS.json'),
                      'settings': sha(WORKSPACE / 'defaults/settings.template.json')},
        'runtime_lock_sha256': sha(ROOT / 'shared/r2.lock.json'),
        'model_sha256': sha(model_source),
    }
    build_id = hashlib.sha256(encode(snapshot)).hexdigest()
    package = ROOT / 'build/run' / ('dev-' + channel) / 'AIMe'
    core = package / 'core/AIMeCore.exe'
    core.parent.mkdir(parents=True, exist_ok=bool(args.channel))
    shutil.copyfile(build / 'bin/core/AIMeCore.exe', core)
    assert sha(core) == record['artifact_sha256']
    crt = Path('D:/VSBuildTools/VC/Redist/MSVC/14.44.35112/x64/Microsoft.VC143.CRT')
    for dll in crt.glob('*.dll'):
        shutil.copyfile(dll, core.parent / dll.name)
    manifest = {'schema': 'aime.v2.dev-manifest.v1', 'application_id': 'AIMe2', 'app_version': 'v2.0',
                'runtime_id': 'r2', 'workspace_id': owner['workspace_id'], 'release_id': None,
                'build_id': build_id, 'build_snapshot': snapshot,
                'components': {'desktop': None, 'benchmark': None,
                               'core': {'component_id': record['component_id'], 'artifact_sha256': sha(core),
                                        'path': 'core/AIMeCore.exe'}},
                'paths': {'core_exe': 'core/AIMeCore.exe', 'runtime_root': 'runtime/r2',
                          'model_file': model_contract['model_path'].removeprefix('shared/'),
                          'contracts_dir': 'contracts'}}
    write(package / 'dev-manifest.json', manifest)
    data = ROOT / 'build/dev-data' / owner['workspace_id'] / channel
    runtime_root = ROOT / 'shared/runtime/r2'
    contracts_root = WORKSPACE / 'contracts'
    resource_model = model_source
    mode, origin, test_run, release = 'dev', 'dev', None, None

    def context():
        instance = str(uuid.uuid4())
        state = data / 'state/instances' / instance
        paths = {'core_exe': core, 'runtime_root': runtime_root, 'model_file': resource_model,
                 'contracts_dir': contracts_root, 'data_root': data, 'state_root': state,
                 'logs_root': data / 'logs', 'benchmark_root': data / 'benchmarks', 'cache_root': data / 'cache',
                 'temp_root': data / 'temp' / instance, 'credentials_file': state / 'credentials.json'}
        value = {'schema': 'aime.v2.runtime-context.v1', 'mode': mode, 'artifact_origin': origin,
                 'application_id': 'AIMe2', 'app_version': 'v2.0', 'runtime_id': 'r2',
                 'workspace_id': owner['workspace_id'], 'dev_channel': channel if origin == 'dev' else None, 'test_run_id': test_run,
                 'release_id': release, 'build_id': build_id, 'build_snapshot': snapshot,
                 'namespace_id': ('dev:' + owner['workspace_id'] + ':' + channel) if mode == 'dev' else ('test:' + owner['workspace_id'] + ':' + test_run),
                 'instance_id': instance,
                 'manifest_file': str(package / ('dev-manifest.json' if origin == 'dev' else 'release.json')), 'package_root': str(package),
                 'cache_policy': 'dev-compatible' if mode == 'dev' else 'isolated-test', 'settings_schema': 'aime.v2.desktop-settings.v1',
                 'start_paused': True, 'launch_parameters': {}, 'paths': {key: str(path) for key, path in paths.items()}}
        file = state / 'launch-context.json'
        write(file, value)
        return file

    env = os.environ.copy()
    env['PATH'] = str(core.parent) + ';' + str(Path(os.environ['SystemRoot']) / 'System32')
    for key in list(env):
        if key.startswith('AIME_'):
            del env[key]
    evidence.mkdir(parents=True, exist_ok=True)

    def run_core(name, file=None, extra=()):
        command = [str(core), '--inference-smoke', '--name', 'cs2', '--target', 'ct_head']
        if file:
            command += ['--context', str(file), '--workspace', str(ROOT)]
        command += list(extra)
        process = subprocess.run(command, env=env, cwd=evidence, capture_output=True, timeout=180)
        (evidence / (name + '.stdout.log')).write_bytes(process.stdout)
        (evidence / (name + '.stderr.log')).write_bytes(process.stderr)
        return process

    missing = run_core('missing-context')
    assert missing.returncode != 0, 'Core accepted missing context'
    if args.cli_contract:
        port = 47649

        def listening():
            try:
                with socket.create_connection(('127.0.0.1', port), timeout=0.15):
                    return True
            except OSError:
                return False

        assert not listening(), 'CLI test port must be free'
        cases = [('valorant', ('--name', 'valorant'), b'only supports cs2'),
                 ('ssjj', ('--name', 'ssjj'), b'only supports cs2'),
                 ('mapping', ('--aim-mapping', 'author_640'), b'must be adaptive_resolution'),
                 ('output', ('--output-index', '1'), b'--output-index must be 0')]
        for name, extra, diagnostic in cases:
            result = run_core('cli-' + name, context(),
                              ('--aim-mapping', 'adaptive_resolution', '--control-port', str(port), *extra))
            combined = result.stdout + result.stderr
            assert result.returncode != 0 and diagnostic in combined, f'CLI boundary failed: {name}'
            if name == 'output':
                assert b'only supports cs2' not in combined and b'must be adaptive_resolution' not in combined
            assert not listening(), f'CLI rejection started control port: {name}'
        print(json.dumps({'result': 'passed', 'scope': 'fixed production CLI with v2 context', 'evidence': str(evidence)}))
        return
    if not args.gpu:
        print(json.dumps({'result': 'passed', 'scope': 'context rejection', 'evidence': str(evidence)}))
        return
    def report(name):
        result = run_core(name, context())
        if result.returncode:
            raise RuntimeError(f'{name} inference failed ({result.returncode}): {result.stderr.decode("utf-8", "replace")}')
        lines = [line for line in result.stdout.decode('utf-8', 'strict').splitlines() if line.startswith('CoreInferenceSmoke:')]
        assert len(lines) == 1, 'Inference report missing/duplicated'
        return json.loads(lines[0].removeprefix('CoreInferenceSmoke:'))

    reports = []
    for name in ('cold', 'warm'):
        reports.append(report(name))
    assert not reports[0]['cache_reused'] and reports[1]['cache_reused'], 'Cold/warm reuse state incorrect'
    assert reports[0]['cache_compatibility_id'] == reports[1]['cache_compatibility_id'], 'Identical inference changed identity'
    assert reports[0]['descriptor'] == reports[1]['descriptor'], 'Measured descriptor changed'
    if args.dev_only:
        write(evidence / 'result.json', {'result': 'passed', 'reports': reports, 'channel': channel})
        print(json.dumps({'result': 'passed', 'evidence': str(evidence), 'channel': channel}))
        return
    dev_report = reports[-1]
    wrong_path = run_core('wrong-model-path', context(), ('--model', str(WORKSPACE / 'contracts/MODEL_CONTRACT.json')))
    assert wrong_path.returncode != 0, 'Core accepted different model'

    # This is a minimal actual Core candidate fixture, not a complete release payload.
    package = evidence / '中文 空格载荷' / 'AIMe'
    core = package / 'core/AIMeCore.exe'
    core.parent.mkdir(parents=True)
    shutil.copyfile(build / 'bin/core/AIMeCore.exe', core)
    for dll in crt.glob('*.dll'):
        shutil.copyfile(dll, core.parent / dll.name)
    runtime_root = package / 'runtime/r2'
    runtime_lock = json.loads((ROOT / 'shared/r2.lock.json').read_text(encoding='utf-8'))
    names = {'onnxruntime.dll', 'onnxruntime_providers_shared.dll', 'onnxruntime_providers_nv_tensorrt_rtx.dll',
             'tensorrt_rtx_1_5.dll', 'tensorrt_onnxparser_rtx_1_5.dll', 'tensorrt_plugins.dll',
             'cudart64_12.dll', 'opencv_world4130.dll'}
    copied = 0
    for relative, expected in runtime_lock['files'].items():
        if relative.startswith('shared/runtime/r2/') and Path(relative).name in names:
            target = runtime_root / relative.removeprefix('shared/runtime/r2/')
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(ROOT / relative, target)
            assert sha(target) == expected['sha256']
            copied += 1
    assert copied == 8, 'Candidate inference closure incomplete'
    contracts_root = package / 'contracts'
    contracts_root.mkdir(parents=True)
    for file in (WORKSPACE / 'contracts').glob('*.json'):
        shutil.copyfile(file, contracts_root / file.name)
    resource_model = package / 'models/固定 模型.onnx'
    resource_model.parent.mkdir(parents=True)
    shutil.copyfile(model_source, resource_model)
    desktop = build / 'bin/desktop/AIMe.exe'
    desktop_record = json.loads((desktop.parent / 'AIMeDesktop.build.json').read_text(encoding='utf-8'))
    shutil.copyfile(desktop, package / 'AIMe.exe')
    benchmark_file = package / 'tools/benchmark/source-manifest.json'
    benchmark_snapshot = {'schema': 'aime.v2.benchmark-producer-fixture.v1', 'source_sha256': sha(WORKSPACE / 'tools/AIMeBenchmark.py')}
    write(benchmark_file, benchmark_snapshot)
    benchmark_id = hashlib.sha256(encode(benchmark_snapshot)).hexdigest()
    snapshot['components'].update(desktop=desktop_record['component_id'], benchmark=benchmark_id)
    build_id = hashlib.sha256(encode(snapshot)).hexdigest()
    release = 'v2.0-b' + build_id[:16]
    manifest.update(layout_schema='aime.v2.package.v1', release_id=release, build_id=build_id, build_snapshot=snapshot)
    manifest.pop('schema')
    manifest['components'].update(desktop={'component_id': desktop_record['component_id'], 'artifact_sha256': sha(package / 'AIMe.exe'), 'path': 'AIMe.exe'},
                                  benchmark={'component_id': benchmark_id, 'artifact_sha256': sha(benchmark_file), 'path': 'tools/benchmark/source-manifest.json'})
    manifest['paths'].update(runtime_root='runtime/r2', model_file='models/固定 模型.onnx')
    write(package / 'release.json', manifest)
    mode, origin, test_run = 'test', 'candidate', 'a09-candidate-' + run
    data = ROOT / 'build/test-data' / test_run
    candidate = report('candidate-unicode-cold')
    assert not candidate['cache_reused'] and candidate['cache_compatibility_id'] == dev_report['cache_compatibility_id']
    assert not Path(candidate['model_runtime_cache_path']).is_relative_to(Path(dev_report['model_runtime_cache_path']).parents[2])
    repeated = run_core('candidate-test-not-fresh', context())
    assert repeated.returncode != 0 and b'CACHE_TEST_NOT_FRESH' in repeated.stderr
    moved = evidence / '移动 后中文目录' / 'AIMe'
    assert package.resolve().is_relative_to(evidence.resolve()) and moved.resolve().is_relative_to(evidence.resolve())
    moved.parent.mkdir(parents=True)
    package.rename(moved)
    package = moved
    core = package / 'core/AIMeCore.exe'
    runtime_root = package / 'runtime/r2'
    contracts_root = package / 'contracts'
    resource_model = package / 'models/固定 模型.onnx'
    test_run = 'a09-moved-' + run
    data = ROOT / 'build/test-data' / test_run
    relocated = report('candidate-moved-unicode')
    assert relocated['cache_compatibility_id'] == candidate['cache_compatibility_id'] and not relocated['cache_reused']
    with resource_model.open('r+b') as stream:
        first = stream.read(1)
        stream.seek(0)
        stream.write(bytes([first[0] ^ 1]))
    test_run = 'a09-corrupt-' + run
    data = ROOT / 'build/test-data' / test_run
    corrupt = run_core('candidate-corrupt-model', context())
    assert corrupt.returncode != 0 and b'CORE_MODEL_SHA256' in corrupt.stderr
    assert sha(model_source) == snapshot['model_sha256'], 'Original model changed'
    write(evidence / 'result.json', {'result': 'passed', 'reports': reports, 'candidate': candidate, 'relocated': relocated,
                                    'checks': ['missing-context', 'wrong-model', 'candidate-unicode', 'test-isolation', 'corrupt-model'],
                                    'candidate_scope': 'minimal Core fixture; benchmark producer is a frozen source fixture'})
    print(json.dumps({'result': 'passed', 'scope': 'actual Core dev cold/warm and Unicode candidate isolation', 'evidence': str(evidence)}))


if __name__ == '__main__':
    main()
