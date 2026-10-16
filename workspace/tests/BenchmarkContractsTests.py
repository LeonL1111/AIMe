# Required Notice: Copyright (c) 2026 AIMe
# Full license: PolyForm Noncommercial License 1.0.0
# Complete license text located at workspace/LICENSE
# https://polyformproject.org/licenses/noncommercial/1.0.0
"""B01 offline contracts, source semantics, golden values and legacy evidence."""
import argparse
import ast
import copy
import importlib.util
import json
import math
import re
from pathlib import Path
import shutil
from statistics import quantiles
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'workspace/benchmark'))
sys.path.insert(0, str(ROOT / 'workspace/tools'))
import BenchmarkContracts as contracts


def require(condition, message):
    if not condition:
        raise AssertionError(message)


def rejects(operation, code):
    try:
        operation()
    except contracts.ContractError as error:
        require(str(error) == code, f'{error} != {code}')
    else:
        raise AssertionError('Invalid contract was accepted')


def audit(event, arguments):
    if event in ('subprocess.Popen', 'socket.connect'):
        raise AssertionError('Contract verification must remain offline and CPU-only')
    if event == 'open' and isinstance(arguments[0], (str, bytes)):
        path = str(arguments[0]).replace('\\', '/').casefold()
        if path.startswith('d:/aime/') or '/appdata/local/aime2/' in path:
            raise AssertionError('Contract checks must not access legacy or real user data')


def load_benchmark():
    file = ROOT / 'workspace/tools/AIMeBenchmark.py'
    spec = importlib.util.spec_from_file_location('B01GoldenBenchmark', file)
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


def check_golden(registry, definitions):
    benchmark = load_benchmark()
    source = (ROOT / 'workspace/tools/AIMeBenchmark.py').read_text(encoding='utf-8')
    functions = {node.name: node for node in ast.parse(source).body if isinstance(node, ast.FunctionDef)}
    for name, reference in definitions['algorithms'].items():
        actual_source = ast.get_source_segment(source, functions[name])
        if name == 'build_summary':
            # B02 adds only a typed output sink. Removing these exact adapter lines must
            # recover the complete frozen source bytes, including every original calculation.
            additions = ('    analysis_result: dict[str, Any] | None = None,\n',
                         '    if analysis_result is not None:\n        analysis_result["metrics"] = dict(metrics)\n')
            for addition in additions:
                require(actual_source.count(addition) == 1, 'Structured analysis adapter shape')
                actual_source = actual_source.replace(addition, '', 1)
        if name in ('write_csv_header', 'write_csv_records'):
            require(actual_source.count('extrasaction=csv_extras_action()') == 1, 'CSV strict writer adapter shape')
            actual_source = actual_source.replace('extrasaction=csv_extras_action()', 'extrasaction="ignore"', 1)
        actual = actual_source.encode('utf-8')
        require(contracts.sha256(actual) == reference['function_sha256'], 'Frozen metric algorithm changed: ' + name)
    a01 = contracts.read_document(ROOT / 'docs/baseline/fixtures/benchmark_vectors.json')
    for vector in a01['percentiles']:
        require(benchmark.percentile(vector['input'], vector['pct']) == vector['expected'], 'A01 percentile changed')
    require(benchmark.summarize_left_button_input(a01['raw_input']['input']) == a01['raw_input']['expected'], 'Raw Input meaning changed')
    perf = a01['performance']
    require(benchmark.build_performance_telemetry(perf['rows'], perf['metadata']) == perf['expected'], 'A01 performance changed')
    independent = quantiles([1.0, 2.0, 3.0, 4.0], n=100, method='inclusive')
    require(math.isclose(independent[94], benchmark.percentile([1, 2, 3, 4], .95), abs_tol=1e-12), 'Independent P95')
    require(a01['raw_input']['expected']['left_button_paired_hold_duration_ms'] == 350.0 - 100.0, 'Independent hold interval')
    require(math.isclose(perf['expected']['counters']['mailbox_overwrite_rate'], 3.0 / 210.0), 'Independent original denominator')
    require(benchmark.percentile([], .95) == 0 and benchmark.percentile([math.nan, math.inf, 7.0], .95) == 7.0, 'Finite/empty sample policy')
    require(benchmark.tracking_quality_verdict('live_observational', True, True, True) == 'INCONCLUSIVE', 'Observation is not controlled PASS')
    golden = contracts.read_document(ROOT / 'workspace/benchmark/fixtures/metric_golden.json')
    metric_ids = {entry['metric_id'] for entry in definitions['metrics']}
    for case in golden['cases']:
        actual = {}
        metadata = copy.deepcopy(case['metadata'])
        traces = copy.deepcopy(case['traces'])
        if case['id'] == 'observational-tracking':
            # Runtime permission evidence must not change the established sample meaning or metric formulas.
            metadata['runtime_conditions'] = {
                'key_tracking_enabled': True, 'hotkey_tracking_trigger': 'MouseRight',
                'input_backend': {'requested_backend': 'windows_standard', 'active_backend': 'windows_standard',
                                  'effect': 'api_accepted'},
                'output_permission_revision': 9,
                'output_permission': {'allowed': False, 'trigger_held': False, 'preview_safe': True},
            }
            for record in traces:
                record.update(output_permission_revision=9, key_tracking_enabled=True, trigger_held=False,
                              output_allowed=False, no_output_reason='trigger_not_held')
        analysis = benchmark.analyze_summary(copy.deepcopy(case['rows']), traces, metadata)
        actual.update(analysis.metrics)
        require(analysis.verdicts == metadata['verdicts'], 'DTO verdict identity')
        require(analysis.data_sufficiency == metadata['data_sufficiency'], 'DTO sufficiency identity')
        require(set(actual) == metric_ids, 'Scalar metric catalog coverage')
        require(actual == case['expected']['metrics'], '79 frozen values changed: ' + case['id'])
        require(metadata['verdicts'] == case['expected']['verdicts'], 'Frozen verdict changed')
        require(metadata['data_sufficiency'] == case['expected']['data_sufficiency'], 'Frozen sufficiency changed')
        if case['id'] == 'observational-tracking':
            require(actual['infer_capture_ratio'] == 100.0 / 100.0, 'Independent capture ratio')
            require(actual['memory_growth_mb'] == 119.0 - 100.0, 'Independent memory endpoint difference')
            require(actual['frame_to_publish_ms_p99_peak'] == 36.0, 'Rolling P99 peak preservation')


