"""A34 compatibility gate using frozen A01 inputs and existing native tests."""
from __future__ import annotations

import argparse
from datetime import datetime
import hashlib
import json
import math
from pathlib import Path
import re
import subprocess
import sys
import uuid
import xml.etree.ElementTree as ET

sys.path.insert(0, str(Path(__file__).resolve().parent))
import aime

ROOT = aime.ROOT
PYTHON = ROOT / 'shared/runtime/r2/python/python.exe'
CTEST = aime.CMAKE.with_name('ctest.exe')
RETIRED = {
    'BenchmarkTests': ('BenchmarkContractsTests', 'BenchmarkResultTests', 'WorkerControlTests', 'BenchmarkWorkflowIntegrationChecks'),
    'BenchmarkSessionTests': ('WorkerControlTests', 'WorkerRuntimeTests', 'BenchmarkWorkflowIntegrationChecks'),
    'ControlPanelTests': ('AIMeDesktopTests', 'ParameterEditModelTests', 'ConfigurationServiceTests',
                          'ProfileCoordinatorTests', 'HotkeyEditorTests', 'LogServiceTests'),
    'ToolchainConsistencyTests': ('ModelContractTests', 'CoreInferenceInputsTests', 'CorePathContractTests', 'BenchmarkContractsTests'),
}
COVERAGE = {
    'F01': ('CoreInstanceTests', 'ControlClientTests', 'controller'),
    'F02': ('controller', 'ProcessSupervisionTests'),
    'F03': ('controller', 'RuntimeStateModelTests'),
    'F04': ('SettingsStoreTests', 'ConfigurationServiceTests', 'profile'),
    'F05': ('AimRuntimeTests', 'ConfigurationServiceTests', 'controller'),
    'F06': ('RuntimeStateModelTests', 'AIMeDesktopTests', 'candidate'),
    'F07': ('BenchmarkContractsTests', 'AimRuntimeTests', 'RuntimeStateModelTests'),
    'F08': ('CoordinateTransformTests', 'RuntimeStateModelTests'),
    'F09': ('ModelContractTests', 'DiagnosticServiceTests', 'candidate'),
    'F10': ('DebugPreviewTests', 'AIMeDesktopTests', 'preview'),
    'F11': ('TrackingConfigTests', 'TrackingParameterManifestTests', 'ParameterEditModelTests', 'candidate'),
    'F12': ('ParameterEditModelTests', 'ProfileCoordinatorTests', 'profile'),
    'F13': ('ProfileCodecTests', 'TrackingProfileTests', 'profile'),
    'F14': ('AnalysisPackageReaderTests', 'DataMigrationTests', 'ProfileCodecTests'),
    'F15': ('WorkerControlTests', 'BenchmarkWorkflowIntegrationChecks'),
    'F16': ('AimRuntimeTests', 'BenchmarkContractsTests', 'BenchmarkResultTests', 'BenchmarkWorkflowIntegrationChecks'),
    'F17': ('HotkeyEditorTests', 'ConfigurationServiceTests', 'hotkeys'),
    'F18': ('RuntimeLogTests', 'LogServiceTests', 'logs'),
    'F19': ('BenchmarkContractsTests', 'BenchmarkWorkflowIntegrationChecks'),
    'F20': ('WorkerControlTests', 'BenchmarkWorkflowIntegrationChecks'),
    'F21': ('BenchmarkHistoryTests', 'BenchmarkResultReaderTests', 'BenchmarkResultsViewTests', 'AnalysisPackageReaderTests'),
    'F22': ('ProcessSupervisionTests', 'BenchmarkWorkflowIntegrationChecks'),
    'F23': ('DataMigrationTests', 'SettingsStoreTests', 'TrackingProfileTests'),
    'F24': ('AimRuntimeTests', 'CoordinateTransformTests', 'CoreInferenceInputsTests', 'candidate', 'logs'),
}
# These files contain the implemented v2 context, loader, instance, logging and
# parameter-publication adapters. Pure computation outside them remains A01 bytes.
CORE_ADAPTERS = {
    'include/detector/OnnxDetector.hpp', 'include/ModelContract.hpp',
    'include/MouseController.hpp', 'include/RuntimeControl.hpp', 'include/TrackingConfig.hpp',
    'src/detector/OnnxDetector.cpp', 'src/main.cpp', 'src/ModelContract.cpp',
    'src/MouseController.cpp', 'src/RuntimeControl.cpp', 'src/TrackingConfig.cpp',
}


