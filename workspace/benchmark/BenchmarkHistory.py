# Required Notice: Copyright (c) 2026 AIMe
# Full license: PolyForm Noncommercial License 1.0.0
# Complete license text located at workspace/LICENSE
# https://polyformproject.org/licenses/noncommercial/1.0.0
"""Explicit, bounded historical format adapters and trusted offline reanalysis."""
from __future__ import annotations

import argparse
import copy
import csv
from decimal import Decimal, InvalidOperation
import hashlib
import io
import json
import math
import os
from pathlib import Path
import sys
import tempfile
from types import FunctionType
import uuid

if __name__ == '__main__':
    sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
    sys.path.insert(0, str(Path(__file__).resolve().parent))

import AIMeBenchmark as benchmark
import BenchmarkContracts as contracts
from BenchmarkResult import (ResultWriter, SessionContractSnapshot, require, require_public_document,
                             validate_runtime_metadata, validate_source)
import RuntimeContext
import TrackingProfile
import WorkerBootstrap

INPUT_LIMIT = 64 * 1024 * 1024
ROW_LIMIT = 100_000


class Inputs:
    """Capture selected regular files and recheck their identities before publication."""
    def __init__(self, root):
        self.root = RuntimeContext.checked_absolute(root)
        require(self.root.is_dir(), 'BENCH_HISTORY_INPUT_DIRECTORY')
        self.records = {}
        self.total = 0

    def read(self, name, *, optional=False):
        require(isinstance(name, str) and Path(name).name == name and name not in ('.', '..'), 'BENCH_HISTORY_INPUT_PATH')
        path = RuntimeContext.checked_absolute(self.root / name)
        if optional and not path.exists():
            require(name not in self.records or self.records[name] is None, 'BENCH_HISTORY_INPUT_CHANGED')
            self.records[name] = None
            return None
        require(path.is_file() and path.stat().st_nlink == 1, 'BENCH_HISTORY_INPUT_FILE')
        limit = contracts.DOCUMENT_LIMIT if name.endswith(('.json', '.md')) else INPUT_LIMIT
        size = path.stat().st_size
        require(0 <= size <= limit, 'BENCH_HISTORY_INPUT_SIZE')
        with path.open('rb') as handle:
            raw = handle.read(limit + 1)
        require(len(raw) == size, 'BENCH_HISTORY_INPUT_CHANGED')
        if name.endswith('.json'):
            require_public_document(contracts.decode_document(raw), 'BENCH_HISTORY_PRIVATE_STATE')
        self.total += len(raw) if name not in self.records else 0
        require(self.total <= INPUT_LIMIT, 'BENCH_HISTORY_INPUT_TOTAL')
        record = {'sha256': contracts.sha256(raw), 'size': len(raw)}
        if name in self.records:
            require(self.records[name] == record, 'BENCH_HISTORY_INPUT_CHANGED')
        self.records[name] = record
        return raw

    def unchanged(self):
        for name, expected in self.records.items():
            path = RuntimeContext.checked_absolute(self.root / name)
            if expected is None:
                require(not path.exists(), 'BENCH_HISTORY_INPUT_CHANGED')
                continue
            require(path.is_file() and path.stat().st_nlink == 1 and path.stat().st_size == expected['size'],
                    'BENCH_HISTORY_INPUT_CHANGED')
            with path.open('rb') as handle:
                digest = hashlib.sha256()
                remaining = expected['size']
                while remaining:
                    block = handle.read(min(65536, remaining))
                    require(bool(block), 'BENCH_HISTORY_INPUT_CHANGED')
                    digest.update(block)
                    remaining -= len(block)
                require(not handle.read(1), 'BENCH_HISTORY_INPUT_CHANGED')
                actual = digest.hexdigest()
            require(actual == expected['sha256'], 'BENCH_HISTORY_INPUT_CHANGED')


def producer_snapshot():
    root = Path(WorkerBootstrap.__file__).resolve().parents[1]
    files = {}
    for name in sorted(WorkerBootstrap.FILES):
        path = RuntimeContext.checked_absolute(root / name)
        require(path.is_file() and path.stat().st_nlink == 1, 'BENCH_HISTORY_PRODUCER_FILE')
        with path.open('rb') as handle:
            raw = handle.read(contracts.DOCUMENT_LIMIT + 1)
        require(0 < len(raw) <= contracts.DOCUMENT_LIMIT, 'BENCH_HISTORY_PRODUCER_SIZE')
        files[name] = contracts.sha256(raw)
    return {'producer_id': contracts.sha256(contracts.canonical(files)), 'files': files}


