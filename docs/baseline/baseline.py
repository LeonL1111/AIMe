"""A01: capture and verify local v1.23 evidence using Git and Python stdlib."""
from __future__ import annotations

import argparse
import ast
import copy
import csv
import hashlib
import importlib.util
from importlib.machinery import SourceFileLoader
import json
from pathlib import Path
import subprocess
import sys
import zipfile

HERE = Path(__file__).resolve().parent
sys.dont_write_bytecode = True


def sha(path: Path) -> str:
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def read(path: Path):
    return json.loads(path.read_text(encoding='utf-8-sig'))


def write(name: str, value) -> None:
    target = HERE / name
    target.parent.mkdir(parents=True, exist_ok=True)
    with target.open('x', encoding='utf-8', newline='\n') as stream:
        stream.write(json.dumps(value, ensure_ascii=False, indent=2, allow_nan=False) + '\n')


def git(root: Path, *args: str) -> bytes:
    return subprocess.run(['git', '--no-optional-locks', '-C', str(root), *args],
                          check=True, capture_output=True).stdout


def files(tree: Path):
    for path in sorted(tree.rglob('*')):
        if path.is_symlink() or path.is_junction():
            raise ValueError(f'Linked baseline input: {path}')
        if path.is_file() and '__pycache__' not in path.parts and path.suffix != '.pyc':
            yield path


def constants(path: Path) -> tuple[ast.Module, dict]:
    tree = ast.parse(path.read_text(encoding='utf-8-sig'))
    values = {}
    def evaluate(node):
        if isinstance(node, ast.Name):
            return values[node.id]
        if isinstance(node, (ast.Tuple, ast.List)):
            result = []
            for item in node.elts:
                if isinstance(item, ast.Starred):
                    result.extend(evaluate(item.value))
                else:
                    result.append(evaluate(item))
            return result
        return ast.literal_eval(node)
    for node in tree.body:
        if isinstance(node, ast.Assign) and len(node.targets) == 1 and isinstance(node.targets[0], ast.Name):
            try:
                values[node.targets[0].id] = evaluate(node.value)
            except (ValueError, TypeError, KeyError):
                continue  # Nonconstant runtime expressions are never evaluated.
    return tree, values


def load(name: str, path: Path):
    spec = importlib.util.spec_from_file_location(name, path, loader=SourceFileLoader(name, str(path)))
    if spec is None or spec.loader is None:
        raise ImportError(path)
    module = importlib.util.module_from_spec(spec)
    sys.modules[name] = module
    spec.loader.exec_module(module)
    return module


