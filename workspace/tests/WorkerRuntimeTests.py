"""Exercise private worker isolation, source freezing and frozen candidate loading."""
from __future__ import annotations

import copy
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
import uuid

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import WorkerRuntime as worker
import aime


class WorkerRuntimeTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temporary = tempfile.TemporaryDirectory(prefix='a24-', dir=ROOT / 'build')
        cls.folder = Path(cls.temporary.name)
        cls.original_source = worker.SOURCE
        cls.source = cls.folder / 'workspace'
        initial = worker.source_manifest()
        for name in initial['files']:
            destination = cls.source / name
            destination.parent.mkdir(parents=True, exist_ok=True)
            destination.write_bytes((worker.SOURCE / name).read_bytes())
        # A private workspace fixture exercises editing without touching live source.
        worker.SOURCE = cls.source
        worker.ISOLATION = cls.source / 'benchmark/python314._pth'
        cls.channel = 'a24-tests-' + uuid.uuid4().hex[:8]
        aime.dev_prepare(cls.channel)
        aime.dev_sync(cls.channel)
        cls.prepared = worker.prepare_dev(cls.channel)
        cls.manifest = worker.source_manifest()

    @classmethod
    def tearDownClass(cls):
        worker.SOURCE = cls.original_source
        worker.ISOLATION = cls.original_source / 'benchmark/python314._pth'
        cls.temporary.cleanup()

    def launch(self, command=None, **options):
        env = {'SystemRoot': os.environ['SystemRoot'], 'PATH': '',
               'PYTHONPATH': str(self.folder), 'PYTHONHOME': str(self.folder),
               'PYTHONUSERBASE': str(self.folder)}
        return subprocess.run(command or self.prepared['command'], cwd=self.folder, env=env,
                              capture_output=True, text=True, encoding='utf-8', timeout=60,
                              creationflags=subprocess.CREATE_NO_WINDOW, **options)

    def test_isolated_dev_and_complete_source_closure(self):
        # Neither cwd nor environment packages can substitute a standard-library dependency.
        (self.folder / 'json.py').write_text('raise RuntimeError("untrusted cwd")\n', encoding='utf-8')
        (self.folder / 'sitecustomize.py').write_text('raise RuntimeError("site")\n', encoding='utf-8')
        result = self.launch()
        self.assertEqual(result.returncode, 0, result.stderr)
        probe = json.loads(result.stdout)
        self.assertEqual(probe['producer_id'], self.manifest['component_id'])
        self.assertEqual(probe['context'], json.loads(Path(self.prepared['context']).read_text(encoding='utf-8')))
        self.assertEqual(probe['core_exe'], probe['context']['paths']['core_exe'])
        self.assertEqual(probe['model_file'], probe['context']['paths']['model_file'])
        self.assertEqual(probe['isolated'], 1)
        self.assertTrue(probe['dont_write_bytecode'])
        self.assertFalse(probe['site_loaded'])
        payload = Path(self.prepared['payload'])
        self.assertEqual(probe['pycache_prefix'], str(payload / '.bytecode'))
        self.assertFalse(Path(probe['pycache_prefix']).exists())
        self.assertEqual({p.relative_to(payload).as_posix() for p in payload.rglob('*') if p.is_file()},
                         set(self.manifest['files']))
        self.assertFalse(any(p.suffix.lower() in ('.exe', '.dll', '.pyd', '.onnx', '.pyc')
                             for p in payload.rglob('*')))
        for module, name in worker.MODULES.items():
            self.assertEqual(probe['module_sha256'][module], self.manifest['files'][name])
        self.assertIn('tools/V123RuntimeContract.py', self.manifest['files'])
        # These existing modules stay within the declared closure, with no pip dependencies.
        self.assertNotIn('AIMeControlPanel', worker.MODULES)

    def test_explicit_frozen_source_root(self):
        frozen = self.folder / 'candidate-inputs/workspace'
        frozen.mkdir(parents=True)
        for name in self.manifest['files']:
            target = frozen / name
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes((self.source / name).read_bytes())
        self.assertEqual(worker.source_manifest(frozen), self.manifest)
        artifact = self.folder / 'candidate-source-manifest.json'
        aime.write(artifact, self.manifest)
        payload = self.folder / 'candidate-payload'
        worker.freeze_payload(payload, artifact, source_root=frozen)
        worker.verify_payload(payload, self.manifest)
        source = frozen / 'tools/TrackingProfile.py'
        source.write_bytes(source.read_bytes() + b'\n# changed candidate input\n')
        with self.assertRaisesRegex(ValueError, 'WORKER_BUILD_SOURCE_CHANGED'):
            worker.freeze_payload(payload, artifact, source_root=frozen)

    def test_workspace_edit_does_not_change_deferred_import(self):
        command = [*self.prepared['command'], '--wait-for-probe']
        process = subprocess.Popen(command, cwd=self.folder,
                                   env={'SystemRoot': os.environ['SystemRoot'], 'PATH': ''},
                                   stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                   text=True, encoding='utf-8', creationflags=subprocess.CREATE_NO_WINDOW)
        source = self.source / 'tools/TrackingProfile.py'
        original = source.read_bytes()
        try:
            first = process.stdout.readline()
            self.assertTrue(first, process.stderr.read() if process.poll() is not None else 'No probe')
            json.loads(first)
            source.write_bytes(b'raise RuntimeError("edited workspace must not execute")\n')
            # Frozen contract/source inputs also reject concurrent writes.
            with self.assertRaises(OSError):
                (Path(self.prepared['payload']) / 'contracts/MODEL_CONTRACT.json').write_bytes(b'{}')
            process.stdin.write('verify\n')
            process.stdin.flush()
            output, error = process.communicate(timeout=60)
            self.assertEqual(process.returncode, 0, error)
            self.assertEqual(json.loads(output)['deferred_module_sha256'],
                             self.manifest['files']['tools/TrackingProfile.py'])
        finally:
            source.write_bytes(original)
            if process.poll() is None:
                process.kill()
                process.communicate(timeout=5)

    def test_private_history_cli_uses_frozen_producer_without_core(self):
        source = self.folder / 'historical.json'
        source.write_bytes(b'{"metrics":{"zero":0,"missing":null}}')
        before = source.read_bytes()
        context = json.loads(Path(self.prepared['context']).read_text(encoding='utf-8'))
        output = Path(context['paths']['benchmark_root']) / 'history-test'
        result = self.launch([*self.prepared['command'], '--history', 'migrate-results', '--',
            '--input', str(source), '--output-root', str(output)])
        self.assertEqual(result.returncode, 0, result.stderr)
        run = json.loads(Path(json.loads(result.stdout)['result']).read_text(encoding='utf-8'))
        self.assertEqual(run['metrics'], {'zero': 0, 'missing': None})
        self.assertEqual(run['analysis_provenance']['adapter_producer_id'], self.manifest['component_id'])
        self.assertEqual(source.read_bytes(), before)
        self.assertIn('benchmark/BenchmarkHistory.py', self.manifest['files'])
        rejected = self.launch([*self.prepared['command'], '--history', 'migrate-results', '--run'])
        self.assertNotEqual(rejected.returncode, 0)
        rejected = self.launch([*self.prepared['command'], '--history', 'migrate-results',
                               '--worker-context', str(self.folder / 'absent.json')])
        self.assertNotEqual(rejected.returncode, 0)
        self.assertIn('--history does not use an active worker context', rejected.stderr)

    def test_tampering_and_undeclared_code_rejected(self):
        payload = Path(self.prepared['payload'])
        file = payload / 'tools/TrackingProfile.py'
        original = file.read_bytes()
        try:
            file.write_bytes(original + b'\nraise RuntimeError("tampered")\n')
            result = self.launch()
            self.assertNotEqual(result.returncode, 0)
            self.assertIn('WORKER_PAYLOAD_HASH', result.stderr)
        finally:
            file.write_bytes(original)
        extra = payload / 'tools/untrusted.py'
        try:
            extra.write_text('raise RuntimeError("untrusted")\n', encoding='utf-8')
            result = self.launch()
            self.assertNotEqual(result.returncode, 0)
            self.assertIn('WORKER_PAYLOAD_INVENTORY', result.stderr)
        finally:
            extra.unlink()
        linked = payload / 'tools/untrusted.py'
        try:
            os.link(file, linked)
            with self.assertRaisesRegex(ValueError, 'CTX_HARDLINK|WORKER_PAYLOAD_INVENTORY'):
                worker.verify_payload(payload, self.manifest)
        finally:
            if linked.exists():
                linked.unlink()

    def test_json_and_source_contract_rejections(self):
        spec = importlib.util.spec_from_file_location('a24_bootstrap_validation',
            self.original_source / 'benchmark/WorkerBootstrap.py')
        bootstrap = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(bootstrap)
        for content, code in [(b'{"x":1,"x":2}', 'WORKER_JSON_DUPLICATE'),
                              (b'{"x":NaN}', 'WORKER_JSON_NUMBER'),
                              (b'{"x":1e999}', 'WORKER_JSON_NUMBER'),
                              (b'[]', 'WORKER_JSON_OBJECT'),
                              (b'{"x":' + b'[' * 65 + b'0' + b']' * 65 + b'}', 'WORKER_JSON_DEPTH')]:
            with self.assertRaisesRegex(ValueError, code):
                bootstrap.document(content)
        source = self.source / 'tools/AIMeBenchmark.py'
        original = source.read_bytes()
        try:
            source.write_bytes(original + b'\nimport undeclared_worker_plugin\n')
            with self.assertRaisesRegex(ValueError, 'WORKER_UNDECLARED_IMPORT'):
                worker.source_manifest()
        finally:
            source.write_bytes(original)
        altered = copy.deepcopy(self.manifest)
        altered['component_id'] = '0' * 64
        with self.assertRaisesRegex(ValueError, 'WORKER_PRODUCER_ID'):
            worker.verify_payload(Path(self.prepared['payload']), altered)
        command = [item for item in self.prepared['command'] if not item.startswith('pycache_prefix=')]
        # Remove the corresponding -X; argparse then sees no bytecode isolation flag.
        command.pop(command.index(str(Path(self.prepared['payload']) / 'benchmark/WorkerBootstrap.py')) - 1)
        result = self.launch(command)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('WORKER_BYTECODE_PREFIX', result.stderr)

    def test_frozen_candidate_uses_payload_after_workspace_changes(self):
        package = self.folder / '冻结 包'
        package.mkdir()
        runtime = package / 'core'
        # One deployment copy for this candidate fixture, reused by both launches.
        shutil.copytree(ROOT / 'shared/runtime/r2/python', runtime / 'python',
                        ignore=shutil.ignore_patterns('__pycache__', '*.pyc'))
        original_manifest = json.loads((ROOT / 'build/run' / ('dev-' + self.channel) /
                                        'AIMe/dev-manifest.json').read_text(encoding='utf-8'))
        manifest = copy.deepcopy(original_manifest)
        for role in ('desktop', 'core'):
            path = package / manifest['components'][role]['path']
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text('candidate loader fixture ' + str(uuid.uuid4()), encoding='utf-8')
            manifest['components'][role]['artifact_sha256'] = aime.sha(path)
        artifact = package / 'tools/benchmark/source-manifest.json'
        artifact.parent.mkdir(parents=True)
        aime.write(artifact, self.manifest)
        payload = package / 'tools/benchmark/payload'
        worker.freeze_payload(payload, artifact)
        contracts = package / 'contracts'
        contracts.mkdir()
        for name in ('MODEL_CONTRACT.json', 'TRACKING_PARAMETERS.json'):
            shutil.copyfile(payload / 'contracts' / name, contracts / name)
        model = package / 'models/model.onnx'
        model.parent.mkdir()
        model.write_bytes(b'synthetic loader fixture model')
        manifest['build_snapshot']['model_sha256'] = aime.sha(model)
        manifest['build_id'] = hashlib.sha256(aime.canonical(manifest['build_snapshot'])).hexdigest()
        manifest['release_id'] = manifest['app_version'] + '-b' + manifest['build_id'][:16]
        manifest.pop('schema')
        manifest['layout_schema'] = 'aime.v2.package.v1'
        manifest['paths'] = {'core_exe': 'core/AIMeCore.exe', 'runtime_root': 'core',
                             'model_file': 'models/model.onnx', 'contracts_dir': 'contracts'}
        release_file = package / 'release.json'
        aime.write(release_file, manifest)
        context = json.loads(Path(self.prepared['context']).read_text(encoding='utf-8'))
        context.update(mode='release', artifact_origin='candidate', dev_channel=None,
                       release_id=manifest['release_id'], build_id=manifest['build_id'],
                       build_snapshot=manifest['build_snapshot'], namespace_id='default',
                       cache_policy='release-isolated', package_root=str(package), manifest_file=str(release_file))
        # The real Windows known folder is used, matching the C++/Python release contract.
        data = worker.context_module()._known_folder() / 'AIMe2/releases' / context['release_id']
        state = data / 'state/instances' / context['instance_id']
        context['paths'] = {key: str(path) for key, path in {
            'core_exe': package / 'core/AIMeCore.exe', 'runtime_root': runtime, 'model_file': model,
            'contracts_dir': contracts, 'data_root': data, 'state_root': state, 'logs_root': data / 'logs',
            'benchmark_root': data / 'benchmarks',
            'cache_root': data / 'cache/r2' / manifest['build_snapshot']['model_sha256'],
            'temp_root': data / 'temp' / context['instance_id'], 'credentials_file': state / 'credentials.json'}.items()}
        file = state / 'launch-benchmark-context.json'
        self.assertFalse(data.exists(), 'Candidate fixture must own its data directory')
        source = self.source / 'tools/TrackingProfile.py'
        original = source.read_bytes()
        try:
            aime.write(file, context)
            command = [str(runtime / 'python/python.exe'), '-I', '-B', '-X', 'utf8',
                       '-X', 'pycache_prefix=' + str(payload / '.bytecode'),
                       str(payload / 'benchmark/WorkerBootstrap.py'), '--context', str(file)]
            before = worker.source_manifest()['component_id']
            source.write_bytes(b'raise RuntimeError("workspace edited")\n')
            for _ in range(2):
                result = self.launch(command)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(json.loads(result.stdout)['producer_id'], before)
            run_id = 'a24-' + uuid.uuid4().hex
            test_data = ROOT / 'build/test-data' / run_id
            test_state = test_data / 'state/instances' / context['instance_id']
            test_context = copy.deepcopy(context)
            test_context.update(mode='test', test_run_id=run_id,
                                namespace_id='test:' + context['workspace_id'] + ':' + run_id,
                                cache_policy='isolated-test')
            test_context['paths'].update({key: str(path) for key, path in {
                'data_root': test_data, 'state_root': test_state, 'logs_root': test_data / 'logs',
                'benchmark_root': test_data / 'benchmarks', 'cache_root': test_data / 'cache',
                'temp_root': test_data / 'temp' / context['instance_id'],
                'credentials_file': test_state / 'credentials.json'}.items()})
            test_file = test_state / 'launch-benchmark-context.json'
            aime.write(test_file, test_context)
            missing_owner = self.launch([*command[:-1], str(test_file)])
            self.assertNotEqual(missing_owner.returncode, 0)
            self.assertIn('CTX_FIELD_TYPE', missing_owner.stderr)
            test_command = [*command[:-1], str(test_file), '--developer-root', str(ROOT)]
            result = self.launch(test_command)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(json.loads(result.stdout)['context'], test_context)
            self.assertFalse(any(payload.rglob('*.pyc')))
        finally:
            source.write_bytes(original)
            # Only this uniquely identified fixture's owned data is removed.
            if data.exists():
                resolved = worker.context_module().checked_absolute(data).resolve(strict=True)
                root = (worker.context_module()._known_folder() / 'AIMe2/releases').resolve(strict=True)
                self.assertTrue(resolved.is_relative_to(root) and resolved == data)
                shutil.rmtree(resolved)


if __name__ == '__main__':
    unittest.main()