def require(condition, code):
    if not condition:
        raise ValueError(code)


def source_check(state, candidate):
    inputs = state['steps']['R01']['files']
    frozen = ROOT / 'build/release-inputs' / candidate
    for name, digest in inputs.items():
        path = Path(name)
        require(not path.is_absolute() and not path.drive and '..' not in path.parts, 'A34_INPUT_PATH')
        require(aime.sha(ROOT / path) == digest and aime.sha(frozen / path) == digest,
                'A34_INPUT_CHANGED: ' + name)
    manifest = aime.read(ROOT / 'docs/baseline/baseline_manifest.json')
    preserved = []
    for name, entry in manifest['files'].items():
        path = Path(name)
        if (path.parts[:2] != ('workspace', 'src') and path.parts[:2] != ('workspace', 'include')):
            continue
        if path.suffix not in ('.cpp', '.hpp', '.cu', '.cuh') or path.relative_to('workspace').as_posix() in CORE_ADAPTERS:
            continue
        require(aime.sha(ROOT / path) == entry['sha256'], 'A34_ALGORITHM_PROVENANCE_REQUIRED: ' + name)
        preserved.append(name)
    require(len(preserved) >= 30, 'A34_CORE_BASELINE_EMPTY')
    for name in ('TRACKING_PARAMETERS.json', 'MODEL_CONTRACT.json'):
        require(aime.sha(ROOT / 'workspace' / name) == aime.sha(ROOT / 'docs/baseline/fixtures' / name)
                == manifest['files']['workspace/' + name]['sha256'],
                'A34_CONTRACT_CHANGED: ' + name)
    protected_functions = {}
    for file, owner, methods in (
        ('src/detector/OnnxDetector.cpp', 'OnnxDetector',
         ('runGpuOutput', 'postprocessRaw', 'warmUp', 'runCorrectnessSelfTest', 'infer')),
        ('src/MouseController.cpp', 'MouseController', ('MoveRelative', 'fire', 'selectDriver')),
    ):
        sources = [(root / 'workspace' / file).read_text(encoding='utf-8')
                   for root in (ROOT, Path(manifest['reference_root']))]
        for method in methods:
            bodies = []
            for source in sources:
                signature = re.search(r'^.*\b' + owner + '::' + method + r'\(', source, re.MULTILINE)
                require(signature is not None, 'A34_CORE_FUNCTION_MISSING: ' + method)
                start = signature.start()
                bodies.append(source[start:source.index('\n}', start) + 2])
            require(bodies[0] == bodies[1], 'A34_ALGORITHM_PROVENANCE_REQUIRED: ' + method)
            protected_functions[owner + '::' + method] = hashlib.sha256(bodies[0].encode('utf-8')).hexdigest()
    return {'candidate_input_count': len(inputs), 'preserved_computation_files': preserved,
            'adapter_files': sorted(CORE_ADAPTERS), 'protected_functions': protected_functions}