def check_schema_tools(directory, registry):
    sys.path.insert(0, str(directory))
    from jsonschema import Draft202012Validator
    from referencing import Registry, Resource
    resources = []
    ids = set()
    for file in [contracts.CONTRACT_ROOT / 'common/1.0.0.json', *contracts.CONTRACT_ROOT.glob('*/1.0.0/schema.json')]:
        schema = contracts.read_document(file)
        Draft202012Validator.check_schema(schema)
        require(schema['$id'] not in ids, 'Schema URI uniqueness')
        ids.add(schema['$id'])
        resources.append((schema['$id'], Resource.from_contents(schema)))
    offline = Registry().with_resources(resources)
    validators = {entry['family']: Draft202012Validator(contracts.read_document(contracts.CONTRACT_ROOT / entry['schema_path']), registry=offline)
                  for entry in registry['entries']}
    for family in ('samples', 'metrics_spec'):
        validators[family].validate(contracts.read_document(contracts.CONTRACT_ROOT / family / '1.0.0/definition.json'))
    fixtures = ROOT / 'workspace/benchmark/fixtures'
    for family, file in [('result', 'result_1.0.0.json'), ('samples', 'csv_meta_1.0.0.json'), ('package', 'package_1.0.0.json')]:
        validators[family].validate(contracts.read_document(fixtures / file))
    sidecar = contracts.read_document(fixtures / 'csv_meta_1.0.0.json')
    sidecar['state'] = 'complete'
    require(not validators['samples'].is_valid(sidecar), 'Terminal CSV cannot retain unfinished hash')
    package = contracts.read_document(fixtures / 'package_1.0.0.json')
    package['members'][0]['role'] = 'csv'
    require(not validators['package'].is_valid(package), 'Member role/path pairing')
    package = contracts.read_document(fixtures / 'package_1.0.0.json')
    package['members'][1] = {**package['members'][0], 'sha256': '0' * 64}
    require(not validators['package'].is_valid(package), 'Duplicate package names')
    result = contracts.read_document(fixtures / 'result_1.0.0.json')
    result['source']['tracking_config_revision'] = 18446744073709551616
    require(not validators['result'].is_valid(result), 'uint64 revision boundary')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--schema-tools', type=Path)
    args = parser.parse_args()
    sys.addaudithook(audit)
    registry = contracts.load_registry()
    require(re.fullmatch(contracts.SEMVER_PATTERN, '1.1.0-dev.1') is not None, 'Prerelease version')
    require(re.fullmatch(contracts.SEMVER_PATTERN, '1.1.0+build.1') is not None, 'SemVer metadata')
    require(re.fullmatch(contracts.SEMVER_PATTERN, '1.1.0-01') is None, 'SemVer numeric leading zero')
    references = contracts.version_references(registry)
    contracts.validate_versions(references, registry)
    samples = contracts.read_document(contracts.CONTRACT_ROOT / 'samples/1.0.0/definition.json')
    definitions = contracts.read_document(contracts.CONTRACT_ROOT / 'metrics_spec/1.0.0/definition.json')
    inventory = contracts.read_document(ROOT / 'docs/baseline/acceptance_inventory.json')
    require({stream['file']: stream['fields'] for stream in samples['streams']} == inventory['benchmark_csv_fields'], 'Exact six CSV columns/order')
    require(len({m['metric_id'] for m in definitions['metrics']}) == len(definitions['metrics']) == 79, 'Metric ID uniqueness')
    require(len({s['stream_id'] for s in samples['streams']}) == 6, 'Stream identity uniqueness')
    expected_types = {'detection_role': 'string', 'class_id': 'integer', 'candidate_class_id': 'integer',
        'person_tracklet_id': 'integer', 'pair_cost': 'number', 'candidate_confidence': 'number',
        'candidate_box_x': 'number', 'aim_point_x': 'number', 'applied_gate_px': 'number', 'candidate_valid': 'boolean'}
    for field, kind in expected_types.items():
        require(samples['fields'][field]['type'] == kind, 'Nullable Core serializer field type: ' + field)
    for metric in definitions['metrics']:
        for source in metric['sources']:
            allowed = samples['performance_payload']['fields'] if source['stream_id'] == 'performance_telemetry' else samples['fields']
            require(source['fields'] and all(field in allowed for field in source['fields']), 'Registered source fields: ' + metric['metric_id'])
    for family in contracts.FAMILIES:
        unknown = copy.deepcopy(references)
        unknown[family]['schema_version'] = '99.0.0'
        rejects(lambda: contracts.validate_versions(unknown, registry), 'BENCH_VERSION_UNSUPPORTED')
        unknown = copy.deepcopy(references)
        unknown[family]['definition_sha256'] = '0' * 64
        rejects(lambda: contracts.validate_versions(unknown, registry), 'BENCH_VERSION_IDENTITY')
    rejects(lambda: contracts.decode_document(b'{"x":0,"x":1}'), 'BENCH_JSON_DUPLICATE_KEY')
    rejects(lambda: contracts.decode_document(b'{"x":1e9999}'), 'BENCH_JSON_NONFINITE')
    fixtures = ROOT / 'workspace/benchmark/fixtures'
    verified = contracts.classify_legacy((fixtures / 'legacy_performance_verified.json').read_bytes(), registry)
    unknown = contracts.classify_legacy((fixtures / 'legacy_package_unverified.json').read_bytes(), registry)
    require(verified['classification'] == 'legacy_verified' and verified['source_kind'] == 'synthetic', 'Trusted exact baseline recognition')
    require(unknown['metrics_version'] is None and unknown['legacy_definition_id'] is None and unknown['verification'] == 'definition_unverified', 'Legacy schema cannot imply metric version')
    require(contracts.classify_legacy((fixtures / 'legacy_performance_verified.json').read_bytes() + b' ', registry)['metrics_version'] is None, 'Changed legacy bytes stay explicit')
    temporary_root = ROOT / 'build/verification/B01'
    temporary_root.mkdir(parents=True, exist_ok=True)
    temporary = tempfile.TemporaryDirectory(prefix='contracts-', dir=temporary_root)
    copied = Path(temporary.name)
    require(copied.resolve().is_relative_to(temporary_root.resolve()), 'Temporary cleanup boundary')
    try:
        shutil.copytree(contracts.CONTRACT_ROOT, copied / 'contracts')
        document = contracts.read_document(copied / 'contracts/registry.json')
        document['entries'].append(copy.deepcopy(document['entries'][0]))
        registry_path = copied / 'contracts/registry.json'
        original = registry_path.read_bytes()
        registry_path.write_bytes(contracts.canonical(document))
        rejects(lambda: contracts.load_registry(copied / 'contracts'), 'BENCH_REGISTRY_DUPLICATE')
        registry_path.write_bytes(original)
        changed = copied / 'contracts/samples/1.0.0/definition.json'
        changed.write_bytes(b'{}')
        rejects(lambda: contracts.load_registry(copied / 'contracts'), 'BENCH_DEFINITION_CHANGED')
    finally:
        require(copied.resolve().is_relative_to(temporary_root.resolve()), 'Temporary cleanup boundary')
        temporary.cleanup()
    check_golden(registry, definitions)
    if args.schema_tools:
        check_schema_tools(args.schema_tools, registry)
    schema_result = 'passed' if args.schema_tools else 'separate maintenance check'
    print('B01 passed: four bundles, six CSV streams/576 columns, 79 IDs x three golden cases and rejected identity/legacy/duplicate/changed definitions; schema validation=' + schema_result + '.')


if __name__ == '__main__':
    main()