def flatten_recorded(document, prefix='', output=None):
    output = {} if output is None else output
    for key, value in document.items():
        require(len(prefix.encode('utf-8')) + len(key.encode('utf-8')) + (1 if prefix else 0) <= 256,
                'BENCH_METRIC_ID')
        name = prefix + '.' + key if prefix else key
        if isinstance(value, dict):
            flatten_recorded(value, name, output)
        elif value is None or type(value) in (int, float):
            require(name not in output, 'BENCH_HISTORY_METRIC_COLLISION')
            require(len(output) < 4096 and (value is None or (-(1 << 63) <= value < (1 << 64)
                    if type(value) is int else math.isfinite(value))), 'BENCH_METRIC_COUNT_NUMBER')
            output[name] = value
    return output


def current_input(inputs, snapshot):
    run_raw = inputs.read('run.json')
    run = contracts.decode_document(run_raw)
    require(run.get('schema') == contracts.FAMILIES['result'] and run.get('schema_version') == '1.0.0',
            'BENCH_HISTORY_RESULT_VERSION')
    contracts.validate_versions(run.get('benchmark_versions'), contracts.load_registry())
    require(run['benchmark_versions'] == snapshot.versions, 'BENCH_HISTORY_SOURCE_VERSION')
    validate_source(run.get('source'))
    require(run.get('state') in ('complete', 'interrupted', 'failed'), 'BENCH_HISTORY_NOT_FINAL')
    require(isinstance(run.get('legacy_payload'), dict), 'BENCH_HISTORY_RECORDED_RESULT')
    validate_runtime_metadata(run['legacy_payload'])
    require(all(isinstance(run.get(key), dict) for key in ('metrics', 'verdicts', 'data_sufficiency', 'diagnostics'))
            and 'error' in run, 'BENCH_HISTORY_RECORDED_RESULT')
    evaluation = run.get('evaluation_config')
    require(isinstance(evaluation, dict) and isinstance(evaluation.get('canonical_json'), str)
            and contracts.sha256(evaluation['canonical_json'].encode('utf-8')) == evaluation.get('sha256')
            and contracts.decode_document(evaluation['canonical_json'].encode('utf-8')) == evaluation.get('values'),
            'BENCH_EVALUATION_HASH')
    files = {'run.json': run_raw}
    roles = {item['path']: item for item in snapshot.definition('package')['members']}
    artifacts = run.get('artifacts')
    require(isinstance(artifacts, list) and len(artifacts) == len(roles) - 2, 'BENCH_HISTORY_ARTIFACTS')
    seen = set()
    for artifact in artifacts:
        require(isinstance(artifact, dict), 'BENCH_HISTORY_ARTIFACTS')
        name = artifact.get('path')
        require(isinstance(name, str) and name in roles and name not in ('run.json', 'summary.md') and name not in seen
                and artifact.get('role') == roles[name]['role'], 'BENCH_HISTORY_ARTIFACTS')
        seen.add(name)
        raw = inputs.read(name)
        require(inputs.records[name] == {'sha256': artifact.get('sha256'), 'size': artifact.get('size')},
                'BENCH_HISTORY_ARTIFACT_HASH')
        files[name] = raw
    for family in ('samples', 'metrics_spec'):
        name = 'samples_spec.json' if family == 'samples' else 'metrics_spec.json'
        require(files[name] == snapshot.definition_bytes(family), 'BENCH_HISTORY_DEFINITION')
    collection = run.get('collection')
    require(collection == {'samples_schema_version': '1.0.0',
        'stream_ids': [s['stream_id'] for s in snapshot.definition('samples')['streams']],
        'fields': {s['stream_id']: s['fields'] for s in snapshot.definition('samples')['streams']}}, 'BENCH_HISTORY_COLLECTION')
    for stream in snapshot.definition('samples')['streams']:
        name = stream['file']
        sidecar = contracts.decode_document(files[name + '.meta.json'])
        require(sidecar.get('schema') == contracts.FAMILIES['samples'] and sidecar.get('schema_version') == '1.0.0'
                and sidecar.get('benchmark_versions') == run['benchmark_versions'] and sidecar.get('source') == run['source']
                and sidecar.get('fields') == stream['fields'] and sidecar.get('stream_id') == stream['stream_id']
                and sidecar.get('file') == name and sidecar.get('state') == run['state']
                and sidecar.get('csv_sha256') == inputs.records[name]['sha256']
                and sidecar.get('csv_size') == inputs.records[name]['size'], 'BENCH_HISTORY_SIDECAR')
        descriptions = sidecar.get('field_descriptions')
        require(isinstance(descriptions, dict), 'BENCH_HISTORY_UNITS')
        for field in stream['fields']:
            expected = snapshot.definition('samples')['fields'][field]
            actual = descriptions.get(field)
            require(isinstance(actual, dict) and actual.get('unit') == expected['unit']
                    and actual.get('time_base') == expected['time_base'] and actual.get('type') == expected['type'],
                    'BENCH_HISTORY_UNITS')
    package_raw = inputs.read('package.json', optional=True)
    if package_raw is not None:
        package = contracts.decode_document(package_raw)
        require(package.get('schema') == contracts.FAMILIES['package'] and package.get('schema_version') == '1.0.0'
                and package.get('benchmark_versions') == run['benchmark_versions'] and package.get('source') == run['source']
                and package.get('state') == run['state'], 'BENCH_HISTORY_PACKAGE')
        members = package.get('members')
        require(isinstance(members, list) and len(members) == len(roles), 'BENCH_HISTORY_PACKAGE')
        declared = set()
        for member in members:
            require(isinstance(member, dict), 'BENCH_HISTORY_PACKAGE')
            name = member.get('path')
            require(isinstance(name, str) and name in roles and name not in declared and member.get('role') == roles[name]['role']
                    and member.get('schema') == roles[name]['schema'], 'BENCH_HISTORY_PACKAGE')
            declared.add(name)
            if name not in files:
                files[name] = inputs.read(name)
            require(inputs.records[name] == {'sha256': member.get('sha256'), 'size': member.get('size')},
                    'BENCH_HISTORY_PACKAGE_HASH')
    profile = TrackingProfile.validate_tracking_profile_document(contracts.decode_document(files['parameter_profile.json']),
                TrackingProfile.load_tracking_manifest())
    require(contracts.sha256(files['parameter_profile.json']) == run['source']['profile_document_sha256']
            and profile.profile_sha256.lower() == run['source']['profile_canonical_sha256']
            and profile.manifest_sha256.lower() == run['source']['parameter_manifest_sha256'], 'BENCH_HISTORY_PROFILE')
    performance = contracts.decode_document(files['performance_telemetry.json'])
    require(performance.get('source') == run['source'] and performance.get('benchmark_versions') == run['benchmark_versions']
            and performance.get('collection') == collection, 'BENCH_HISTORY_PERFORMANCE')
    return run, files