def candidate_control(report):
    profile = aime.read(ROOT / 'docs/baseline/fixtures/default_profile.json')
    manifest = aime.read(ROOT / 'docs/baseline/fixtures/TRACKING_PARAMETERS.json')
    actual = report['parameters']['parameters']
    require(set(actual) == set(profile['parameters']) and len(actual) == 129, 'A34_PARAMETER_NAMES')
    for entry in manifest['parameter_entries']:
        name = entry['name']
        value, expected = actual[name], profile['parameters'][name]
        require(type(value) is bool if entry['type'] == 'boolean' else
                type(value) is int if entry['type'] == 'integer' else
                type(value) in (int, float), 'A34_PARAMETER_TYPE: ' + name)
        require(value == expected if isinstance(expected, bool) else
                math.isclose(value, expected, rel_tol=1e-6, abs_tol=1e-9), 'A34_PARAMETER_DEFAULT: ' + name)
    require(report['parameters']['profile_sha256'].lower() == profile['profile_sha256'].lower(), 'A34_PROFILE_SHA')
    status = report['status']
    require(status['paused'] is True and status['gpu_mode_self_test_passed'] is True, 'A34_REAL_GPU_SELF_TEST')
    require(status['active_gpu_mode'] == 'tensorrt-rtx-end-to-end-topk-300' and
            status['gpu_mode_fallback_reason'] == '', 'A34_GPU_MODE')
    model = aime.read(ROOT / 'docs/baseline/fixtures/MODEL_CONTRACT.json')
    require(status['model_input_shape'] == [1, 3, 320, 320] and status['model_output_shape'] == [1, 300, 6]
            and status['model_class_remap'] == [1, 0, 3, 2] and status['model_adapter'] == 'EndToEndTopK300'
            and status['model_sha256'].lower() == model['model_sha256'].lower(), 'A34_MODEL_IDENTITY')
    return {'parameters': 129, 'modules': len(manifest['module_definitions']),
            'gpu_self_test': 'passed', 'algorithm_revision': status['algorithm_revision'],
            'profile_sha256': profile['profile_sha256'], 'model_sha256': status['model_sha256']}


def supported_tests(names):
    require(not set(RETIRED) & names, 'A34_RETIRED_TEST_REGISTERED')
    for replacements in RETIRED.values():
        require(set(replacements) <= names, 'A34_LEGACY_REPLACEMENT_MISSING')
    require({'UIAcceptanceDpi1', 'UIAcceptanceDpi1.5', 'UIAcceptanceDpi2', 'UIAcceptanceMixedDpi'} <= names,
            'A34_UI_MATRIX_MISSING')
    return names


def qt_results(registry):
    reports = {}
    for test in registry['tests']:
        command = test.get('command', [])
        for index, argument in enumerate(command[:-1]):
            if argument != '-o' or ',' not in command[index + 1]:
                continue
            filename, format_name = command[index + 1].rsplit(',', 1)
            if format_name not in ('xunitxml', 'junitxml'):
                continue
            path = Path(filename).resolve()
            require(path.is_relative_to(ROOT / 'build'), 'A34_QT_EVIDENCE_PATH')
            cases = list(ET.parse(path).getroot().iter('testcase'))
            require(cases and not any(case.find(kind) is not None for case in cases
                                     for kind in ('failure', 'error')), 'A34_QT_CASE_FAILED')
            reports[test['name']] = {'path': str(path), 'cases': len(cases),
                                    'skips': [{'name': case.attrib['name'],
                                               'reason': case.find('skipped').attrib.get('message', '')}
                                              for case in cases if case.find('skipped') is not None]}
    return reports


