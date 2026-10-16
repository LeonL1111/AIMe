"""Exercise signing boundaries, failure retention and actual Authenticode negatives."""
from __future__ import annotations

import argparse
import copy
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import aime
import PeReleaseChecks

SIGNED = None
EVIDENCE = None


class SignaturePolicyTests(unittest.TestCase):
    def test_supplier_byte_changes_and_extra_members_are_rejected(self):
        with tempfile.TemporaryDirectory(prefix='a32-inventory-', dir=ROOT / 'build') as directory:
            root = Path(directory)
            for name in ('AIMe.exe', 'vendor.dll', 'release.json'):
                (root / name).write_bytes(b'original')
            original = aime.inventory(root)
            (root / 'AIMe.exe').write_bytes(b'signed')
            aime.signed_inventory(original, root, {'AIMe.exe'}, {'files': {}})
            (root / 'vendor.dll').write_bytes(b'modified supplier')
            with self.assertRaisesRegex(ValueError, 'SUPPLIER_OR_PAYLOAD_CHANGED'):
                aime.signed_inventory(original, root, {'AIMe.exe'}, {'files': {}})
            (root / 'vendor.dll').write_bytes(b'original')
            (root / 'unexpected.dll').write_bytes(b'extra')
            with self.assertRaisesRegex(ValueError, 'MEMBER_SET_CHANGED'):
                aime.signed_inventory(original, root, {'AIMe.exe'}, {'files': {}})

    def test_changed_signtool_hash_is_rejected(self):
        lock = aime.read(ROOT / 'shared/toolchain.lock.json')
        tool = Path(lock['tools']['windows_sdk']['signtool'])
        self.assertEqual(aime.signing_tool(ROOT), tool)
        record = next(entry for entry in lock['pe_metadata'] if Path(entry['path']) == tool)
        record['sha256'] = '0' * 64
        with patch.object(aime, 'read', return_value=lock):
            with self.assertRaisesRegex(ValueError, 'SIGNATURE_TOOL_LOCK'):
                aime.signing_tool(ROOT)

    def signing_fixture(self, directory):
        root = Path(directory)
        candidate_id = 'fixture'
        build = root / 'build'
        inputs = build / 'release-inputs' / candidate_id
        version = aime.read(ROOT / 'AIMe.json')['version']
        package = build / 'staging' / candidate_id / aime.package_name(version)
        policy = PeReleaseChecks.signing_policy()
        identity = aime.read(ROOT / 'docs/signing/development-identity.json')
        files = {}
        for name in ('shared/signing-policy.json', 'shared/toolchain.lock.json'):
            destination = inputs / name
            destination.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(ROOT / name, destination)
            files[name] = aime.sha(destination)
        aime.write(inputs / 'shared/r2.lock.json', {'files': {}})
        for name in ('AIMe.exe', 'core/AIMeCore.exe', 'core/vendor.dll'):
            file = package / name
            file.parent.mkdir(parents=True, exist_ok=True)
            file.write_bytes(b'unsigned-fixture:' + name.encode())
        aime.write(package / policy['public_identity'], identity)
        aime.write(package / 'licenses/signing/signing-policy.json', policy)
        shutil.copyfile(ROOT / 'docs/signing/development.cer', package / policy['public_certificate'])
        aime.write(package / 'licenses/provenance.json', {'supplier_files': {
            'core/vendor.dll': {'sha256': aime.sha(package / 'core/vendor.dll'), 'original_signature_status': 'NotSigned'}}})
        metadata = {'candidate_id': candidate_id, 'distribution_status': 'unsigned-internal-candidate',
                    'build_id': 'b' * 64, 'release_id': version + '-b' + 'b' * 16,
                    'components': {role: {'component_id': role + '-input-id', 'path': name,
                                         'artifact_sha256': aime.sha(package / name)}
                                   for name, role in [('AIMe.exe', 'desktop'), ('core/AIMeCore.exe', 'core')]}}
        aime.write(package / 'release.json', metadata)
        original = aime.inventory(package)
        state_file = build / 'verification' / candidate_id / 'candidate-state.json'
        aime.write(state_file, {'candidate_id': candidate_id, 'status': 'payload-ready', 'next_step': 'R07',
                               'package': str(package), 'steps': {'R01': {'files': files}, 'R06': {
                                   'inventory_sha256': hashlib.sha256(aime.canonical(original)).hexdigest()}}})
        return root, build, package, state_file, metadata, original, identity

    def test_signing_keeps_unsigned_bytes_and_synchronizes_actual_artifacts(self):
        with tempfile.TemporaryDirectory(prefix='a32-sign-', dir=ROOT / 'build') as directory:
            root, build, unsigned, state_file, metadata, original, identity = self.signing_fixture(directory)
            commands = []
            def execute(args, **kwargs):
                commands.append([str(arg) for arg in args])
                if 'sign' in args:
                    file = Path(args[-1])
                    file.write_bytes(file.read_bytes() + b'signed-fixture')
                return ''
            with (patch.object(aime, 'ROOT', root), patch.object(aime, 'BUILD', build),
                  patch.object(aime, 'signing_identity', return_value={'identity': identity}),
                  patch.object(PeReleaseChecks, 'verify_package', return_value={}),
                  patch.object(aime, 'run', side_effect=execute),
                  patch.object(aime, 'signature_check', side_effect=lambda file, *a, **k:
                      {'result': 'passed', 'file_sha256': aime.sha(file), 'timestamp_chain_valid': True})):
                result = aime.sign_candidate('fixture')
                with self.assertRaisesRegex(ValueError, 'SIGNATURE_CANDIDATE_STATE'):
                    aime.sign_candidate('fixture')
            signed = Path(result['signed_package'])
            final = aime.read(signed / 'release.json')
            self.assertEqual(aime.inventory(unsigned), original)
            self.assertEqual(final['build_id'], metadata['build_id'])
            self.assertEqual(final['release_id'], metadata['release_id'])
            for role, component in final['components'].items():
                self.assertEqual(component['component_id'], metadata['components'][role]['component_id'])
                self.assertEqual(component['artifact_sha256'], aime.sha(signed / component['path']))
                self.assertNotEqual(component['artifact_sha256'], metadata['components'][role]['artifact_sha256'])
            self.assertEqual(aime.sha(signed / 'core/vendor.dll'), original['core/vendor.dll'])
            self.assertEqual(aime.read(state_file)['next_step'], 'signed-zip')
            self.assertEqual(result['status'], 'signed-candidate-ready')
            self.assertEqual(len([command for command in commands if 'sign' in command]), 2)
            self.assertNotIn('checks', final)

    def test_timestamp_failure_is_bounded_and_preserves_failed_evidence(self):
        with tempfile.TemporaryDirectory(prefix='a32-fail-', dir=ROOT / 'build') as directory:
            root, build, unsigned, state_file, _, original, identity = self.signing_fixture(directory)
            attempts = []
            def execute(args, **kwargs):
                if 'sign' in args:
                    self.assertEqual(kwargs['timeout'], 90)
                    attempts.append(str(args[-1]))
                    raise RuntimeError('fixture timestamp service failed')
                return ''
            with (patch.object(aime, 'ROOT', root), patch.object(aime, 'BUILD', build),
                  patch.object(aime, 'signing_identity', return_value={'identity': identity}),
                  patch.object(PeReleaseChecks, 'verify_package', return_value={}),
                  patch.object(aime, 'run', side_effect=execute)):
                with self.assertRaisesRegex(RuntimeError, 'ATTEMPTS_EXHAUSTED'):
                    aime.sign_candidate('fixture')
            self.assertEqual(len(attempts), 3)
            self.assertEqual(aime.inventory(unsigned), original)
            self.assertEqual(aime.read(state_file)['status'], 'failed')
            failed = aime.read(state_file.parent / 'signing/result.json')
            self.assertEqual(failed['status'], 'failed')
            self.assertEqual(len(failed['files']['AIMe.exe']['attempts']), 3)
            self.assertTrue(all(Path(file).exists() for file in attempts))

    def test_default_lab_guard_exits_before_account_or_certificate_operations(self):
        command = [str(Path('C:/Windows/System32/WindowsPowerShell/v1.0/powershell.exe')),
                   '-NoLogo', '-NoProfile', '-NonInteractive', '-File', str(ROOT / 'tools/SignatureTrustLab.ps1'),
                   '-Directory', str(ROOT / 'build/verification/A32/guard'), '-SignTool', str(aime.signing_tool(ROOT)),
                   '-ExpectedThumbprint', aime.read(ROOT / 'docs/signing/development-identity.json')['thumbprint']]
        result = subprocess.run(command, capture_output=True, timeout=20)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn(b'SIGNATURE_LAB_INTERACTIVE_TRUST_REQUIRED', result.stdout + result.stderr)

    def test_isolated_maintenance_entry_resolves_modules_and_rejects_invalid_id(self):
        result = subprocess.run([str(ROOT / 'shared/runtime/r2/python/python.exe'), '-I', '-B', '-X', 'utf8',
                                 str(ROOT / 'tools/aime.py'), 'sign-candidate', '--candidate-id', '../outside'],
                                capture_output=True, timeout=20)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn(b'CTX_IDENTIFIER', result.stderr)
        self.assertNotIn(b'ModuleNotFoundError', result.stderr)

    def test_isolated_signed_payload_reaches_policy_validation(self):
        with tempfile.TemporaryDirectory(prefix='signed-isolated-', dir=ROOT / 'build') as directory:
            script = """
import importlib.util
from pathlib import Path
import sys
spec = importlib.util.spec_from_file_location('isolated_aime', sys.argv[1])
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)
folder = Path(sys.argv[2])
try:
    module.check_signed_payload(folder, folder, folder, {}, unsigned_inventory_sha256='')
except FileNotFoundError as error:
    assert Path(error.filename) == folder / 'shared/signing-policy.json'
    print('POLICY_GATE_REACHED')
else:
    raise AssertionError('missing signing policy was accepted')
"""
            result = subprocess.run(
                [str(ROOT / 'shared/runtime/r2/python/python.exe'), '-I', '-B', '-X', 'utf8', '-c', script,
                 str(ROOT / 'tools/aime.py'), directory], capture_output=True, timeout=20)
            self.assertEqual(result.returncode, 0, result.stderr.decode('utf-8', errors='replace'))
            self.assertIn(b'POLICY_GATE_REACHED', result.stdout)