def capture(root: Path, date: str) -> None:
    if (HERE / 'baseline_manifest.json').exists():
        raise FileExistsError('Frozen baseline already exists; use verify.')
    inventory = {}
    def record(path: Path, group: str):
        relative = path.relative_to(root).as_posix()
        inventory[relative] = {'sha256': sha(path), 'size': path.stat().st_size, 'group': group}
    for tree, group in [('workspace', 'working_source'), ('tools', 'working_tools'),
                        ('versions/v1.23/source', 'release_source'),
                        ('versions/v1.23/app', 'release_payload'),
                        ('shared/third_party/CLI11', 'build_dependency')]:
        for path in files(root / tree):
            record(path, group)
    protected = ['AIMe.json', '.gitattributes', '.gitignore', 'README.md', 'LICENSE',
                 'MISSION_CONTROL.md', 'docs/V123_ORIGINAL_SOURCE_MANIFEST.sha256',
                 'shared/r1.json', 'versions/v1.23/VERSION.json',
                 'build/bin/Release/AIMe.exe', 'build/CMakeCache.txt',
                 'build/CTestTestfile.cmake', 'build/build.ninja',
                 'build/generated/GeneratedProjectConfig.hpp',
                 'build/migration/configure.log', 'build/migration/build.log',
                 'build/Testing/Temporary/LastTestsFailed.log']
    protected.extend(['AIMe_v1.24_Architecture_Proposal.md', 'PROGRAM_ARCHITECTURE_REPORT.md', 'V2_PLAN_Prompt.md'])
    for name in protected:
        record(root / name, 'identity_or_historical_evidence')
    for path in files(root / 'versions/v1.23/verification'):
        if path.name != 'sync.json':
            record(path, 'historical_check')
    lock = read(root / 'shared/r1.json')
    for name, expected in lock['files'].items():
        path = root / name
        if not path.resolve().is_relative_to(root / 'shared'):
            raise ValueError('Runtime lock path escapes shared root')
        record(path, 'runtime_lock')
        if inventory[name]['sha256'] != expected.lower():
            raise ValueError(f'r1 lock mismatch: {name}')
    actual_runtime = {path.relative_to(root).as_posix()
                      for tree in ('shared/runtime/r1', 'shared/models') for path in files(root / tree)}
    if actual_runtime != set(lock['files']):
        raise ValueError('r1 actual file set differs from frozen lock')
    version = read(root / 'versions/v1.23/VERSION.json')
    for name, expected in version['source_sha256'].items():
        for prefix in ('workspace/', 'versions/v1.23/source/'):
            if inventory[prefix + name]['sha256'] != expected.lower():
                raise ValueError(f'Release source mismatch: {prefix}{name}')
    exe = inventory['versions/v1.23/app/AIMe.exe']['sha256']
    if exe != version['executable_sha256'].lower() or exe != inventory['build/bin/Release/AIMe.exe']['sha256']:
        raise ValueError('Executable identity mismatch')
    tracked = git(root, 'ls-files', '-z').decode('utf-8').split('\0')
    head_hashes, changed = {}, []
    for name in filter(None, tracked):
        if name.startswith('workspace/') or name.startswith('tools/') or name in ('README.md', 'AIMe.json'):
            digest = hashlib.sha256(git(root, 'show', f'HEAD:{name}')).hexdigest()
            head_hashes[name] = digest
            current = inventory.get(name)
            if current is None or current['sha256'] != digest:
                changed.append(name)
    status = git(root, 'status', '--porcelain=v1', '-uall').decode('utf-8').splitlines()
    manifest = {'schema': 'aime.v2.baseline.v1', 'task_id': 'A01', 'date': date,
                'reference_root': root.as_posix(), 'git_head': git(root, 'rev-parse', 'HEAD').decode().strip(),
                'git_v1_23_tag': git(root, 'rev-parse', 'v1.23').decode().strip(),
                'git_status_at_capture': status, 'git_head_sha256': head_hashes,
                'tracked_working_changes': changed, 'source_snapshot_count': len(version['source_sha256']),
                'runtime_lock_count': len(lock['files']), 'release_executable_sha256': exe,
                'files': inventory}
    make_vectors(root)
    write('baseline_manifest.json', manifest)
    print(json.dumps({'files': len(inventory), 'release_source': len(version['source_sha256']),
                      'runtime_lock': len(lock['files']), 'working_changes': changed}, ensure_ascii=False))


