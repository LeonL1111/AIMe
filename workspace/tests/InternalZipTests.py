"""Check unsigned ZIP roundtrip, integrity failures and extraction boundaries."""
from __future__ import annotations

from contextlib import contextmanager
import argparse
import hashlib
import json
from pathlib import Path
import sys
import shutil
import tempfile
import unittest
import zipfile
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
sys.path.insert(0, str(ROOT / 'workspace/tests'))
import aime
SIGNED_PACKAGE = None
APP_VERSION = aime.read(ROOT / 'AIMe.json')['version']
PACKAGE_PREFIX = aime.package_name(APP_VERSION) + '/'


class InternalZipTests(unittest.TestCase):
    def archive(self, root, *, record=None, members=None, distribution_status='unsigned-internal-candidate', app_version=APP_VERSION):
        content = b'public synthetic unsigned candidate fixture'
        hashes = {'schema': 'aime.v2.hash-manifest.v1', 'distribution_status': distribution_status,
                  'files': {'AIMe.exe': record or {'size': len(content), 'sha256': hashlib.sha256(content).hexdigest()}}}
        file = root / ('fixture-' + str(len(list(root.glob('*.zip')))) + '.zip')
        with zipfile.ZipFile(file, 'x', zipfile.ZIP_DEFLATED, allowZip64=True) as bundle:
            prefix = aime.package_name(app_version) + '/'
            bundle.writestr(prefix + 'AIMe.exe', content)
            bundle.writestr(prefix + 'SHA256SUMS.json', json.dumps(hashes))
            for name, value in members or []:
                if isinstance(name, str):
                    item = zipfile.ZipInfo(name)
                    item.filename = name  # Preserve malformed names; Windows ZipInfo normalizes backslashes.
                    name = item
                bundle.writestr(name, value)
        return file

    def test_explicit_previous_version_roundtrip(self):
        with tempfile.TemporaryDirectory(prefix='v21-previous-zip-', dir=ROOT / 'build') as folder:
            root = Path(folder); archive = self.archive(root, app_version='v2.0')
            with self.assertRaisesRegex(ValueError, 'INTERNAL_ZIP_MEMBER_PATH'):
                aime.internal_archive_members(archive)
            manifest = aime.internal_archive_members(archive, app_version='v2.0')
            extracted = aime.extract_internal_archive(archive, root / 'previous', app_version='v2.0')
            self.assertEqual(extracted.name, 'AIMe-v2.0-win-x64')
            self.assertEqual(aime.inventory(extracted), {name: value['sha256'] for name, value in manifest['files'].items()} |
                             {'SHA256SUMS.json': aime.sha(extracted / 'SHA256SUMS.json')})

    def test_roundtrip_new_unicode_directory(self):
        with tempfile.TemporaryDirectory(prefix='a30-zip-', dir=ROOT / 'build') as folder:
            root = Path(folder)
            archive = self.archive(root)
            manifest = aime.internal_archive_members(archive)
            package = aime.extract_internal_archive(archive, root / '全新 中文 空格路径')
            self.assertEqual(aime.sha(package / 'AIMe.exe'), manifest['files']['AIMe.exe']['sha256'])
            with self.assertRaisesRegex(ValueError, 'INTERNAL_ZIP_DESTINATION_EXISTS'):
                aime.extract_internal_archive(archive, package.parent)

    def test_hash_mismatch_and_bad_record(self):
        with tempfile.TemporaryDirectory(prefix='a30-hash-', dir=ROOT / 'build') as folder:
            root = Path(folder)
            archive = self.archive(root, record={'size': len(b'public synthetic unsigned candidate fixture'), 'sha256': '0' * 64})
            with self.assertRaisesRegex(ValueError, 'INTERNAL_ZIP_HASH_MISMATCH'):
                aime.internal_archive_members(archive)
            archive = self.archive(root, record={'size': True, 'sha256': '0' * 64})
            with self.assertRaisesRegex(ValueError, 'INTERNAL_ZIP_HASH_RECORD'):
                aime.internal_archive_members(archive)

    def test_paths_duplicates_links_and_undeclared_members(self):
        with tempfile.TemporaryDirectory(prefix='a30-path-', dir=ROOT / 'build') as folder:
            root = Path(folder)
            cases = [('outside/file', 'INTERNAL_ZIP_MEMBER_PATH'),
                     (PACKAGE_PREFIX + '../escape', 'CTX_PATH_COMPONENT'),
                     (PACKAGE_PREFIX + 'core\\escape', 'INTERNAL_ZIP_MEMBER_PATH'),
                     (PACKAGE_PREFIX + 'aime.EXE', 'INTERNAL_ZIP_DUPLICATE'),
                     (PACKAGE_PREFIX + 'extra', 'INTERNAL_ZIP_HASH_MANIFEST')]
            for name, error in cases:
                with self.subTest(name=name):
                    archive = self.archive(root, members=[(name, b'fixture')])
                    with self.assertRaisesRegex(ValueError, error):
                        aime.internal_archive_members(archive)
            link = zipfile.ZipInfo(PACKAGE_PREFIX + 'link')
            link.create_system = 3; link.external_attr = 0o120777 << 16
            archive = self.archive(root, members=[(link, b'AIMe.exe')])
            with self.assertRaisesRegex(ValueError, 'INTERNAL_ZIP_LINK'):
                aime.internal_archive_members(archive)


