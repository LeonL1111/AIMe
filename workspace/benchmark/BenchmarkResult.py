# Required Notice: Copyright (c) 2026 AIMe
# Full license: PolyForm Noncommercial License 1.0.0
# Complete license text located at workspace/LICENSE
# https://polyformproject.org/licenses/noncommercial/1.0.0
"""Immutable per-session Benchmark definitions and structured metric values."""
from __future__ import annotations

import json
import csv
import hashlib
import math
import os
from pathlib import Path
import re
import uuid
import zipfile

import BenchmarkContracts as contracts
import RuntimeContext


def require(condition, code):
    if not condition:
        raise contracts.ContractError(code)


_BACKENDS = ('none', 'logitech', 'windows_standard')
_NATIVE_DOMAINS = ('none', 'Win32', 'NTSTATUS', 'HRESULT', 'IbInputSimulator',
                   'QFileDevice', 'ExitStatus', 'Socket')
_INPUT_EVENT_FIELDS = {
    'event_id': str, 'module': ('core', 'input', 'capture', 'hotkey', 'configuration',
                              'voice', 'control', 'desktop', 'detection', 'diagnostic'),
    'stage': ('launch', 'load', 'initialize', 'self-test', 'connect', 'switch-backend',
              'dispatch', 'verify', 'monitor', 'apply', 'capture', 'detect', 'pause',
              'resume', 'shutdown', 'playback', 'read', 'save', 'export'),
    'code': str, 'native_domain': _NATIVE_DOMAINS, 'native_value': (str, type(None)),
    'state': ('failed', 'degraded', 'unavailable', 'rejected', 'ready', 'paused', 'stopped'),
    'result': ('failed', 'rejected', 'inconclusive', 'succeeded', 'cancelled', 'timed-out'),
    'backend': ('none', 'logitech', 'windows'), 'parent_event_id': str,
    'operation_id': str, 'request_id': str, 'occurrence_count': int,
}
RUNTIME_CONDITION_FIELDS = {
    'key_tracking_enabled': bool, 'key_tracking_revision': int, 'hotkey_tracking_trigger': str,
    'hotkey_key_tracking_toggle': str,
    'paused': bool, 'running': bool, 'output_permission_revision': int,
    'input_backend': {
        'supported': bool, 'revision': int,
        'requested_backend': ('logitech', 'windows_standard'), 'active_backend': _BACKENDS,
        'stage': ('ready', 'unavailable', 'switching', 'verifying'),
        'effect': ('unverified', 'api_accepted', 'desktop_observed', 'not_observed', 'inconclusive'),
        'error_code': str, 'native_domain': _NATIVE_DOMAINS, 'native_value': (str, type(None)),
        'event': _INPUT_EVENT_FIELDS,
    },
    'output_permission': {
        'backend_available': bool, 'preview_safe': bool,
        'preview_protection': ('safe', 'dragging', 'overlap', 'capture_unknown'),
        'key_tracking_enabled': bool, 'trigger_held': bool, 'hotkey_recording': bool,
        'configuration_applying': bool, 'allowed': bool,
        'phase': ('waiting_release', 'released', 'held'),
        'capture_sequence_floor': int, 'frame_not_before_ms': (int, float),
    },
}
OPTIONAL_TRACE_FIELDS = {
    'output_permission_revision': int, 'key_tracking_enabled': bool, 'trigger_held': bool,
    'output_allowed': bool, 'no_output_reason': str,
}


def _validate_runtime_fields(value, fields):
    require(isinstance(value, dict) and not set(value) - set(fields), 'BENCH_RUNTIME_CONDITIONS')
    for key, item in value.items():
        expected = fields[key]
        if isinstance(expected, dict):
            if key == 'event' and item is None:
                continue
            _validate_runtime_fields(item, expected)
        elif isinstance(expected, tuple):
            if all(isinstance(kind, type) for kind in expected):
                require(type(item) in expected, 'BENCH_RUNTIME_CONDITIONS')
            else:
                require(type(item) is str and item in expected, 'BENCH_RUNTIME_CONDITIONS')
        else:
            require(type(item) is expected, 'BENCH_RUNTIME_CONDITIONS')
        if type(item) in (int, float):
            require(0 <= item < (1 << 64) and (type(item) is int or math.isfinite(item)), 'BENCH_RUNTIME_CONDITIONS')
        if isinstance(item, str):
            require(len(item) <= 256 and '\x00' not in item, 'BENCH_RUNTIME_CONDITIONS')