def ctest_results(path):
    root = ET.parse(path).getroot()
    cases = list(root.iter('testcase'))
    require(cases and not any(case.find(kind) is not None for case in cases
                              for kind in ('failure', 'error', 'skipped')), 'A34_CTEST_NOT_PASSED')
    names = {case.attrib['name'] for case in cases}
    return supported_tests(names)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--candidate-id', required=True)
    args = parser.parse_args()
    require(re.fullmatch(r'[A-Za-z0-9][A-Za-z0-9._-]{0,63}', args.candidate_id), 'A34_CANDIDATE_ID')
    state = aime.read(ROOT / 'build/verification' / args.candidate_id / 'candidate-state.json')
    package = Path(state['package'])
    require(state['candidate_id'] == args.candidate_id and
            package.resolve() == (ROOT / 'build/staging' / args.candidate_id / 'AIMe-v2.0-win-x64').resolve(),
            'A34_CANDIDATE_PACKAGE')
    output = ROOT / 'build/verification/A34'
    run_root = output / ('run-' + datetime.now().strftime('%Y%m%d-%H%M') + '-' + uuid.uuid4().hex[:8])
    run_root.mkdir(parents=True)
    report = {'schema': 'aime.v2.compatibility-checks.v1', 'task_id': 'A34', 'status': 'incomplete',
              'date': datetime.now().strftime('%Y/%m/%d'), 'time': datetime.now().strftime('%H:%M'),
              'candidate_id': args.candidate_id, 'package': str(package), 'checks': {},
              'legacy_replacements': RETIRED, 'functional_coverage': COVERAGE}

    def command(label, argv, timeout=600, cwd=ROOT):
        log = run_root / (label + '.log')
        with log.open('wb') as stream:
            completed = subprocess.run([str(arg) for arg in argv], cwd=cwd, stdin=subprocess.DEVNULL,
                                       stdout=stream, stderr=subprocess.STDOUT, timeout=timeout,
                                       creationflags=subprocess.CREATE_NO_WINDOW)
        report['checks'][label] = {'exit_code': completed.returncode, 'log': str(log)}
        aime.write(run_root / 'result.json', report)
        print(label + ': ' + ('passed' if completed.returncode == 0 else 'failed'), flush=True)
        require(completed.returncode == 0, 'A34_COMMAND_FAILED: ' + label)
        return log

    def python(label, file, *argv, timeout=600):
        return command(label, [PYTHON, '-I', '-B', '-X', 'utf8', ROOT / file, *argv], timeout)

    try:
        report['source'] = source_check(state, args.candidate_id)
        python('baseline', 'docs/baseline/baseline.py', 'verify')
        command('configure', [aime.CMAKE, '--preset', 'test-release'], cwd=ROOT / 'workspace')
        command('build', [aime.CMAKE, '--build', '--preset', 'test-release'], cwd=ROOT / 'workspace')
        registry_log = command('ctest-registry', [CTEST, '--preset', 'test-release', '--show-only=json-v1'],
                               cwd=ROOT / 'workspace')
        registry = json.loads(registry_log.read_text(encoding='utf-8'))
        registered = supported_tests({test['name'] for test in registry['tests']})
        junit = run_root / 'ctest.xml'
        command('ctest', [CTEST, '--preset', 'test-release', '-j', '1', '--timeout', '120',
                          '--output-junit', junit],
                timeout=1200, cwd=ROOT / 'workspace')
        names = ctest_results(junit)
        require(names == registered, 'A34_REGISTERED_RESULT_SET_MISMATCH')
        report['qt_case_results'] = qt_results(registry)
        for label, file, argv in (
            ('controller', 'workspace/tests/desktop/AppControllerIntegrationChecks.py', ()),
            ('preview', 'workspace/tests/desktop/AppControllerIntegrationChecks.py', ('--preview-only',)),
            ('logs', 'workspace/tests/desktop/AppControllerIntegrationChecks.py', ('--logs-only',)),
            ('profile', 'workspace/tests/desktop/ProfileCoordinatorIntegrationChecks.py', ()),
            ('hotkeys', 'workspace/tests/desktop/ProfileCoordinatorIntegrationChecks.py', ('--hotkeys',)),
        ):
            python(label, file, *argv)
            names.add(label)
        log = python('candidate', 'workspace/tests/CandidateRuntimeChecks.py', '--package', package)
        result = json.loads(log.read_text(encoding='utf-8'))
        runtime = aime.read(result['evidence'])
        report['candidate_runtime'] = {'evidence': result['evidence'],
                                      **candidate_control(aime.read(runtime['control_report']))}
        names.add('candidate')
        require(all(set(checks) <= names for checks in COVERAGE.values()), 'A34_FUNCTIONAL_COVERAGE_MISSING')
        require(source_check(state, args.candidate_id) == report['source'], 'A34_INPUT_CHANGED_DURING_TEST')
        python('baseline-final', 'docs/baseline/baseline.py', 'verify')
        report.update(status='complete', ctest_count=len(ctest_results(junit)),
                      functional_count=len(COVERAGE), checked_pages=5, passed=sorted(names))
    except (OSError, ValueError, KeyError, TypeError, subprocess.SubprocessError, ET.ParseError) as error:
        report['error'] = type(error).__name__ + ': ' + str(error)
        raise
    finally:
        aime.write(run_root / 'result.json', report)
        aime.write(output / 'result.json', {**report, 'run_evidence': str(run_root / 'result.json')})
    print(json.dumps({'status': report['status'], 'evidence': str(output / 'result.json')}))


if __name__ == '__main__':
    main()
