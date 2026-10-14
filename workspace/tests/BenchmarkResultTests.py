"""CPU-only frozen session definitions and structured analysis regression tests."""
from __future__ import annotations

import copy
import csv
import argparse
import hashlib
import json
import io
from pathlib import Path
import shutil
import sys
import tempfile
from types import SimpleNamespace
import unittest
import zipfile
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'workspace/tools'))
sys.path.insert(0, str(ROOT / 'workspace/benchmark'))
import AIMeBenchmark as benchmark
import BenchmarkContracts as contracts
from BenchmarkResult import (SessionContractSnapshot, ResultWriter, OPTIONAL_TRACE_FIELDS,
                             optional_trace_conditions, runtime_conditions_from_status,
                             runtime_conditions_markdown, validate_runtime_metadata)
SCHEMA_TOOLS = None


def schema_validators():
    if SCHEMA_TOOLS is None:
        return None
    sys.path.insert(0, str(SCHEMA_TOOLS))
    from jsonschema import Draft202012Validator
    from referencing import Registry, Resource
    files = [contracts.CONTRACT_ROOT / 'common/1.0.0.json', *contracts.CONTRACT_ROOT.glob('*/1.0.0/schema.json')]
    resources = [contracts.read_document(file) for file in files]
    registry = Registry().with_resources([(value['$id'], Resource.from_contents(value)) for value in resources])
    return {entry['family']: Draft202012Validator(contracts.read_document(contracts.CONTRACT_ROOT / entry['schema_path']),
                registry=registry) for entry in contracts.load_registry()['entries']}


