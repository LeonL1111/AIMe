"""Exercise first-party resource checks and fail-closed pinned PKI configuration."""
from __future__ import annotations

import argparse
import copy
import json
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import aime
import PeReleaseChecks as checks

DESKTOP = ROOT / 'build/gui-dev/bin/desktop/AIMe.exe'
CORE = ROOT / 'build/dev/bin/core/AIMeCore.exe'


class SigningMetadataTests(unittest.TestCase):
    def test_exact_first_party_whitelist(self):
        value = checks.signing_policy()
        for name in ('core/onnxruntime.dll', '../AIMe.exe', 'AIMeCore.exe'):
            invalid = copy.deepcopy(value)
            invalid['first_party'][1]['path'] = name
            with patch.object(checks, 'read', return_value=invalid):
                with self.assertRaisesRegex(ValueError, 'SIGNING_POLICY'):
                    checks.signing_policy()

    def test_manifest_privilege_architecture_and_identity(self):
        path = ROOT / 'workspace/resources/Desktop.manifest'
        raw = path.read_bytes()
        checks.manifest_identity(raw, 'AIMe2.Desktop', '2.1.0.0')
        for old, new in [(b'asInvoker', b'requireAdministrator'), (b'amd64', b'x86'),
                         (b'AIMe2.Desktop', b'Other.Desktop'), (b'PerMonitorV2', b'System'),
                         (b'uiAccess="false"', b'uiAccess="true"')]:
            with self.assertRaises(ValueError):
                checks.manifest_identity(raw.replace(old, new), 'AIMe2.Desktop', '2.1.0.0')

    def test_pe_machine_subsystem(self):
        with tempfile.TemporaryDirectory(prefix='a31-header-', dir=ROOT / 'build') as folder:
            file = Path(folder) / 'test.exe'
            data = bytearray(512)
            data[:2] = b'MZ'
            struct.pack_into('<I', data, 0x3c, 0x80)
            data[0x80:0x84] = b'PE\0\0'
            struct.pack_into('<H', data, 0x84, 0x8664)
            struct.pack_into('<H', data, 0x98, 0x20b)
            struct.pack_into('<H', data, 0x98 + 68, 2)
            file.write_bytes(data)
            checks.pe_header(file, 2)
            with self.assertRaisesRegex(ValueError, 'PE_SUBSYSTEM'):
                checks.pe_header(file, 3)
            struct.pack_into('<H', data, 0x84, 0x14c)
            file.write_bytes(data)
            with self.assertRaisesRegex(ValueError, 'PE_ARCHITECTURE'):
                checks.pe_header(file, 2)

    def test_actual_resources_and_mismatched_version_icon(self):
        entries = checks.signing_policy()['first_party']
        icon = ROOT / 'workspace/resources/AIMe.ico'
        for file, entry in zip((DESKTOP, CORE), entries):
            self.assertTrue(file.is_file(), str(file))
            checks.pe_header(file, entry['subsystem'])
            self.assertEqual(checks.pe_resources(file, entry, '2.1.0.0', icon)['execution_level'], 'asInvoker')
            with self.assertRaisesRegex(ValueError, 'PE_MANIFEST_IDENTITY'):
                checks.pe_resources(file, entry, '2.0.0.0', icon)
        with tempfile.TemporaryDirectory(prefix='a31-icon-', dir=ROOT / 'build') as folder:
            invalid = Path(folder) / 'invalid.ico'
            data = bytearray(icon.read_bytes())
            data[-1000] ^= 1
            invalid.write_bytes(data)
            with self.assertRaisesRegex(ValueError, 'PE_ICON_BYTES'):
                checks.pe_resources(DESKTOP, entries[0], '2.1.0.0', invalid)

    def test_current_key_public_pins_and_reuse(self):
        first = aime.signing_identity()
        self.assertEqual(first['key_export_policy'], 'NonExportable')
        self.assertEqual(aime.sha(ROOT / 'docs/signing/development.cer'), first['identity']['certificate_der_sha256'])
        self.assertEqual(aime.signing_identity(initialize=True)['identity'], first['identity'])
        self.assertEqual(aime.signing_identity()['identity'], first['identity'])

    def test_changed_or_missing_identity_rejected_without_key_creation(self):
        with tempfile.TemporaryDirectory(prefix='a31-pin-', dir=ROOT / 'build') as folder:
            target = Path(folder)
            for relative in ('tools/SigningIdentity.ps1', 'shared/signing-policy.json',
                             'docs/signing/development-identity.json', 'docs/signing/development.cer',
                             'build/local/signing-identity.json'):
                destination = target / relative
                destination.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(ROOT / relative, destination)
            command = [shutil.which('pwsh'), '-NoProfile', '-NonInteractive', '-File',
                       str(target / 'tools/SigningIdentity.ps1'), '-Action', 'Check']
            def run():
                # Native Windows diagnostics may use the console code page; the
                # ASCII failure codes below must still be present in every case.
                return subprocess.run(command, capture_output=True, text=True, encoding='utf-8', errors='replace')
            self.assertEqual(run().returncode, 0)
            identity = target / 'docs/signing/development-identity.json'
            original = identity.read_bytes()
            for field, invalid in [('certificate_der_sha256', '0' * 64), ('subject_public_key_info_sha256', '0' * 64),
                                   ('code_signing_eku', '1.3.6.1.5.5.7.3.1'), ('not_after_utc', '2000-01-01T00:00:00Z')]:
                value = json.loads(original)
                value[field] = invalid
                aime.write(identity, value)
                result = run()
                self.assertNotEqual(result.returncode, 0)
                self.assertIn('SIGNING_PUBLIC_PIN', result.stderr)
            identity.write_bytes(original)
            cer = target / 'docs/signing/development.cer'
            original_cer = cer.read_bytes()
            cer.write_bytes(original_cer + b'changed')
            result = run()
            self.assertNotEqual(result.returncode, 0)
            self.assertIn('SIGNING_PUBLIC_CER', result.stderr)
            cer.write_bytes(original_cer)
            (target / 'build/local/signing-identity.json').unlink()
            result = run()
            self.assertNotEqual(result.returncode, 0)
            self.assertIn('SIGNING_IDENTITY_NOT_INITIALIZED', result.stderr)


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--desktop', type=Path, default=DESKTOP)
    parser.add_argument('--core', type=Path, default=CORE)
    args, remaining = parser.parse_known_args()
    DESKTOP, CORE = args.desktop, args.core
    unittest.main(argv=[sys.argv[0], *remaining])