def validate_runtime_metadata(metadata):
    """Old metadata stays valid; new condition fields have a bounded, strict wire format."""
    require(isinstance(metadata, dict), 'BENCH_RUNTIME_CONDITIONS')
    if 'runtime_conditions' in metadata:
        _validate_runtime_fields(metadata['runtime_conditions'], RUNTIME_CONDITION_FIELDS)
    if 'tracking_output_conditions_last' in metadata:
        record = metadata['tracking_output_conditions_last']
        fields = {**OPTIONAL_TRACE_FIELDS, 'session_id': int, 'record_id': int, 'sequence_id': int}
        _validate_runtime_fields(record, fields)
        require(bool(set(record) & set(OPTIONAL_TRACE_FIELDS)), 'BENCH_RUNTIME_CONDITIONS')


def runtime_conditions_from_status(status):
    """Project only fields actually supplied by get_status; never infer a legacy Core's mode."""
    def project(value, fields):
        require(isinstance(value, dict), 'BENCH_RUNTIME_CONDITIONS')
        return {key: project(item, fields[key]) if isinstance(fields[key], dict) and item is not None else item
                for key, item in value.items() if key in fields}
    conditions = project(status, RUNTIME_CONDITION_FIELDS)
    # paused/running exist in old Core and do not imply support for the new conditions.
    if not set(conditions) - {'paused', 'running'}:
        return None
    _validate_runtime_fields(conditions, RUNTIME_CONDITION_FIELDS)
    return json.loads(contracts.canonical(conditions))


def optional_trace_conditions(record):
    conditions = {key: value for key, value in record.items() if key in OPTIONAL_TRACE_FIELDS}
    if not conditions:
        return None
    fields = {**OPTIONAL_TRACE_FIELDS, 'session_id': int, 'record_id': int, 'sequence_id': int}
    conditions.update({key: record[key] for key in ('session_id', 'record_id', 'sequence_id') if key in record})
    _validate_runtime_fields(conditions, fields)
    return conditions


def runtime_conditions_markdown(metadata):
    validate_runtime_metadata(metadata)
    conditions = metadata.get('runtime_conditions')
    last = metadata.get('tracking_output_conditions_last')
    if conditions is None and last is None:
        return ''
    text = '\n\n## 运行条件\n\n缺失字段表示 unavailable。\n'
    for label, value in (('采集前 Core 状态', conditions), ('末条 Trace 输出许可', last)):
        if value is not None:
            text += ('\n' + label + '：\n\n```json\n'
                     + json.dumps(value, ensure_ascii=False, sort_keys=True, indent=2) + '\n```\n')
    return text


def require_public_document(document, code='BENCH_RESULT_SECRET', secrets=()):
    """Check decoded JSON so escaped keys and values cannot conceal private state."""
    if isinstance(document, dict):
        require(not any(key.casefold() in ('auth_token', 'access_token', 'authorization', 'api_key')
                        for key in document), code)
        for value in document.values():
            require_public_document(value, code, secrets)
    elif isinstance(document, list):
        for value in document:
            require_public_document(value, code, secrets)
    elif isinstance(document, str):
        require(not any(token in document for token in secrets if token), code)


