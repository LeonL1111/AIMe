"""Check unsigned ZIP roundtrip, integrity failures and extraction boundaries."""
from __future__ import annotations

import hashlib
import json
from pathlib import Path
import sys
import tempfile
import unittest
import zipfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import aime


class InternalZipTests(unittest.TestCase):
    def archive(self, root, *, record=None, members=None):
        content = b'public synthetic unsigned candidate fixture'
        hashes = {'schema': 'aime.v2.hash-manifest.v1', 'distribution_status': 'unsigned-internal-candidate',
                  'files': {'AIMe.exe': record or {'size': len(content), 'sha256': hashlib.sha256(content).hexdigest()}}}
        file = root / ('fixture-' + str(len(list(root.glob('*.zip')))) + '.zip')
        with zipfile.ZipFile(file, 'x', zipfile.ZIP_DEFLATED, allowZip64=True) as bundle:
            bundle.writestr('AIMe-v2.0-win-x64/AIMe.exe', content)
            bundle.writestr('AIMe-v2.0-win-x64/SHA256SUMS.json', json.dumps(hashes))
            for name, value in members or []:
                if isinstance(name, str):
                    item = zipfile.ZipInfo(name)
                    item.filename = name  # Preserve malformed names; Windows ZipInfo normalizes backslashes.
                    name = item
                bundle.writestr(name, value)
        return file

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
                     ('AIMe-v2.0-win-x64/../escape', 'CTX_PATH_COMPONENT'),
                     ('AIMe-v2.0-win-x64/core\\escape', 'INTERNAL_ZIP_MEMBER_PATH'),
                     ('AIMe-v2.0-win-x64/aime.EXE', 'INTERNAL_ZIP_DUPLICATE'),
                     ('AIMe-v2.0-win-x64/extra', 'INTERNAL_ZIP_HASH_MANIFEST')]
            for name, error in cases:
                with self.subTest(name=name):
                    archive = self.archive(root, members=[(name, b'fixture')])
                    with self.assertRaisesRegex(ValueError, error):
                        aime.internal_archive_members(archive)
            link = zipfile.ZipInfo('AIMe-v2.0-win-x64/link')
            link.create_system = 3; link.external_attr = 0o120777 << 16
            archive = self.archive(root, members=[(link, b'AIMe.exe')])
            with self.assertRaisesRegex(ValueError, 'INTERNAL_ZIP_LINK'):
                aime.internal_archive_members(archive)


if __name__ == '__main__':
    unittest.main()
