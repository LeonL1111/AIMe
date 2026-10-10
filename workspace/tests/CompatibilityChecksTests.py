"""Negative acceptance tests for the A34 candidate and evidence gates."""
from __future__ import annotations

import copy
from pathlib import Path
import sys
import tempfile
import unittest
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import CompatibilityChecks as gate


class CompatibilityChecksTests(unittest.TestCase):
    def report(self):
        profile = gate.aime.read(ROOT / 'workspace/defaults/profile.template.json')
        model = gate.aime.read(ROOT / 'docs/baseline/fixtures/MODEL_CONTRACT.json')
        return {'parameters': {'parameters': profile['parameters'], 'profile_sha256': profile['profile_sha256']},
                'status': {'paused': True, 'gpu_mode_self_test_passed': True,
                           'active_gpu_mode': 'tensorrt-rtx-end-to-end-topk-300', 'gpu_mode_fallback_reason': '',
                           'model_input_shape': [1, 3, 320, 320], 'model_output_shape': [1, 300, 6],
                           'model_class_remap': [1, 0, 3, 2], 'model_adapter': 'EndToEndTopK300',
                           'model_sha256': model['model_sha256'], 'algorithm_revision': 'fixture'}}

    def test_parameter_and_actual_self_test_gates(self):
        original = self.report()
        self.assertEqual(gate.candidate_control(original)['parameters'], 133)
        for group, key, value in (
            ('parameters', 'profile_sha256', '0' * 64),
            ('status', 'gpu_mode_self_test_passed', False),
            ('status', 'paused', False),
            ('status', 'model_output_shape', [1, 8400, 8]),
            ('status', 'model_sha256', '0' * 64),
            ('status', 'gpu_mode_fallback_reason', 'fallback'),
        ):
            changed = copy.deepcopy(original)
            changed[group][key] = value
            with self.subTest(group=group, key=key), self.assertRaises(ValueError):
                gate.candidate_control(changed)
        for replacement in (False, 321):
            changed = copy.deepcopy(original)
            changed['parameters']['parameters']['model.width'] = replacement
            with self.subTest(value=replacement), self.assertRaises(ValueError):
                gate.candidate_control(changed)
        changed = copy.deepcopy(original)
        del changed['parameters']['parameters']['model.width']
        with self.assertRaisesRegex(ValueError, 'A34_PARAMETER_NAMES'):
            gate.candidate_control(changed)
        for name, value in (('control.x_enabled', False), ('control.y_enabled', 1),
                            ('control.x_tracking_ratio', 1.5), ('control.y_tracking_ratio', 0.5)):
            changed = copy.deepcopy(original)
            changed['parameters']['parameters'][name] = value
            with self.subTest(name=name), self.assertRaises(ValueError):
                gate.candidate_control(changed)

    def test_supported_registry_rejects_retired_tests(self):
        names = {name for replacements in gate.RETIRED.values() for name in replacements}
        names.update(('UIAcceptanceDpi1', 'UIAcceptanceDpi1.5', 'UIAcceptanceDpi2', 'UIAcceptanceMixedDpi'))
        self.assertEqual(gate.supported_tests(names), names)
        for retired in gate.RETIRED:
            with self.subTest(retired=retired), self.assertRaisesRegex(ValueError, 'A34_RETIRED_TEST_REGISTERED'):
                gate.supported_tests(names | {retired})

    def test_qt_xml_skip_is_reported_and_failure_rejected(self):
        with tempfile.TemporaryDirectory(dir=ROOT / 'build', prefix='dd02-qt-') as directory:
            path = Path(directory) / 'qt.xml'
            root = ET.Element('testsuite')
            case = ET.SubElement(root, 'testcase', name='mixedScreens')
            ET.SubElement(case, 'skipped', message='Only one display is available')
            ET.ElementTree(root).write(path)
            registry = {'tests': [{'name': 'UIAcceptanceMixedDpi', 'command': ['fixture', '-o', str(path) + ',xunitxml']}]}
            self.assertEqual(gate.qt_results(registry)['UIAcceptanceMixedDpi']['skips'],
                             [{'name': 'mixedScreens', 'reason': 'Only one display is available'}])
            ET.SubElement(case, 'failure')
            ET.ElementTree(root).write(path)
            with self.assertRaisesRegex(ValueError, 'A34_QT_CASE_FAILED'):
                gate.qt_results(registry)

    def test_evidence_requires_all_replacements_and_passed_cases(self):
        names = {test for tests in gate.RETIRED.values() for test in tests}
        names.update(('UIAcceptanceDpi1', 'UIAcceptanceDpi1.5', 'UIAcceptanceDpi2', 'UIAcceptanceMixedDpi'))
        with tempfile.TemporaryDirectory(dir=ROOT / 'build', prefix='a34-evidence-') as directory:
            path = Path(directory) / 'ctest.xml'
            root = ET.Element('testsuite')
            for name in sorted(names):
                ET.SubElement(root, 'testcase', name=name)
            ET.ElementTree(root).write(path)
            self.assertEqual(gate.ctest_results(path), names)
            for kind in ('failure', 'error', 'skipped'):
                child = ET.SubElement(root[0], kind)
                ET.ElementTree(root).write(path)
                with self.subTest(kind=kind), self.assertRaisesRegex(ValueError, 'A34_CTEST_NOT_PASSED'):
                    gate.ctest_results(path)
                root[0].remove(child)
            root.remove(next(case for case in root if case.attrib['name'] == 'WorkerControlTests'))
            ET.ElementTree(root).write(path)
            with self.assertRaisesRegex(ValueError, 'A34_LEGACY_REPLACEMENT_MISSING'):
                gate.ctest_results(path)


if __name__ == '__main__':
    unittest.main()
