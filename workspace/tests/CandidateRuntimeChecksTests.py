"""Developer checks for exact lab boundaries, observations and short-run resource budgets."""
from __future__ import annotations

import copy
import base64
import zipfile
import os
import re
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import Mock, patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import aime
import CandidateRuntimeChecks as checks


class CandidateRuntimeChecksTests(unittest.TestCase):
    def snapshot(self, moment=0, **changes):
        value = {'pid': 123, 'creation_filetime': '123456789', 'executable': 'D:/fixture/AIMe.exe',
                 'private_bytes': 100 * 1024 * 1024, 'handles': 100, 'threads': 10,
                 'observed_monotonic': moment}
        value.update(changes)
        return value

    def test_missing_observations_and_pid_reuse_are_rejected(self):
        snapshots = {label: self.snapshot(index) for index, label in enumerate(('B0', 'B1', 'B2'))}
        with self.assertRaisesRegex(ValueError, 'SAMPLES_MISSING'):
            checks.resource_budgets(snapshots, [])
        del snapshots['B1']
        with self.assertRaisesRegex(ValueError, 'SAMPLES_MISSING'):
            checks.resource_budgets(snapshots, [self.snapshot()])
        snapshots['B1'] = self.snapshot(1, creation_filetime='99999')
        with self.assertRaisesRegex(ValueError, 'PID_REUSE'):
            checks.resource_budgets(snapshots, [self.snapshot()])

    def test_simple_budgets_distinguish_growth_stable_step_and_recovery(self):
        for metric, over in [('handles', 20), ('threads', 3), ('private_bytes', 70 * 1024 * 1024)]:
            with self.subTest(metric=metric):
                b0 = self.snapshot()
                b1 = self.snapshot(1, **{metric: b0[metric] + over // 2})
                b2 = self.snapshot(2, **{metric: b0[metric] + over})
                snapshots = {'B0': b0, 'B1': b1, 'B2': b2}
                result = checks.resource_budgets(snapshots, [b0, b1, b2])
                self.assertEqual(result['result'], 'failed')
                snapshots['B1'][metric] = snapshots['B2'][metric]
                self.assertEqual(checks.resource_budgets(snapshots, list(snapshots.values()))['result'], 'review-required')
                snapshots['B2'][metric] = b0[metric]
                self.assertEqual(checks.resource_budgets(snapshots, list(snapshots.values()))['result'], 'passed')

    def test_private_bytes_budget_uses_twenty_percent_for_large_baseline(self):
        snapshots = {label: self.snapshot(index, private_bytes=1024 * 1024 * 1024)
                     for index, label in enumerate(('B0', 'B1', 'B2'))}
        result = checks.resource_budgets(snapshots, list(snapshots.values()))
        self.assertEqual(result['comparisons']['private_bytes']['budget'], 1024 * 1024 * 1024 // 5)

    def test_corrupt_or_reordered_observations_are_rejected(self):
        base = {label: self.snapshot(index) for index, label in enumerate(('B0', 'B1', 'B2'))}
        for changes in ({'handles': True}, {'threads': -1}, {'private_bytes': None},
                        {'pid': True}, {'creation_filetime': 'not-a-time'}):
            snapshots = copy.deepcopy(base)
            snapshots['B1'].update(changes)
            with self.assertRaisesRegex(ValueError, 'SAMPLE_INVALID'):
                checks.resource_budgets(snapshots, list(snapshots.values()))
        for moment in (0, float('nan'), float('inf')):
            snapshots = copy.deepcopy(base)
            snapshots['B1']['observed_monotonic'] = moment
            with self.assertRaisesRegex(ValueError, 'TIMELINE_INVALID'):
                checks.resource_budgets(snapshots, list(snapshots.values()))

    def test_lab_paths_reject_overlap_payload_drift_and_links(self):
        with tempfile.TemporaryDirectory(prefix='dd04-paths-', dir=ROOT / 'build') as folder:
            base = Path(folder)
            package, evidence = base / '中文 程序', base / '证据'
            package.mkdir(); evidence.mkdir()
            member = package / 'AIMe.exe'; member.write_bytes(b'developer path fixture')
            before = aime.inventory(package)
            self.assertEqual(checks.lab_paths(package, evidence, expected_inventory=before), (package, evidence))
            for wrong in (package, package / 'inside', base):
                wrong.mkdir(exist_ok=True)
                with self.assertRaisesRegex(ValueError, 'PATH_OVERLAP'):
                    checks.lab_paths(package, wrong)
            with self.assertRaisesRegex(ValueError, 'ABSOLUTE_PATH'):
                checks.lab_paths(Path('relative'), evidence)
            member.write_bytes(b'changed')
            with self.assertRaisesRegex(ValueError, 'PAYLOAD_DRIFT'):
                checks.lab_paths(package, evidence, expected_inventory=before)
            alias = package / 'alias.exe'; os.link(member, alias)
            with self.assertRaisesRegex(ValueError, 'CTX_HARDLINK'):
                checks.lab_paths(package, evidence)

    def test_lab_binding_rejects_zip_manifest_and_extracted_payload_drift(self):
        with tempfile.TemporaryDirectory(prefix='dd04-bind-', dir=ROOT / 'build') as folder:
            base = Path(folder); package = base / 'package'; package.mkdir()
            (package / 'AIMe.exe').write_bytes(b'payload binding mechanism fixture')
            identity = {'candidate_id': 'dd04-fixture', 'build_id': 'fixture-build', 'release_id': 'fixture-release'}
            aime.write(package / 'release.json', identity)
            files = {name: {'sha256': value, 'size': (package / name).stat().st_size}
                     for name, value in aime.inventory(package).items()}
            manifest = {'schema': 'aime.v2.hash-manifest.v1', 'distribution_status': 'signed-development-candidate', 'files': files}
            aime.write(package / 'SHA256SUMS.json', manifest)
            original_manifest = (package / 'SHA256SUMS.json').read_bytes()
            archive = base / 'fixture.zip'
            with zipfile.ZipFile(archive, 'x') as bundle:
                for file in package.iterdir():
                    bundle.write(file, aime.package_name() + '/' + file.name)
            seal_file = base / 'SEALED_CANDIDATE.json'
            seal = {'schema': 'aime.v2.sealed-candidate.v1', 'status': 'sealed-zip-candidate', **identity,
                    'source_commit': '0'*40, 'archive': str(archive),
                    'zip': {'sha256': aime.sha(archive), 'size': archive.stat().st_size},
                    'payload_manifest': {'sha256': aime.sha(package / 'SHA256SUMS.json'), 'size': len(original_manifest)}}
            aime.write(seal_file, seal)
            binding = checks.lab_binding(package, seal_file)
            self.assertEqual(binding['inventory'], aime.inventory(package, include_bytecode=True))
            extra = package / 'unexpected.pyc'; extra.write_bytes(b'not part of sealed payload')
            with self.assertRaisesRegex(ValueError, 'PAYLOAD_DRIFT'):
                checks.lab_binding(package, seal_file)
            extra.unlink()
            aime.write(package / 'SHA256SUMS.json', {})
            with self.assertRaisesRegex(ValueError, 'MANIFEST_DRIFT'):
                checks.lab_binding(package, seal_file)
            (package / 'SHA256SUMS.json').write_bytes(original_manifest)
            with archive.open('ab') as stream:
                stream.write(b'archive changed')
            with self.assertRaisesRegex(ValueError, 'ZIP_DRIFT'):
                checks.lab_binding(package, seal_file)

    def test_lab_identity_rejects_wrong_sid_account_and_profile(self):
        with tempfile.TemporaryDirectory(prefix='dd04-users-', dir=ROOT / 'build') as folder:
            base = Path(folder); name = 'AIMeSig012345abcdef'; sid = 'S-1-5-21-1-2-3-1001'
            profile = base / name
            checks.lab_user(name, sid, profile, base)
            checks.lab_user(name, sid, base / (name + '.PC'), base)
            for wrong in ('Administrator', name + 'suffix', '../' + name):
                with self.assertRaisesRegex(ValueError, 'ACCOUNT_NAME'):
                    checks.lab_user(wrong, sid, profile, base)
            for wrong in ('S-1-5-18', 'S-1-5-32-544', 'S-1-5-21-1-2-3-500', sid + 'junk'):
                with self.assertRaisesRegex(ValueError, 'ACCOUNT_SID'):
                    checks.lab_user(name, wrong, profile, base)
            for wrong in (base / 'other', base / 'nested' / name, base.parent / name):
                with self.assertRaisesRegex(ValueError, 'PROFILE_BOUNDARY'):
                    checks.lab_user(name, sid, wrong, base)

    def test_module_origins_require_loaded_modules_and_exact_approved_paths(self):
        with tempfile.TemporaryDirectory(prefix='dd04-modules-', dir=ROOT / 'build') as folder:
            package = Path(folder) / 'package'; package.mkdir()
            library = package / 'Qt6Core.dll'; library.write_bytes(b'payload origin fixture')
            module = {'path': str(library), 'sha256': aime.sha(library)}
            self.assertEqual(checks.module_origins([module], package, {}, {'qt6core.dll'}, payload_inventory=aime.inventory(package))['result'], 'passed')
            with self.assertRaisesRegex(ValueError, 'REQUIRED_MISSING'):
                checks.module_origins([module], package, {}, {'qwindows.dll'}, payload_inventory=aime.inventory(package))
            with self.assertRaisesRegex(ValueError, 'PAYLOAD_HASH'):
                checks.module_origins([{**module, 'sha256': '0' * 64}], package, {}, set(), payload_inventory=aime.inventory(package))
            external = Path(folder) / 'Qt6Core.dll'; external.write_bytes(b'outside payload')
            external_module = {'path': str(external), 'sha256': aime.sha(external)}
            with self.assertRaisesRegex(ValueError, 'EXTERNAL_ORIGIN'):
                checks.module_origins([external_module], package, {}, set(), payload_inventory=aime.inventory(package))
            second = external.with_name('second.dll'); second.write_bytes(b'another outside payload')
            with self.assertRaises(ValueError) as rejected:
                checks.module_origins([external_module, {'path': str(second), 'sha256': aime.sha(second)}], package,
                                     {}, set(), payload_inventory=aime.inventory(package))
            self.assertIn(str(external).replace('\\', '\\\\'), str(rejected.exception))
            self.assertIn(str(second).replace('\\', '\\\\'), str(rejected.exception))
            allowed = {str(external.resolve()): aime.sha(external)}
            with self.assertRaisesRegex(ValueError, 'EXTERNAL_ORIGIN'):
                checks.module_origins([external_module], package, allowed, set(), payload_inventory=aime.inventory(package))
            system = Path(os.environ['SystemRoot']) / 'System32/kernel32.dll'
            system_module = {'path': str(system), 'sha256': aime.sha(system)}
            allowed = {str(system.resolve()): aime.sha(system)}
            self.assertEqual(checks.module_origins([system_module], package, allowed, {'kernel32.dll'},
                                                  payload_inventory=aime.inventory(package))['result'], 'passed')
            with self.assertRaisesRegex(ValueError, 'SAMPLES_MISSING'):
                checks.module_origins([], package, allowed, set(), payload_inventory=aime.inventory(package))
            for name in ('icu.dll', 'WinTypes.dll', 'kernel.appcore.dll', 'umpdc.dll', 'Windows.UI.dll',
                         'Windows.UI.Immersive.dll', 'directxdatabasehelper.dll', 'DataExchange.dll',
                         'input.dll', 'ktmw32.dll', 'TextShaping.dll', 'OneCoreCommonProxyStub.dll',
                         'psapi.dll', 'drvstore.dll', 'mfcore.dll', 'RTWorkQ.dll', 'gpapi.dll'):
                system_file = system.with_name(name)
                if system_file.is_file():
                    system_module = {'path': str(system_file), 'sha256': aime.sha(system_file)}
                    approved = checks.lab_system_modules([system_module], {'system_dlls': [], 'driver_dlls': []})
                    self.assertEqual(checks.module_origins([system_module], package, approved, {name.lower()},
                                                          payload_inventory=aime.inventory(package))['result'], 'passed')
            for driver in system.parent.joinpath('DriverStore/FileRepository').glob('nv*/nvcuda64.dll'):
                module = {'path': str(driver), 'sha256': aime.sha(driver)}
                approved = checks.lab_system_modules([module], {'system_dlls': [], 'driver_dlls': []})
                self.assertEqual(checks.module_origins([module], package, approved, {'nvcuda64.dll'},
                                                      payload_inventory=aime.inventory(package))['result'], 'passed')
            tip = system.with_name('wetype_tip.dll')
            if tip.is_file():
                injected = {'path': str(tip), 'sha256': aime.sha(tip)}
                approved = checks.lab_system_modules([injected], {'system_dlls': [], 'driver_dlls': []})
                self.assertEqual(approved, {})
                with self.assertRaisesRegex(ValueError, 'EXTERNAL_ORIGIN'):
                    checks.module_origins([injected], package, approved, set(), payload_inventory=aime.inventory(package))

    def test_root_recovery_skips_already_confirmed_restoration(self):
        source = (ROOT / 'tools/SignatureTrustLab.ps1').read_text(encoding='utf-8')
        function = re.search(r'function Restore-LabRoot \{.*?\n\}', source, re.S).group(0)
        probe = function + r"""
$result=@{root_restored=$true;root_import_attempted=$true}
Restore-LabRoot
if(-not $result.root_restored){throw 'confirmed restoration changed'}
$result=@{root_restored=$false;root_import_attempted=$false}
Restore-LabRoot
if(-not $result.root_restored){throw 'untouched root not restored'}
$result=@{root_restored=$false;root_import_attempted=$true;initial_root_absent=$false}
$rejected=$false;try{Restore-LabRoot}catch{if($_.Exception.Message -ceq 'SIGNATURE_LAB_ROOT_BASELINE'){$rejected=$true}else{throw}}
if(-not $rejected){throw 'pending unsafe restoration accepted'}
'passed'
"""
        powershell = Path(os.environ['SystemRoot']) / 'System32/WindowsPowerShell/v1.0/powershell.exe'
        result = subprocess.run([str(powershell), '-NoLogo', '-NoProfile', '-NonInteractive', '-Command', probe],
                                capture_output=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stderr.decode('utf-8', errors='replace'))
        self.assertIn(b'passed', result.stdout)

    def test_native_unicode_keyboard_input_roundtrips_escaped_text(self):
        script = next(value for value in checks.ui_action.__code__.co_consts
                      if isinstance(value, str) and 'public static class AIMeLabUiDpi' in value)
        native = re.search(r"Add-Type -TypeDefinition @'\n(.*?)\n'@", script, re.S).group(1)
        action = '[AIMeLabUiDpi]::TypeUnicode($owned.Id,$text)'
        probe = r"""
$ErrorActionPreference='Stop'
Add-Type -TypeDefinition @'
NATIVE_DEFINITION
'@
Add-Type -AssemblyName System.Windows.Forms
$form=[Windows.Forms.Form]::new();$form.Text='AIMe keyboard entry check';$form.ShowInTaskbar=$true
$edit=[Windows.Forms.TextBox]::new();$edit.Name='benchmark_scenario';$edit.Text='previous';$form.Controls.Add($edit)
# The legacy .NET Framework single-line Edit fixture needs the Qt Ctrl+A behavior explicitly.
$edit.add_KeyDown({if($_.Control -and $_.KeyCode -eq [Windows.Forms.Keys]::A){$edit.SelectAll();$_.SuppressKeyPress=$true}})
try {
 $form.Show();$form.Activate();$null=$edit.Focus();[Windows.Forms.Application]::DoEvents()
 $deadline=[DateTime]::UtcNow.AddSeconds(2)
 while([AIMeLabUiDpi]::ForegroundOwner() -ne $PID -and [DateTime]::UtcNow -lt $deadline){
  [Windows.Forms.Application]::DoEvents();Start-Sleep -Milliseconds 20
 }
 if([AIMeLabUiDpi]::ForegroundOwner() -ne $PID){throw 'editor did not receive foreground'}
 $owned=@{Id=$PID}
 foreach($bad in @("bad`ntext",("x"*4097),([string][char]0xd83d),([string][char]0xde00))){
  $rejected=$false;try{[AIMeLabUiDpi]::TypeUnicode($PID,$bad)}catch{if($_.Exception.InnerException.Message -ceq 'LOCAL_UI_TEXT_INPUT'){$rejected=$true}else{throw}}
  if(-not $rejected -or $edit.Text -cne 'previous'){throw 'invalid keyboard input was accepted'}
 }
 $rejected=$false;try{[AIMeLabUiDpi]::TypeUnicode([uint32]::MaxValue,'wrong owner')}catch{if($_.Exception.InnerException.Message -ceq 'LOCAL_UI_TEXT_FOCUS'){$rejected=$true}else{throw}}
 if(-not $rejected -or $edit.Text -cne 'previous'){throw 'foreign foreground was accepted'}
 foreach($text in @('回退 {+^%~()[]} 验证 😀','',('x'*4096))){
 $form.Activate();$null=$edit.Focus();[Windows.Forms.Application]::DoEvents()
 if([AIMeLabUiDpi]::ForegroundOwner() -ne $PID){throw 'editor did not receive foreground for input case'}
 $operation={ACTION_DEFINITION}
 & $operation
 [Windows.Forms.Application]::DoEvents()
 $deadline=[DateTime]::UtcNow.AddSeconds(2)
 while($edit.Text -cne $text -and [DateTime]::UtcNow -lt $deadline){
  if([AIMeLabUiDpi]::ForegroundOwner() -ne $PID){throw ('editor lost foreground; input length='+$text.Length+'; foreground='+[AIMeLabUiDpi]::ForegroundOwner())}
  [Windows.Forms.Application]::DoEvents();Start-Sleep -Milliseconds 20
 }
 if($edit.Text -cne $text){
  [Console]::OutputEncoding=[Text.UTF8Encoding]::new($false)
  @{expected_length=$text.Length;actual_length=$edit.Text.Length}|ConvertTo-Json -Compress
  throw 'Unicode input did not roundtrip'
 }
 }
 [AIMeLabUiDpi]::TypeUnicode($PID,'末尾😀',$false)
 [Windows.Forms.Application]::DoEvents()
 if($edit.Text -cne (('x'*4096)+'末尾😀')){throw 'Unicode append did not roundtrip'}
} finally {$form.Close();$form.Dispose()}
'passed'
""".replace('NATIVE_DEFINITION', native).replace('ACTION_DEFINITION', action)
        powershell = Path(os.environ['SystemRoot']) / 'System32/WindowsPowerShell/v1.0/powershell.exe'
        result = subprocess.run([str(powershell), '-NoLogo', '-NoProfile', '-NonInteractive', '-Mta', '-Command', probe],
                                capture_output=True, timeout=20)
        self.assertEqual(result.returncode, 0, result.stdout.decode('utf-8', errors='replace') + result.stderr.decode('utf-8', errors='replace'))
        self.assertIn(b'passed', result.stdout)

    def test_root_registry_cleanup_removes_only_exact_pin_in_private_fixture(self):
        source = (ROOT / 'tools/SignatureTrustLab.ps1').read_text(encoding='utf-8')
        native = re.search(r'Add-Type -TypeDefinition @"\n(.*?)\n"@', source, re.S).group(1)
        probe = r"""
$ErrorActionPreference='Stop'
Add-Type -TypeDefinition @'
NATIVE_DEFINITION
'@
Add-Type -TypeDefinition @'
using System;using System.Runtime.InteropServices;
public static class AIMeFixtureCertificate {
 [DllImport("crypt32.dll",SetLastError=true)] static extern IntPtr CertOpenStore(IntPtr p,uint e,IntPtr c,uint f,IntPtr r);
 [DllImport("crypt32.dll",SetLastError=true)] static extern bool CertAddEncodedCertificateToStore(IntPtr s,uint e,byte[] b,uint n,uint d,IntPtr o);
 [DllImport("crypt32.dll")] static extern bool CertCloseStore(IntPtr s,uint f);
 public static void Add(Microsoft.Win32.RegistryKey key,byte[] bytes){
  IntPtr store=CertOpenStore(new IntPtr(4),0,IntPtr.Zero,0,key.Handle.DangerousGetHandle());
  if(store==IntPtr.Zero)throw new System.ComponentModel.Win32Exception(Marshal.GetLastWin32Error());
  try{if(!CertAddEncodedCertificateToStore(store,1,bytes,(uint)bytes.Length,4,IntPtr.Zero))throw new System.ComponentModel.Win32Exception(Marshal.GetLastWin32Error());}
  finally{CertCloseStore(store,0);}
 }
}
'@
$path='Software\AIMeVerification\'+[Guid]::NewGuid().ToString('N')
$key=$null;$rsa=$null;$cert=$null
try {
 $key=[Microsoft.Win32.Registry]::CurrentUser.CreateSubKey($path)
 $rsa=[Security.Cryptography.RSA]::Create(2048)
 $request=[Security.Cryptography.X509Certificates.CertificateRequest]::new('CN=AIMe registry cleanup fixture',$rsa,[Security.Cryptography.HashAlgorithmName]::SHA256,[Security.Cryptography.RSASignaturePadding]::Pkcs1)
 $cert=$request.CreateSelfSigned([DateTimeOffset]::Now.AddDays(-1),[DateTimeOffset]::Now.AddDays(1))
 $bytes=$cert.Export([Security.Cryptography.X509Certificates.X509ContentType]::Cert)
 [AIMeFixtureCertificate]::Add($key,$bytes)
 $method=[AIMeLabCertificate].GetMethod('RemovePinned',[Reflection.BindingFlags]'NonPublic,Static')
 $rejected=$false
 try{$null=$method.Invoke($null,@($key,$cert.Thumbprint,('0'*64)))}catch{if($_.Exception.ToString() -notmatch 'SIGNATURE_LAB_ROOT_PIN'){throw};$rejected=$true}
 $preserved=$key.OpenSubKey('Certificates\'+$cert.Thumbprint)
 try{if(-not $rejected -or -not $preserved){throw 'mismatched pin removed certificate'}}finally{if($preserved){$preserved.Dispose()}}
 $hash=[Security.Cryptography.SHA256]::Create()
 try{$digest=([BitConverter]::ToString($hash.ComputeHash($bytes))).Replace('-','').ToLowerInvariant()}finally{$hash.Dispose()}
 if(-not $method.Invoke($null,@($key,$cert.Thumbprint,$digest))){throw 'removal did not pass'}
 $left=$key.OpenSubKey('Certificates\'+$cert.Thumbprint)
 if($left){$left.Dispose();throw 'pinned certificate remains'}
 if(-not $method.Invoke($null,@($key,$cert.Thumbprint,$digest))){throw 'repeat cleanup did not pass'}
 'passed'
} finally {
 if($cert){$cert.Dispose()};if($rsa){$rsa.Dispose()};if($key){$key.Dispose()}
 [Microsoft.Win32.Registry]::CurrentUser.DeleteSubKeyTree($path,$false)
}
""".replace('NATIVE_DEFINITION', native)
        result = subprocess.run(['pwsh', '-NoLogo', '-NoProfile', '-NonInteractive', '-Command', probe],
                                capture_output=True, timeout=20)
        self.assertEqual(result.returncode, 0, result.stderr.decode('utf-8', errors='replace'))
        self.assertIn(b'passed', result.stdout)

    def test_new_core_observation_does_not_query_historical_pids(self):
        import ast
        tree = ast.parse(Path(checks.__file__).read_text(encoding='utf-8'))
        with tempfile.TemporaryDirectory(prefix='dd04-instance-history-', dir=ROOT / 'build') as folder:
            data = Path(folder)
            package = data / 'package'; package.mkdir()
            for name, value in (('history', {'core_pid': 123, 'stage': 'exited'}),
                                ('fresh', {'core_pid': 321, 'stage': 'ready', 'process_creation_filetime': '456'})):
                file = data / 'state/instances' / name / 'instance.json'
                file.parent.mkdir(parents=True)
                aime.write(file, value)
            for owner, nested in (('local_runtime', 'start_core'), ('local_rollback', 'visit')):
                outer = next(node for node in tree.body if isinstance(node, ast.FunctionDef) and node.name == owner)
                parent = next(node for node in outer.body if isinstance(node, ast.FunctionDef) and node.name == nested)
                ready = next(node for node in parent.body if isinstance(node, ast.FunctionDef) and node.name == 'ready')
                query = Mock(side_effect=lambda pid: {'creation_filetime': '456', 'executable': str(package / 'core/AIMeCore.exe')}
                             if pid == 321 else (_ for _ in ()).throw(RuntimeError('historical PID must not be queried')))
                scope = {'data': data, 'existing': {'history'}, 'observed_json': aime.read,
                         'aime': Mock(process_info=query), 'package': package, 'tree': package,
                         'RuntimeContext': Mock(), 'WorkerControl': Mock(), 'release': {}, 'Path': Path}
                exec(compile(ast.Module(body=[ready], type_ignores=[]), str(checks.__file__), 'exec'), scope)
                self.assertEqual(scope['ready']()['core_pid'], 321)
                query.assert_called_once_with(321)
                query.side_effect = RuntimeError('current process is not verifiable')
                with self.assertRaisesRegex(RuntimeError, 'current process'):
                    scope['ready']()

    def test_resource_repeat_preserves_initial_failure_and_rejects_continued_growth(self):
        import ast
        tree = ast.parse(Path(checks.__file__).read_text(encoding='utf-8'))
        runtime = next(node for node in tree.body if isinstance(node, ast.FunctionDef) and node.name == 'local_runtime')
        block = next(node for node in ast.walk(runtime) if isinstance(node, ast.If)
                     and "report['resource_budgets']['result'] != 'passed'" == ast.unparse(node.test))
        code = compile(ast.Module(body=[block], type_ignores=[]), str(checks.__file__), 'exec')
        with tempfile.TemporaryDirectory(prefix='dd04-resource-review-', dir=ROOT / 'build') as folder:
            (Path(folder) / 'analysis_package.zip').write_bytes(b'resource-review history fixture')
            for final_handles, passed in ((102, True), (130, False)):
                initial = {'result': 'failed', 'comparisons': {'handles': {'over_budget': True}}}
                baseline = self.snapshot(0, role='gui', state='alive')
                report = {'resource_budgets': initial, 'idle_snapshots': {'B2': baseline}, 'samples': [baseline]}
                scope = {'report': report, 'expected_gui': self.snapshot(), 'second': {'complete': {'output': folder}},
                         'save': Mock(), 'Path': Path, 'aime': aime, 'ui_action': Mock(return_value={'name': '报告状态：完成'}),
                         'wait': lambda predicate, seconds, error: predicate(), 'time': Mock(),
                         'sample_process': Mock(side_effect=[self.snapshot(1, state='alive', handles=101),
                                                            self.snapshot(2, state='alive', handles=final_handles)]),
                         'resource_budgets': checks.resource_budgets}
                if passed:
                    exec(code, scope)
                    self.assertEqual(report['resource_budgets']['result'], 'passed')
                    self.assertIs(report['resource_budgets']['initial'], initial)
                else:
                    with self.assertRaisesRegex(ValueError, 'BUDGET_REPEAT_FAILED'):
                        exec(code, scope)
                    self.assertIs(report['resource_budgets'], initial)
                self.assertEqual(set(report['resource_review']['snapshots']), {'R0', 'R1', 'R2'})

    def test_host_shell_classification_cannot_satisfy_business_dependencies(self):
        with tempfile.TemporaryDirectory(prefix='dd04-shell-', dir=ROOT / 'build') as folder:
            package = Path(folder) / 'package'; package.mkdir()
            library = Path(folder) / 'Qt6Core.dll'; library.write_bytes(b'host extension mechanism fixture')
            module = {'path': str(library), 'sha256': aime.sha(library)}
            approved = {str(library): {'sha256': module['sha256'], 'scope': 'host fixture'}}
            result = checks.module_origins([module], package, {}, set(), payload_inventory={}, host_shell_extensions=approved)
            self.assertEqual(result['modules'][0]['origin'], 'registered-host-shell-extension')
            with self.assertRaisesRegex(ValueError, 'REQUIRED_MISSING'):
                checks.module_origins([module], package, {}, {'qt6core.dll'}, payload_inventory={}, host_shell_extensions=approved)
            with self.assertRaisesRegex(ValueError, 'EXTERNAL_ORIGIN'):
                checks.module_origins([{**module, 'sha256': '0' * 64}], package, {}, set(), payload_inventory={}, host_shell_extensions=approved)
            self.assertEqual(checks.lab_shell_extensions([module], 'core'), {})
            self.assertEqual(checks.lab_shell_extensions([module], 'gui-recovered'), {})

    def test_keyboard_preparation_binds_account_and_verifies_builtin_profile_without_system_changes(self):
        self.assertIn("`$ProgressPreference='SilentlyContinue'", (ROOT / 'tools/SignatureTrustLab.ps1').read_text(encoding='utf-8'))
        script = r"""
$ErrorActionPreference='Stop'
$tokens=$null;$errors=$null
$ast=[Management.Automation.Language.Parser]::ParseFile('DD04_SCRIPT_PATH',[ref]$tokens,[ref]$errors)
if($errors.Count){throw 'parse errors'}
$function=$ast.FindAll({param($n)$n -is [Management.Automation.Language.FunctionDefinitionAst] -and $n.Name -ceq 'Initialize-LabKeyboard'},$true)
if($function.Count -ne 1){throw 'missing keyboard helper'}
. ([ScriptBlock]::Create($function[0].Extent.Text))
$script:writes=0;$script:language=$null;$script:tip=$null
function Set-WinUserLanguageList {param($LanguageList,[switch]$Force,$WarningAction,$WarningVariable) $script:writes++;$script:language=$LanguageList}
function Set-WinDefaultInputMethodOverride {param($InputTip) $script:writes++;$script:tip=$InputTip}
function Get-WinUserLanguageList {return ,$script:language}
function Get-WinDefaultInputMethodOverride {return @{InputMethodTip=$script:tip}}
try {Initialize-LabKeyboard 'S-1-5-21-1-2-3-1001';throw 'other account accepted'}
catch {if($_.Exception.Message -cne 'SIGNATURE_LAB_KEYBOARD_IDENTITY'){throw}}
if($script:writes -ne 0){throw 'identity rejection mutated profile'}
$result=Initialize-LabKeyboard ([Security.Principal.WindowsIdentity]::GetCurrent().User.Value)
if($result.result -cne 'passed' -or $script:writes -ne 2 -or $result.input_tip -cne '0409:00000409'){throw 'builtin keyboard not verified'}
$script:tip='0409:00000409'
function Get-WinDefaultInputMethodOverride {return @{InputMethodTip='0804:wrong'}}
try {Initialize-LabKeyboard ([Security.Principal.WindowsIdentity]::GetCurrent().User.Value);throw 'wrong override accepted'}
catch {if($_.Exception.Message -cne 'SIGNATURE_LAB_KEYBOARD_RESULT'){throw}}
'passed'
""".replace('DD04_SCRIPT_PATH', str(ROOT / 'tools/SignatureTrustLab.ps1').replace("'", "''"))
        powershell = Path(os.environ['SystemRoot']) / 'System32/WindowsPowerShell/v1.0/powershell.exe'
        result = subprocess.run([str(powershell), '-NoLogo', '-NoProfile', '-NonInteractive', '-Command', script],
                                capture_output=True, timeout=20)
        self.assertEqual(result.returncode, 0, result.stderr.decode('utf-8', errors='replace'))
        self.assertIn(b'passed', result.stdout)

    def test_cache_is_finalized_after_session_close_and_keeps_generation_identity(self):
        active = {'schema': 'aime.v2.cache-status.v1', 'cache_compatibility_id': 'a' * 64,
                  'initialized': False, 'generation': 'fixture-generation', 'artifact_count': 0}
        completed = {**active, 'initialized': True, 'artifact_count': 2}
        self.assertEqual(checks.finalized_cache(active, completed), completed)
        for changes in ({'initialized': False}, {'artifact_count': 0}, {'artifact_count': True},
                        {'generation': 'other-generation'}, {'cache_compatibility_id': 'b' * 64}):
            with self.subTest(changes=changes), self.assertRaisesRegex(ValueError, 'LOCAL_CACHE_GENERATION'):
                checks.finalized_cache(active, {**completed, **changes})

    def test_live_metadata_read_retries_brief_denial_and_rejects_persistent_or_invalid_data(self):
        denied = PermissionError(13, 'fixture sharing window')
        value = {'state': 'complete'}
        with patch.object(checks.aime, 'read', side_effect=[denied, value]) as reader, \
                patch.object(checks.time, 'monotonic', side_effect=[0, .1]), patch.object(checks.time, 'sleep'):
            self.assertIs(checks.observed_json(Path('fixture.json')), value)
            self.assertEqual(reader.call_count, 2)
        with patch.object(checks.aime, 'read', side_effect=denied), \
                patch.object(checks.time, 'monotonic', side_effect=[0, 1.1]), \
                self.assertRaises(PermissionError) as raised:
            checks.observed_json(Path('fixture.json'))
        self.assertIs(raised.exception, denied)
        with patch.object(checks.aime, 'read', side_effect=ValueError('invalid JSON')) as reader, \
                self.assertRaisesRegex(ValueError, 'invalid JSON'):
            checks.observed_json(Path('fixture.json'))
        self.assertEqual(reader.call_count, 1)

    def test_process_query_race_requires_signalled_owned_handle(self):
        kernel = Mock()
        kernel.OpenProcess.return_value = 123
        kernel.GetProcessTimes.return_value = 1
        kernel.QueryFullProcessImageNameW.return_value = 0
        with patch('ctypes.WinDLL', return_value=kernel):
            kernel.WaitForSingleObject.side_effect = [258, 0]
            self.assertIsNone(aime.process_info(123))
            kernel.WaitForSingleObject.assert_called_with(123, 100)
            kernel.CloseHandle.assert_called_with(123)
            kernel.WaitForSingleObject.side_effect = [258, 258]
            with self.assertRaisesRegex(RuntimeError, 'process image'):
                aime.process_info(123)
            kernel.WaitForSingleObject.side_effect = [0xffffffff]
            with self.assertRaisesRegex(RuntimeError, 'wait state'):
                aime.process_info(123)

    def test_native_window_enumeration_is_bound_to_the_exact_process(self):
        script = next(value for value in checks.ui_action.__code__.co_consts
                      if isinstance(value, str) and 'public static class AIMeLabUiDpi' in value)
        native = re.search(r"Add-Type -TypeDefinition @'\n(.*?)\n'@", script, re.S).group(1)
        probe = r"""
$ErrorActionPreference='Stop'
$env:PSModulePath=Join-Path $PSHOME 'Modules'
Add-Type -TypeDefinition @'
NATIVE_DEFINITION
'@
Add-Type -AssemblyName System.Windows.Forms
$form=[Windows.Forms.Form]::new();$form.Text='AIMe native window check';$form.ShowInTaskbar=$false
try {
 $form.Show()
 $found=@([AIMeLabUiDpi]::WindowsFor([uint32]$PID))
 if($found -notcontains $form.Handle){throw 'owned window missing'}
 if(@([AIMeLabUiDpi]::WindowsFor(OTHER_PROCESS_ID)) -contains $form.Handle){throw 'foreign PID accepted'}
 $rejected=$false;try{[AIMeLabUiDpi]::WindowsFor(0)}catch{$rejected=$true}
 if(-not $rejected){throw 'zero PID accepted'}
} finally {$form.Close();$form.Dispose()}
'passed'
""".replace('NATIVE_DEFINITION', native)
        probe = probe.replace('OTHER_PROCESS_ID', str(os.getpid()))
        powershell = Path(os.environ['SystemRoot']) / 'System32/WindowsPowerShell/v1.0/powershell.exe'
        result = subprocess.run([str(powershell), '-NoLogo', '-NoProfile', '-NonInteractive', '-Sta', '-Command', probe],
                                capture_output=True, timeout=15)
        self.assertEqual(result.returncode, 0, result.stderr.decode('utf-8', errors='replace'))
        self.assertIn(b'passed', result.stdout)

    def test_native_file_dialog_selects_filename_and_idok_and_closes_fixture(self):
        script = next(value for value in checks.ui_action.__code__.co_consts
                      if isinstance(value, str) and 'public static class AIMeLabUiDpi' in value)
        native = re.search(r"Add-Type -TypeDefinition @'\n(.*?)\n'@", script, re.S).group(1)
        selector = script[script.index(' $deadline=[DateTime]::UtcNow.AddSeconds(8)'):script.index(' [AIMeLabUiDpi]::SetText($fieldHandle')]
        powershell = Path(os.environ['SystemRoot']) / 'System32/WindowsPowerShell/v1.0/powershell.exe'
        fixture = ("$ErrorActionPreference='Stop';$env:PSModulePath=Join-Path $PSHOME 'Modules';"
                   "Add-Type -AssemblyName System.Windows.Forms;$dialog=[Windows.Forms.OpenFileDialog]::new();"
                   "$dialog.Title='打开 Benchmark 报告';try{$null=$dialog.ShowDialog()}finally{$dialog.Dispose()}")
        encoded = base64.b64encode(fixture.encode('utf-16-le')).decode('ascii')
        child = subprocess.Popen([str(powershell), '-NoLogo', '-NoProfile', '-Sta', '-EncodedCommand', encoded],
                                 stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                                 creationflags=subprocess.CREATE_NO_WINDOW)
        try:
            probe = r"""
$ErrorActionPreference='Stop';$env:PSModulePath=Join-Path $PSHOME 'Modules'
Add-Type -TypeDefinition @'
NATIVE_DEFINITION
'@
Add-Type -AssemblyName UIAutomationClient;Add-Type -AssemblyName UIAutomationTypes
$owned=Get-Process -Id TARGET_PID;$null=$owned.Handle
try {
SELECTOR
 if([AIMeLabUiDpi]::Control($dialogHandle,$fieldHandle,TARGET_PID,'Button') -or
    [AIMeLabUiDpi]::Control($dialogHandle,$fieldHandle,OTHER_PID,'Edit')){throw 'wrong control identity accepted'}
 [AIMeLabUiDpi]::SetText($fieldHandle,'D:\AIMe2.0\build\中文路径检查.json')
 $cancel=[AIMeLabUiDpi]::GetDlgItem($dialogHandle,2)
 if(-not [AIMeLabUiDpi]::Control($dialogHandle,$cancel,TARGET_PID,'Button')){throw 'cancel control missing'}
 [AIMeLabUiDpi]::Click($cancel)
 'passed'
} finally {$owned.Dispose()}
""".replace('NATIVE_DEFINITION', native).replace('TARGET_PID', str(child.pid)).replace('OTHER_PID', str(os.getpid())).replace('SELECTOR', selector).replace('PROCESS_ID', str(child.pid))
            result = subprocess.run([str(powershell), '-NoLogo', '-NoProfile', '-Mta', '-Command', probe],
                                    capture_output=True, timeout=15)
            self.assertEqual(result.returncode, 0, result.stderr.decode('utf-8', errors='replace'))
            self.assertIn(b'passed', result.stdout)
            self.assertEqual(child.wait(timeout=5), 0)
        finally:
            if child.poll() is None:
                child.kill()
                child.wait(timeout=5)

    def test_native_long_commands_preserve_unicode_exit_status_and_remove_command_files(self):
        script = r"""
$ErrorActionPreference='Stop';Set-StrictMode -Version Latest
$env:PSModulePath=[IO.Path]::Combine($PSHOME,'Modules')+';'+[IO.Path]::Combine($env:ProgramFiles,'WindowsPowerShell','Modules')
$tokens=$null;$errors=$null
$ast=[Management.Automation.Language.Parser]::ParseFile('DD04_SCRIPT_PATH',[ref]$tokens,[ref]$errors)
if($errors.Count){throw 'parse errors'}
foreach($function in $ast.FindAll({param($n)$n -is [Management.Automation.Language.FunctionDefinitionAst] -and $n.Name -in @('Native','Quote','Save-Json')},$true)){
 . ([ScriptBlock]::Create($function.Extent.Text))
}
class AIMeCredentialProcess : IDisposable {
 [string]$UserSid='S-1-5-21-1-2-3-1001';[string]$LogonSid='S-1-5-5-1-0'
 [uint32]$Pid=1;[long]$CreationFileTime=1;[string]$Executable;[string]$Arguments;[string]$Directory
 static [AIMeCredentialProcess]Start([string]$user,[string]$domain,[string]$password,[string]$app,[string]$commandLine,[string]$cwd,[Action[string,string]]$prepare){
  if($commandLine.Length -ge 1024){throw 'long command reached secondary logon'}
  $child=[AIMeCredentialProcess]::new();$child.Executable=$app;$child.Arguments=$commandLine.Substring($commandLine.IndexOf('"',1)+1);$child.Directory=$cwd;return $child
 }
 [void]Resume(){}
 [uint32]Wait([uint32]$timeout){
  $start=[Diagnostics.ProcessStartInfo]::new();$start.FileName=$this.Executable;$start.Arguments=$this.Arguments
  $start.WorkingDirectory=$this.Directory;$start.UseShellExecute=$false;$start.CreateNoWindow=$true
  $child=[Diagnostics.Process]::Start($start)
  try{if(-not $child.WaitForExit($timeout)){$child.Kill();$child.WaitForExit();throw 'command timeout'};return [uint32]$child.ExitCode}finally{$child.Dispose()}
 }
 [void]Abort(){}
 [void]Dispose(){}
}
$Directory='DD04_EVIDENCE_PATH';$runtimeEvidence=Join-Path $Directory 'runtime-evidence';$null=New-Item -ItemType Directory -Path $runtimeEvidence
$user=@{Name='unused';SID=[Security.Principal.SecurityIdentifier]::new('S-1-5-21-1-2-3-1001')}
$credential=[Management.Automation.PSCredential]::new('unused',(ConvertTo-SecureString 'fixture' -AsPlainText -Force))
$result=@{command_files=@();owned_processes=@()}
$code="print('中文路径') #"+('x'*1500)
$entry=Native 'DD04_PYTHON_PATH' @('-I','-B','-X','utf8','-c',$code) 'unicode-long'
if($entry.exit_code -ne 0 -or (Get-Content -LiteralPath (Join-Path $Directory $entry.log) -Raw -Encoding UTF8).Trim() -cne '中文路径'){throw 'unicode command failed'}
$failed=Native 'DD04_PYTHON_PATH' @('-I','-c',("import sys;sys.exit(7) #"+('x'*1500))) 'nonzero-long'
if($failed.exit_code -ne 7){throw 'exit status changed'}
if(@(Get-ChildItem -LiteralPath $Directory -Filter 'native-command-*.cmd').Count -ne 0 -or $result.command_files.Count -ne 2){throw 'command file cleanup failed'}
try {Native 'DD04_PYTHON_PATH' @('unsafe&argument') 'unsafe';throw 'unsafe argument accepted'}
catch {if($_.Exception.Message -cne 'SIGNATURE_LAB_COMMAND_ARGUMENT'){throw}}
'passed'
"""
        with tempfile.TemporaryDirectory(prefix='dd04-command-', dir=ROOT / 'build') as folder:
            for key, value in {'DD04_SCRIPT_PATH': ROOT / 'tools/SignatureTrustLab.ps1',
                               'DD04_EVIDENCE_PATH': folder, 'DD04_PYTHON_PATH': sys.executable}.items():
                script = script.replace(key, str(value).replace("'", "''"))
            powershell = Path(os.environ['SystemRoot']) / 'System32/WindowsPowerShell/v1.0/powershell.exe'
            result = subprocess.run([str(powershell), '-NoLogo', '-NoProfile', '-NonInteractive', '-Command', script],
                                    capture_output=True, timeout=30)
            self.assertEqual(result.returncode, 0, result.stderr.decode('utf-8', errors='replace'))
            self.assertIn(b'passed', result.stdout)

    def test_lab_control_requires_canonical_existing_protocol_credentials(self):
        import base64
        sys.path.insert(0, str(ROOT / 'workspace/benchmark'))
        import WorkerControl
        package = ROOT / 'build/control-credential-fixture'
        core = {'core_exe': str(package / 'core/AIMeCore.exe'), 'namespace_id': 'default', 'instance_id': 'fixture'}
        token = base64.urlsafe_b64encode(bytes(range(32))).decode('ascii').rstrip('=')
        credentials = {'schema': 'aime.v2.credentials.v1', 'namespace_id': 'default',
                       'instance_id': 'fixture', 'auth_token': token}
        process, client = Mock(), Mock()
        client.request.return_value = {'ok': True, 'paused': True}
        with patch.object(aime, 'read', return_value=credentials), \
                patch.object(WorkerControl, 'NativeProcess', return_value=process), \
                patch.object(WorkerControl, 'ControlClient', return_value=client) as factory:
            self.assertTrue(checks.lab_control(core, package / 'data', package, 'get_status')['paused'])
            self.assertEqual(factory.call_args.args[0]['auth_token'], token)
            process.close.assert_called_once()
            for bad in ('0' * 64, 'a' * 43, token + '=', None):
                credentials['auth_token'] = bad
                with self.assertRaisesRegex(ValueError, 'LOCAL_CONTROL_CREDENTIAL_SCOPE'):
                    checks.lab_control(core, package / 'data', package, 'get_status')
            self.assertEqual(factory.call_count, 1)


    def test_trust_store_observer_reads_native_provider_and_reports_subprocess_errors(self):
        # Signature verification is separate; this check exercises the real legacy certificate provider with an absent pin.
        with patch.object(aime, 'signature_check', return_value={'windows_status': '0x800B0109'}), \
                patch.object(aime, 'read', return_value={'thumbprint': '0' * 40}):
            result = checks.lab_trust(ROOT, 'T0', Path('powershell-not-invoked-by-signature-fixture'))
            self.assertEqual({store['store'] for store in result['user_stores']}, {'My', 'Root', 'TrustedPublisher'})
            self.assertTrue(all(not store['certificates'] for store in result['user_stores']))
            failed = subprocess.CompletedProcess([], 5, stdout=b'', stderr=b'certificate provider unavailable')
            with patch.object(checks.subprocess, 'run', return_value=failed):
                with self.assertRaisesRegex(RuntimeError, r'LOCAL_TRUST_STORE_OBSERVATION\(5\).*certificate provider unavailable'):
                    checks.lab_trust(ROOT, 'T0', Path('unused'))

    def test_full_local_root_baseline_reuses_complete_t0_and_rejects_missing_or_present_root(self):
        script = r"""
$ErrorActionPreference='Stop';Set-StrictMode -Version Latest
$tokens=$null;$errors=$null
$ast=[Management.Automation.Language.Parser]::ParseFile('DD04_SCRIPT_PATH',[ref]$tokens,[ref]$errors)
if($errors.Count){throw 'parse errors'}
$gate=$ast.FindAll({param($n) $n -is [Management.Automation.Language.IfStatementAst] -and
 $n.Extent.Text.Contains('$roots=@($result.T0.user_stores')},$true)
if($gate.Count -ne 1){throw 'missing root baseline gate'}
$check=[ScriptBlock]::Create($gate[0].Extent.Text)
$FullLocalAcceptance=$true
function Native {throw 'duplicate certutil observation'}
function Verify {throw 'duplicate untrusted signature observation'}
$result=@{T0=@{result='passed';user_stores=@(@{store='Root';certificates=@()})}}
& $check
foreach($t0 in @(@{result='failed';user_stores=@(@{store='Root';certificates=@()})},
 @{result='passed';user_stores=@()},
 @{result='passed';user_stores=@(@{store='Root';certificates=@(@{pin='present'})})},
 @{result='passed';user_stores=@(@{store='Root';certificates=@()},@{store='Root';certificates=@()})})) {
 $result=@{T0=$t0}
 try {& $check;throw 'invalid root baseline accepted'}
 catch {if($_.Exception.Message -cne 'SIGNATURE_LAB_INITIAL_TRUST'){throw}}
}
'passed'
"""
        script = script.replace('DD04_SCRIPT_PATH', str(ROOT / 'tools/SignatureTrustLab.ps1').replace("'", "''"))
        powershell = Path(os.environ['SystemRoot']) / 'System32/WindowsPowerShell/v1.0/powershell.exe'
        result = subprocess.run([str(powershell), '-NoLogo', '-NoProfile', '-NonInteractive', '-Command', script],
                                capture_output=True, timeout=20)
        self.assertEqual(result.returncode, 0, result.stderr.decode('utf-8', errors='replace'))
        self.assertIn(b'passed', result.stdout)

    def test_readonly_probe_requires_exact_windows_denial_and_cleans_owned_writable_probe(self):
        with tempfile.TemporaryDirectory(prefix='dd07-write-probe-', dir=ROOT / 'build') as folder:
            package = Path(folder)
            result = checks.lab_readonly_probe(package)
            self.assertEqual(result['result'], 'unexpectedly-writable')
            self.assertFalse(Path(result['path']).exists())
            self.assertEqual(list(package.iterdir()), [])
            kernel = Mock()
            kernel.CreateFileW.return_value = checks.ctypes.c_void_p(-1).value
            with patch.object(checks.ctypes, 'WinDLL', return_value=kernel), \
                    patch.object(checks.ctypes, 'get_last_error', return_value=5):
                denied = checks.lab_readonly_probe(package)
                self.assertEqual((denied['result'], denied['winerror']), ('access-denied', 5))
                kernel.CloseHandle.assert_not_called()
                kernel.DeleteFileW.assert_not_called()
            with patch.object(checks.ctypes, 'WinDLL', return_value=kernel), \
                    patch.object(checks.ctypes, 'get_last_error', return_value=3):
                with self.assertRaises(OSError) as error:
                    checks.lab_readonly_probe(package)
                self.assertEqual(error.exception.winerror, 3)

    def test_logon_sid_uses_native_token_query_and_rejects_invalid_handles(self):
        script = r"""
$ErrorActionPreference='Stop'
$tokens=$null;$errors=$null
$ast=[Management.Automation.Language.Parser]::ParseFile('DD04_SCRIPT_PATH',[ref]$tokens,[ref]$errors)
if($errors.Count){throw 'parse errors'}
$types=$ast.FindAll({param($n) $n -is [Management.Automation.Language.CommandAst] -and $n.GetCommandName() -eq 'Add-Type'},$true)
if($types.Count -ne 1){throw 'missing native helper'}
Invoke-Expression $types[0].Extent.Text
$identity=[Security.Principal.WindowsIdentity]::GetCurrent()
try {
 $sid=[AIMeCredentialProcess]::ReadLogonSid($identity.Token)
 if($sid -cnotmatch '^S-1-5-5-[0-9]+-[0-9]+$'){throw 'native logon SID invalid'}
 if(@($identity.Groups|Where-Object {$_.Value -ceq $sid}).Count){throw 'managed groups unexpectedly include logon SID'}
 if(-not [AIMeLabDesktop]::Read('desktop').Contains($sid)){throw 'native logon SID does not match this desktop'}
 try {[AIMeCredentialProcess]::ReadLogonSid([IntPtr]::Zero);throw 'invalid token accepted'}
 catch {if($_.Exception.InnerException -isnot [ComponentModel.Win32Exception] -or $_.Exception.InnerException.NativeErrorCode -ne 6){throw}}
 try {[AIMeCredentialProcess]::Start('unused','unused','unused','unused','unused','unused',$null);throw 'missing desktop preparation accepted'}
 catch {if($_.Exception.InnerException.Message -cne 'SIGNATURE_LAB_DESKTOP_PREPARE_REQUIRED'){throw}}
 'passed'
}finally{$identity.Dispose()}
"""
        script = script.replace('DD04_SCRIPT_PATH', str(ROOT / 'tools/SignatureTrustLab.ps1').replace("'", "''"))
        powershell = Path(os.environ['SystemRoot']) / 'System32/WindowsPowerShell/v1.0/powershell.exe'
        result = subprocess.run([str(powershell), '-NoLogo', '-NoProfile', '-NonInteractive', '-Command', script],
                                capture_output=True, timeout=20)
        self.assertEqual(result.returncode, 0, result.stderr.decode('utf-8', errors='replace'))
        self.assertIn(b'passed', result.stdout)

    def test_desktop_grant_passes_native_mapped_access_and_rejects_other_logon(self):
        script = r"""
$ErrorActionPreference='Stop'
$tokens=$null;$errors=$null
$ast=[Management.Automation.Language.Parser]::ParseFile('DD04_SCRIPT_PATH',[ref]$tokens,[ref]$errors)
if($errors.Count){throw 'parse errors'}
$types=$ast.FindAll({param($n) $n -is [Management.Automation.Language.CommandAst] -and $n.GetCommandName() -eq 'Add-Type'},$true)
Invoke-Expression $types[0].Extent.Text
Add-Type -TypeDefinition @"
using System;
using System.ComponentModel;
using System.Runtime.InteropServices;
using System.Security.AccessControl;
public static class AIMeDesktopAccessFixture {
 [StructLayout(LayoutKind.Sequential)] struct Mapping {public uint Read,Write,Execute,All;}
 [DllImport("advapi32.dll",SetLastError=true)] static extern bool DuplicateToken(IntPtr original,int level,out IntPtr duplicate);
 [DllImport("advapi32.dll")] static extern void MapGenericMask(ref uint mask,ref Mapping mapping);
 [DllImport("advapi32.dll",SetLastError=true)] static extern bool AccessCheck(byte[] descriptor,IntPtr token,uint desired,ref Mapping mapping,byte[] privileges,ref uint length,out uint granted,out bool allowed);
 [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr handle);
 public static bool Allowed(string dacl,IntPtr primary,bool station) {
  var descriptor=new RawSecurityDescriptor("O:SYG:SY"+dacl);var bytes=new byte[descriptor.BinaryLength];descriptor.GetBinaryForm(bytes,0);
  IntPtr token;if(!DuplicateToken(primary,2,out token))throw new Win32Exception(Marshal.GetLastWin32Error());
  try {
   var map=station?new Mapping{Read=0x20303,Write=0x2001c,Execute=0x20060,All=0xf037f}:new Mapping{Read=0x20041,Write=0x200be,Execute=0x20100,All=0xf01ff};
   uint desired=0xe0000000;MapGenericMask(ref desired,ref map);
   uint size=1024,granted;bool allowed;
   if(!AccessCheck(bytes,token,desired,ref map,new byte[size],ref size,out granted,out allowed))throw new Win32Exception(Marshal.GetLastWin32Error());
   return allowed;
  }finally{CloseHandle(token);}
 }
}
"@
$identity=[Security.Principal.WindowsIdentity]::GetCurrent()
try {
 $sid=[AIMeCredentialProcess]::ReadLogonSid($identity.Token)
 foreach($kind in @('window_station','desktop')) {
  $dacl=[AIMeLabDesktop]::Granted('D:',$sid,$kind)
  if(-not [AIMeDesktopAccessFixture]::Allowed($dacl,$identity.Token,($kind -eq 'window_station'))){throw ('mapped desktop access denied:'+ $kind)}
  $other=[AIMeLabDesktop]::Granted('D:','S-1-5-5-1-0',$kind)
  if([AIMeDesktopAccessFixture]::Allowed($other,$identity.Token,($kind -eq 'window_station'))){throw 'different logon session accepted'}
  $account=[AIMeLabDesktop]::Granted('D:',$identity.User.Value,$kind)
  if(-not [AIMeDesktopAccessFixture]::Allowed($account,$identity.Token,($kind -eq 'window_station'))){throw 'exact account denied'}
  $otherAccount=[AIMeLabDesktop]::Granted('D:','S-1-5-21-1-2-3-1001',$kind)
  if([AIMeDesktopAccessFixture]::Allowed($otherAccount,$identity.Token,($kind -eq 'window_station'))){throw 'different account accepted'}
  foreach($invalid in @('S-1-1-0','S-1-5-18','S-1-5-32-545')){
   try {[AIMeLabDesktop]::Granted('D:',$invalid,$kind);throw 'broad principal accepted'}
   catch {if($_.Exception.InnerException.Message -cne 'SIGNATURE_LAB_LOGON_SID_BOUNDARY'){throw}}
  }
 }
 $before=[AIMeLabDesktop]::Read('session_namespace')
 $grant=[AIMeLabDesktop]::Granted('D:',$identity.User.Value,'session_namespace')
 $acl=([Security.AccessControl.RawSecurityDescriptor]::new($grant)).DiscretionaryAcl
 if($acl.Count -ne 1 -or $acl[0].AccessMask -ne 12 -or $acl[0].SecurityIdentifier.Value -cne $identity.User.Value -or
    $acl[0].AceFlags -ne [Security.AccessControl.AceFlags]::None){throw 'session namespace grant exceeds exact creation rights'}
 try {[AIMeLabDesktop]::Replace('session_namespace','D:',$grant);throw 'unowned session namespace accepted'}
 catch {if($_.Exception.InnerException.Message -cne 'SIGNATURE_LAB_DESKTOP_EXTERNAL_CHANGE'){throw}}
 if([AIMeLabDesktop]::Read('session_namespace') -cne $before){throw 'read-only namespace check changed ACL'}
 'passed'
}finally{$identity.Dispose()}
"""
        script = script.replace('DD04_SCRIPT_PATH', str(ROOT / 'tools/SignatureTrustLab.ps1').replace("'", "''"))
        powershell = Path(os.environ['SystemRoot']) / 'System32/WindowsPowerShell/v1.0/powershell.exe'
        result = subprocess.run([str(powershell), '-NoLogo', '-NoProfile', '-NonInteractive', '-Command', script],
                                capture_output=True, timeout=20)
        self.assertEqual(result.returncode, 0, result.stderr.decode('utf-8', errors='replace'))
        self.assertIn(b'passed', result.stdout)

    def test_acl_cleanup_only_restores_this_transaction_and_profile_boundaries(self):
        script = r"""
$ErrorActionPreference='Stop'
$tokens=$null;$errors=$null
$ast=[Management.Automation.Language.Parser]::ParseFile('DD04_SCRIPT_PATH',[ref]$tokens,[ref]$errors)
if($errors.Count){throw 'parse errors'}
$functions=$ast.FindAll({param($n) $n -is [Management.Automation.Language.FunctionDefinitionAst] -and
 $n.Name -in @('Test-LabDaclEqual','Restore-LabAcl','Assert-LabProfileBoundary','Save-Json')},$true)
if($functions.Count -ne 4){throw 'missing functions'}
foreach($f in $functions){. ([ScriptBlock]::Create($f.Extent.Text))}
class AclFixture {
 [string]$Sddl
 AclFixture([string]$s){$this.Sddl=$s}
 [string]GetSecurityDescriptorSddlForm([Security.AccessControl.AccessControlSections]$sections){return $this.Sddl}
 [void]SetSecurityDescriptorSddlForm([string]$s,[Security.AccessControl.AccessControlSections]$sections){$this.Sddl=$s}
}
$original='D:(A;;FA;;;SY)';$ours='D:(A;;FA;;;SY)(A;;FR;;;BU)';$external='D:(A;;FA;;;SY)(A;;FW;;;BU)'
$script:current=$original;$script:writes=0;$script:failWrite=$false
function Get-Acl {param($LiteralPath) return [AclFixture]::new($script:current)}
function Set-Acl {param($LiteralPath,$AclObject) $script:writes++;if(-not $script:failWrite){$script:current=$AclObject.Sddl.Replace('D:','D:AI')}}
if(-not (Restore-LabAcl 'D:\fixture' $original $null) -or $script:writes -ne 0){throw 'no-change cleanup'}
$script:current=$ours.Replace('D:','D:AI')
if(-not (Restore-LabAcl 'D:\fixture' $original $ours) -or $script:writes -ne 1){throw 'owned cleanup with kernel inheritance flag'}
if(-not (Restore-LabAcl 'D:\fixture' $original $null) -or $script:writes -ne 1){throw 'repeated cleanup wrote ACL'}
foreach($changed in @($external,$ours.Replace('D:','D:P'),$ours.Replace('FR','FW'),$ours.Replace(';;;BU',';;;BA'))){
 $script:current=$changed;$script:writes=0
 try {Restore-LabAcl 'D:\fixture' $original $ours;throw 'external change accepted'}
 catch {if($_.Exception.Message -cne 'SIGNATURE_LAB_ACL_EXTERNAL_CHANGE'){throw}}
 if($script:writes -ne 0 -or $script:current -cne $changed){throw 'external ACL overwritten'}
}
$script:current=$ours;$script:failWrite=$true
try {Restore-LabAcl 'D:\fixture' $original $ours;throw 'failed write accepted'}
catch {if($_.Exception.Message -cne 'SIGNATURE_LAB_ACL_RESTORE'){throw}}
Assert-LabProfileBoundary 'AIMeSig012345abcdef' 'S-1-5-21-1-2-3-1001' 'D:\fixture\AIMeSig012345abcdef.PC' 'D:\fixture'
foreach($bad in @(@('Administrator','S-1-5-21-1-2-3-1001','D:\fixture\Administrator'),
 @('AIMeSig012345abcdef','S-1-5-18','D:\fixture\AIMeSig012345abcdef'),
 @('AIMeSig012345abcdef','S-1-5-21-1-2-3-1001','D:\fixture\nested\AIMeSig012345abcdef'))){
 try {Assert-LabProfileBoundary $bad[0] $bad[1] $bad[2] 'D:\fixture';throw 'bad boundary accepted'}
 catch {if($_.Exception.Message -notmatch '^SIGNATURE_LAB_(ACCOUNT|PROFILE)_BOUNDARY$'){throw}}
}
'passed'
"""
        script = script.replace('DD04_SCRIPT_PATH', str(ROOT / 'tools/SignatureTrustLab.ps1').replace("'", "''"))
        powershell = Path(os.environ['SystemRoot']) / 'System32/WindowsPowerShell/v1.0/powershell.exe'
        with tempfile.TemporaryDirectory(prefix='dd04-receipt-', dir=ROOT / 'build') as folder:
            script += "\n$Directory='" + folder.replace("'", "''") + "'; Save-Json @{stage='before'}; Save-Json @{stage='after'}\n"
            result = subprocess.run([str(powershell), '-NoLogo', '-NoProfile', '-NonInteractive', '-Command', script],
                                    capture_output=True, timeout=20)
            self.assertEqual(result.returncode, 0, result.stderr.decode('utf-8', errors='replace'))
            self.assertIn(b'passed', result.stdout)
            self.assertEqual(aime.read(Path(folder) / 'trust-result.json'), {'stage': 'after'})
            self.assertEqual([file.name for file in Path(folder).iterdir()], ['trust-result.json'])

    def test_attended_lab_requires_enabled_administrator_token_before_any_mutation(self):
        shell = checks.ctypes.WinDLL('shell32', use_last_error=True)
        shell.IsUserAnAdmin.argtypes = []
        shell.IsUserAnAdmin.restype = checks.wintypes.BOOL
        elevated = bool(shell.IsUserAnAdmin())
        powershell = Path(os.environ['SystemRoot']) / 'System32/WindowsPowerShell/v1.0/powershell.exe'
        with tempfile.TemporaryDirectory(prefix='dd07-admin-preflight-', dir=ROOT / 'build') as folder:
            result = subprocess.run([str(powershell), '-NoLogo', '-NoProfile', '-NonInteractive', '-File',
                str(ROOT / 'tools/SignatureTrustLab.ps1'), '-Directory', folder,
                '-ExpectedThumbprint', 'A' * 40, '-AllowInteractiveTrust', '-SignTool', 'D:/fixture/signtool.exe'],
                capture_output=True, timeout=20)
            self.assertNotEqual(result.returncode, 0)
            expected = b'SIGNATURE_LAB_SIGNTOOL' if elevated else b'SIGNATURE_LAB_ADMINISTRATIVE_SESSION_REQUIRED'
            self.assertIn(expected, result.stdout + result.stderr)
            self.assertEqual(list(Path(folder).iterdir()), [])

    def test_native_preflight_is_read_only_and_rejects_overlapping_directories(self):
        powershell = Path(os.environ['SystemRoot']) / 'System32/WindowsPowerShell/v1.0/powershell.exe'
        with tempfile.TemporaryDirectory(prefix='dd04-preflight-', dir=ROOT / 'build') as folder:
            package, evidence = Path(folder) / '程序 目录', Path(folder) / '证据'
            package.mkdir(); evidence.mkdir()
            command = [str(powershell), '-NoLogo', '-NoProfile', '-NonInteractive', '-File',
                       str(ROOT / 'tools/SignatureTrustLab.ps1'), '-Directory', str(evidence),
                       '-PackageDirectory', str(package), '-SignTool', 'D:/fixture/signtool.exe',
                       '-ExpectedThumbprint', 'A' * 40, '-ValidatePathsOnly']
            result = subprocess.run(command, capture_output=True, timeout=20)
            self.assertEqual(result.returncode, 0, result.stderr.decode('utf-8', errors='replace'))
            self.assertIn(b'"result": "passed"', result.stdout)
            self.assertFalse((evidence / 'trust-result.json').exists())
            command[command.index('-PackageDirectory') + 1] = str(evidence)
            result = subprocess.run(command, capture_output=True, timeout=20)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn(b'LOCAL_LAB_PATH_OVERLAP', result.stdout + result.stderr)

    def test_recovery_record_boundaries_and_failure_cancel_cleanup_without_system_changes(self):
        script = r"""
$ErrorActionPreference='Stop';Set-StrictMode -Version Latest
$tokens=$null;$errors=$null
$ast=[Management.Automation.Language.Parser]::ParseFile('DD04_SCRIPT_PATH',[ref]$tokens,[ref]$errors)
if($errors.Count){throw 'parse errors'}
$functions=$ast.FindAll({param($n)$n -is [Management.Automation.Language.FunctionDefinitionAst] -and
 $n.Name -in @('Assert-LabProfileBoundary','Assert-LabRecovery','Convert-LabJson','Assert-LabAccount','Complete-LabCleanup')},$true)
foreach($function in $functions){Invoke-Expression $function.Extent.Text}
$projectRoot=Split-Path -Parent 'DD04_TOOLS_PATH';$Directory='DD04_EVIDENCE_PATH';$package='DD04_PACKAGE_PATH'
$profiles='DD04_PROFILES_PATH';$sid='S-1-5-21-1-2-3-1001';$thumb='A'*40;$dacl='D:(A;;FA;;;SY)'
$stores=@(foreach($store in @('Cert:\CurrentUser\My','Cert:\CurrentUser\Root','Cert:\CurrentUser\TrustedPublisher',
 'Cert:\LocalMachine\My','Cert:\LocalMachine\Root','Cert:\LocalMachine\TrustedPublisher')){
 $my=$store -ceq 'Cert:\CurrentUser\My';@{store=$store;present=$my;has_private_key=$my;private_key_verified=$my;der_sha256=if($my){'b'*64}else{$null}}
})
$baseline=@{schema='aime.v2.signature-trust-lab.v1';run_id='012345abcdef';user_name='AIMeSig012345abcdef';user_sid=$null
 initiator_sid=$sid;initiator_session=1;machine_name=[Environment]::MachineName;expected_thumbprint=$thumb;certificate_der_sha256='b'*64
 profiles_root=$profiles;profile_path=$null;account_created=$false;account_removed=$false;profile_removed=$false;separate_payload=$true
 evidence_directory=$Directory;package_directory=$package;full_local_acceptance=$false;previous_package=$null;result='in-progress'
 directory_dacl_original=$dacl;directory_dacl_changed=$null;desktop_dacl_original=@{window_station=$dacl;desktop=$dacl};desktop_dacl_changed=@{}
 host_stores_before=$stores;cleanup_errors=@();owned_processes=@();journal_dacl_original=$null;journal_dacl_changed=$null
 package_dacl_original=$dacl;package_dacl_changed=$null;parent_dacl_original=$dacl;parent_dacl_changed=$null
 old_package_dacl_original=$null;old_package_dacl_changed=$null;root_import_attempted=$false;root_restored=$false;initial_root_absent=$false
 hive_mount_attempted=$false;hive_mounted_by_lab=$false}
function Clone {Convert-LabJson ($baseline|ConvertTo-Json -Depth 10|ConvertFrom-Json)}
$record=Clone
Assert-LabRecovery $record $Directory $thumb $sid 1 $profiles
if($record.cleanup_errors.Count -ne 0 -or $record.desktop_dacl_changed -isnot [hashtable]){throw 'JSON roundtrip shape'}
foreach($mutation in @(
 @{key='initiator_sid';value='S-1-5-21-1-2-3-1002'},@{key='initiator_session';value=2},@{key='expected_thumbprint';value=('B'*40)},
 @{key='package_directory';value='C:\Windows'},@{key='package_directory';value=$Directory},
 @{key='account_created';value='false'},@{key='host_stores_before';value=@()},@{key='directory_dacl_original';value=$null})) {
 $record=Clone;$record[$mutation.key]=$mutation.value
 try{Assert-LabRecovery $record $Directory $thumb $sid 1 $profiles;throw 'invalid recovery accepted'}
 catch{if($_.Exception.Message -notmatch '^SIGNATURE_LAB_RECOVERY_'){throw}}
}
$record=Clone;$record.account_created=$true;$record.user_sid='S-1-5-18'
try{Assert-LabRecovery $record $Directory $thumb $sid 1 $profiles;throw 'system SID accepted'}
catch{if($_.Exception.Message -notmatch '^SIGNATURE_LAB_ACCOUNT_BOUNDARY'){throw}}
Add-Type -TypeDefinition 'public static class AIMeLabDesktop {public static int Calls; public static bool Replace(string k,string e,string r){Calls++;return true;}}'
function Save-Json($Value){$script:saves++}
function Restore-LabRoot{$script:steps+='root';$result.root_restored=$true}
function Restore-LabAcl([string]$Path,[string]$Original,[string]$Changed){
 $script:steps+=$Path;if($script:fail -and $Path -eq $package){throw 'SIGNATURE_LAB_ACL_EXTERNAL_CHANGE'};return $true
}
function Host-SigningState{return $stores}
function Get-LocalUser{return $script:accounts}
function Get-CimInstance{return $null}
function Remove-LocalUser{throw 'unexpected account mutation'}
function Remove-CimInstance{throw 'unexpected profile mutation'}
$script:accounts=@()
$result=Clone;$result.account_created=$true;$result.user_sid='S-1-5-21-1-2-3-1002'
$script:accounts=@([pscustomobject]@{Name='builtin-admin';SID=[Security.Principal.SecurityIdentifier]::new('S-1-5-21-1-2-3-500')},
 [pscustomobject]@{Name='existing-user';SID=[Security.Principal.SecurityIdentifier]::new($result.user_sid)})
try{Assert-LabAccount;throw 'foreign account SID accepted'}catch{if($_.Exception.Message -notmatch '^SIGNATURE_LAB_ACCOUNT_BOUNDARY'){throw}}
$script:accounts=@()
foreach($failCleanup in @($false,$true)) {
 $result=Clone;$script:fail=$failCleanup;$script:saves=0;$script:steps=@()
 Complete-LabCleanup
 if($result.cleanup_complete -eq $failCleanup -or $result.result -cne 'failed' -or
  -not $result.account_removed -or -not $result.profile_removed -or -not $result.root_restored -or
  -not $result.my_private_key_preserved -or -not $result.host_stores_unchanged -or $script:saves -lt 2){throw 'cleanup verdict or continuation'}
 if($failCleanup -and $result.cleanup_errors -notcontains 'SIGNATURE_LAB_ACL_EXTERNAL_CHANGE'){throw 'cleanup error lost'}
 if($script:steps[0] -cne 'root'){throw 'cleanup order'}
}
if([AIMeLabDesktop]::Calls -ne 4){throw 'desktop cleanup not reused'}
'passed'
"""
        powershell = Path(os.environ['SystemRoot']) / 'System32/WindowsPowerShell/v1.0/powershell.exe'
        with tempfile.TemporaryDirectory(prefix='dd04-recovery-', dir=ROOT / 'build') as folder:
            base = Path(folder); package = base / '程序'; evidence = base / '证据'; profiles = base / 'profiles'
            package.mkdir(); evidence.mkdir(); profiles.mkdir()
            values = {'DD04_SCRIPT_PATH': ROOT / 'tools/SignatureTrustLab.ps1', 'DD04_TOOLS_PATH': ROOT / 'tools',
                      'DD04_EVIDENCE_PATH': evidence, 'DD04_PACKAGE_PATH': package, 'DD04_PROFILES_PATH': profiles}
            for key, value in values.items():
                script = script.replace(key, str(value).replace("'", "''"))
            result = subprocess.run([str(powershell), '-NoLogo', '-NoProfile', '-NonInteractive', '-Command', script],
                                    capture_output=True, timeout=20)
            self.assertEqual(result.returncode, 0, result.stderr.decode('utf-8', errors='replace'))
            self.assertIn(b'passed', result.stdout)
            self.assertEqual(list(evidence.iterdir()), [])

    def test_local_cli_guard_and_recovery_do_not_depend_on_drifted_payload_or_tool(self):
        with tempfile.TemporaryDirectory(prefix='dd04-cli-', dir=ROOT / 'build') as folder:
            root = Path(folder); candidate = 'dd04-fixture'; build = root / 'build'
            seal_file = root / 'dist/local' / candidate / 'SEALED_CANDIDATE.json'
            seal_file.parent.mkdir(parents=True)
            archive = seal_file.parent / 'fixture.zip'; archive.write_bytes(b'CLI boundary fixture')
            seal = {'candidate_id': candidate, 'status': 'sealed-zip-candidate', 'archive': str(archive),
                    'zip': {'sha256': aime.sha(archive), 'size': archive.stat().st_size}}
            aime.write(seal_file, seal)
            state_file = build / 'verification' / candidate / 'candidate-state.json'
            state = {'candidate_id': candidate, 'status': 'sealed-zip-candidate',
                     'seal': str(seal_file), 'seal_sha256': aime.sha(seal_file)}
            aime.write(state_file, state)
            with patch.object(aime, 'ROOT', root), patch.object(aime, 'BUILD', build):
                with self.assertRaisesRegex(ValueError, 'ATTENDED_TRUST_REQUIRED'):
                    aime.verify_local(candidate)
                with self.assertRaisesRegex(ValueError, 'PREVIOUS_ZIP_REQUIRED'):
                    aime.verify_local(candidate, allow_interactive_trust=True)
                evidence = build / 'verification' / candidate / 'local/fixture/evidence'
                evidence.mkdir(parents=True)
                package = evidence.parent / '程序/package'; package.mkdir(parents=True)
                state.update(status='failed', local_lab={'evidence_directory': str(evidence),
                                                        'package_directory': str(package), 'cleanup_complete': False})
                aime.write(state_file, state)
                with self.assertRaisesRegex(ValueError, 'RECOVERY_REQUIRED'):
                    state['status'] = 'local-verifying'; aime.write(state_file, state)
                    aime.verify_local(candidate, allow_interactive_trust=True)
                receipt_file = evidence / 'trust-result.json'
                receipt = {'candidate_seal': str(seal_file), 'evidence_directory': str(evidence),
                           'package_directory': str(package), 'expected_thumbprint': 'A'*40, 'cleanup_complete': False}
                aime.write(receipt_file, receipt)
                state['status'] = 'failed'; aime.write(state_file, state)
                archive.unlink(); seal_file.unlink()
                commands = []
                def restored(command, **kwargs):
                    commands.append(list(map(str, command)))
                    aime.write(receipt_file, {**receipt, 'cleanup_complete': True, 'result': 'failed'})
                with (patch.object(aime, 'run', side_effect=restored),
                      patch.object(aime.shutil, 'which', return_value=None),
                      patch.object(aime, 'signing_tool', side_effect=AssertionError('recovery used SignTool'))):
                    result = aime.verify_local(candidate, lab_directory=evidence, recover=True)
                self.assertEqual(result['result'], 'restored')
                self.assertFalse(result['validation_completed'])
                self.assertIn('-Recover', commands[0]); self.assertNotIn('-FullLocalAcceptance', commands[0])
                self.assertNotIn('-SignTool', commands[0])
                self.assertTrue(aime.read(state_file)['local_lab']['cleanup_complete'])
                self.assertEqual(aime.read(state_file)['status'], 'failed')

    def test_prepared_recovery_entry_is_idempotent_without_account_trust_or_acl_mutation(self):
        script = r"""
$ErrorActionPreference='Stop';[Console]::OutputEncoding=[Text.UTF8Encoding]::new($false)
$tokens=$null;$errors=$null
$ast=[Management.Automation.Language.Parser]::ParseFile('DD04_SCRIPT_PATH',[ref]$tokens,[ref]$errors)
$native=$ast.FindAll({param($n)$n -is [Management.Automation.Language.CommandAst] -and $n.GetCommandName() -eq 'Add-Type'},$true)
Add-Type -TypeDefinition $native[0].CommandElements[2].Value
$functions=$ast.FindAll({param($n)$n -is [Management.Automation.Language.FunctionDefinitionAst] -and $n.Name -eq 'Host-SigningState'},$true)
Invoke-Expression $functions[0].Extent.Text
$ExpectedThumbprint='269BD31FCFB22F8A5A5327A1F258F4E197289815'
$Directory='DD04_EVIDENCE_PATH';$package='DD04_PACKAGE_PATH'
$access=[Security.AccessControl.AccessControlSections]::Access
$hostStores=@(Host-SigningState)
$descriptor=@{window_station=[AIMeLabDesktop]::Read('window_station');desktop=[AIMeLabDesktop]::Read('desktop')}
$record=@{schema='aime.v2.signature-trust-lab.v1';run_id='012345abcdef';user_name='AIMeSig012345abcdef';user_sid=$null
 initiator_sid=[Security.Principal.WindowsIdentity]::GetCurrent().User.Value;initiator_session=[Diagnostics.Process]::GetCurrentProcess().SessionId
 machine_name=[Environment]::MachineName;expected_thumbprint=$ExpectedThumbprint;certificate_der_sha256='c247ae46d97b2b679cd712e1bfe3da17191e974ceb472e9aeeedf44f26434444'
 profiles_root=[Environment]::ExpandEnvironmentVariables((Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\ProfileList').ProfilesDirectory)
 profile_path=$null;account_created=$false;account_removed=$false;profile_removed=$false;separate_payload=$true
 evidence_directory=$Directory;package_directory=$package;full_local_acceptance=$false;previous_package=$null;result='in-progress'
 directory_dacl_original=(Get-Acl -LiteralPath $Directory).GetSecurityDescriptorSddlForm($access);directory_dacl_changed=$null
 desktop_dacl_original=$descriptor;desktop_dacl_changed=@{};host_stores_before=$hostStores;cleanup_errors=@();owned_processes=@()
 journal_dacl_original=$null;journal_dacl_changed=$null;package_dacl_original=(Get-Acl -LiteralPath $package).GetSecurityDescriptorSddlForm($access)
 package_dacl_changed=$null;parent_dacl_original=(Get-Acl -LiteralPath (Split-Path -Parent $package)).GetSecurityDescriptorSddlForm($access)
 parent_dacl_changed=$null;old_package_dacl_original=$null;old_package_dacl_changed=$null;root_import_attempted=$false;root_restored=$false
 initial_root_absent=$false;hive_mount_attempted=$false;hive_mounted_by_lab=$false;candidate_seal=$null;previous_zip=$null}
[IO.File]::WriteAllText((Join-Path $Directory 'trust-result.json'),($record|ConvertTo-Json -Depth 10),[Text.UTF8Encoding]::new($false))
"""
        powershell = Path(os.environ['SystemRoot']) / 'System32/WindowsPowerShell/v1.0/powershell.exe'
        with tempfile.TemporaryDirectory(prefix='dd04-prepared-', dir=ROOT / 'build') as folder:
            base = Path(folder); package = base / '程序'; evidence = base / '证据'
            package.mkdir(); evidence.mkdir()
            before = {str(path): self._directory_acl(path) for path in (base, package, evidence)}
            for key, value in {'DD04_SCRIPT_PATH': ROOT / 'tools/SignatureTrustLab.ps1',
                               'DD04_EVIDENCE_PATH': evidence, 'DD04_PACKAGE_PATH': package}.items():
                script = script.replace(key, str(value).replace("'", "''"))
            prepared = subprocess.run([str(powershell), '-NoLogo', '-NoProfile', '-NonInteractive', '-Command', script],
                                      capture_output=True, timeout=20,
                                      env={k: v for k, v in os.environ.items() if k.casefold() != 'psmodulepath'})
            self.assertEqual(prepared.returncode, 0, prepared.stderr.decode('utf-8', errors='replace'))
            command = [str(powershell), '-NoLogo', '-NoProfile', '-NonInteractive', '-File',
                       str(ROOT / 'tools/SignatureTrustLab.ps1'), '-Directory', str(evidence),
                       '-ExpectedThumbprint', '269BD31FCFB22F8A5A5327A1F258F4E197289815', '-Recover']
            for _ in range(2):
                result = subprocess.run(command, capture_output=True, timeout=20)
                self.assertEqual(result.returncode, 0, result.stderr.decode('utf-8', errors='replace'))
                report = aime.read(evidence / 'trust-result.json')
                self.assertTrue(report['cleanup_complete']); self.assertTrue(report['recovery_only'])
                self.assertEqual(report['result'], 'failed')
                self.assertFalse(report['account_created']); self.assertFalse(report['root_import_attempted'])
                self.assertTrue(report['host_stores_unchanged']); self.assertTrue(report['my_private_key_preserved'])
                self.assertEqual(report['owned_processes'], [])
            self.assertEqual(before, {str(path): self._directory_acl(path) for path in (base, package, evidence)})

    def _directory_acl(self, path):
        powershell = Path(os.environ['SystemRoot']) / 'System32/WindowsPowerShell/v1.0/powershell.exe'
        script = ("(Get-Acl -LiteralPath '" + str(path).replace("'", "''") +
                  "').GetSecurityDescriptorSddlForm([Security.AccessControl.AccessControlSections]::Access)")
        result = subprocess.run([str(powershell), '-NoLogo', '-NoProfile', '-NonInteractive', '-Command', script],
                                capture_output=True, timeout=10,
                                env={k: v for k, v in os.environ.items() if k.casefold() != 'psmodulepath'})
        self.assertEqual(result.returncode, 0, result.stderr.decode('utf-8', errors='replace'))
        return result.stdout.strip()

    def test_actual_windows_observer_reads_this_process_without_injection(self):
        identity = aime.process_info(os.getpid())
        result = checks.sample_process(identity)
        self.assertEqual(result['state'], 'alive')
        self.assertEqual(result['pid'], os.getpid())
        self.assertEqual(result['creation_filetime'], identity['creation_filetime'])
        self.assertGreater(result['private_bytes'], 0)
        self.assertGreater(result['handles'], 0)
        self.assertGreater(result['threads'], 0)


    def test_ui_actions_reject_stale_process_and_ambiguous_missing_selector(self):
        expected = {'pid': 123, 'creation_filetime': '1', 'executable': 'D:/fixture.exe'}
        with patch.object(aime, 'process_info', return_value={**expected, 'creation_filetime': '2'}):
            with self.assertRaisesRegex(ValueError, 'UI_PROCESS_IDENTITY'):
                checks.ui_action(expected, 'invoke', object_name='startCoreButton')
        with patch.object(aime, 'process_info', return_value=expected):
            with self.assertRaisesRegex(ValueError, 'UI_SELECTOR'):
                checks.ui_action(expected, 'invoke')
        with self.assertRaisesRegex(ValueError, 'UI_ACTION'):
            checks.ui_action(expected, 'unrecognized')

    def test_ui_selector_waits_for_publication_and_rejects_duplicate_or_missing(self):
        script = next(value for value in checks.ui_action.__code__.co_consts
                      if isinstance(value, str) and 'public static class AIMeLabUiDpi' in value)
        start = script.index("if($spec.action -cne 'close'){\n") + len("if($spec.action -cne 'close'){\n")
        selector = script[start:script.index(' $target=$matches[0]')]
        probe = r"""
$ErrorActionPreference='Stop'
Add-Type -AssemblyName UIAutomationClient;Add-Type -AssemblyName UIAutomationTypes
$spec=@{action='read';object_name='benchmarkResultState';name=$null}
$owned=@{HasExited=$false}
$item=[pscustomobject]@{Current=@{AutomationId='QApplication.mainWindow.benchmarkResultState';Name='ready'}}
foreach($mode in @('delayed','duplicate','missing')){
 $script:attempt=0;$script:mode=$mode
 $target=[pscustomobject]@{}
 $target|Add-Member ScriptMethod FindAll {
  param($scope,$condition)
  $script:attempt++
  if($script:mode -eq 'duplicate'){return @($item,$item)}
  if($script:mode -eq 'delayed' -and $script:attempt -gt 1){return $item}
  return @()
 }
 $failed=$false
 try {
SELECTOR
 } catch {
  if($_.Exception.Message -notmatch 'LOCAL_UI_ELEMENT_MISSING_OR_AMBIGUOUS:'){throw}
  $failed=$true
 }
 if($mode -eq 'delayed' -and ($failed -or $matches.Count -ne 1 -or $script:attempt -ne 2)){throw 'publication not observed'}
 if($mode -ne 'delayed' -and -not $failed){throw 'invalid selector accepted'}
 if($mode -eq 'duplicate' -and $script:attempt -ne 1){throw 'ambiguity retried'}
}
'passed'
""".replace('SELECTOR', selector)
        powershell = Path(os.environ['SystemRoot']) / 'System32/WindowsPowerShell/v1.0/powershell.exe'
        result = subprocess.run([str(powershell), '-NoLogo', '-NoProfile', '-NonInteractive', '-Mta', '-Command', probe],
                                capture_output=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stderr.decode('utf-8', errors='replace'))
        self.assertIn(b'passed', result.stdout)

    def test_fault_acl_roundtrip_preserves_rules_and_denies_atomic_replacement(self):
        import ast
        tree = ast.parse(Path(checks.__file__).read_text(encoding='utf-8'))
        faults = next(node for node in tree.body if isinstance(node, ast.FunctionDef) and node.name == 'local_io_faults')
        helper = next(node for node in faults.body if isinstance(node, ast.FunctionDef) and node.name == 'ps')
        with tempfile.TemporaryDirectory(prefix='AIMeFaultAcl-') as folder:
            root = Path(folder)
            settings = root / 'settings.json'
            settings.write_bytes(b'{"valid":true}')
            scope = {'settings': settings, 'base64': base64, 'subprocess': subprocess, 'json': __import__('json'),
                     'powershell': Path(os.environ['SystemRoot']) / 'System32/WindowsPowerShell/v1.0/powershell.exe'}
            exec(compile(ast.Module(body=[helper], type_ignores=[]), str(checks.__file__), 'exec'), scope)
            ps = scope['ps']
            sid = ps('[Security.Principal.WindowsIdentity]::GetCurrent().User.Value|ConvertTo-Json -Compress')
            entries = []
            try:
                for path, rights in ((settings, 'Write,Delete'), (root, 'CreateFiles,DeleteSubdirectoriesAndFiles')):
                    original = ps('AccessSddl (Get-Acl -LiteralPath $p)|ConvertTo-Json -Compress', path)
                    changed = ps("$a=Get-Acl -LiteralPath $p;$a.AddAccessRule([Security.AccessControl.FileSystemAccessRule]::new("
                                 "[Security.Principal.SecurityIdentifier]::new('" + sid + "'),'" + rights + "','Deny'));"
                                 "AccessSddl $a|ConvertTo-Json -Compress", path)
                    entries.append((path, original))
                    encoded = base64.b64encode(changed.encode()).decode()
                    ps("SetAccessSddl ([Text.Encoding]::UTF8.GetString([Convert]::FromBase64String('" + encoded + "')))", path)
                    self.assertEqual(ps('AccessSddl (Get-Acl -LiteralPath $p)|ConvertTo-Json -Compress', path), changed)
                    self.assertNotEqual(original, changed)
                with self.assertRaises(PermissionError):
                    settings.open('wb')
                with self.assertRaises(PermissionError):
                    (root / 'atomic-save.tmp').open('xb')
                self.assertEqual(settings.read_bytes(), b'{"valid":true}')
            finally:
                for path, original in reversed(entries):
                    encoded = base64.b64encode(original.encode()).decode()
                    ps("SetAccessSddl ([Text.Encoding]::UTF8.GetString([Convert]::FromBase64String('" + encoded + "')))", path)
                    self.assertEqual(ps('AccessSddl (Get-Acl -LiteralPath $p)|ConvertTo-Json -Compress', path), original)
            settings.write_bytes(b'{"recovered":true}')
            self.assertEqual(settings.read_bytes(), b'{"recovered":true}')

    def test_sampler_explains_confirmed_exit_race_and_rejects_live_observation_failure(self):
        import ast
        import threading
        import time
        tree = ast.parse(Path(checks.__file__).read_text(encoding='utf-8'))
        runtime = next(node for node in tree.body if isinstance(node, ast.FunctionDef) and node.name == 'local_runtime')
        sampler = next(node for node in runtime.body if isinstance(node, ast.FunctionDef) and node.name == 'sampler')
        code = compile(ast.Module(body=[sampler], type_ignores=[]), str(checks.__file__), 'exec')
        for exited in (False, True):
            expected = self.snapshot(); watched = {'gui': expected}; done = threading.Event()
            report = {'samples': []}; errors = []
            def observer(value):
                self.assertEqual(value, expected)
                if exited:
                    watched.pop('gui')
                raise RuntimeError('observation failed')
            class OneTick:
                def is_set(self):
                    return done.is_set()
                def set(self):
                    done.set()
                def wait(self, interval):
                    done.set()
            namespace = {'time': time, 'lock': threading.Lock(), 'watched': watched, 'done': OneTick(),
                         'sample_process': observer, 'report': report, 'errors': errors, 'subprocess': subprocess}
            exec(code, namespace)
            namespace['sampler']()
            if exited:
                self.assertEqual(errors, [])
                self.assertEqual(report['samples'][0]['state'], 'exited')
                self.assertIn('confirmed exit', report['samples'][0]['reason'])
            else:
                self.assertEqual(errors, ['observation failed'])
                self.assertEqual(report['samples'], [])

    def test_observer_failure_is_not_misclassified_as_exit(self):
        expected = {'pid': 123, 'creation_filetime': '1', 'executable': 'D:/fixture.exe'}
        with (patch.object(aime, 'process_info', return_value=expected),
              patch.object(checks.subprocess, 'run', return_value=subprocess.CompletedProcess([], 1, b'', b'Access denied'))):
            with self.assertRaisesRegex(RuntimeError, 'OBSERVATION_FAILED'):
                checks.sample_process(expected)
        with patch.object(aime, 'process_info', return_value={**expected, 'creation_filetime': '2'}):
            with self.assertRaisesRegex(ValueError, 'PROCESS_IDENTITY'):
                checks.sample_process(expected)
        with patch.object(aime, 'process_info', side_effect=[expected, None]):
            with patch.object(checks.subprocess, 'run', return_value=subprocess.CompletedProcess([], 1, b'', b'Process exited')):
                self.assertEqual(checks.sample_process(expected)['state'], 'exited')


if __name__ == '__main__':
    unittest.main()