class SessionContractSnapshot:
    """Capture all four published bundles once; return detached views to callers."""
    def __init__(self, evaluation_values, *, root=None):
        root = Path(root) if root is not None else contracts.CONTRACT_ROOT
        registry = contracts.load_registry(root)
        versions = contracts.version_references(registry)
        self._versions = contracts.canonical(versions)
        self._definitions = {}
        for family in contracts.FAMILIES:
            entry = next(item for item in registry['entries']
                         if item['family'] == family and item['schema_version'] == versions[family]['schema_version'])
            definition = root / entry['definition_path']
            with definition.open('rb') as stream:
                raw = stream.read(contracts.DOCUMENT_LIMIT + 1)
            # Verify the bytes retained here, independently of the earlier registry read.
            record = next(item for item in entry['files'] if item['path'] == entry['definition_path'])
            require(contracts.sha256(raw) == record['sha256'], 'BENCH_SNAPSHOT_CHANGED')
            contracts.decode_document(raw)
            self._definitions[family] = raw
        require(isinstance(evaluation_values, dict), 'BENCH_EVALUATION_OBJECT')
        canonical = contracts.canonical(evaluation_values)
        require(len(canonical) <= contracts.DOCUMENT_LIMIT, 'BENCH_EVALUATION_SIZE')
        contracts.decode_document(canonical)
        self._evaluation = contracts.canonical({'values': json.loads(canonical),
            'canonical_json': canonical.decode('utf-8'), 'sha256': contracts.sha256(canonical)})

    @property
    def versions(self):
        return json.loads(self._versions)

    @property
    def evaluation(self):
        return json.loads(self._evaluation)

    def definition_bytes(self, family):
        require(family in self._definitions, 'BENCH_FAMILY')
        return self._definitions[family]

    def definition(self, family):
        return contracts.decode_document(self.definition_bytes(family))

    def stream(self, stream_id):
        matches = [item for item in self.definition('samples')['streams'] if item['stream_id'] == stream_id]
        require(len(matches) == 1, 'BENCH_STREAM_UNSUPPORTED')
        return matches[0]

    def fields(self, stream_id):
        return self.stream(stream_id)['fields']

    def validate_record(self, stream_id, record):
        require(isinstance(record, dict), 'BENCH_SAMPLE_OBJECT')
        require(not set(record) - set(self.fields(stream_id)), 'BENCH_SAMPLE_UNREGISTERED_FIELD')

    def metric_values(self, analysis, *, valid_sample_counts=None):
        definitions = self.definition('metrics_spec')['metrics']
        expected = {item['metric_id'] for item in definitions}
        if analysis is None:
            values, sufficiency = {}, {}
        else:
            values, sufficiency = analysis.metrics, analysis.data_sufficiency
            require(set(values) == expected, 'BENCH_METRIC_CATALOG')
        counts = {} if valid_sample_counts is None else valid_sample_counts
        require(isinstance(counts, dict) and not set(counts) - expected, 'BENCH_METRIC_SAMPLE_COUNT')
        result = {}
        for item in definitions:
            metric_id = item['metric_id']
            value = values.get(metric_id)
            count = counts.get(metric_id)
            require(count is None or type(count) is int and count >= 0, 'BENCH_METRIC_SAMPLE_COUNT')
            if analysis is None:
                status = 'unavailable'
            else:
                require(type(value) in (int, float) and math.isfinite(value), 'BENCH_METRIC_NUMBER')
                stream_ids = {source['stream_id'] for source in item['sources']}
                domains = set()
                if stream_ids & {'metrics', 'performance_telemetry'}:
                    domains.add('performance')
                if stream_ids & {'tracking_trace', 'tracking_episodes', 'selection_candidates', 'raw_input_trace'}:
                    domains.add('tracking')
                if 'acquisition_trace' in stream_ids:
                    domains.add('acquisition_diagnostic')
                status = 'available' if domains and all(sufficiency.get(domain) is True for domain in domains) else 'insufficient'
            result[metric_id] = {'value': value, 'status': status, 'unit': item['unit'],
                                 'valid_sample_count': count}
        return result