def csv_records(raw, stream, definition, budget):
    if raw is None:
        return [], set(), None
    require(len(raw) <= INPUT_LIMIT, 'BENCH_HISTORY_INPUT_SIZE')
    try:
        reader = csv.DictReader(io.StringIO(raw.decode('utf-8-sig'), newline=''), strict=True)
        fields = reader.fieldnames
        require(isinstance(fields, list) and len(fields) == len(set(fields)) and not set(fields) - set(stream['fields']),
                'BENCH_HISTORY_CSV_FIELDS')
        rows = []
        for row in reader:
            budget[0] += 1
            require(budget[0] <= ROW_LIMIT and None not in row and None not in row.values(), 'BENCH_HISTORY_CSV_ROWS')
            converted = {}
            for name, value in row.items():
                require(len(value.encode('utf-8')) <= 4096, 'BENCH_HISTORY_CSV_CELL')
                kind = definition['fields'][name]['type']
                if value == '':
                    continue
                if kind == 'string':
                    converted[name] = value
                elif kind == 'boolean':
                    require(value.casefold() in ('true', 'false', '1', '0'), 'BENCH_HISTORY_CSV_BOOLEAN')
                    converted[name] = value.casefold() in ('true', '1')
                elif kind == 'integer':
                    try:
                        number = Decimal(value)
                    except InvalidOperation as error:
                        raise contracts.ContractError('BENCH_HISTORY_CSV_INTEGER') from error
                    require(number.is_finite() and -(1 << 63) <= number < (1 << 64)
                            and number == number.to_integral_value(), 'BENCH_HISTORY_CSV_INTEGER')
                    converted[name] = int(number)
                else:
                    try:
                        number = float(value)
                    except ValueError as error:
                        raise contracts.ContractError('BENCH_HISTORY_CSV_NUMBER') from error
                    require(math.isfinite(number), 'BENCH_HISTORY_CSV_NUMBER')
                    converted[name] = number
            rows.append(converted)
        return rows, set(fields), raw
    except (UnicodeError, csv.Error) as error:
        raise contracts.ContractError('BENCH_HISTORY_CSV_ENCODING') from error


