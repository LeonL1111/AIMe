"""Golden values, source preservation and rejection tests for explicit history operations."""
from __future__ import annotations

import argparse
import copy
import csv
import json
from pathlib import Path
import sys
import subprocess
import tempfile
import unittest
from unittest.mock import Mock, patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'workspace/tests'))
sys.path.insert(0, str(ROOT / 'workspace/tools'))
sys.path.insert(0, str(ROOT / 'workspace/benchmark'))
import AIMeBenchmark as benchmark
import BenchmarkContracts as contracts
import BenchmarkHistory as history
import TrackingProfile
from BenchmarkResult import ResultWriter, SessionContractSnapshot
import BenchmarkResultTests as result_tests


def evaluation(scenario):
    return {'scenario': scenario, 'thresholds': dict(benchmark.PASS_LIMITS)}


AXIS_CASES = [
    {'control.x_enabled': x, 'control.y_enabled': y,
     'control.x_tracking_ratio': 0.5, 'control.y_tracking_ratio': 1.5}
    for x in (False, True) for y in (False, True)
] + [dict(TrackingProfile.V21_AXIS_DEFAULTS),
     dict(TrackingProfile.V21_AXIS_DEFAULTS, **{'control.x_tracking_ratio': 1.0000000000000002})]


def axis_profile(parameters):
    document = contracts.read_document(ROOT / 'workspace/defaults/profile.template.json')
    document['parameters'].update(parameters)
    manifest = TrackingProfile.load_tracking_manifest()
    document['profile_sha256'] = TrackingProfile.tracking_profile_sha256(document['parameters'], manifest)
    return TrackingProfile.validate_tracking_profile_document(document, manifest)


def source_fixture(directory, case, *, state='complete', analyze=True, profile=None, runtime_snapshot=None):
    metadata = copy.deepcopy(case['metadata'])
    snapshot = SessionContractSnapshot(evaluation(metadata.get('scenario', '实战观察')))
    source = contracts.read_document(ROOT / 'workspace/benchmark/fixtures/result_1.0.0.json')['source']
    raw = profile.encoded() if profile else (ROOT / 'workspace/defaults/profile.template.json').read_bytes()
    profile = contracts.decode_document(raw)
    source.update(profile_document_sha256=contracts.sha256(raw), profile_canonical_sha256=profile['profile_sha256'].lower(),
                  parameter_manifest_sha256=profile['manifest_sha256'].lower())
    source['components']['benchmark'] = source['producer_id']
    if runtime_snapshot is not None:
        source['tracking_config_revision'] = runtime_snapshot['revision']
    streams = snapshot.definition('samples')['streams']
    collection = {'samples_schema_version': '1.0.0', 'stream_ids': [s['stream_id'] for s in streams],
                  'fields': {s['stream_id']: s['fields'] for s in streams}}
    writer = ResultWriter(directory, snapshot, source, collection, raw)
    for stream in streams:
        rows = case['rows'] if stream['stream_id'] == 'metrics' else case['traces'] if stream['stream_id'] == 'tracking_trace' else []
        with writer.path(stream['file']).open('w', encoding='utf-8-sig', newline='') as handle:
            output = csv.DictWriter(handle, fieldnames=stream['fields'], extrasaction='raise')
            output.writeheader(); output.writerows(rows)
    if runtime_snapshot is None:
        writer.write_json('parameter_snapshot.json', {'schema': 'aimer.v1.23.parameter-snapshot.v1', 'status': 'unavailable'})
    else:
        with patch.object(benchmark, '_RESULT_WRITER', writer):
            parameters = benchmark.write_runtime_parameter_artifacts(
                Path(directory), TrackingProfile.load_tracking_manifest().path, runtime_snapshot)
        benchmark.update_tracking_snapshot_metadata(metadata, parameters)
    if analyze:
        writer.analysis = benchmark.analyze_summary(copy.deepcopy(case['rows']), copy.deepcopy(case['traces']), metadata)
    writer.write_json('performance_telemetry.json', benchmark.build_performance_telemetry(case['rows'], metadata))
    metadata['status'] = state
    writer.publish_package(metadata)
    return contracts.read_document(writer.path('run.json'))