def make_vectors(root: Path) -> None:
    source = root / 'workspace'
    sys.path.insert(0, str(source / 'tools'))
    profile = load('TrackingProfile', source / 'tools/TrackingProfile.py')
    benchmark = load('A01Benchmark', source / 'tools/AIMeBenchmark.py')
    manifest = profile.load_tracking_manifest(source / 'TRACKING_PARAMETERS.json')
    default = profile.build_default_tracking_profile(manifest, created_at='2026-10-01T00:00:00Z')
    if default.profile_sha256 != '916FBB4BFEE8D67D4E8200EC69919D447938B25C344977B61C602A132DB7F65A':
        raise ValueError('Original default Profile golden SHA mismatch')
    write('fixtures/default_profile.json', default.document())
    (HERE / 'fixtures/TRACKING_PARAMETERS.json').write_bytes((source / 'TRACKING_PARAMETERS.json').read_bytes())
    (HERE / 'fixtures/MODEL_CONTRACT.json').write_bytes((source / 'MODEL_CONTRACT.json').read_bytes())
    canonical = ''.join(f"{d['name']}={profile._canonical_value(d, default.parameters[d['name']])}\n" for d in manifest.definitions)
    (HERE / 'fixtures/default_profile.canonical.txt').write_text(canonical, encoding='utf-8', newline='\n')
    positives = []
    for name, parameter, value in [('fraction', 'association.low_max_cost', 0.56),
                                   ('float_integer', 'control.normal_bandwidth_base', 2.0)]:
        document = copy.deepcopy(default.document())
        document['parameters'][parameter] = value
        document['profile_sha256'] = profile.tracking_profile_sha256(document['parameters'], manifest)
        checked = profile.validate_tracking_profile_document(document, manifest)
        positives.append({'id': name, 'input': document, 'expected_profile_sha256': checked.profile_sha256})
    negatives = []
    operations = [('unknown', 'add', 'a01.unknown', 1), ('missing', 'remove', manifest.names[0], None),
                  ('boolean_type', 'set', 'selection.body_first_head_fallback_enabled', 1),
                  ('float_range', 'set', 'association.low_max_cost', -1.0),
                  ('integer_overflow', 'set', next(d['name'] for d in manifest.definitions if d['type'] == 'integer'), 9223372036854775808)]
    for name, operation, parameter, value in operations:
        document = copy.deepcopy(default.document())
        if operation == 'remove':
            del document['parameters'][parameter]
        else:
            document['parameters'][parameter] = value
        try:
            profile.validate_tracking_profile_document(document, manifest)
        except profile.TrackingProfileError as error:
            negatives.append({'id': name, 'input': document, 'expected_error_code': error.code})
        else:
            raise ValueError(f'Negative vector accepted: {name}')
    write('fixtures/profile_vectors.json', {'positive': positives, 'negative': negatives})
    tree, panel = constants(source / 'tools/AIMeControlPanel.pyw')
    original_panel = load('A01Panel', source / 'tools/AIMeControlPanel.pyw')
    ui_vectors = []
    for operation, values in [('body_anchor_offset_from_height_percent', [10, 28, 90, 9, '28.5']),
                              ('normalize_hotkey', ['', 'none', 'Ctrl+F1', 'Alt+A', 'Ctrl+Ctrl+F1', 'Ctrl'])]:
        callback = getattr(original_panel, operation)
        for value in values:
            vector = {'operation': operation, 'input': value}
            try:
                vector['expected'] = callback(value)
            except ValueError as error:
                vector['expected_error_type'] = 'ValueError'
                vector['expected_error'] = str(error)
            ui_vectors.append(vector)
    for option in original_panel.PREVIEW_COMMANDS:
        ui_vectors.append({'operation': 'preview_command_for', 'input': option,
                           'expected': original_panel.preview_command_for(option)})
    write('fixtures/ui_vectors.json', {'source_kind': 'synthetic', 'vectors': ui_vectors,
                                      'default_benchmark_draft': original_panel.default_benchmark_draft()})
    page_names = next(ast.literal_eval(node.value) for node in ast.walk(tree)
                      if isinstance(node, ast.Assign) and any(isinstance(t, ast.Name) and t.id == 'page_names' for t in node.targets))
    settings = next(node for node in tree.body if isinstance(node, ast.ClassDef) and node.name == 'PanelSettings')
    defaults = {node.target.id: ast.literal_eval(node.value) if not isinstance(node.value, ast.Name) else panel[node.value.id]
                for node in settings.body if isinstance(node, ast.AnnAssign) and isinstance(node.target, ast.Name)
                and not isinstance(node.value, ast.Call)}
    _, fields = constants(source / 'tools/AIMeBenchmark.py')
    benchmark_tree = ast.parse((source / 'tools/AIMeBenchmark.py').read_text(encoding='utf-8-sig'))
    metadata_keys = set()
    for node in ast.walk(benchmark_tree):
        if isinstance(node, ast.Subscript) and isinstance(node.value, ast.Name) and node.value.id == 'metadata' and isinstance(node.slice, ast.Constant) and isinstance(node.slice.value, str):
            metadata_keys.add(node.slice.value)
        if isinstance(node, ast.AnnAssign) and isinstance(node.target, ast.Name) and node.target.id == 'metadata' and isinstance(node.value, ast.Dict):
            metadata_keys.update(key.value for key in node.value.keys if isinstance(key, ast.Constant) and isinstance(key.value, str))
    package_function = next(node for node in benchmark_tree.body if isinstance(node, ast.FunctionDef) and node.name == 'create_analysis_package')
    package_fields = next([key.value for key in node.value.keys if isinstance(key, ast.Constant)] for node in ast.walk(package_function)
                          if isinstance(node, ast.Assign) and any(isinstance(target, ast.Name) and target.id == 'package_document' for target in node.targets))
    csv_constants = {'metrics.csv': 'CSV_FIELDS', 'tracking_trace.csv': 'TRACE_FIELDS',
                     'tracking_episodes.csv': 'EPISODE_FIELDS', 'selection_candidates.csv': 'SELECTION_CANDIDATE_FIELDS',
                     'acquisition_trace.csv': 'ACQUISITION_FIELDS', 'raw_input_trace.csv': 'RAW_INPUT_FIELDS'}
    (HERE / 'fixtures/csv').mkdir()
    for name, constant in csv_constants.items():
        benchmark.write_csv_header(HERE / 'fixtures/csv' / name, fields[constant])
    write('acceptance_inventory.json', {
        'parameter_count': len(manifest.names), 'module_definitions': read(source / 'TRACKING_PARAMETERS.json')['module_definitions'],
        'pages': page_names, 'panel_defaults': defaults,
        'panel_constants': {name: panel[name] for name in ['TARGET_OPTIONS', 'HOTKEY_FIELDS', 'TRACKING_MODULES',
                             'BENCHMARK_DRAFT_FIELDS', 'BENCHMARK_PHASE_LABELS', 'BENCHMARK_VERDICT_LABELS']},
        'benchmark_csv_fields': {name: fields[constant] for name, constant in csv_constants.items()},
        'benchmark_pass_limits': fields['PASS_LIMITS'], 'performance_payload_schema': fields['PERFORMANCE_TELEMETRY_SCHEMA'],
        'benchmark_package_members': list(benchmark.ANALYSIS_PACKAGE_MEMBERS),
        'benchmark_run_literal_metadata_keys': sorted(metadata_keys), 'benchmark_package_fields': package_fields,
        'benchmark_format_version': None, 'metrics_definition_version': None,
        'legacy_source': 'v1.23源码与SHA；不从app版本推导四族版本。'})
    raw = [{'raw_input_device': 'synthetic-mouse', 'raw_input_time_ms': 100.0, 'raw_input_left_down': True},
           {'raw_input_device': 'synthetic-mouse', 'raw_input_time_ms': 350.0, 'raw_input_left_up': True}]
    rows = [{'control_reachable': True, 'capture_published_count': 110, 'mailbox_overwrite_count': 2,
             'infer_total_ms_avg': 5.0, 'infer_total_ms_p95': 7.0},
            {'control_reachable': True, 'capture_published_count': 210, 'mailbox_overwrite_count': 3,
             'infer_total_ms_avg': 6.0, 'infer_total_ms_p95': 8.0}]
    metadata = {'requested_backend': 'synthetic', 'elapsed_sec': 2.0, 'arguments': {'poll_sec': 1.0},
                'counter_baseline': {'capture_published_count': 10, 'mailbox_overwrite_count': 1}}
    percentiles = [{'input': [1.0, 2.0, 3.0, 4.0], 'pct': pct,
                    'expected': benchmark.percentile([1.0, 2.0, 3.0, 4.0], pct)} for pct in (0.05, 0.5, 0.95, 0.99)]
    write('fixtures/benchmark_vectors.json', {'source_kind': 'synthetic', 'percentiles': percentiles,
          'raw_input': {'input': raw, 'expected': benchmark.summarize_left_button_input(raw)},
          'performance': {'rows': rows, 'metadata': metadata, 'expected': benchmark.build_performance_telemetry(rows, metadata)}})
    with zipfile.ZipFile(HERE / 'fixtures/original_test_vectors.zip', 'x', zipfile.ZIP_DEFLATED) as archive:
        for path in sorted((source / 'tests').iterdir()):
            if path.suffix in ('.py', '.cpp'):
                archive.write(path, path.relative_to(source).as_posix())
        archive.write(source / 'LICENSE', 'LICENSE')