class SignedZipTests(unittest.TestCase):
    @contextmanager
    def candidate(self):
        import SignatureTests
        import PeReleaseChecks
        with tempfile.TemporaryDirectory(prefix='dd03-seal-', dir=ROOT / 'build') as folder:
            helper = SignatureTests.SignaturePolicyTests()
            root, build, unsigned, state_file, metadata, original, identity = helper.signing_fixture(folder)
            (unsigned / 'README.zh-CN.md').write_text('synthetic local acceptance fixture', encoding='utf-8')
            state = aime.read(state_file)
            state['source_commit'] = '1' * 40
            state['steps']['R06']['inventory_sha256'] = hashlib.sha256(aime.canonical(aime.inventory(unsigned))).hexdigest()
            aime.write(state_file, state)
            def execute(args, **kwargs):
                if 'sign' in args:
                    file = Path(args[-1]); file.write_bytes(file.read_bytes() + b'synthetic-signature')
                return ''
            with (patch.object(aime, 'ROOT', root), patch.object(aime, 'BUILD', build),
                  patch.object(aime, 'signing_identity', return_value={'identity': identity}),
                  patch.object(PeReleaseChecks, 'verify_package', return_value={}),
                  patch.object(aime, 'run', side_effect=execute),
                  patch.object(aime, 'signature_check', side_effect=lambda file, *a, **k:
                      {'result': 'passed', 'file_sha256': aime.sha(file), 'timestamp_chain_valid': True})):
                result = aime.sign_candidate('fixture')
                yield root, build, unsigned, Path(result['signed_package']), state_file

    def test_signed_roundtrip_manifest_hash_and_explicit_acceptance_state(self):
        with self.candidate() as (root, build, unsigned, signed, state_file):
            before = aime.inventory(signed, include_bytecode=True)
            sealed = aime.signed_zip('fixture')
            self.assertEqual(aime.inventory(signed, include_bytecode=True), before)
            archive = Path(sealed['archive'])
            self.assertEqual(sealed['zip']['sha256'], aime.sha(archive))
            with zipfile.ZipFile(archive) as bundle:
                self.assertEqual(bundle.namelist(), sorted(bundle.namelist()))
                data = bundle.read(PACKAGE_PREFIX + 'SHA256SUMS.json')
            self.assertEqual(sealed['payload_manifest']['sha256'], hashlib.sha256(data).hexdigest())
            self.assertEqual(sealed['payload_manifest']['size'], len(data))
            extracted = aime.extract_internal_archive(archive, root / '验收 新解压', distribution_status='signed-development-candidate')
            actual = aime.inventory(extracted, include_bytecode=True); actual.pop('SHA256SUMS.json')
            self.assertEqual(actual, before)
            with self.assertRaisesRegex(ValueError, 'LOCAL_STATE_ORDER'):
                aime.local_candidate_transition('fixture', 'local-complete')
            self.assertEqual(aime.local_candidate_transition('fixture', 'local-verifying')['status'], 'local-verifying')
            report = archive.parent / 'acceptance.json'
            aime.write(report, {'schema': 'aime.v2.local-acceptance.v1', 'status': 'local-complete'})
            with self.assertRaisesRegex(ValueError, 'LOCAL_ACCEPTANCE_INCOMPLETE'):
                aime.local_candidate_transition('fixture', 'local-complete', report)
            self.assertEqual(aime.read(state_file)['status'], 'local-verifying')
            acceptance = {'schema': 'aime.v2.local-acceptance.v1', 'status': 'local-complete',
                          'candidate_id': 'fixture', 'zip_sha256': sealed['zip']['sha256'],
                          'payload_manifest_sha256': sealed['payload_manifest']['sha256'],
                          'build_id': sealed['build_id'], 'release_id': sealed['release_id'],
                          'source_commit': sealed['source_commit'], 'input_manifest_sha256': sealed['input_manifest_sha256'],
                          'gates': {'DD' + str(n).zfill(2): 'pass' for n in range(1, 10)},
                          'restoration': {'result': 'passed', **{key: True for key in
                              ('account_removed', 'profile_removed', 'root_restored', 'directory_dacl_restored',
                               'owned_processes_exited', 'host_stores_unchanged', 'my_private_key_preserved')}},
                          'evidence': [{'path': str(build / 'verification/fixture/signing/result.json'),
                                        'sha256': '0' * 64}]}
            aime.write(report, acceptance)
            with self.assertRaisesRegex(ValueError, 'LOCAL_ACCEPTANCE_EVIDENCE_CHANGED'):
                aime.local_candidate_transition('fixture', 'local-complete', report)
            acceptance['evidence'][0]['sha256'] = aime.sha(acceptance['evidence'][0]['path'])
            acceptance['restoration']['root_restored'] = False
            aime.write(report, acceptance)
            with self.assertRaisesRegex(ValueError, 'LOCAL_ACCEPTANCE_INCOMPLETE'):
                aime.local_candidate_transition('fixture', 'local-complete', report)
            acceptance['restoration']['root_restored'] = True
            aime.write(report, acceptance)
            with self.assertRaisesRegex(ValueError, 'LOCAL_ACCEPTANCE_DIRECT_RESULTS_MISSING'):
                aime.local_candidate_transition('fixture', 'local-complete', report)
            for task in ('DD07', 'DD08', 'DD09'):
                path = build / 'verification/fixture' / (task + '.json')
                aime.write(path, {'task_id': task, 'status': 'complete', **{key: acceptance[key] for key in
                    ('candidate_id', 'build_id', 'release_id', 'zip_sha256', 'payload_manifest_sha256')}})
                acceptance['evidence'].append({'task_id': task, 'path': str(path), 'sha256': aime.sha(path)})
            aime.write(report, acceptance)
            self.assertEqual(aime.local_candidate_transition('fixture', 'local-complete', report)['status'], 'local-complete')
            with self.assertRaisesRegex(ValueError, 'SEALED_CANDIDATE_STATE'):
                aime.signed_zip('fixture')

    def test_old_state_payload_metadata_and_signature_errors_are_rejected(self):
        for kind in ('old-state', 'unsigned-change', 'unsigned-metadata-change', 'supplier-change', 'metadata-change', 'bad-signature'):
            with self.subTest(kind=kind), self.candidate() as (root, build, unsigned, signed, state_file):
                state = aime.read(state_file)
                if kind == 'old-state':
                    state['status'] = 'signed-awaiting-dual-environment'; aime.write(state_file, state)
                elif kind == 'unsigned-change':
                    (unsigned / 'AIMe.exe').write_bytes(b'changed unsigned artifact')
                elif kind == 'unsigned-metadata-change':
                    metadata = aime.read(unsigned / 'release.json')
                    metadata['components']['desktop']['artifact_sha256'] = '0' * 64
                    aime.write(unsigned / 'release.json', metadata)
                elif kind == 'supplier-change':
                    (signed / 'core/vendor.dll').write_bytes(b'changed supplier')
                elif kind == 'metadata-change':
                    metadata = aime.read(signed / 'release.json'); metadata['zip_sha256'] = '0' * 64
                    aime.write(signed / 'release.json', metadata)
                else:
                    aime.signature_check.side_effect = ValueError('fixture signature rejection')
                with self.assertRaises(ValueError):
                    aime.signed_zip('fixture')
                self.assertFalse((root / 'dist/local/fixture').exists())
                self.assertNotEqual(aime.read(state_file)['status'], 'local-complete')

    def test_publish_failure_preserves_existing_output_and_failed_state(self):
        with self.candidate() as (root, build, unsigned, signed, state_file):
            with patch.object(Path, 'rename', side_effect=OSError('synthetic interrupted publish')):
                with self.assertRaisesRegex(OSError, 'interrupted publish'):
                    aime.signed_zip('fixture')
            self.assertEqual(aime.read(state_file)['status'], 'failed')
            self.assertFalse((root / 'dist/local/fixture').exists())
            self.assertTrue(list((root / 'dist/local').glob('*.tmp')))
        with self.candidate() as (root, build, unsigned, signed, state_file):
            target = root / 'dist/local/fixture'; target.mkdir(parents=True)
            marker = target / 'keep.txt'; marker.write_text('existing release', encoding='utf-8')
            with self.assertRaisesRegex(ValueError, 'SEALED_OUTPUT_EXISTS'):
                aime.signed_zip('fixture')
            self.assertEqual(marker.read_text(encoding='utf-8'), 'existing release')

    def test_signed_archive_status_encryption_and_size_limits(self):
        with tempfile.TemporaryDirectory(prefix='dd03-archive-', dir=ROOT / 'build') as folder:
            archive = InternalZipTests().archive(Path(folder), distribution_status='signed-development-candidate')
            with self.assertRaisesRegex(ValueError, 'INTERNAL_ZIP_HASH_MANIFEST'):
                aime.internal_archive_members(archive)
            aime.internal_archive_members(archive, distribution_status='signed-development-candidate')
            for size, flags, message in ((1024**3 + 1, 0, 'SIZE_LIMIT'), (1, 1, 'MEMBER_PATH')):
                item = zipfile.ZipInfo(PACKAGE_PREFIX + 'AIMe.exe'); item.file_size = size; item.flag_bits = flags
                with patch.object(zipfile.ZipFile, 'infolist', return_value=[item]):
                    with self.assertRaisesRegex(ValueError, message):
                        aime.internal_archive_members(archive, distribution_status='signed-development-candidate')