def fingerprints(directory):
    return {p.name: contracts.sha256(p.read_bytes()) for p in Path(directory).iterdir() if p.is_file()}


class BenchmarkHistoryTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix='b04-tests-', dir=ROOT / 'build')
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        self.cases = contracts.read_document(ROOT / 'workspace/benchmark/fixtures/metric_golden.json')['cases']

    def verify_output(self, result):
        directory = Path(result['directory'])
        run = contracts.read_document(directory / 'run.json')
        validators = result_tests.schema_validators()
        if validators is not None:
            validators['result'].validate(run)
            validators['package'].validate(contracts.read_document(directory / 'package.json'))
            for stream in SessionContractSnapshot({}).definition('samples')['streams']:
                validators['samples'].validate(contracts.read_document(directory / (stream['file'] + '.meta.json')))
        self.assertEqual(result['result_sha256'], contracts.sha256((directory / 'run.json').read_bytes()))
        self.assertIn(result['result_sha256'], (directory / 'summary.md').read_text(encoding='utf-8'))
        origin = run['legacy_payload']['analysis_provenance']
        self.assertEqual(origin['target_versions'], run['benchmark_versions'])
        for name, record in origin['source_files'].items():
            source = Path(origin['source_root']) / name
            if record is None:
                self.assertFalse(source.exists())
            else:
                self.assertEqual(record, {'sha256': contracts.sha256(source.read_bytes()), 'size': source.stat().st_size})
        return run

    def test_current_axes_preserve_locked_profile_and_report_identity(self):
        manifest = TrackingProfile.load_tracking_manifest()
        for index, parameters in enumerate(AXIS_CASES):
            with self.subTest(parameters=parameters):
                profile = axis_profile(parameters)
                self.assertEqual(len(profile.parameters), 133)
                response = {'ok': True, 'revision': 7, 'manifest_sha256': profile.manifest_sha256,
                            'profile_sha256': profile.profile_sha256, 'parameters': profile.parameters,
                            'locked': True, 'lock': {'session_id': 'axis-fixture', 'owner_pid': 42,
                                'revision': 7, 'manifest_sha256': profile.manifest_sha256,
                                'profile_sha256': profile.profile_sha256}}
                client = Mock()
                client.request_payload.side_effect = lambda request, **_: (
                    {'ok': True, 'locked': False} if request['command'] == 'unlock_tracking_parameters'
                    else copy.deepcopy(response))
                lease = benchmark.TrackingParameterLease(client, 'axis-fixture', manifest, owner_pid=42)
                try:
                    self.assertEqual(lease.acquire()['parameters'], profile.parameters)
                    self.assertEqual(lease.verify()['profile_sha256'], profile.profile_sha256)
                    source = self.root / f'axes-{index}'
                    original = source_fixture(source, self.cases[0], profile=profile,
                                              runtime_snapshot=lease.snapshot_response)
                    snapshot = contracts.read_document(source / 'parameter_snapshot.json')
                    self.assertEqual(snapshot['parameters'], profile.parameters)
                    self.assertEqual(snapshot['profile_sha256'], profile.profile_sha256)
                    self.assertEqual(original['legacy_payload']['tracking_parameter_snapshot']['parameters'], profile.parameters)
                    raw = (source / 'parameter_profile.json').read_bytes()
                    self.assertEqual(contracts.sha256(raw), original['source']['profile_document_sha256'])
                    before = fingerprints(source)
                    for operation in ('migrate-results', 'reanalyze-results'):
                        result = history.execute(operation, source, self.root / 'output',
                            evaluation=evaluation(self.cases[0]['metadata'].get('scenario', '实战观察'))
                                if operation == 'reanalyze-results' else None)
                        run = self.verify_output(result)
                        for key in ('parameter_manifest_sha256', 'profile_document_sha256', 'profile_canonical_sha256'):
                            self.assertEqual(run['source'][key], original['source'][key])
                        self.assertEqual(run['metrics'], original['metrics'])
                        self.assertEqual(run['verdicts'], original['verdicts'])
                        self.assertTrue(all(v['schema_version'] == '1.0.0' for v in run['benchmark_versions'].values()))
                        self.assertEqual((Path(result['directory']) / 'parameter_profile.json').read_bytes(), raw)
                        self.assertEqual(fingerprints(source), before)
                finally:
                    self.assertFalse(lease.release()['locked'])
                self.assertFalse(lease.acquired)
                response['manifest_sha256'] = response['lock']['manifest_sha256'] = '0' * 64
                with self.assertRaisesRegex(RuntimeError, 'hashes are inconsistent'):
                    lease.acquire()
                self.assertFalse(lease.acquired)
                self.assertEqual(client.request_payload.call_args.args[0]['command'], 'unlock_tracking_parameters')

    def test_versioned_migration_preserves_all_recorded_values_and_input_bytes(self):
        for index, case in enumerate(self.cases):
            source = self.root / f'input-{index}'
            original = source_fixture(source, case)
            before = fingerprints(source)
            with patch.object(benchmark, 'analyze_summary', side_effect=AssertionError('migration recomputed metrics')):
                result = history.execute('migrate-results', source, self.root / 'output')
            migrated = self.verify_output(result)
            for key in ('metrics', 'verdicts', 'data_sufficiency', 'diagnostics', 'error', 'evaluation_config'):
                self.assertEqual(migrated[key], original[key])
            self.assertEqual(fingerprints(source), before)
            self.assertEqual(migrated['source']['session_id'], original['source']['session_id'])
            self.assertNotEqual(migrated['source']['producer_id'], original['source']['producer_id'])
            origin = migrated['legacy_payload']['analysis_provenance']
            self.assertFalse(origin['recalculates_metrics'])
            self.assertEqual(origin['analysis_id'], result['analysis_id'])
            self.assertEqual(origin['source_versions'], origin['target_versions'])
            self.assertEqual(migrated['legacy_payload']['component_provenance']['core'], 'source_report_recorded')

    def test_reanalysis_matches_golden_values_and_new_evaluation_identity(self):
        for index, case in enumerate(self.cases):
            source = self.root / f'input-{index}'
            original = source_fixture(source, case)
            before = fingerprints(source)
            selected = evaluation(case['metadata'].get('scenario', '实战观察'))
            result = history.execute('reanalyze-results', source, self.root / 'output', evaluation=selected)
            value = self.verify_output(result)
            self.assertEqual({key: item['value'] for key, item in value['metrics'].items()}, case['expected']['metrics'])
            self.assertEqual(value['verdicts'], case['expected']['verdicts'])
            self.assertEqual(value['evaluation_config']['values'], selected)
            origin = value['legacy_payload']['analysis_provenance']
            self.assertTrue(origin['recalculates_metrics'])
            self.assertEqual(origin['source_session_id'], original['source']['session_id'])
            self.assertEqual(origin['unavailable_metrics'], [])
            self.assertEqual(fingerprints(source), before)

    def test_failed_and_interrupted_migrations_preserve_nulls_and_original_state(self):
        for state in ('failed', 'interrupted'):
            source = self.root / state
            original = source_fixture(source, self.cases[0], state=state, analyze=False)
            before = fingerprints(source)
            migrated = self.verify_output(history.execute('migrate-results', source, self.root / 'output'))
            self.assertEqual(migrated['state'], state)
            for key in ('metrics', 'verdicts', 'data_sufficiency', 'diagnostics', 'error'):
                self.assertEqual(migrated[key], original[key])
            self.assertTrue(all(item['value'] is None for item in migrated['metrics'].values()))
            self.assertEqual(fingerprints(source), before)

    def test_legacy_json_keeps_numbers_nulls_and_unversioned_definition(self):
        source = self.root / 'input'; source.mkdir()
        raw = b'{"version":"v1.23","metrics":{"zero":0,"missing":null,"sentinel":-1,"large":18446744073709551615}}'
        file = source / 'run.json'; file.write_bytes(raw)
        result = history.execute('migrate-results', file, self.root / 'output')
        value = contracts.read_document(Path(result['result']))
        self.assertEqual(value['metrics'], contracts.decode_document(raw)['metrics'])
        self.assertIsNone(value['analysis_provenance']['source_versions'])
        self.assertIsNone(value['analysis_provenance']['target_versions'])
        self.assertEqual((Path(result['directory']) / 'original_result.json').read_bytes(), raw)
        self.assertEqual(file.read_bytes(), raw)

    def test_missing_legacy_streams_are_unavailable(self):
        source = self.root / 'input'
        original = source_fixture(source, self.cases[0])
        legacy = {'status': 'complete', 'scenario': self.cases[0]['metadata'].get('scenario', '实战观察')}
        (source / 'run.json').write_bytes(contracts.canonical(legacy))
        # This isolated source explicitly selects a legacy contract; no input is altered by execute.
        for stream in SessionContractSnapshot({}).definition('samples')['streams']:
            (source / stream['file']).unlink()
        before = fingerprints(source)
        result = history.execute('reanalyze-results', source, self.root / 'output', evaluation=evaluation('实战观察'),
            source_contract='legacy-v1.23-a01', source_identity=original['source'])
        value = self.verify_output(result)
        self.assertTrue(all(item['value'] is None and item['status'] == 'unavailable' for item in value['metrics'].values()))
        self.assertTrue(all(value['verdicts'][key] == 'INCONCLUSIVE' for key in
            ('DATA_SUFFICIENT', 'PERFORMANCE_PASS', 'TRACKING_QUALITY_PASS', 'ACQUISITION_DIAGNOSTIC_ONLY')))
        self.assertEqual(fingerprints(source), before)

    def test_explicit_thresholds_are_isolated_and_recorded(self):
        source = self.root / 'input'; source_fixture(source, self.cases[2])
        selected = evaluation('实战观察')
        selected['thresholds']['control_hz_p5_min'] = 1_000_000
        original_limits = dict(benchmark.PASS_LIMITS)
        first = self.verify_output(history.execute('reanalyze-results', source, self.root / 'output', evaluation=selected))
        second = self.verify_output(history.execute('reanalyze-results', source, self.root / 'output', evaluation=evaluation('实战观察')))
        self.assertEqual(first['metrics'], second['metrics'])
        self.assertNotEqual(first['evaluation_config']['sha256'], second['evaluation_config']['sha256'])
        self.assertEqual(first['evaluation_config']['values'], selected)
        self.assertEqual(first['verdicts']['PERFORMANCE_PASS'], 'FAIL')
        self.assertEqual(second['verdicts']['PERFORMANCE_PASS'], 'PASS')
        self.assertEqual(benchmark.PASS_LIMITS, original_limits)
        self.assertNotEqual(first['legacy_payload']['analysis_provenance']['analysis_id'],
                            second['legacy_payload']['analysis_provenance']['analysis_id'])

    def test_direct_private_cli_has_closed_errors_and_preserves_input(self):
        directory = self.root / 'input'; directory.mkdir()
        source = directory / 'run.json'; source.write_bytes(b'{"metrics":{"zero":0,"missing":null}}')
        command = [sys.executable, '-I', '-B', '-X', 'utf8', str(ROOT / 'workspace/benchmark/BenchmarkHistory.py'),
                   'migrate-results', '--input', str(source), '--output-root', str(self.root / 'output')]
        before = source.read_bytes()
        result = subprocess.run(command, capture_output=True, text=True, encoding='utf-8', timeout=30)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertTrue(Path(json.loads(result.stdout)['result']).is_file())
        failed = subprocess.run([*command, '--metrics-version', '2.0.0'], capture_output=True,
                                text=True, encoding='utf-8', timeout=30)
        self.assertEqual(failed.returncode, 2)
        self.assertEqual(json.loads(failed.stderr)['error'], 'BENCH_HISTORY_METRICS_VERSION')
        self.assertEqual(source.read_bytes(), before)

    def test_legacy_ambiguity_private_state_collision_and_resource_bounds_reject(self):
        source = self.root / 'input'; original = source_fixture(source, self.cases[0])
        (source / 'run.json').write_bytes(contracts.canonical({'status': 'complete', 'metrics': {'zero': 0}}))
        with self.assertRaisesRegex(contracts.ContractError, 'LEGACY_SOURCE_REQUIRED'):
            history.execute('reanalyze-results', source, self.root / 'output', evaluation=evaluation('实战观察'))
        identity = copy.deepcopy(original['source']); identity['parameter_manifest_sha256'] = '0' * 64
        with self.assertRaisesRegex(contracts.ContractError, 'PROFILE'):
            history.execute('reanalyze-results', source, self.root / 'output', evaluation=evaluation('实战观察'),
                source_contract='legacy-v1.23-a01', source_identity=identity)
        (source / 'run.json').write_bytes(b'{"metrics":{"x":0},"auth_\\u0074oken":"secret"}')
        with self.assertRaisesRegex(contracts.ContractError, 'PRIVATE_STATE'):
            history.execute('migrate-results', source, self.root / 'output')
        stream = SessionContractSnapshot({}).stream('metrics')
        definition = SessionContractSnapshot({}).definition('samples')
        with patch.object(history, 'ROW_LIMIT', 1):
            with self.assertRaisesRegex(contracts.ContractError, 'CSV_ROWS'):
                history.csv_records(b'capture_fps\r\n1\r\n2\r\n', stream, definition, [0])
        with self.assertRaisesRegex(contracts.ContractError, 'CSV_FIELDS'):
            history.csv_records(b'capture_fps,capture_fps\r\n1,2\r\n', stream, definition, [0])
        with self.assertRaisesRegex(contracts.ContractError, 'CSV_NUMBER'):
            history.csv_records(b'capture_fps\r\nnan\r\n', stream, definition, [0])
        with self.assertRaisesRegex(contracts.ContractError, 'METRIC_COLLISION'):
            history.flatten_recorded({'a': {'b': 1}, 'a.b': 2})

    def test_large_integer_threshold_and_recorded_metric_have_closed_errors(self):
        source = self.root / 'input'; original = source_fixture(source, self.cases[0])
        selected = evaluation('实战观察'); selected['thresholds']['control_hz_p5_min'] = 10 ** 1000
        configuration = self.root / 'evaluation.json'; configuration.write_bytes(contracts.canonical(selected))
        command = [sys.executable, '-I', '-B', '-X', 'utf8', str(ROOT / 'workspace/benchmark/BenchmarkHistory.py'),
            'reanalyze-results', '--input', str(source), '--output-root', str(self.root / 'output'),
            '--evaluation-config', str(configuration)]
        failed = subprocess.run(command, capture_output=True, text=True, encoding='utf-8', timeout=30)
        self.assertEqual(failed.returncode, 2)
        self.assertEqual(json.loads(failed.stderr)['error'], 'BENCH_HISTORY_EVALUATION_THRESHOLDS')
        original['metrics']['control_hz_p5']['value'] = 10 ** 1000
        (source / 'run.json').write_bytes(contracts.canonical(original))
        (source / 'package.json').unlink()  # Test a valid standalone directory; input mutation is fixture setup only.
        with self.assertRaisesRegex(contracts.ContractError, 'RECORDED_METRIC'):
            history.execute('migrate-results', source, self.root / 'output')

    def test_private_snapshot_with_consistent_hashes_rejects_without_publication(self):
        source = self.root / 'input'; original = source_fixture(source, self.cases[0])
        path = source / 'parameter_snapshot.json'
        path.write_bytes(b'{"schema":"aimer.v1.23.parameter-snapshot.v1","auth_\\u0074oken":"secret"}')
        record = next(item for item in original['artifacts'] if item['path'] == path.name)
        record.update(sha256=contracts.sha256(path.read_bytes()), size=path.stat().st_size)
        (source / 'run.json').write_bytes(contracts.canonical(original))
        package = contracts.read_document(source / 'package.json')
        for item in package['members']:
            if item['path'] in (path.name, 'run.json'):
                file = source / item['path']
                item.update(sha256=contracts.sha256(file.read_bytes()), size=file.stat().st_size)
        (source / 'package.json').write_bytes(contracts.canonical(package))
        before = fingerprints(source)
        with self.assertRaisesRegex(contracts.ContractError, 'PRIVATE_STATE'):
            history.execute('migrate-results', source, self.root / 'output')
        self.assertEqual(fingerprints(source), before)
        self.assertFalse((self.root / 'output').exists())

    def test_input_growth_during_hash_recheck_rejects_with_bounded_read(self):
        source = self.root / 'input'; source.mkdir()
        file = source / 'metrics.csv'; file.write_bytes(b'capture_fps\r\n1\r\n')
        inputs = history.Inputs(source); inputs.read(file.name)
        original_open = Path.open
        def grow_then_open(path, mode='r', *args, **kwargs):
            if path == file and mode == 'rb':
                with original_open(file, 'ab') as handle:
                    handle.write(b'2\r\n')
            return original_open(path, mode, *args, **kwargs)
        with patch.object(Path, 'open', grow_then_open):
            with self.assertRaisesRegex(contracts.ContractError, 'INPUT_CHANGED'):
                inputs.unchanged()

    def test_invalid_versions_configuration_units_timebase_and_input_changes_reject(self):
        source = self.root / 'input'; source_fixture(source, self.cases[0])
        for options, error in (({'metrics_version': '2.0.0'}, 'METRICS_VERSION'),
                ({'evaluation': {}}, 'EVALUATION'),
                ({'evaluation': {'scenario': '实战观察', 'thresholds': {}}}, 'EVALUATION_THRESHOLDS')):
            with self.assertRaisesRegex(contracts.ContractError, error):
                history.execute('reanalyze-results', source, self.root / 'output', **options)
        with self.assertRaisesRegex(contracts.ContractError, 'OUTPUT_OVERLAP'):
            history.execute('migrate-results', source, source / 'output')
        for field in ('unit', 'time_base'):
            run = contracts.read_document(source / 'run.json')
            sidecar_file = source / 'metrics.csv.meta.json'
            original = sidecar_file.read_bytes()
            sidecar = contracts.decode_document(original)
            sidecar['field_descriptions']['elapsed_sec'][field] = 'wrong'
            sidecar_file.write_bytes(contracts.canonical(sidecar))
            record = next(item for item in run['artifacts'] if item['path'] == sidecar_file.name)
            record.update(sha256=contracts.sha256(sidecar_file.read_bytes()), size=sidecar_file.stat().st_size)
            (source / 'run.json').write_bytes(contracts.canonical(run))
            with self.assertRaisesRegex(contracts.ContractError, 'UNITS'):
                history.execute('migrate-results', source, self.root / 'output')
            sidecar_file.write_bytes(original)
            record.update(sha256=contracts.sha256(original), size=len(original))
            (source / 'run.json').write_bytes(contracts.canonical(run))
        with patch.object(history.Inputs, 'unchanged', side_effect=contracts.ContractError('BENCH_HISTORY_INPUT_CHANGED')):
            with self.assertRaisesRegex(contracts.ContractError, 'INPUT_CHANGED'):
                history.execute('migrate-results', source, self.root / 'output')
        self.assertFalse(list((self.root / 'output').glob('*/run.json')))