def evaluation_scope(evaluation):
    """Bind explicit thresholds to trusted functions without changing live worker globals."""
    require(isinstance(evaluation, dict) and set(evaluation) == {'scenario', 'thresholds'}
            and isinstance(evaluation['scenario'], str) and 0 < len(evaluation['scenario']) <= 256,
            'BENCH_HISTORY_EVALUATION')
    thresholds = evaluation['thresholds']
    require(isinstance(thresholds, dict) and set(thresholds) == set(benchmark.PASS_LIMITS)
            and all((type(value) is int and 0 <= value < (1 << 64)
                     or type(value) is float and math.isfinite(value) and value >= 0)
                    for value in thresholds.values()), 'BENCH_HISTORY_EVALUATION_THRESHOLDS')
    require(all(thresholds[key] <= 1 for key in thresholds if 'ratio' in key or key == 'mailbox_overwrite_rate_max'),
            'BENCH_HISTORY_EVALUATION_THRESHOLDS')
    scope = dict(benchmark.__dict__)
    scope['PASS_LIMITS'] = copy.deepcopy(thresholds)
    for name in ('build_performance_telemetry', 'build_summary', 'analyze_summary'):
        original = getattr(benchmark, name)
        bound = FunctionType(original.__code__, scope, original.__name__, original.__defaults__, original.__closure__)
        bound.__kwdefaults__ = original.__kwdefaults__
        scope[name] = bound
    return scope


def analysis_markdown(metrics, verdicts, evaluation, unavailable):
    text = '# Benchmark 重新分析\n\n'
    text += '本次评价配置：`' + contracts.canonical(evaluation).decode('utf-8').replace('`', '\\u0060') + '`\n\n'
    if unavailable:
        text += '缺少必需采集字段的指标标为不可用。\n\n'
    text += '\n'.join('- ' + key + ': ' + value for key, value in verdicts.items())
    text += '\n\n| metric_id | 计算值 | 单位 | 数据状态 |\n| --- | --- | --- | --- |\n'
    text += '\n'.join('| ' + name + ' | ' + ('—' if item['value'] is None else str(item['value']))
        + ' | ' + item['unit'] + ' | ' + item['status'] + ' |' for name, item in metrics.items()) + '\n'
    return text


def provenance(operation, adapter, inputs, producer, analysis_id, source_versions, target_versions, **extra):
    return {'schema': 'aime.benchmark.analysis-provenance.v1', 'operation': operation, 'adapter_id': adapter,
        'analysis_id': analysis_id, 'adapter_producer_id': producer['producer_id'], 'producer_files': producer['files'],
        'source_root': str(inputs.root), 'source_files': copy.deepcopy(inputs.records),
        'source_versions': source_versions, 'target_versions': target_versions,
        'recalculates_metrics': operation == 'reanalyze-results', 'conversion_losses': [], **extra}


