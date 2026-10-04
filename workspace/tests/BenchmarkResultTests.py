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
import unittest
import zipfile
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'workspace/tools'))
sys.path.insert(0, str(ROOT / 'workspace/benchmark'))
import AIMeBenchmark as benchmark
import BenchmarkContracts as contracts
from BenchmarkResult import SessionContractSnapshot, ResultWriter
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