def validate_source(source):
    keys = {'application_id', 'app_version', 'mode', 'artifact_origin', 'workspace_id', 'release_id',
            'build_id', 'components', 'producer_id', 'instance_id', 'session_id', 'algorithm_revision',
            'model_sha256', 'model_contract_sha256', 'parameter_manifest_sha256',
            'profile_document_sha256', 'profile_canonical_sha256', 'tracking_config_revision'}
    require(isinstance(source, dict) and set(source) == keys, 'BENCH_SOURCE_FIELDS')
    require(source['application_id'] == 'AIMe2' and isinstance(source['app_version'], str)
            and source['app_version'] and source['mode'] in ('dev', 'test', 'release')
            and source['artifact_origin'] in ('dev', 'candidate'), 'BENCH_SOURCE_IDENTITY')
    for key in ('workspace_id', 'instance_id', 'session_id'):
        value = source[key]
        require(isinstance(value, str), 'BENCH_SOURCE_UUID')
        try:
            parsed = uuid.UUID(value)
        except ValueError as error:
            raise contracts.ContractError('BENCH_SOURCE_UUID') from error
        require(str(parsed) == value and parsed.int != 0, 'BENCH_SOURCE_UUID')
    require(source['release_id'] is None or isinstance(source['release_id'], str), 'BENCH_SOURCE_RELEASE')
    require(isinstance(source['algorithm_revision'], str) and source['algorithm_revision'], 'BENCH_SOURCE_ALGORITHM')
    require(type(source['tracking_config_revision']) is int and 0 <= source['tracking_config_revision'] < (1 << 64),
            'BENCH_SOURCE_REVISION')
    hashes = [source[key] for key in keys if key.endswith('_sha256') or key in ('build_id', 'producer_id')]
    components = source['components']
    require(isinstance(components, dict) and set(components) == {'core', 'desktop', 'benchmark'}, 'BENCH_SOURCE_COMPONENTS')
    hashes.extend(components.values())
    require(all(isinstance(value, str) and re.fullmatch('[0-9a-f]{64}', value) for value in hashes), 'BENCH_SOURCE_HASH')
    require(components['benchmark'] == source['producer_id'], 'BENCH_SOURCE_PRODUCER')


