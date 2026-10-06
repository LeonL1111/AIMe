"""Prepare the private interpreter and bounded, content-addressed worker payload."""
from __future__ import annotations

import argparse
import ast
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / 'workspace'
MODULES = {
    'AIMeBenchmark': 'tools/AIMeBenchmark.py',
    'BenchmarkSession': 'tools/BenchmarkSession.py',
    'TrackingProfile': 'tools/TrackingProfile.py',
    'V123RuntimeContract': 'tools/V123RuntimeContract.py',
    'RuntimeContext': 'tools/RuntimeContext.py',
    'WorkerContext': 'benchmark/WorkerContext.py',
    'WorkerControl': 'benchmark/WorkerControl.py',
    'WorkerBootstrap': 'benchmark/WorkerBootstrap.py',
    'BenchmarkContracts': 'benchmark/BenchmarkContracts.py',
    'BenchmarkResult': 'benchmark/BenchmarkResult.py',
    'BenchmarkHistory': 'benchmark/BenchmarkHistory.py',
}
ISOLATION = SOURCE / 'benchmark/python314._pth'


def canonical(value):
    return json.dumps(value, sort_keys=True, ensure_ascii=False, separators=(',', ':')).encode('utf-8')


def context_module():
    spec = importlib.util.spec_from_file_location('worker_runtime_context', SOURCE / MODULES['RuntimeContext'])
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def source_manifest(source_root=None):
    context = context_module()
    source_root = context.checked_absolute(SOURCE if source_root is None else source_root)
    context.require_unprotected(source_root)
    files = [*MODULES.values(), 'tools/AIMePaths.py', 'benchmark/python314._pth',
             'contracts/MODEL_CONTRACT.json', 'contracts/TRACKING_PARAMETERS.json']
    files += [p.relative_to(source_root).as_posix()
              for p in sorted((source_root / 'benchmark/contracts').rglob('*.json'))]
    hashes = {}
    for name in files:
        path = context.checked_absolute(source_root / name)
        if path.stat().st_nlink != 1:
            raise ValueError('WORKER_SOURCE_LINK')
        content = path.read_bytes()
        if not 0 < len(content) <= 1024 * 1024:
            raise ValueError('WORKER_SOURCE_SIZE')
        hashes[name] = hashlib.sha256(content).hexdigest()
        if name.endswith('.py'):
            tree = ast.parse(content, filename=name)
            for node in ast.walk(tree):
                imports = ([alias.name.split('.')[0] for alias in node.names]
                           if isinstance(node, ast.Import) else
                           [node.module.split('.')[0]] if isinstance(node, ast.ImportFrom) and node.module else [])
                for imported in imports:
                    if imported not in sys.stdlib_module_names and imported not in MODULES and imported != 'AIMePaths':
                        raise ValueError('WORKER_UNDECLARED_IMPORT: ' + imported)
    return {'schema': 'aime.v2.benchmark-source.v1',
            'component_id': hashlib.sha256(canonical(hashes)).hexdigest(), 'files': hashes}


def prepare_python(runtime_root):
    context = context_module()
    runtime = context.checked_absolute(runtime_root)
    context.require_unprotected(runtime)
    directory = runtime / 'python'
    executable = context.checked_absolute(directory / 'python.exe')
    target = context.checked_absolute(directory / 'python314._pth')
    content = ISOLATION.read_bytes()
    if content != b'Lib\nDLLs\n':
        raise ValueError('WORKER_ISOLATION_CONFIG')
    # A first-party configuration is the only addition; supplier bytes remain frozen.
    if target.exists() and target.read_bytes() != content:
        raise ValueError('WORKER_EXISTING_ISOLATION_CONFIG')
    if not target.exists():
        with target.open('xb') as stream:
            stream.write(content)
    bytecode = context.checked_absolute(directory / '.aime-uncached')
    if bytecode.exists():
        raise ValueError('WORKER_BYTECODE_PREFIX_EXISTS')
    result = subprocess.run([str(executable), '-I', '-B', '-X', 'utf8',
                             '-X', 'pycache_prefix=' + str(bytecode), '-c',
                             'import sys,json;print(json.dumps([sys.version_info[:3],sys.flags.isolated,'
                             'sys.dont_write_bytecode,"site" in sys.modules,sys.path]))'],
                            check=True, capture_output=True, text=True, encoding='utf-8',
                            env={'SystemRoot': os.environ['SystemRoot'], 'PATH': ''}, timeout=30)
    version, isolated, no_bytecode, site, paths = json.loads(result.stdout)
    if version != [3, 14, 3] or isolated != 1 or not no_bytecode or site:
        raise ValueError('WORKER_INTERPRETER_ISOLATION')
    if [Path(path) for path in paths] != [directory / 'Lib', directory / 'DLLs']:
        raise ValueError('WORKER_INTERPRETER_PATH')
    return executable