class ActualSignedZipTests(unittest.TestCase):
    def test_real_signed_copies_and_corrupted_digest(self):
        original = SIGNED_PACKAGE
        self.assertIsNotNone(original, 'Use --signed-package for explicit real PE fixture checks')
        self.assertTrue(original.is_dir(), 'Explicit real signed candidate fixture is required')
        identity = original / 'licenses/signing/development-identity.json'
        with tempfile.TemporaryDirectory(prefix='dd03-real-signed-', dir=ROOT / 'build') as folder:
            for name in ('AIMe.exe', 'core/AIMeCore.exe'):
                copy = Path(folder) / Path(name).name
                shutil.copyfile(original / name, copy)
                self.assertEqual(aime.signature_check(copy, identity)['file_sha256'], aime.sha(original / name))
                damaged = bytearray(copy.read_bytes()); damaged[1024] ^= 1; copy.write_bytes(damaged)
                with self.assertRaises(ValueError):
                    aime.signature_check(copy, identity)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(add_help=False)
    parser.add_argument('--signed-package', type=Path)
    args, remaining = parser.parse_known_args()
    SIGNED_PACKAGE = args.signed_package
    tests = ['InternalZipTests', 'SignedZipTests']
    if SIGNED_PACKAGE is not None:
        tests.append('ActualSignedZipTests')
    unittest.main(argv=[sys.argv[0], *remaining], defaultTest=tests)