class ResultWriter:
    """Publish one session's supported flat result layout with an acyclic hash graph."""
    def __init__(self, directory, snapshot, source, collection, profile_bytes, *, context=None, secrets=(), core_capabilities=None,
                 recorded_result=None, component_provenance=None):
        self.directory = RuntimeContext.checked_absolute(directory)
        RuntimeContext.require_unprotected(self.directory)
        self.context = context
        if context is not None:
            RuntimeContext.require_writable(context, self.directory)
            require(RuntimeContext.within(self.directory, context['paths']['benchmark_root']), 'BENCH_OUTPUT_DOMAIN')
        validate_source(source)
        self.snapshot = snapshot
        self._source = contracts.canonical(source)
        self._collection = contracts.canonical(collection)
        require(collection.get('samples_schema_version') == snapshot.versions['samples']['schema_version']
                and set(collection.get('stream_ids', [])) == {s['stream_id'] for s in snapshot.definition('samples')['streams']}
                and collection.get('fields') == {s['stream_id']: s['fields'] for s in snapshot.definition('samples')['streams']},
                'BENCH_COLLECTION_CAPABILITY')
        require(isinstance(profile_bytes, bytes) and contracts.sha256(profile_bytes) == source['profile_document_sha256'],
                'BENCH_PROFILE_DOCUMENT')
        profile = contracts.decode_document(profile_bytes)
        require(profile.get('schema') == 'aimer.v1.23.tracking-profile.v1'
                and str(profile.get('profile_sha256', '')).lower() == source['profile_canonical_sha256'], 'BENCH_PROFILE_CANONICAL')
        self.profile_bytes = profile_bytes
        self.secrets = tuple(secrets)
        self.analysis = None
        self._core_capabilities = contracts.canonical(core_capabilities or {})
        self._recorded_result = None
        if recorded_result is not None:
            require(isinstance(recorded_result, dict), 'BENCH_RECORDED_RESULT')
            definitions = {item['metric_id']: item for item in snapshot.definition('metrics_spec')['metrics']}
            metrics = recorded_result.get('metrics')
            require(isinstance(metrics, dict) and set(metrics) == set(definitions), 'BENCH_METRIC_CATALOG')
            for name, item in metrics.items():
                require(isinstance(item, dict) and set(item) == {'value', 'status', 'unit', 'valid_sample_count'},
                        'BENCH_RECORDED_METRIC')
                value, status, count = item['value'], item['status'], item['valid_sample_count']
                require(status in ('available', 'insufficient', 'unavailable')
                        and ((status == 'unavailable' and value is None)
                             or (status != 'unavailable' and
                                 (type(value) is int and -(1 << 63) <= value < (1 << 64)
                                  or type(value) is float and math.isfinite(value)))),
                        'BENCH_RECORDED_METRIC')
                require(item['unit'] == definitions[name]['unit'] and (count is None or type(count) is int and count >= 0),
                        'BENCH_RECORDED_METRIC')
            for key in ('verdicts', 'data_sufficiency', 'diagnostics'):
                require(isinstance(recorded_result.get(key), dict), 'BENCH_RECORDED_RESULT')
            require(all(value in ('PASS', 'FAIL', 'INCONCLUSIVE', 'AVAILABLE')
                        for value in recorded_result['verdicts'].values()), 'BENCH_RECORDED_VERDICT')
            require('error' in recorded_result and (recorded_result['error'] is None or isinstance(recorded_result['error'], dict)),
                    'BENCH_RECORDED_RESULT')
            self._recorded_result = contracts.canonical({key: recorded_result[key]
                for key in ('metrics', 'verdicts', 'data_sufficiency', 'diagnostics', 'error')})
        provenance = component_provenance if component_provenance is not None else {
            'core': 'authenticated_instance', 'benchmark': 'frozen_producer', 'desktop': 'context_build_snapshot'}
        require(isinstance(provenance, dict) and set(provenance) == {'core', 'benchmark', 'desktop'}
                and all(isinstance(value, str) and 0 < len(value) <= 128 for value in provenance.values()), 'BENCH_COMPONENT_PROVENANCE')
        self._component_provenance = contracts.canonical(provenance)
        self._published = False
        self.directory.mkdir(parents=True, exist_ok=True)
        self.write_bytes('samples_spec.json', snapshot.definition_bytes('samples'))
        self.write_bytes('metrics_spec.json', snapshot.definition_bytes('metrics_spec'))
        self.write_bytes('parameter_profile.json', profile_bytes)

    @property
    def source(self):
        return json.loads(self._source)

    @property
    def collection(self):
        return json.loads(self._collection)

    def path(self, name):
        require(isinstance(name, str) and Path(name).name == name and name not in ('.', '..'), 'BENCH_OUTPUT_PATH')
        path = RuntimeContext.checked_absolute(self.directory / name)
        RuntimeContext.require_unprotected(path)
        if self.context is not None:
            RuntimeContext.require_writable(self.context, path)
        return path

    def write_bytes(self, name, content):
        path = self.path(name)
        require(not self._published, 'BENCH_RESULT_PUBLISHED')
        require(isinstance(content, bytes) and not any(token.encode() in content for token in self.secrets if token),
                'BENCH_RESULT_SECRET')
        if name.endswith('.json'):
            require_public_document(contracts.decode_document(content), secrets=self.secrets)
        temporary = self.path('.' + name + '.' + uuid.uuid4().hex + '.tmp')
        try:
            with temporary.open('xb') as stream:
                stream.write(content)
                stream.flush()
                os.fsync(stream.fileno())
            os.replace(temporary, path)
        finally:
            if temporary.exists():
                temporary.unlink()

    def write_json(self, name, value):
        self.write_bytes(name, contracts.canonical(value))

    def file_record(self, name):
        path = self.path(name)
        limits = self.snapshot.definition('package')['limits']
        size = path.stat().st_size
        require(not name.endswith('.json') or size <= contracts.DOCUMENT_LIMIT, 'BENCH_JSON_SIZE')
        limit = limits['total_bytes'] if name == 'analysis_package.zip' else limits['member_bytes']
        require(path.is_file() and size <= limit and path.stat().st_nlink == 1, 'BENCH_MEMBER_SIZE_LINK')
        digest = hashlib.sha256()
        with path.open('rb') as stream:
            for block in iter(lambda: stream.read(1024 * 1024), b''):
                digest.update(block)
        return {'sha256': digest.hexdigest(), 'size': size}

    def csv_metadata(self, state, *, final=False):
        definition = self.snapshot.definition('samples')
        for stream in definition['streams']:
            name = stream['file']
            if final:
                with self.path(name).open('r', encoding='utf-8-sig', newline='') as handle:
                    require(next(csv.reader(handle), None) == stream['fields'], 'BENCH_CSV_COLUMNS')
                record = self.file_record(name)
            else:
                record = {'sha256': None, 'size': None}
            self.write_json(name + '.meta.json', {'schema': contracts.FAMILIES['samples'], 'schema_version': '1.0.0',
                'document_kind': 'csv-meta', 'benchmark_versions': self.snapshot.versions, 'source': self.source,
                'stream_id': stream['stream_id'], 'file': name, 'fields': stream['fields'],
                'field_descriptions': {field: definition['fields'][field] for field in stream['fields']},
                'state': state, 'csv_sha256': record['sha256'], 'csv_size': record['size']})

    @staticmethod
    def state(metadata):
        state = metadata.get('status')
        return state if state in ('finalizing', 'complete', 'interrupted', 'failed') else 'collecting'

    def publish_run(self, metadata, *, final=False):
        validate_runtime_metadata(metadata)
        state = self.state(metadata)
        if self._published:
            require(state == 'failed', 'BENCH_RESULT_PUBLISHED')
            self._published = False
            for name in ('package.json', 'analysis_package.zip'):
                self.path(name).unlink(missing_ok=True)
        self.csv_metadata(state if final else ('finalizing' if state != 'collecting' else 'collecting'), final=final)
        members = self.snapshot.definition('package')['members']
        artifacts = []
        for member in members:
            # Derived artifacts never feed back into the authoritative run hash.
            if member['path'] in ('run.json', 'summary.md'):
                continue
            record = self.file_record(member['path']) if final else {'sha256': None, 'size': None}
            artifacts.append({'path': member['path'], 'role': member['role'], **record})
        metadata = dict(metadata)
        metadata['collection_preflight'] = json.loads(self._core_capabilities)
        metadata['component_provenance'] = json.loads(self._component_provenance)
        analysis = self.analysis
        result = {'schema': contracts.FAMILIES['result'], 'schema_version': '1.0.0',
            'benchmark_versions': self.snapshot.versions, 'source': self.source,
            'evaluation_config': self.snapshot.evaluation, 'collection': self.collection, 'state': state,
            'metrics': self.snapshot.metric_values(analysis) if self._recorded_result is None else {},
            'verdicts': analysis.verdicts if analysis is not None else {},
            'data_sufficiency': analysis.data_sufficiency if analysis is not None else {},
            'diagnostics': analysis.diagnostics if analysis is not None else {}, 'artifacts': artifacts,
            'legacy_payload': metadata, 'error': ({'code': metadata.get('end_reason', 'benchmark_failed'),
            'message': str(metadata.get('report_error', ''))} if state == 'failed' else None)}
        if self._recorded_result is not None:
            result.update(json.loads(self._recorded_result))
        self.write_json('run.json', result)
        return result

    def publish_package(self, metadata):
        state = self.state(metadata)
        require(state in ('complete', 'interrupted', 'failed'), 'BENCH_PACKAGE_STATE')
        profile = contracts._read_bytes(self.path('parameter_profile.json'))
        require(profile == self.profile_bytes, 'BENCH_PROFILE_CHANGED')
        performance_file = self.path('performance_telemetry.json')
        performance = contracts.read_document(performance_file) if performance_file.exists() else {
            'schema': 'aimer.v1.16.performance.v1', 'version': 'v1.23', 'status': 'unavailable',
            'reason': metadata.get('end_reason', 'not_collected')}
        require(performance.get('schema') == 'aimer.v1.16.performance.v1', 'BENCH_PERFORMANCE_SCHEMA')
        performance.update(benchmark_versions=self.snapshot.versions, source=self.source, collection=self.collection)
        self.write_json('performance_telemetry.json', performance)
        result = self.publish_run(metadata, final=True)
        run_hash = self.file_record('run.json')['sha256']
        source = self.source
        header = '# Benchmark 版本与来源\n\n' + '\n'.join([
            '- ' + family + ': `' + ref['schema_version'] + '` / `' + ref['definition_sha256'] + '`'
            for family, ref in self.snapshot.versions.items()]) + '\n' + '\n'.join([
            '- app_version: `' + source['app_version'] + '`', '- session: `' + source['session_id'] + '`',
            '- producer/renderer: `' + source['producer_id'] + '`', '- evaluation_config SHA: `' + self.snapshot.evaluation['sha256'] + '`',
            '- source run.json SHA: `' + run_hash + '`', '- state: `' + state + '`']) + '\n\n'
        body = self.analysis.markdown if self.analysis is not None else '# Benchmark\n\n' + str(metadata.get('report_error', '数据未完成采集')) + '\n'
        self.write_bytes('summary.md', (header + body + runtime_conditions_markdown(metadata)).encode('utf-8'))
        members = [{**member, **self.file_record(member['path'])} for member in self.snapshot.definition('package')['members']]
        manifest = {'schema': contracts.FAMILIES['package'], 'schema_version': '1.0.0',
                    'benchmark_versions': self.snapshot.versions, 'source': source, 'state': result['state'], 'members': members}
        raw = contracts.canonical(manifest)
        require(len(raw) <= contracts.DOCUMENT_LIMIT, 'BENCH_PACKAGE_SIZE')
        limits = self.snapshot.definition('package')['limits']
        require(sum(item['size'] for item in members) + len(raw) <= limits['total_bytes'], 'BENCH_PACKAGE_TOTAL')
        temporary = self.path('.analysis_package.' + uuid.uuid4().hex + '.tmp')
        try:
            with zipfile.ZipFile(temporary, 'x', compression=zipfile.ZIP_DEFLATED, compresslevel=6) as archive:
                archive.writestr('package.json', raw)
                for member in members:
                    archive.write(self.path(member['path']), member['path'])
            with zipfile.ZipFile(temporary) as archive:
                require(set(archive.namelist()) == {'package.json', *(item['path'] for item in members)}
                        and len(archive.infolist()) == len(members) + 1 <= limits['member_count'], 'BENCH_PACKAGE_MEMBERS')
                for member in [{'path': 'package.json', 'size': len(raw), 'sha256': contracts.sha256(raw)}, *members]:
                    info = archive.getinfo(member['path'])
                    require(info.file_size == member['size'] and info.file_size / max(1, info.compress_size) <= limits['compression_ratio'],
                            'BENCH_PACKAGE_RATIO_SIZE')
                    digest = hashlib.sha256()
                    with archive.open(info) as stream:
                        for block in iter(lambda: stream.read(1024 * 1024), b''):
                            digest.update(block)
                    require(digest.hexdigest() == member['sha256'], 'BENCH_PACKAGE_CHANGED')
            self.write_bytes('package.json', raw)
            os.replace(temporary, self.path('analysis_package.zip'))
        finally:
            if temporary.exists():
                temporary.unlink()
        self._published = True
        return {'path': str(self.path('analysis_package.zip')), **self.file_record('analysis_package.zip'),
                'member_count': len(members) + 1}