@unittest.skipUnless(SIGNED is not None, 'Actual signed fixture supplied by explicit maintenance verification')
class ActualSignatureTests(unittest.TestCase):
    def setUp(self):
        if EVIDENCE:
            self.folder = EVIDENCE / self._testMethodName
            self.folder.mkdir(parents=True, exist_ok=False)
        else:
            self.temporary = tempfile.TemporaryDirectory(prefix='a32-negative-', dir=ROOT / 'build')
            self.addCleanup(self.temporary.cleanup)
            self.folder = Path(self.temporary.name)
        self.identity = ROOT / 'docs/signing/development-identity.json'
        self.tool = aime.signing_tool(ROOT)

    def copy(self, source):
        destination = self.folder / 'fixture.exe'
        shutil.copyfile(source, destination)
        return destination

    def sign_without_timestamp(self, file):
        aime.run([self.tool, 'sign', '/fd', 'SHA256', '/sha1', aime.read(self.identity)['thumbprint'], '/s', 'My', file],
                 timeout=30, log=self.folder / 'sign.log')

    def test_pinned_signature_and_trusted_timestamp_chain(self):
        file = self.copy(SIGNED)
        checks = aime.signature_check(file, self.identity)
        self.assertTrue(checks['timestamp_chain_valid'])
        self.assertEqual(checks['file_sha256'], aime.sha(file))
        aime.write(self.folder / 'checks.json', checks)

    def test_unsigned_is_rejected(self):
        file = self.copy(ROOT / 'build/gui-dev/bin/desktop/AIMe.exe')
        with self.assertRaisesRegex(ValueError, 'SIGNATURE_WINDOWS_STATUS: 0x800B0100'):
            aime.signature_check(file, self.identity)

    def test_corrupted_digest_is_rejected(self):
        file = self.copy(SIGNED)
        data = bytearray(file.read_bytes())
        data[0x50] ^= 1
        file.write_bytes(data)
        with self.assertRaisesRegex(ValueError, 'SIGNATURE_WINDOWS_STATUS: 0x80096010'):
            aime.signature_check(file, self.identity)

    def test_supplier_certificate_is_rejected(self):
        file = self.copy(self.tool)
        with self.assertRaisesRegex(ValueError, 'SIGNATURE_CERTIFICATE_PIN'):
            aime.signature_check(file, self.identity)

    def test_missing_timestamp_is_rejected(self):
        file = self.copy(ROOT / 'build/gui-dev/bin/desktop/AIMe.exe')
        self.sign_without_timestamp(file)
        with self.assertRaisesRegex(ValueError, 'SIGNATURE_RFC3161_MISSING'):
            aime.signature_check(file, self.identity)

    def test_failed_timestamp_is_rejected(self):
        file = self.copy(ROOT / 'build/gui-dev/bin/desktop/AIMe.exe')
        with self.assertRaises(RuntimeError):
            aime.run([self.tool, 'sign', '/fd', 'SHA256', '/sha1', aime.read(self.identity)['thumbprint'], '/s', 'My',
                      '/tr', 'http://127.0.0.1:1', '/td', 'SHA256', file], timeout=20, log=self.folder / 'sign.log')
        with self.assertRaises(ValueError):
            aime.signature_check(file, self.identity)


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--signed-fixture', type=Path)
    parser.add_argument('--evidence', type=Path)
    args, remaining = parser.parse_known_args()
    SIGNED = args.signed_fixture.absolute() if args.signed_fixture else None
    EVIDENCE = args.evidence.absolute() if args.evidence else None
    if SIGNED is not None and not SIGNED.is_file():
        parser.error('--signed-fixture must identify an actual signed PE')
    if EVIDENCE is not None and (SIGNED is None or EVIDENCE.exists()):
        parser.error('--evidence requires a signed fixture and a fresh output directory')
    ActualSignatureTests.__unittest_skip__ = SIGNED is None
    unittest.main(argv=[sys.argv[0], *remaining])