def execute(operation, source, output_root, *, evaluation=None, metrics_version='1.0.0', source_contract=None,
            source_identity=None, context=None, producer=None):
    require(operation in ('migrate-results', 'reanalyze-results'), 'BENCH_HISTORY_OPERATION')
    require(operation != 'migrate-results' or evaluation is None, 'BENCH_HISTORY_MIGRATION_EVALUATION')
    require(metrics_version == '1.0.0', 'BENCH_HISTORY_METRICS_VERSION')
    source = RuntimeContext.checked_absolute(source)
    inputs = Inputs(source if source.is_dir() else source.parent)
    output_root = RuntimeContext.checked_absolute(output_root)
    RuntimeContext.require_unprotected(output_root)
    require(not RuntimeContext.within(output_root, inputs.root), 'BENCH_HISTORY_OUTPUT_OVERLAP')
    if context is not None:
        RuntimeContext.require_writable(context, output_root)
        require(RuntimeContext.within(output_root, context['paths']['benchmark_root']), 'BENCH_OUTPUT_DOMAIN')
    initial_producer = producer_snapshot() if producer is None else {'producer_id': producer, 'files': {}}
    require(isinstance(initial_producer['producer_id'], str) and len(initial_producer['producer_id']) == 64
            and all(char in '0123456789abcdef' for char in initial_producer['producer_id']), 'BENCH_SOURCE_PRODUCER')
    analysis_id = str(uuid.uuid4())
    snapshot = SessionContractSnapshot(evaluation if evaluation is not None else {})
    document_raw = inputs.read('run.json' if source.is_dir() else source.name)
    document = contracts.decode_document(document_raw)
    require_public_document(document, 'BENCH_HISTORY_PRIVATE_STATE')
    current = document.get('schema') == contracts.FAMILIES['result']
    if current:
        require(source.is_dir() or source.name == 'run.json', 'BENCH_HISTORY_INPUT_PATH')
        require(source_contract is None and source_identity is None, 'BENCH_HISTORY_SOURCE_OPTIONS')
        run, files = current_input(inputs, snapshot)
    else:
        require(document.get('schema') in (None, 'aimer.v1.16.performance.v1') and 'benchmark_versions' not in document,
                'BENCH_HISTORY_SOURCE_VERSION')
        run, files = document, {}
    output_root.mkdir(parents=True, exist_ok=True)
    target = RuntimeContext.checked_absolute(output_root / analysis_id)
    with tempfile.TemporaryDirectory(prefix='.history-', dir=output_root) as temporary:
        stage = RuntimeContext.checked_absolute(Path(temporary) / 'analysis')
        require(RuntimeContext.within(stage, output_root), 'BENCH_HISTORY_OUTPUT_OVERLAP')
        stage.mkdir()
        if operation == 'migrate-results' and not current:
            require(source_contract is None and source_identity is None, 'BENCH_HISTORY_SOURCE_OPTIONS')
            recorded = run.get('metrics') if run.get('schema') is None else run
            require(isinstance(recorded, dict), 'BENCH_HISTORY_RECORDED_METRICS')
            metrics = flatten_recorded(recorded, 'performance' if run.get('schema') else '')
            require(bool(metrics), 'BENCH_HISTORY_RECORDED_METRICS')
            evidence = contracts.classify_legacy(document_raw, contracts.load_registry())
            origin = provenance(operation, 'legacy-json-to-legacy-run.v1', inputs, initial_producer, analysis_id, None, None,
                legacy_evidence=evidence, source_schema=run.get('schema'), target_format='unversioned-history-run',
                non_numeric_fields='retained in original_result.json')
            normalized = {'metrics': metrics, 'analysis_provenance': origin}
            if run.get('version') == 'v1.23':
                normalized['version'] = 'v1.23'
            (stage / 'original_result.json').write_bytes(document_raw)
            (stage / 'run.json').write_bytes(contracts.canonical(normalized))
            contracts.decode_document((stage / 'run.json').read_bytes())
        else:
            if not current:
                require(operation == 'reanalyze-results' and source.is_dir()
                        and source_contract == 'legacy-v1.23-a01' and isinstance(source_identity, dict),
                        'BENCH_HISTORY_LEGACY_SOURCE_REQUIRED')
                validate_source(source_identity)
                run = {'source': source_identity, 'legacy_payload': document, 'state': 'complete', 'benchmark_versions': None}
                require(document.get('status') in ('complete', 'interrupted', 'failed'), 'BENCH_HISTORY_NOT_FINAL')
                run['state'] = document['status']
                for name in ('parameter_profile.json', 'parameter_snapshot.json'):
                    files[name] = inputs.read(name)
                require(contracts.sha256(files['parameter_profile.json']) == source_identity['profile_document_sha256'],
                        'BENCH_HISTORY_PROFILE')
                profile = TrackingProfile.validate_tracking_profile_document(contracts.decode_document(files['parameter_profile.json']),
                    TrackingProfile.load_tracking_manifest())
                require(profile.profile_sha256.lower() == source_identity['profile_canonical_sha256']
                        and profile.manifest_sha256.lower() == source_identity['parameter_manifest_sha256'],
                        'BENCH_HISTORY_PROFILE')
            selected_source = copy.deepcopy(run['source'])
            selected_source['producer_id'] = initial_producer['producer_id']
            selected_source['components']['benchmark'] = initial_producer['producer_id']
            definition = snapshot.definition('samples')
            collection = {'samples_schema_version': '1.0.0', 'stream_ids': [s['stream_id'] for s in definition['streams']],
                          'fields': {s['stream_id']: s['fields'] for s in definition['streams']}}
            metadata = copy.deepcopy(run['legacy_payload'])
            metadata['status'] = run['state']
            analysis = None
            recorded_result = run if operation == 'migrate-results' else None
            parsed, available, budget = {}, {}, [0]
            for stream in definition['streams']:
                name = stream['file']
                raw = files.get(name) if current else inputs.read(name, optional=True)
                if operation == 'migrate-results':
                    require(next(csv.reader(io.StringIO(raw.decode('utf-8-sig'), newline='')), None) == stream['fields'],
                            'BENCH_HISTORY_CSV_FIELDS')
                    continue
                rows, fields, raw = csv_records(raw, stream, definition, budget)
                if current:
                    require(next(csv.reader(io.StringIO(raw.decode('utf-8-sig'), newline='')), None) == stream['fields'],
                            'BENCH_HISTORY_CSV_FIELDS')
                parsed[stream['stream_id']], available[stream['stream_id']] = rows, fields
                if raw is not None and fields == set(stream['fields']):
                    files[name] = raw
                else:
                    text = io.StringIO(newline='')
                    writer = csv.DictWriter(text, fieldnames=stream['fields'], extrasaction='raise', lineterminator='\r\n')
                    writer.writeheader(); writer.writerows(rows)
                    files[name] = b'\xef\xbb\xbf' + text.getvalue().encode('utf-8')
            if operation == 'reanalyze-results':
                scope = evaluation_scope(evaluation)
                metadata.update(scenario=evaluation['scenario'], scenario_kind=benchmark.classify_scenario(evaluation['scenario']))
                performance = scope['build_performance_telemetry'](parsed['metrics'], metadata)
                analysis = scope['analyze_summary'](parsed['metrics'], parsed['tracking_trace'], metadata, performance,
                    parsed['acquisition_trace'], parsed['tracking_episodes'] or None)
                metrics = snapshot.metric_values(analysis)
                unavailable = []
                for item in snapshot.definition('metrics_spec')['metrics']:
                    if any((source['stream_id'] == 'performance_telemetry'
                            and available.get('metrics', set()) != set(snapshot.fields('metrics')))
                            or (source['stream_id'] != 'performance_telemetry'
                            and not set(source['fields']) <= available.get(source['stream_id'], set())) for source in item['sources']):
                        metrics[item['metric_id']].update(value=None, status='unavailable', valid_sample_count=None)
                        unavailable.append(item['metric_id'])
                verdicts, sufficiency = copy.deepcopy(analysis.verdicts), copy.deepcopy(analysis.data_sufficiency)
                for item in snapshot.definition('metrics_spec')['metrics']:
                    if item['metric_id'] not in unavailable:
                        continue
                    streams = {source['stream_id'] for source in item['sources']}
                    domains = set()
                    if streams & {'metrics', 'performance_telemetry'}:
                        domains.add('performance')
                    if streams & {'tracking_trace', 'tracking_episodes', 'selection_candidates', 'raw_input_trace'}:
                        domains.add('tracking')
                    if 'acquisition_trace' in streams:
                        domains.add('acquisition_diagnostic')
                    for domain in domains:
                        sufficiency[domain] = False
                        key = {'performance': 'PERFORMANCE_PASS', 'tracking': 'TRACKING_QUALITY_PASS',
                               'acquisition_diagnostic': 'ACQUISITION_DIAGNOSTIC_ONLY'}[domain]
                        verdicts[key] = 'INCONCLUSIVE'
                        verdicts['DATA_SUFFICIENT'] = 'INCONCLUSIVE'
                recorded_result = {'metrics': metrics, 'verdicts': verdicts,
                    'data_sufficiency': sufficiency, 'diagnostics': analysis.diagnostics, 'error': None}
                analysis = benchmark.BenchmarkAnalysis(analysis.metrics, verdicts, sufficiency, analysis.diagnostics,
                    analysis_markdown(metrics, verdicts, evaluation, unavailable))
                metadata.update(verdicts=verdicts, data_sufficiency=sufficiency)
                metadata['status'] = 'complete'
                files['performance_telemetry.json'] = contracts.canonical(performance)
            else:
                snapshot = SessionContractSnapshot(run['evaluation_config']['values'])
                unavailable = []
                summary = files.get('summary.md')
                analysis = benchmark.BenchmarkAnalysis({}, run['verdicts'], run['data_sufficiency'], run['diagnostics'],
                    summary.decode('utf-8-sig') if summary is not None else '# Benchmark\n\n已保留原指标与判定。\n')
            origin = provenance(operation, 'result-1.0.0-preserve.v1' if operation == 'migrate-results' else 'samples-a01-to-metrics-1.0.0.v1',
                inputs, initial_producer, analysis_id, run['benchmark_versions'], snapshot.versions,
                source_session_id=run['source']['session_id'], source_evaluation_config=run.get('evaluation_config'),
                source_state=run['state'],
                target_evaluation_config=snapshot.evaluation, unavailable_metrics=unavailable,
                source_identity_evidence='recorded_result' if current else 'operator_supplied', source_samples_contract=source_contract)
            metadata['analysis_provenance'] = origin
            writer = ResultWriter(stage, snapshot, selected_source, collection, files['parameter_profile.json'],
                recorded_result=recorded_result, component_provenance={
                    'core': 'source_report_recorded' if current else 'operator_supplied',
                    'desktop': 'source_report_recorded' if current else 'operator_supplied',
                    'benchmark': 'offline_analysis_producer'})
            for stream in definition['streams']:
                writer.write_bytes(stream['file'], files[stream['file']])
            writer.write_bytes('parameter_snapshot.json', files['parameter_snapshot.json'])
            if 'performance_telemetry.json' in files:
                writer.write_bytes('performance_telemetry.json', files['performance_telemetry.json'])
            writer.analysis = analysis
            writer.publish_package(metadata)
        inputs.unchanged()
        if producer is None:
            require(producer_snapshot() == initial_producer, 'BENCH_HISTORY_PRODUCER_CHANGED')
        os.rename(stage, target)
    return {'operation': operation, 'analysis_id': analysis_id, 'directory': str(target),
            'result': str(target / 'run.json'), 'result_sha256': contracts.sha256((target / 'run.json').read_bytes())}