class BenchmarkResultTests(unittest.TestCase):
    def runtime_status_fixture(self):
        return {
            'ok': True, 'auth_token': 'private', 'paused': False, 'running': True,
            'key_tracking_enabled': True, 'key_tracking_revision': 7,
            'hotkey_tracking_trigger': 'MouseRight', 'output_permission_revision': 9,
            'input_backend': {
                'supported': True, 'revision': 3, 'requested_backend': 'windows_standard',
                'active_backend': 'windows_standard', 'stage': 'ready', 'effect': 'api_accepted',
                'error_code': '', 'native_domain': 'none', 'native_value': None, 'event': None,
                'operation': {'private': 'unregistered'},
            },
            'output_permission': {
                'backend_available': True, 'preview_safe': True, 'preview_protection': 'safe',
                'key_tracking_enabled': True, 'trigger_held': False, 'hotkey_recording': False,
                'configuration_applying': False, 'allowed': False, 'phase': 'released',
                'capture_sequence_floor': 50, 'frame_not_before_ms': 100.5,
            },
        }

    def writer_fixture(self, directory):
        snapshot = SessionContractSnapshot({'scenario': 'fixture', 'thresholds': benchmark.PASS_LIMITS})
        source = contracts.read_document(ROOT / 'workspace/benchmark/fixtures/result_1.0.0.json')['source']
        profile = (ROOT / 'docs/baseline/fixtures/default_profile.json').read_bytes()
        source['profile_document_sha256'] = contracts.sha256(profile)
        source['profile_canonical_sha256'] = contracts.decode_document(profile)['profile_sha256'].lower()
        source['components']['benchmark'] = source['producer_id']
        streams = snapshot.definition('samples')['streams']
        collection = {'samples_schema_version': '1.0.0', 'stream_ids': [s['stream_id'] for s in streams],
                      'fields': {s['stream_id']: s['fields'] for s in streams}}
        writer = ResultWriter(Path(directory), snapshot, source, collection, profile)
        for stream in streams:
            with writer.path(stream['file']).open('w', encoding='utf-8-sig', newline='') as handle:
                output = csv.DictWriter(handle, fieldnames=stream['fields'], extrasaction='raise')
                output.writeheader()
        writer.write_json('parameter_snapshot.json', {'schema': 'aimer.v1.23.parameter-snapshot.v1', 'version': 'v1.23'})
        return writer

    def test_runtime_conditions_projection_types_and_legacy(self):
        self.assertIsNone(runtime_conditions_from_status({'ok': True, 'paused': False, 'running': True}))
        validate_runtime_metadata({'status': 'complete'})
        self.assertEqual(runtime_conditions_markdown({'status': 'complete'}), '')
        status = self.runtime_status_fixture()
        status['hotkey_key_tracking_toggle'] = 'F20'
        conditions = runtime_conditions_from_status(status)
        self.assertEqual(conditions['hotkey_key_tracking_toggle'], 'F20')
        self.assertNotIn('auth_token', conditions)
        self.assertNotIn('operation', conditions['input_backend'])
        self.assertEqual(conditions['input_backend']['effect'], 'api_accepted')
        self.assertFalse(conditions['output_permission']['allowed'])
        status['output_permission']['allowed'] = True
        self.assertFalse(conditions['output_permission']['allowed'])
        for path, value in [
            (('key_tracking_enabled',), 1), (('key_tracking_revision',), True),
            (('hotkey_tracking_trigger',), False), (('hotkey_key_tracking_toggle',), False), (('output_permission_revision',), -1),
            (('output_permission_revision',), 1 << 64),
            (('input_backend', 'requested_backend'), 'none'),
            (('input_backend', 'active_backend'), 'unknown'),
            (('input_backend', 'stage'), 'failed'),
            (('input_backend', 'effect'), 'success'),
            (('output_permission', 'allowed'), 'false'),
            (('output_permission', 'preview_protection'), 'unknown'),
            (('output_permission', 'phase'), 'pressed'),
            (('output_permission', 'frame_not_before_ms'), float('nan')),
        ]:
            with self.subTest(path=path, value=value):
                invalid = copy.deepcopy(conditions)
                target = invalid if len(path) == 1 else invalid[path[0]]
                target[path[-1]] = value
                with self.assertRaisesRegex(contracts.ContractError, 'BENCH_RUNTIME_CONDITIONS'):
                    validate_runtime_metadata({'runtime_conditions': invalid})
        with self.assertRaisesRegex(contracts.ContractError, 'BENCH_RUNTIME_CONDITIONS'):
            validate_runtime_metadata({'runtime_conditions': {**conditions, 'auth_token': 'private'}})
        partial = runtime_conditions_from_status({'ok': True, 'key_tracking_enabled': False})
        self.assertEqual(partial, {'key_tracking_enabled': False})
        self.assertIn('unavailable', runtime_conditions_markdown({'runtime_conditions': partial}))
        event = {'event_id': 'input-1', 'module': 'input', 'stage': 'dispatch',
                 'code': 'INPUT_DISPATCH_FAILED', 'native_domain': 'Win32', 'native_value': '5',
                 'state': 'failed', 'result': 'failed', 'backend': 'windows',
                 'parent_event_id': '', 'operation_id': '', 'request_id': '', 'occurrence_count': 1}
        conditions['input_backend']['event'] = event
        validate_runtime_metadata({'runtime_conditions': conditions})
        conditions['input_backend']['event']['backend'] = 'unknown'
        with self.assertRaisesRegex(contracts.ContractError, 'BENCH_RUNTIME_CONDITIONS'):
            validate_runtime_metadata({'runtime_conditions': conditions})

    def test_runtime_conditions_result_report_and_history_read(self):
        import BenchmarkHistory as history
        conditions = runtime_conditions_from_status(self.runtime_status_fixture())
        record = {'session_id': 1, 'record_id': 2, 'sequence_id': 3,
                  'output_permission_revision': 9, 'key_tracking_enabled': True,
                  'trigger_held': False, 'output_allowed': False,
                  'no_output_reason': 'trigger_not_held'}
        metadata = {'status': 'complete', 'runtime_conditions': conditions,
                    'tracking_output_conditions_last': record}
        with tempfile.TemporaryDirectory(prefix='t15-runtime-', dir=ROOT / 'build') as directory:
            writer = self.writer_fixture(directory)
            writer.publish_package(metadata)
            result = contracts.read_document(writer.path('run.json'))
            self.assertEqual(result['legacy_payload']['runtime_conditions'], conditions)
            self.assertEqual(result['legacy_payload']['tracking_output_conditions_last'], record)
            summary = writer.path('summary.md').read_text(encoding='utf-8')
            self.assertIn('"key_tracking_enabled": true', summary)
            self.assertIn('"allowed": false', summary)
            self.assertIn('"effect": "api_accepted"', summary)
            self.assertIn('"active_backend": "windows_standard"', summary)
            with zipfile.ZipFile(writer.path('analysis_package.zip')) as archive:
                self.assertEqual(json.loads(archive.read('run.json'))['legacy_payload']['runtime_conditions'], conditions)
            result['legacy_payload']['runtime_conditions']['key_tracking_enabled'] = 'false'
            class Inputs:
                def read(self, name):
                    if name != 'run.json':
                        raise AssertionError('Invalid runtime metadata must be rejected before reading samples')
                    return contracts.canonical(result)
            with self.assertRaisesRegex(contracts.ContractError, 'BENCH_RUNTIME_CONDITIONS'):
                history.current_input(Inputs(), writer.snapshot)

    def test_optional_output_trace_preserves_frozen_samples(self):
        snapshot = SessionContractSnapshot({})
        record = {'session_id': 1, 'record_id': 2, 'sequence_id': 3,
                  'output_permission_revision': 9, 'key_tracking_enabled': True,
                  'trigger_held': False, 'output_allowed': False,
                  'no_output_reason': 'trigger_not_held', 'selection_candidates': [],
                  'emitted_mouse_x': 0}
        trace_buffer = io.StringIO()
        trace_writer = csv.DictWriter(trace_buffer, fieldnames=snapshot.fields('tracking_trace'), extrasaction='raise')
        selection_writer = csv.DictWriter(io.StringIO(), fieldnames=snapshot.fields('selection_candidates'), extrasaction='raise')
        rows = []
        benchmark.append_trace_records([record], rows, trace_writer, selection_writer)
        self.assertEqual(rows[0]['no_output_reason'], 'trigger_not_held')
        self.assertEqual(rows[0]['emitted_mouse_x'], 0)
        projected = optional_trace_conditions(rows[0])
        self.assertNotIn('emitted_mouse_x', projected)
        self.assertEqual(projected['record_id'], 2)
        self.assertFalse(projected['output_allowed'])
        self.assertEqual(set(projected), set(OPTIONAL_TRACE_FIELDS) | {'session_id', 'record_id', 'sequence_id'})
        self.assertEqual(len(next(csv.reader(io.StringIO(trace_buffer.getvalue())))), len(snapshot.fields('tracking_trace')))
        self.assertIsNone(optional_trace_conditions({'record_id': 4, 'emitted_mouse_x': 0}))
        for field, value in [('output_permission_revision', True), ('key_tracking_enabled', 1),
                             ('trigger_held', 'false'), ('output_allowed', 0), ('no_output_reason', None)]:
            with self.subTest(field=field):
                with self.assertRaisesRegex(contracts.ContractError, 'BENCH_RUNTIME_CONDITIONS'):
                    benchmark.append_trace_records([{**record, field: value}], [], trace_writer, selection_writer)
        with self.assertRaises(ValueError):
            benchmark.append_trace_records([{**record, 'future_unregistered': 1}], [], trace_writer, selection_writer)

    def test_finalization_keeps_bounded_last_permission_snapshot(self):
        metadata = {'runtime_conditions': runtime_conditions_from_status(self.runtime_status_fixture())}
        first = {'record_id': 1, 'output_permission_revision': 9, 'output_allowed': False,
                 'no_output_reason': 'trigger_not_held'}
        last = {'record_id': 2, 'output_permission_revision': 10, 'output_allowed': True,
                'no_output_reason': ''}
        with patch.object(benchmark, '_RESULT_WRITER', None), \
             patch.object(benchmark, 'write_json_atomic'), \
             patch.object(benchmark, 'write_tracking_episodes'), \
             patch.object(benchmark, 'build_tracking_episodes', return_value=[]), \
             patch.object(benchmark, 'build_performance_telemetry', return_value={}), \
             patch.object(benchmark, 'analyze_summary', return_value=SimpleNamespace(markdown='fixture')), \
             patch.object(benchmark, 'write_text_atomic') as write_text:
            self.assertTrue(benchmark.finalize_run(Path('fixture'), [], [first, last], [], metadata, 'complete'))
        self.assertEqual(metadata['tracking_output_conditions_last'], last)
        self.assertIn('"output_allowed": true', write_text.call_args.args[1])
        self.assertEqual(metadata['status'], 'complete')

    def test_offline_report_reads_legacy_and_versioned_runtime_metadata(self):
        conditions = runtime_conditions_from_status(self.runtime_status_fixture())
        legacy = {'scenario': 'fixture', 'runtime_conditions': conditions}
        documents = [legacy, {'schema': 'aime.benchmark.result', 'schema_version': '1.0.0',
                              'legacy_payload': legacy}]
        with tempfile.TemporaryDirectory(prefix='t15-offline-', dir=ROOT / 'build') as directory:
            source = Path(directory) / 'source'
            source.mkdir()
            for index, document in enumerate(documents):
                (source / 'run.json').write_bytes(contracts.canonical(document))
                with patch.object(benchmark, 'load_csv_records', return_value=[]), \
                     patch.object(benchmark, 'write_csv_records'), \
                     patch.object(benchmark, 'write_json_atomic'), \
                     patch.object(benchmark, 'write_text_atomic'), \
                     patch.object(benchmark, 'finalize_run', return_value=True) as finalize, \
                     patch.object(benchmark, 'create_analysis_package'):
                    self.assertTrue(benchmark.regenerate_offline_report(source, Path(directory) / str(index), 'fixture'))
                self.assertEqual(finalize.call_args.args[4]['runtime_conditions'], conditions)
                self.assertNotIn('legacy_payload', finalize.call_args.args[4])

    def test_versioned_package_roundtrip_and_hash_order(self):
        validators = schema_validators()
        cases = contracts.read_document(ROOT / 'workspace/benchmark/fixtures/metric_golden.json')['cases']
        for case in cases:
            with tempfile.TemporaryDirectory(prefix='b02-package-', dir=ROOT / 'build') as directory:
                writer = self.writer_fixture(directory)
                metadata = copy.deepcopy(case['metadata'])
                metadata['status'] = 'collecting'
                initial = writer.publish_run(metadata)
                self.assertEqual(initial['state'], 'collecting')
                self.assertTrue(all(item['sha256'] is None for item in initial['artifacts']))
                self.assertEqual(len(initial['metrics']), 79)
                writer.analysis = benchmark.analyze_summary(copy.deepcopy(case['rows']), copy.deepcopy(case['traces']), metadata)
                writer.write_json('performance_telemetry.json', benchmark.build_performance_telemetry(case['rows'], metadata))
                metadata['status'] = 'complete'
                artifact = writer.publish_package(metadata)
                self.assertEqual(artifact['member_count'], 20)
                run = contracts.read_document(writer.path('run.json'))
                package = contracts.read_document(writer.path('package.json'))
                self.assertEqual({key: item['value'] for key, item in run['metrics'].items()}, case['expected']['metrics'])
                self.assertEqual(run['source'], package['source'])
                self.assertEqual(run['benchmark_versions'], package['benchmark_versions'])
                self.assertEqual(len(package['members']), 19)
                self.assertNotIn('summary.md', {item['path'] for item in run['artifacts']})
                self.assertNotIn('run.json', {item['path'] for item in run['artifacts']})
                run_hash = contracts.sha256(writer.path('run.json').read_bytes())
                self.assertIn(run_hash, writer.path('summary.md').read_text(encoding='utf-8'))
                for stream in writer.snapshot.definition('samples')['streams']:
                    sidecar = contracts.read_document(writer.path(stream['file'] + '.meta.json'))
                    self.assertEqual(sidecar['benchmark_versions'], run['benchmark_versions'])
                    self.assertEqual(sidecar['source'], run['source'])
                    self.assertEqual(sidecar['csv_sha256'], contracts.sha256(writer.path(stream['file']).read_bytes()))
                    self.assertEqual(sidecar['state'], 'complete')
                    if validators:
                        validators['samples'].validate(sidecar)
                with zipfile.ZipFile(artifact['path']) as archive:
                    self.assertEqual(set(archive.namelist()), {'package.json', *(item['path'] for item in package['members'])})
                    for member in package['members']:
                        raw = archive.read(member['path'])
                        self.assertEqual(len(raw), member['size'])
                        self.assertEqual(contracts.sha256(raw), member['sha256'])
                    self.assertEqual(archive.read('package.json'), writer.path('package.json').read_bytes())
                if validators:
                    validators['result'].validate(run)
                    validators['package'].validate(package)
                with self.assertRaisesRegex(contracts.ContractError, 'BENCH_RESULT_PUBLISHED'):
                    writer.publish_run(metadata)

    def test_failed_and_cancelled_outputs_preserve_source_and_versions(self):
        validators = schema_validators()
        for state in ('failed', 'interrupted'):
            with tempfile.TemporaryDirectory(prefix='b02-terminal-', dir=ROOT / 'build') as directory:
                writer = self.writer_fixture(directory)
                result = writer.publish_run({'status': 'collecting'})
                metadata = {'status': state, 'end_reason': 'fixture_stop', 'report_error': 'fixture error'}
                writer.publish_package(metadata)
                final = contracts.read_document(writer.path('run.json'))
                self.assertEqual(final['state'], state)
                self.assertEqual(final['benchmark_versions'], result['benchmark_versions'])
                self.assertEqual(final['source'], result['source'])
                self.assertTrue(all(value['value'] is None and value['status'] == 'unavailable' for value in final['metrics'].values()))
                self.assertEqual({key: final['legacy_payload'][key] for key in metadata}, metadata)
                self.assertEqual(contracts.sha256(writer.path('parameter_profile.json').read_bytes()), final['source']['profile_document_sha256'])
                if validators:
                    validators['result'].validate(final)
                    validators['package'].validate(contracts.read_document(writer.path('package.json')))

    def test_corrupted_member_columns_and_write_failure_reject_publication(self):
        with tempfile.TemporaryDirectory(prefix='b02-rejection-', dir=ROOT / 'build') as directory:
            writer = self.writer_fixture(directory)
            writer.path('metrics.csv').write_text('unexpected\n', encoding='utf-8')
            with self.assertRaisesRegex(contracts.ContractError, 'BENCH_CSV_COLUMNS'):
                writer.publish_package({'status': 'complete'})
            self.assertFalse(writer.path('analysis_package.zip').exists())
            with patch('BenchmarkResult.os.replace', side_effect=OSError('disk full')):
                with self.assertRaisesRegex(OSError, 'disk full'):
                    writer.write_json('run.json', {'status': 'failed'})
            self.assertFalse(list(Path(directory).glob('.*.tmp')))
    def test_structured_analysis_matches_all_golden_cases(self):
        cases = contracts.read_document(ROOT / 'workspace/benchmark/fixtures/metric_golden.json')['cases']
        snapshot = SessionContractSnapshot({'scenario': 'fixture'})
        for case in cases:
            with self.subTest(case=case['id']):
                metadata = copy.deepcopy(case['metadata'])
                analysis = benchmark.analyze_summary(copy.deepcopy(case['rows']), copy.deepcopy(case['traces']), metadata)
                self.assertEqual(analysis.metrics, case['expected']['metrics'])
                self.assertEqual(analysis.verdicts, case['expected']['verdicts'])
                self.assertEqual(analysis.data_sufficiency, case['expected']['data_sufficiency'])
                typed = snapshot.metric_values(analysis)
                self.assertEqual({key: item['value'] for key, item in typed.items()}, analysis.metrics)
                self.assertTrue(all(item['valid_sample_count'] is None for item in typed.values()))
                metadata['verdicts'].clear()
                self.assertEqual(analysis.verdicts, case['expected']['verdicts'])
                # Markdown comes from the same analysis invocation and is only a display artifact.
                self.assertIsInstance(analysis.markdown, str)
                self.assertIn('AIMe', analysis.markdown)

    def test_definitions_and_evaluation_are_frozen_and_detached(self):
        with tempfile.TemporaryDirectory(prefix='b02-definitions-', dir=ROOT / 'build') as name:
            folder = Path(name)
            self.assertTrue(folder.resolve().is_relative_to((ROOT / 'build').resolve()))
            root = folder / 'contracts'
            shutil.copytree(contracts.CONTRACT_ROOT, root)
            values = {'threshold': 2.0, 'scenario': '实战观察', 'options': {'enabled': True}}
            snapshot = SessionContractSnapshot(values, root=root)
            expected = snapshot.definition_bytes('metrics_spec')
            expected_eval = snapshot.evaluation
            values['options']['enabled'] = False
            detached = snapshot.evaluation
            detached['values']['options']['enabled'] = False
            self.assertEqual(snapshot.evaluation, expected_eval)
            self.assertEqual(contracts.sha256(expected_eval['canonical_json'].encode()), expected_eval['sha256'])
            self.assertEqual(json.loads(expected_eval['canonical_json']), expected_eval['values'])
            definition = root / 'metrics_spec/1.0.0/definition.json'
            definition.write_bytes(expected + b'\n')
            self.assertEqual(snapshot.definition_bytes('metrics_spec'), expected)
            with self.assertRaisesRegex(contracts.ContractError, 'BENCH_DEFINITION_CHANGED'):
                SessionContractSnapshot({}, root=root)
            versions = snapshot.versions
            versions['result']['schema_version'] = '2.0.0'
            self.assertEqual(snapshot.versions['result']['schema_version'], '1.0.0')

    def test_collection_capability_checks_and_strict_csv_adapters(self):
        snapshot = SessionContractSnapshot({})
        trace = set(snapshot.fields('tracking_trace')) - set(benchmark.enrich_trace_record({}))
        raw = set(snapshot.fields('raw_input_trace')) - set(benchmark.align_raw_input_record({}))
        capabilities = {'ok': True, 'schema': 'aime.v2.benchmark-collection.v1', 'fields': {
            'status': list(benchmark.STATUS_FIELDS), 'tracking_trace': sorted(trace | {'selection_candidates'}),
            'raw_input_trace': sorted(raw),
            'acquisition_trace': sorted(set(snapshot.fields('acquisition_trace')) | benchmark.ACQUISITION_TRANSPORT_FIELDS),
            'selection_candidates': sorted(set(snapshot.fields('selection_candidates')) - trace)}}
        benchmark.verify_collection_capabilities(snapshot, capabilities)
        extended = copy.deepcopy(capabilities)
        extended['fields']['tracking_trace'].extend(OPTIONAL_TRACE_FIELDS)
        benchmark.verify_collection_capabilities(snapshot, extended)
        for stream in capabilities['fields']:
            broken = copy.deepcopy(capabilities)
            broken['fields'][stream] = []
            with self.assertRaises(RuntimeError):
                benchmark.verify_collection_capabilities(snapshot, broken)
        broken = copy.deepcopy(capabilities)
        broken['fields']['tracking_trace'].append('future_unregistered')
        with self.assertRaises(RuntimeError):
            benchmark.verify_collection_capabilities(snapshot, broken)
        with tempfile.TemporaryDirectory(prefix='b02-fields-', dir=ROOT / 'build') as name:
            writer = self.writer_fixture(name)
            with patch.object(benchmark, '_RESULT_WRITER', writer):
                record = {field: '' for field in capabilities['fields']['acquisition_trace']}
                self.assertEqual(set(benchmark.acquisition_csv_record(record)), set(snapshot.fields('acquisition_trace')))
                with self.assertRaisesRegex(contracts.ContractError, 'BENCH_SAMPLE_UNREGISTERED_FIELD'):
                    benchmark.acquisition_csv_record({**record, 'future_unregistered': 1})
                with self.assertRaises(ValueError):
                    benchmark.write_csv_records(writer.path('metrics.csv'), snapshot.fields('metrics'), [{'future_unregistered': 1}])
                trace_output = csv.DictWriter(io.StringIO(), fieldnames=snapshot.fields('tracking_trace'), extrasaction='raise')
                selection_output = csv.DictWriter(io.StringIO(), fieldnames=snapshot.fields('selection_candidates'), extrasaction='raise')
                with self.assertRaisesRegex(contracts.ContractError, 'BENCH_SAMPLE_UNREGISTERED_FIELD'):
                    benchmark.append_trace_records([{'selection_candidates': [{'future_unregistered': 1}]}], [],
                                                   trace_output, selection_output)

    def test_failed_republication_and_frozen_source(self):
        with tempfile.TemporaryDirectory(prefix='b02-frozen-', dir=ROOT / 'build') as name:
            writer = self.writer_fixture(name)
            versions = writer.snapshot.versions
            source = writer.source
            writer.publish_package({'status': 'complete'})
            raw = writer.path('analysis_package.zip').read_bytes()
            with patch.object(benchmark, '_RESULT_WRITER', writer):
                benchmark.write_text_atomic(writer.path('summary.md'), 'intermediate failure render')
                self.assertEqual(writer.path('analysis_package.zip').read_bytes(), raw)
                benchmark.write_json_atomic(writer.path('run.json'), {'status': 'failed', 'end_reason': 'session_publish_error'})
            self.assertFalse(writer.path('analysis_package.zip').exists())
            writer.publish_package({'status': 'failed', 'end_reason': 'session_publish_error'})
            final = contracts.read_document(writer.path('run.json'))
            self.assertEqual(final['source'], source)
            self.assertEqual(final['benchmark_versions'], versions)
            self.assertEqual(final['state'], 'failed')
            self.assertIn(contracts.sha256(writer.path('run.json').read_bytes()), writer.path('summary.md').read_text())

    def test_unknown_sample_fields_and_unavailable_metrics(self):
        snapshot = SessionContractSnapshot({})
        for stream in snapshot.definition('samples')['streams']:
            snapshot.validate_record(stream['stream_id'], {field: '' for field in stream['fields']})
            with self.assertRaisesRegex(contracts.ContractError, 'BENCH_SAMPLE_UNREGISTERED_FIELD'):
                snapshot.validate_record(stream['stream_id'], {'unregistered': 1})
        typed = snapshot.metric_values(None)
        self.assertEqual(len(typed), 79)
        self.assertTrue(all(item['status'] == 'unavailable' and item['value'] is None for item in typed.values()))
        with self.assertRaisesRegex(contracts.ContractError, 'BENCH_METRIC_SAMPLE_COUNT'):
            snapshot.metric_values(None, valid_sample_counts={'capture_fps_avg': True})
        with self.assertRaises(contracts.ContractError):
            SessionContractSnapshot({'invalid': float('nan')})


if __name__ == '__main__':
    parser = argparse.ArgumentParser(add_help=False)
    parser.add_argument('--schema-tools', type=Path)
    options, remaining = parser.parse_known_args()
    SCHEMA_TOOLS = options.schema_tools
    unittest.main(argv=[sys.argv[0], *remaining])