def create_native_fixtures(directory):
    directory = history.RuntimeContext.checked_absolute(directory)
    history.RuntimeContext.require_unprotected(directory)
    directory.mkdir(parents=True, exist_ok=True)
    index = []
    cases = contracts.read_document(ROOT / 'workspace/benchmark/fixtures/metric_golden.json')['cases']
    with tempfile.TemporaryDirectory(prefix='b04-fixtures-', dir=ROOT / 'build') as temporary:
        for case in cases:
            source = Path(temporary) / case['id']
            source_fixture(source, case)
            before = fingerprints(source)
            for operation in ('migrate-results', 'reanalyze-results'):
                result = history.execute(operation, source, directory,
                    evaluation=evaluation(case['metadata'].get('scenario', '实战观察')) if operation == 'reanalyze-results' else None)
                run = contracts.read_document(Path(result['result']))
                index.append({'name': operation + '-' + case['id'], 'path': result['analysis_id'] + '/analysis_package.zip',
                    'metrics': run['metrics'], 'verdicts': run['verdicts'], 'operation': operation,
                    'analysis_id': result['analysis_id'], 'result_sha256': result['result_sha256'], 'current': True})
                if fingerprints(source) != before:
                    raise AssertionError('Fixture operation changed source')
        for number, parameters in enumerate(AXIS_CASES):
            source = Path(temporary) / f'axes-{number}'
            profile = axis_profile(parameters)
            original = source_fixture(source, cases[0], profile=profile)
            before = fingerprints(source)
            for operation in ('migrate-results', 'reanalyze-results'):
                result = history.execute(operation, source, directory,
                    evaluation=evaluation(cases[0]['metadata'].get('scenario', '实战观察'))
                        if operation == 'reanalyze-results' else None)
                run = contracts.read_document(Path(result['result']))
                if run['metrics'] != original['metrics'] or fingerprints(source) != before:
                    raise AssertionError('Axis profile changed recorded metrics or source')
                index.append({'name': f'{operation}-axes-{number}', 'path': result['analysis_id'] + '/analysis_package.zip',
                    'metrics': run['metrics'], 'verdicts': run['verdicts'], 'operation': operation,
                    'analysis_id': result['analysis_id'], 'result_sha256': result['result_sha256'], 'current': True,
                    'profile_parameters': profile.parameters, 'profile_source': original['source']})
        for state in ('failed', 'interrupted'):
            source = Path(temporary) / state
            original = source_fixture(source, cases[0], state=state, analyze=False)
            before = fingerprints(source)
            result = history.execute('migrate-results', source, directory)
            run = contracts.read_document(Path(result['result']))
            if run['metrics'] != original['metrics'] or fingerprints(source) != before:
                raise AssertionError('Terminal migration changed original values or source')
            index.append({'name': 'migrate-' + state, 'path': result['analysis_id'] + '/analysis_package.zip',
                'metrics': run['metrics'], 'verdicts': run['verdicts'], 'operation': 'migrate-results',
                'analysis_id': result['analysis_id'], 'result_sha256': result['result_sha256'], 'current': True})
        legacy = Path(temporary) / 'legacy.json'
        legacy.write_bytes(b'{"metrics":{"zero":0,"missing":null,"sentinel":-1,"large":18446744073709551615}}')
        result = history.execute('migrate-results', legacy, directory)
        index.append({'name': 'migrate-legacy', 'path': result['analysis_id'] + '/run.json',
            'metrics': contracts.read_document(Path(result['result']))['metrics'], 'current': False})
        source = Path(temporary) / 'missing'
        original = source_fixture(source, cases[0])
        (source / 'run.json').write_bytes(contracts.canonical({'status': 'complete', 'scenario': '实战观察'}))
        for stream in SessionContractSnapshot({}).definition('samples')['streams']:
            (source / stream['file']).unlink()
        result = history.execute('reanalyze-results', source, directory, evaluation=evaluation('实战观察'),
            source_contract='legacy-v1.23-a01', source_identity=original['source'])
        run = contracts.read_document(Path(result['result']))
        index.append({'name': 'reanalyze-missing-legacy', 'path': result['analysis_id'] + '/analysis_package.zip',
            'metrics': run['metrics'], 'verdicts': run['verdicts'], 'operation': 'reanalyze-results',
            'analysis_id': result['analysis_id'], 'result_sha256': result['result_sha256'], 'current': True})
    (directory / 'index.json').write_bytes(contracts.canonical({'cases': index}))
    print(f'B04 native readback fixtures: {len(index)}')


def main():
    parser = argparse.ArgumentParser(add_help=False)
    parser.add_argument('--native-reader-fixtures', type=Path)
    parser.add_argument('--schema-tools', type=Path)
    options, remaining = parser.parse_known_args()
    if options.native_reader_fixtures is not None:
        create_native_fixtures(options.native_reader_fixtures)
    else:
        result_tests.SCHEMA_TOOLS = options.schema_tools
        unittest.main(argv=[sys.argv[0], *remaining])


if __name__ == '__main__':
    main()