def main(arguments=None, *, context=None, producer=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('operation', choices=('migrate-results', 'reanalyze-results'))
    parser.add_argument('--input', required=True, type=Path, help='Final run directory or original recorded legacy JSON')
    parser.add_argument('--output-root', required=True, type=Path, help='New analysis directories; cannot overlap the source')
    parser.add_argument('--metrics-version', default='1.0.0')
    parser.add_argument('--evaluation-config', type=Path, help='Explicit scenario and complete finite nonnegative threshold values')
    parser.add_argument('--source-samples-contract', choices=('legacy-v1.23-a01',))
    parser.add_argument('--source-identity', type=Path, help='Explicit recorded source identities for legacy reanalysis')
    args = parser.parse_args(arguments)
    try:
        evaluation = contracts.read_document(args.evaluation_config) if args.evaluation_config else None
        identity = contracts.read_document(args.source_identity) if args.source_identity else None
        result = execute(args.operation, args.input, args.output_root, evaluation=evaluation,
            metrics_version=args.metrics_version, source_contract=args.source_samples_contract, source_identity=identity,
            context=context, producer=producer)
        print(json.dumps(result, ensure_ascii=False))
        return 0
    except (OSError, ValueError, csv.Error) as error:
        print(json.dumps({'error': str(error)}, ensure_ascii=False), file=sys.stderr)
        return 2


if __name__ == '__main__':
    raise SystemExit(main())