def freeze_payload(target, manifest_file, *, source_root=None):
    """Copy small declared inputs once; never copy Python, GPU runtime or model."""
    context = context_module()
    target = context.checked_absolute(target)
    context.require_unprotected(target)
    source_root = context.checked_absolute(SOURCE if source_root is None else source_root)
    context.require_unprotected(source_root)
    manifest = context.read_json(manifest_file)
    current = source_manifest(source_root)
    if manifest != current:
        raise ValueError('WORKER_BUILD_SOURCE_CHANGED')
    if target.exists():
        verify_payload(target, manifest)
        return target
    target.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='worker-', dir=target.parent) as temporary:
        staging = Path(temporary) / 'payload'
        staging.mkdir()
        for name, expected in manifest['files'].items():
            content = context.checked_absolute(source_root / name).read_bytes()
            if hashlib.sha256(content).hexdigest() != expected:
                raise ValueError('WORKER_SOURCE_CHANGED_DURING_FREEZE')
            destination = staging / name
            destination.parent.mkdir(parents=True, exist_ok=True)
            destination.write_bytes(content)
        verify_payload(staging, manifest)
        staging.rename(target)
    return target


def verify_payload(root, manifest):
    context = context_module()
    root = context.checked_absolute(root)
    if manifest['component_id'] != hashlib.sha256(canonical(manifest['files'])).hexdigest():
        raise ValueError('WORKER_PRODUCER_ID')
    actual = {p.relative_to(root).as_posix() for p in root.rglob('*') if p.is_file()}
    if actual != set(manifest['files']):
        raise ValueError('WORKER_PAYLOAD_INVENTORY')
    for name, digest in manifest['files'].items():
        path = context.checked_absolute(root / name)
        if path.stat().st_nlink != 1 or hashlib.sha256(path.read_bytes()).hexdigest() != digest:
            raise ValueError('WORKER_PAYLOAD_HASH')


def prepare_dev(channel, instance_id=None):
    # Existing preparation/synchronization retains the A08 manifest contract.
    sys.path.insert(0, str(ROOT / 'tools'))
    import aime
    file, value, artifact = aime.dev_context(channel, 'benchmark', instance_id)
    executable = prepare_python(Path(value['paths']['runtime_root']))
    producer = value['build_snapshot']['components']['benchmark']
    payload = Path(value['paths']['temp_root']) / 'producer' / producer
    freeze_payload(payload, artifact)
    return {'context': str(file), 'payload': str(payload), 'python': str(executable),
            'producer_id': producer,
            'command': [str(executable), '-I', '-B', '-X', 'utf8',
                        '-X', 'pycache_prefix=' + str(payload / '.bytecode'),
                        str(payload / MODULES['WorkerBootstrap']), '--context', str(file)]}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--channel', required=True)
    parser.add_argument('--instance-id')
    parser.add_argument('--probe', action='store_true')
    args = parser.parse_args()
    prepared = prepare_dev(args.channel, args.instance_id)
    if args.probe:
        result = subprocess.run(prepared['command'], check=True, capture_output=True,
                                text=True, encoding='utf-8', timeout=60,
                                creationflags=subprocess.CREATE_NO_WINDOW)
        print(result.stdout.strip())
    else:
        print(json.dumps(prepared))


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, RuntimeError, SyntaxError, subprocess.SubprocessError) as error:
        print('Worker preparation failed: ' + str(error), file=sys.stderr)
        raise SystemExit(1)