def verify(root: Path) -> None:
    manifest = read(HERE / 'baseline_manifest.json')
    failures = []
    for name, expected in manifest['files'].items():
        path = root / name
        if not path.is_file() or path.stat().st_size != expected['size'] or sha(path) != expected['sha256']:
            failures.append(name)
    if git(root, 'status', '--porcelain=v1', '-uall').decode('utf-8').splitlines() != manifest['git_status_at_capture']:
        failures.append('Git worktree status changed')
    if git(root, 'rev-parse', 'HEAD').decode().strip() != manifest['git_head']:
        failures.append('Git HEAD changed')
    if git(root, 'rev-parse', 'v1.23').decode().strip() != manifest['git_v1_23_tag']:
        failures.append('Git v1.23 tag changed')
    if failures:
        raise ValueError(f'Baseline changed: {failures}')
    runtime_paths = {path.relative_to(root).as_posix() for tree in ('shared/runtime/r1', 'shared/models') for path in files(root / tree)}
    if runtime_paths != {name for name, value in manifest['files'].items() if value['group'] == 'runtime_lock'}:
        raise ValueError('Runtime/model file set changed')
    for tool in read(HERE / 'build_identity.json')['tools'].values():
        if sha(Path(tool['path'])) != tool['sha256']:
            raise ValueError(f"Original tool changed: {tool['path']}")
    sys.path.insert(0, str(root / 'workspace/tools'))
    profile = load('TrackingProfile', root / 'workspace/tools/TrackingProfile.py')
    benchmark = load('A01Benchmark', root / 'workspace/tools/AIMeBenchmark.py')
    contract = profile.load_tracking_manifest(HERE / 'fixtures/TRACKING_PARAMETERS.json')
    default = profile.load_tracking_profile(HERE / 'fixtures/default_profile.json', contract)
    if hashlib.sha256((HERE / 'fixtures/default_profile.canonical.txt').read_bytes()).hexdigest().upper() != default.profile_sha256:
        raise ValueError('Canonical Profile fixture hash mismatch')
    vectors = read(HERE / 'fixtures/profile_vectors.json')
    for vector in vectors['positive']:
        actual = profile.validate_tracking_profile_document(vector['input'], contract)
        if actual.profile_sha256 != vector['expected_profile_sha256']:
            raise ValueError(f"Positive Profile vector mismatch: {vector['id']}")
    for vector in vectors['negative']:
        try:
            profile.validate_tracking_profile_document(vector['input'], contract)
        except profile.TrackingProfileError as error:
            if error.code != vector['expected_error_code']:
                raise ValueError(f"Negative Profile error mismatch: {vector['id']}") from error
        else:
            raise ValueError(f"Negative Profile accepted: {vector['id']}")
    inventory = read(HERE / 'acceptance_inventory.json')
    if len(contract.names) != 129 or len(set(contract.names)) != 129 or len(inventory['module_definitions']) != 11 or len(inventory['pages']) != 5:
        raise ValueError('129 parameters / 11 modules / 5 pages coverage mismatch')
    for name, fields in inventory['benchmark_csv_fields'].items():
        with (HERE / 'fixtures/csv' / name).open(encoding='utf-8-sig', newline='') as stream:
            if next(csv.reader(stream)) != fields or len(set(fields)) != len(fields):
                raise ValueError(f'CSV field mismatch: {name}')
    golden = read(HERE / 'fixtures/benchmark_vectors.json')
    original_panel = load('A01Panel', root / 'workspace/tools/AIMeControlPanel.pyw')
    ui = read(HERE / 'fixtures/ui_vectors.json')
    for vector in ui['vectors']:
        try:
            actual = getattr(original_panel, vector['operation'])(vector['input'])
        except ValueError as error:
            if vector.get('expected_error_type') != 'ValueError' or str(error) != vector['expected_error']:
                raise ValueError('UI negative vector mismatch') from error
        else:
            if 'expected' not in vector or actual != vector['expected']:
                raise ValueError('UI vector mismatch')
    if original_panel.default_benchmark_draft() != ui['default_benchmark_draft']:
        raise ValueError('Default Benchmark draft mismatch')
    for vector in golden['percentiles']:
        if benchmark.percentile(vector['input'], vector['pct']) != vector['expected']:
            raise ValueError('Benchmark percentile mismatch')
    if benchmark.summarize_left_button_input(golden['raw_input']['input']) != golden['raw_input']['expected']:
        raise ValueError('Benchmark Raw Input summary mismatch')
    perf = golden['performance']
    if benchmark.build_performance_telemetry(perf['rows'], perf['metadata']) != perf['expected']:
        raise ValueError('Benchmark performance golden mismatch')
    for name in ('TRACKING_PARAMETERS.json', 'MODEL_CONTRACT.json'):
        if sha(HERE / 'fixtures' / name) != manifest['files']['workspace/' + name]['sha256']:
            raise ValueError(f'Raw contract fixture mismatch: {name}')
    with zipfile.ZipFile(HERE / 'fixtures/original_test_vectors.zip') as archive:
        expected = {name[len('workspace/'):] for name in manifest['files']
                    if name.startswith('workspace/tests/') and name.count('/') == 2 and Path(name).suffix in ('.py', '.cpp')}
        expected.add('LICENSE')
        if set(archive.namelist()) != expected or len(archive.namelist()) != len(expected):
            raise ValueError('Original test vector archive member mismatch')
        for name in expected:
            if hashlib.sha256(archive.read(name)).hexdigest() != manifest['files']['workspace/' + name]['sha256']:
                raise ValueError(f'Original test vector bytes mismatch: {name}')
    if (HERE / 'A01.json').is_file():
        for name, expected in read(HERE / 'A01.json')['deliverable_sha256'].items():
            if sha(HERE / name) != expected:
                raise ValueError(f'Sealed A01 deliverable changed: {name}')
    print(json.dumps({'checked_files': len(manifest['files']), 'result': 'passed', 'old_root_unchanged': True}))


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action', choices=('capture', 'verify'))
    parser.add_argument('--reference-root', type=Path, default=Path('D:/AIMe'))
    parser.add_argument('--date')
    args = parser.parse_args()
    root = args.reference_root.resolve(strict=True)
    if root == HERE or HERE.is_relative_to(root):
        raise ValueError('Evidence output must be outside the reference root')
    if args.action == 'capture':
        if not args.date:
            parser.error('capture requires local --date YYYY/MM/DD')
        capture(root, args.date)
    else:
        verify(root)


if __name__ == '__main__':
    main()
