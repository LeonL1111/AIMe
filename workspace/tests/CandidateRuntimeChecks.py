"""Validate an actual frozen candidate with isolated test data and clean loading."""
from __future__ import annotations

import argparse
import base64
import json
import hashlib
import threading
import ctypes
from ctypes import wintypes
import os
import re
import shutil
from pathlib import Path
import socket
import subprocess
import sys
import time
import uuid

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import aime



def lab_paths(package: Path, evidence: Path, *, expected_inventory=None) -> tuple[Path, Path]:
    """Keep verification output outside the exact, link-free payload tree."""
    _, checked = aime.dev_paths('default')
    if not package.is_absolute() or not evidence.is_absolute():
        raise ValueError('LOCAL_LAB_ABSOLUTE_PATH')
    package, evidence = checked.checked_absolute(package), checked.checked_absolute(evidence)
    checked.require_unprotected(package)
    checked.require_unprotected(evidence)
    if not package.is_dir() or not evidence.is_dir():
        raise ValueError('LOCAL_LAB_DIRECTORY_MISSING')
    if package == evidence or package.is_relative_to(evidence) or evidence.is_relative_to(package):
        raise ValueError('LOCAL_LAB_PATH_OVERLAP')
    for member in package.rglob("*"):
        checked.checked_absolute(member)
    if expected_inventory is not None and aime.inventory(package, include_bytecode=True) != expected_inventory:
        raise ValueError('LOCAL_LAB_PAYLOAD_DRIFT')
    return package, evidence


def lab_user(name: str, sid: str, profile: Path, profiles_root: Path) -> None:
    """Validate the disposable account boundary before any cleanup selection."""
    if not re.fullmatch(r'AIMeSig[0-9a-f]{12}', name):
        raise ValueError('LOCAL_LAB_ACCOUNT_NAME')
    if not re.fullmatch(r'S-1-5-21(?:-[0-9]+){3}-[0-9]+', sid) or int(sid.rsplit('-', 1)[1]) < 1000:
        raise ValueError('LOCAL_LAB_ACCOUNT_SID')
    if not profile.is_absolute() or not profiles_root.is_absolute():
        raise ValueError('LOCAL_LAB_PROFILE_PATH')
    # A Windows profile can receive a .machine suffix. It must still be one direct child.
    actual, base = profile.resolve(), profiles_root.resolve()
    if actual.parent != base or not (actual.name == name or actual.name.startswith(name + '.')):
        raise ValueError('LOCAL_LAB_PROFILE_BOUNDARY')
    _, checked = aime.dev_paths('default')
    checked.checked_absolute(profile)


def resource_budgets(snapshots: dict, samples: list[dict]) -> dict:
    """Compare three idle snapshots of one GUI, never different PID generations."""
    if set(snapshots) != {'B0', 'B1', 'B2'} or not samples:
        raise ValueError('LOCAL_RESOURCE_SAMPLES_MISSING')
    identity = None
    keys = ('pid', 'creation_filetime', 'executable')
    for value in [*snapshots.values(), *samples]:
        if (not isinstance(value, dict) or any(key not in value for key in keys)
                or not isinstance(value['pid'], int) or isinstance(value['pid'], bool) or value['pid'] <= 0
                or not str(value['creation_filetime']).isdecimal() or int(value['creation_filetime']) <= 0
                or not isinstance(value['executable'], str) or not value['executable']
                or any(not isinstance(value.get(key), int) or isinstance(value[key], bool) or value[key] < 0
                       for key in ('private_bytes', 'handles', 'threads'))):
            raise ValueError('LOCAL_RESOURCE_SAMPLE_INVALID')
        current = tuple(value[key] for key in keys)
        identity = current if identity is None else identity
        if current != identity:
            raise ValueError('LOCAL_RESOURCE_PID_REUSE')
    times = [value.get('observed_monotonic') for value in samples]
    idle_times = [snapshots[label].get('observed_monotonic') for label in ('B0', 'B1', 'B2')]
    if (any(not isinstance(value, (int, float)) or isinstance(value, bool) or not 0 <= value < float('inf')
            for value in [*times, *idle_times])
            or any(a >= b for a, b in zip(times, times[1:]))
            or not times[0] <= idle_times[0] < idle_times[1] < idle_times[2] <= times[-1]):
        raise ValueError('LOCAL_RESOURCE_TIMELINE_INVALID')
    baseline = snapshots['B0']
    budgets = {'handles': 16, 'threads': 2,
               'private_bytes': max(64 * 1024 * 1024, baseline['private_bytes'] // 5)}
    comparisons = {}
    for key, budget in budgets.items():
        b0, b1, b2 = (snapshots[label][key] for label in ('B0', 'B1', 'B2'))
        persistent_growth = b1 > b0 and b2 > b1
        over_budget = b2 - b0 > budget
        comparisons[key] = {'budget': budget, 'delta_b1': b1 - b0, 'delta_b2': b2 - b0,
                            'persistent_growth': persistent_growth, 'over_budget': over_budget}
    verdict = 'failed' if any(x['persistent_growth'] and x['over_budget'] for x in comparisons.values()) else (
        'review-required' if any(x['over_budget'] for x in comparisons.values()) else 'passed')
    return {'result': verdict, 'scope': 'three short idle snapshots; long-term reliability not measured',
            'gui_identity': dict(zip(keys, identity)), 'comparisons': comparisons, 'sample_count': len(samples)}


def sample_process(expected: dict, *, modules=False) -> dict:
    """Read Windows counters and distinguish an observed exit from a failed observation."""
    pid = expected['pid']
    actual = aime.process_info(pid)
    keys = ('creation_filetime', 'executable')
    if actual is None:
        return {'state': 'exited', 'pid': pid, 'creation_filetime': expected['creation_filetime']}
    if any(str(actual[key]) != str(expected[key]) for key in keys):
        raise ValueError('LOCAL_RESOURCE_PROCESS_IDENTITY')
    # PowerShell is the existing x64 observer; no library is loaded into the tested process.
    powershell = Path(os.environ['SystemRoot']) / 'System32/WindowsPowerShell/v1.0/powershell.exe'
    script = ("$ErrorActionPreference='Stop'; [Console]::OutputEncoding=[Text.UTF8Encoding]::new($false); "
              f"$p=Get-Process -Id {pid} -ErrorAction Stop; "
              "$r=@{pid=$p.Id;creation_filetime=[string]$p.StartTime.ToUniversalTime().ToFileTimeUtc();"
              "executable=$p.MainModule.FileName;private_bytes=$p.PrivateMemorySize64;"
              "handles=$p.HandleCount;threads=$p.Threads.Count}; ")
    if modules:
        script += ("$r.modules=@($p.Modules | ForEach-Object {@{path=$_.FileName;"
                   "sha256=(Get-FileHash -LiteralPath $_.FileName -Algorithm SHA256 -ErrorAction Stop).Hash.ToLowerInvariant()}}); ")
    script += '$r | ConvertTo-Json -Depth 5 -Compress'
    result = subprocess.run([str(powershell), '-NoLogo', '-NoProfile', '-NonInteractive', '-Command', script],
                            capture_output=True, timeout=15, creationflags=subprocess.CREATE_NO_WINDOW)
    after = aime.process_info(pid)
    if after is None:
        return {'state': 'exited', 'pid': pid, 'creation_filetime': expected['creation_filetime'],
                'observation': 'process exit confirmed after sampling race'}
    if any(str(after[key]) != str(expected[key]) for key in keys):
        raise ValueError('LOCAL_RESOURCE_PROCESS_IDENTITY')
    if result.returncode:
        raise RuntimeError('LOCAL_RESOURCE_OBSERVATION_FAILED')
    value = json.loads(result.stdout.decode('utf-8-sig'))
    if (value['pid'] != pid or str(value['creation_filetime']) != str(expected['creation_filetime'])
            or Path(value['executable']).resolve() != Path(expected['executable']).resolve()):
        raise ValueError('LOCAL_RESOURCE_PROCESS_IDENTITY')
    value.update(state='alive', observed_monotonic=time.monotonic())
    return value



def ui_action(expected: dict, action: str, *, object_name=None, name=None, value=None) -> dict:
    """Operate only the exact observed Qt window through Windows UI Automation."""
    if action not in ('invoke', 'select', 'value', 'type', 'close', 'read', 'file'):
        raise ValueError('LOCAL_UI_ACTION')
    actual = aime.process_info(expected['pid'])
    if actual is None or any(str(actual[key]) != str(expected[key]) for key in ('creation_filetime', 'executable')):
        raise ValueError('LOCAL_UI_PROCESS_IDENTITY')
    if action not in ('close', 'file') and not object_name and not name:
        raise ValueError('LOCAL_UI_SELECTOR')
    specification = base64.b64encode(json.dumps({'action': action, 'object_name': object_name,
                                                'name': name, 'value': value, 'creation_filetime': str(expected['creation_filetime']),
                                                'executable': expected['executable']}).encode('utf-8')).decode('ascii')
    script = r"""
$ErrorActionPreference='Stop'
[Console]::OutputEncoding=[Text.UTF8Encoding]::new($false)
if([Threading.Thread]::CurrentThread.GetApartmentState() -ne [Threading.ApartmentState]::MTA){throw 'LOCAL_UI_COM_APARTMENT'}
Add-Type -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Text;
using System.Runtime.InteropServices;
public static class AIMeLabUiDpi {
    [DllImport("user32.dll", SetLastError=true)] public static extern bool SetProcessDpiAwarenessContext(IntPtr context);
    [DllImport("user32.dll")] public static extern IntPtr GetThreadDpiAwarenessContext();
    [DllImport("user32.dll")] public static extern bool AreDpiAwarenessContextsEqual(IntPtr a, IntPtr b);
    [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr dialog, int id);
    [DllImport("user32.dll")] static extern bool IsChild(IntPtr parent, IntPtr child);
    [DllImport("user32.dll")] static extern bool IsWindowEnabled(IntPtr window);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern int GetClassNameW(IntPtr window, StringBuilder text, int count);
    [DllImport("user32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
    static extern IntPtr SendMessageTimeoutW(IntPtr window, uint message, IntPtr param, string text, uint flags, uint timeout, out IntPtr result);
    [DllImport("user32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
    static extern IntPtr SendMessageTimeoutW(IntPtr window, uint message, IntPtr param, StringBuilder text, uint flags, uint timeout, out IntPtr result);
    delegate bool Visitor(IntPtr window, IntPtr data);
    [DllImport("user32.dll", SetLastError=true)] static extern bool EnumWindows(Visitor visitor, IntPtr data);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr window, out uint pid);
    [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr window);
    [DllImport("user32.dll")] static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] static extern short GetAsyncKeyState(int key);
    [StructLayout(LayoutKind.Sequential)] struct KeyboardInput {
        public ushort key, scan;
        public uint flags, time;
        public UIntPtr extra;
    }
    [StructLayout(LayoutKind.Sequential)] struct MouseInput {
        public int x, y;
        public uint data, flags, time;
        public UIntPtr extra;
    }
    [StructLayout(LayoutKind.Explicit)] struct InputData {
        [FieldOffset(0)] public KeyboardInput keyboard;
        [FieldOffset(0)] public MouseInput mouse;
    }
    [StructLayout(LayoutKind.Sequential)] struct Input {
        public uint type;
        public InputData data;
    }
    [DllImport("user32.dll", SetLastError=true)]
    static extern uint SendInput(uint count, Input[] inputs, int size);

    public static void TypeUnicode(uint pid, string text, bool replace = true) {
        if (pid == 0 || text == null || text.Length > 4096 || text.IndexOfAny(new[] {'\0', '\r', '\n', '\t'}) >= 0)
            throw new ArgumentException("LOCAL_UI_TEXT_INPUT");
        if (ForegroundOwner() != pid) throw new InvalidOperationException("LOCAL_UI_TEXT_FOCUS");
        foreach (int key in new[] {16, 17, 18, 91, 92})
            if ((GetAsyncKeyState(key) & 0x8000) != 0) throw new InvalidOperationException("LOCAL_UI_TEXT_MODIFIER");
        var inputs = new List<Input>();
        if (replace) {
            inputs.Add(new Input {type = 1, data = new InputData {keyboard = new KeyboardInput {key = 17}}});
            inputs.Add(new Input {type = 1, data = new InputData {keyboard = new KeyboardInput {key = 65}}});
            inputs.Add(new Input {type = 1, data = new InputData {keyboard = new KeyboardInput {key = 65, flags = 2}}});
            inputs.Add(new Input {type = 1, data = new InputData {keyboard = new KeyboardInput {key = 17, flags = 2}}});
        }
        // Keep supplementary-character surrogate units together before their key-up events.
        for (int index = 0; index < text.Length;) {
            int units = char.IsSurrogatePair(text, index) ? 2 : 1;
            if (units == 1 && char.IsSurrogate(text[index])) throw new ArgumentException("LOCAL_UI_TEXT_INPUT");
            for (uint flags = 4; flags <= 6; flags += 2)
                for (int unit = 0; unit < units; ++unit)
                    inputs.Add(new Input {type = 1, data = new InputData {keyboard = new KeyboardInput {scan = text[index + unit], flags = flags}}});
            index += units;
        }
        if (replace && text.Length == 0) {
            inputs.Add(new Input {type = 1, data = new InputData {keyboard = new KeyboardInput {key = 8}}});
            inputs.Add(new Input {type = 1, data = new InputData {keyboard = new KeyboardInput {key = 8, flags = 2}}});
        }
        if (ForegroundOwner() != pid) throw new InvalidOperationException("LOCAL_UI_TEXT_FOCUS");
        uint sent = SendInput((uint)inputs.Count, inputs.ToArray(), Marshal.SizeOf(typeof(Input)));
        if (sent != inputs.Count) {
            int error = Marshal.GetLastWin32Error();
            if (replace && sent > 0 && sent < 4) {
                SendInput(2, new[] {
                    new Input {type = 1, data = new InputData {keyboard = new KeyboardInput {key = 65, flags = 2}}},
                    new Input {type = 1, data = new InputData {keyboard = new KeyboardInput {key = 17, flags = 2}}}
                }, Marshal.SizeOf(typeof(Input)));
            }
            throw new Win32Exception(error, "LOCAL_UI_TEXT_SEND_INPUT");
        }
    }

    public static uint ForegroundOwner() {
        uint owner;
        GetWindowThreadProcessId(GetForegroundWindow(), out owner);
        return owner;
    }

    public static bool Control(IntPtr parent, IntPtr child, uint pid, string kind) {
        uint owner;
        GetWindowThreadProcessId(child, out owner);
        var text = new StringBuilder(256);
        return child != IntPtr.Zero && owner == pid && IsChild(parent, child) && IsWindowEnabled(child)
            && GetClassNameW(child, text, text.Capacity) > 0 && text.ToString() == kind;
    }
    public static void SetText(IntPtr window, string text) {
        if (text == null || text.Length > 32766) throw new ArgumentOutOfRangeException("text");
        IntPtr result;
        // WM_SETTEXT and WM_GETTEXT; SMTO_ABORTIFHUNG bounds both cross-process calls.
        if (SendMessageTimeoutW(window, 0x000c, IntPtr.Zero, text, 2, 2000, out result) == IntPtr.Zero || result == IntPtr.Zero)
            throw new Win32Exception(Marshal.GetLastWin32Error());
        var read = new StringBuilder(text.Length + 1);
        if (SendMessageTimeoutW(window, 0x000d, new IntPtr(read.Capacity), read, 2, 2000, out result) == IntPtr.Zero || read.ToString() != text)
            throw new InvalidOperationException("LOCAL_UI_FILE_VALUE_READBACK");
    }
    public static void Click(IntPtr window) {
        IntPtr result;
        if (SendMessageTimeoutW(window, 0x00f5, IntPtr.Zero, (string)null, 2, 2000, out result) == IntPtr.Zero)
            throw new Win32Exception(Marshal.GetLastWin32Error());
    }
    public static IntPtr[] WindowsFor(uint pid) {
        if (pid == 0) throw new ArgumentOutOfRangeException("pid");
        var found = new List<IntPtr>();
        if (!EnumWindows(delegate(IntPtr window, IntPtr data) {
            uint owner;
            GetWindowThreadProcessId(window, out owner);
            if (owner == pid && IsWindowVisible(window)) found.Add(window);
            return true;
        }, IntPtr.Zero)) throw new Win32Exception(Marshal.GetLastWin32Error());
        return found.ToArray();
    }
}
'@
$dpi=[IntPtr]::new(-4)
if(-not [AIMeLabUiDpi]::SetProcessDpiAwarenessContext($dpi) -and -not [AIMeLabUiDpi]::AreDpiAwarenessContextsEqual([AIMeLabUiDpi]::GetThreadDpiAwarenessContext(),$dpi)){throw 'LOCAL_UI_DPI_AWARENESS'}
Add-Type -AssemblyName UIAutomationClient
Add-Type -AssemblyName UIAutomationTypes
$spec=[Text.Encoding]::UTF8.GetString([Convert]::FromBase64String('SPECIFICATION'))|ConvertFrom-Json
$owned=Get-Process -Id PROCESS_ID -ErrorAction Stop
$null=$owned.Handle
try {
if($owned.HasExited -or [string]$owned.StartTime.ToUniversalTime().ToFileTimeUtc() -cne $spec.creation_filetime -or
   -not $owned.MainModule.FileName.Equals($spec.executable,[StringComparison]::OrdinalIgnoreCase)){throw 'LOCAL_UI_PROCESS_IDENTITY'}
$main=@()
$owned.Refresh()
if($owned.MainWindowHandle -ne [IntPtr]::Zero){
 $window=[Windows.Automation.AutomationElement]::FromHandle($owned.MainWindowHandle)
 if($window.Current.ProcessId -eq PROCESS_ID -and $window.Current.AutomationId -ceq 'QApplication.mainWindow'){$main=@($window)}
}
$windows=@([AIMeLabUiDpi]::WindowsFor(PROCESS_ID)|ForEach-Object {[Windows.Automation.AutomationElement]::FromHandle($_)})
if($main.Count -ne 1){$main=@($windows|Where-Object {$_.Current.ProcessId -eq PROCESS_ID -and $_.Current.AutomationId -ceq 'QApplication.mainWindow'})}
if($main.Count -ne 1){
 $observed=@($windows|ForEach-Object {@{automation_id=$_.Current.AutomationId;name=$_.Current.Name;
  text=@($_.FindAll([Windows.Automation.TreeScope]::Descendants,[Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::ControlTypeProperty,[Windows.Automation.ControlType]::Text))|Select-Object -First 16|ForEach-Object {$_.Current.Name})}})
 throw ('LOCAL_UI_WINDOW_MISSING_OR_AMBIGUOUS: '+($observed|ConvertTo-Json -Depth 4 -Compress))
}
$target=$main[0]
if($spec.action -ceq 'file'){
 $deadline=[DateTime]::UtcNow.AddSeconds(8)
 do {
  $dialogs=@();$dialogHandle=[IntPtr]::Zero
  foreach($handle in [AIMeLabUiDpi]::WindowsFor(PROCESS_ID)){
   $element=[Windows.Automation.AutomationElement]::FromHandle($handle)
   if($element.Current.ProcessId -eq PROCESS_ID -and $element.Current.Name -ceq '打开 Benchmark 报告'){$dialogs+=@($element);$dialogHandle=$handle}
  }
  if($dialogs.Count -eq 1){break}
  if($dialogs.Count -gt 1){throw 'LOCAL_UI_FILE_DIALOG_MISSING_OR_AMBIGUOUS'}
  Start-Sleep -Milliseconds 100
 } while([DateTime]::UtcNow -lt $deadline -and -not $owned.HasExited)
 if($dialogs.Count -ne 1){throw ('LOCAL_UI_FILE_DIALOG_MISSING_OR_AMBIGUOUS: '+(@($windows|ForEach-Object {@{name=$_.Current.Name;automation_id=$_.Current.AutomationId}})|ConvertTo-Json -Compress))}
 do {
  $fieldHandle=[AIMeLabUiDpi]::GetDlgItem($dialogHandle,1148)
  for($depth=0;$depth -lt 3 -and $fieldHandle -ne [IntPtr]::Zero;$depth++){
   $nested=[AIMeLabUiDpi]::GetDlgItem($fieldHandle,1148)
   if($nested -eq [IntPtr]::Zero){break};$fieldHandle=$nested
  }
  $openHandle=[AIMeLabUiDpi]::GetDlgItem($dialogHandle,1)
  $fieldReady=[AIMeLabUiDpi]::Control($dialogHandle,$fieldHandle,PROCESS_ID,'Edit')
  $openReady=[AIMeLabUiDpi]::Control($dialogHandle,$openHandle,PROCESS_ID,'Button')
  if($fieldReady -and $openReady){break}
  Start-Sleep -Milliseconds 100
 } while([DateTime]::UtcNow -lt $deadline -and -not $owned.HasExited)
 if(-not $fieldReady -or -not $openReady){throw 'LOCAL_UI_FILE_CONTROLS_MISSING_OR_AMBIGUOUS'}
 [AIMeLabUiDpi]::SetText($fieldHandle,[string]$spec.value)
 $dialogName=$dialogs[0].Current.Name
 [AIMeLabUiDpi]::Click($openHandle)
 @{result='passed';action='file';dialog=$dialogName}|ConvertTo-Json -Compress
 return
}
if($spec.action -cne 'close'){
 $deadline=[DateTime]::UtcNow.AddSeconds(2)
 do {
  $all=$target.FindAll([Windows.Automation.TreeScope]::Descendants,[Windows.Automation.Condition]::TrueCondition)
  $matches=@($all|Where-Object {
   (-not $spec.object_name -or $_.Current.AutomationId.EndsWith('.'+$spec.object_name,[StringComparison]::Ordinal)) -and
   (-not $spec.name -or $_.Current.Name -ceq $spec.name) -and
   ($spec.action -cne 'select' -or $_.GetCurrentPropertyValue([Windows.Automation.AutomationElement]::IsSelectionItemPatternAvailableProperty))})
  if($matches.Count -ne 0){break}
  Start-Sleep -Milliseconds 100
 } while([DateTime]::UtcNow -lt $deadline -and -not $owned.HasExited)
 if($matches.Count -ne 1){throw ('LOCAL_UI_ELEMENT_MISSING_OR_AMBIGUOUS: '+(@{selector=$spec.object_name;name=$spec.name;count=$matches.Count;available=@($all|ForEach-Object {$_.Current.AutomationId})}|ConvertTo-Json -Compress))}
 $target=$matches[0]
 if($spec.action -cne 'read' -and -not $target.Current.IsEnabled){throw 'LOCAL_UI_ELEMENT_DISABLED'}
}
$id=$target.Current.AutomationId
if($owned.HasExited){throw 'LOCAL_UI_PROCESS_IDENTITY'}
$r=@{result='passed';action=$spec.action;automation_id=$id;name=$target.Current.Name;description=$target.Current.HelpText;enabled=$target.Current.IsEnabled}
switch($spec.action){
 'invoke' {([Windows.Automation.InvokePattern]$target.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern)).Invoke()}
 'select' {([Windows.Automation.SelectionItemPattern]$target.GetCurrentPattern([Windows.Automation.SelectionItemPattern]::Pattern)).Select()}
 'value' {([Windows.Automation.ValuePattern]$target.GetCurrentPattern([Windows.Automation.ValuePattern]::Pattern)).SetValue([string]$spec.value)}
 'type' {
  $text=[string]$spec.value
  if($target.Current.ControlType -ne [Windows.Automation.ControlType]::Edit -or
     -not $target.Current.IsKeyboardFocusable -or $text.Length -gt 4096 -or $text -match '[\x00\r\n\t]'){throw 'LOCAL_UI_TEXT_INPUT'}
  $target.SetFocus()
  $focused=[Windows.Automation.AutomationElement]::FocusedElement
  if([AIMeLabUiDpi]::ForegroundOwner() -ne $owned.Id -or $focused.Current.ProcessId -ne $owned.Id -or
     $focused.Current.AutomationId -cne $target.Current.AutomationId){throw 'LOCAL_UI_TEXT_FOCUS'}
  $pattern=[Windows.Automation.ValuePattern]$target.GetCurrentPattern([Windows.Automation.ValuePattern]::Pattern)
  # Supplementary commits must not overtake Qt's queued key events from a preceding segment.
  $segments=@([regex]::Matches($text,'[^\uD800-\uDFFF]+|[\uD800-\uDBFF][\uDC00-\uDFFF]')|ForEach-Object {$_.Value})
  if(($segments -join '') -cne $text){throw 'LOCAL_UI_TEXT_INPUT'}
  if($text.Length -eq 0){$segments=@('')}
  $expected='';$replace=$true;$inputDeadline=[DateTime]::UtcNow.AddSeconds(5)
  foreach($segment in $segments){
   if([DateTime]::UtcNow -ge $inputDeadline){throw 'LOCAL_UI_TEXT_TIMEOUT'}
   $focused=[Windows.Automation.AutomationElement]::FocusedElement
   if($focused.Current.ProcessId -ne $owned.Id -or $focused.Current.AutomationId -cne $target.Current.AutomationId){throw 'LOCAL_UI_TEXT_FOCUS'}
   [AIMeLabUiDpi]::TypeUnicode($owned.Id,$segment,$replace)
   $expected+=$segment;$replace=$false
   $deadline=[DateTime]::UtcNow.AddSeconds(2)
   while($pattern.Current.Value -cne $expected -and [DateTime]::UtcNow -lt $deadline){
    if([AIMeLabUiDpi]::ForegroundOwner() -ne $owned.Id){throw 'LOCAL_UI_TEXT_FOCUS'}
    Start-Sleep -Milliseconds 20
   }
   if([AIMeLabUiDpi]::ForegroundOwner() -ne $owned.Id -or $pattern.Current.Value -cne $expected){throw 'LOCAL_UI_TEXT_READBACK'}
  }
  if([AIMeLabUiDpi]::ForegroundOwner() -ne $owned.Id -or $pattern.Current.Value -cne $text){throw 'LOCAL_UI_TEXT_READBACK'}
  $r.value=$pattern.Current.Value
 }
 'close' {([Windows.Automation.WindowPattern]$target.GetCurrentPattern([Windows.Automation.WindowPattern]::Pattern)).Close()}
}
if($spec.action -ceq 'read' -and $target.GetCurrentPropertyValue([Windows.Automation.AutomationElement]::IsValuePatternAvailableProperty)){
 $r.value=([Windows.Automation.ValuePattern]$target.GetCurrentPattern([Windows.Automation.ValuePattern]::Pattern)).Current.Value
}
$r|ConvertTo-Json -Compress
} finally {$owned.Dispose()}
""".replace('SPECIFICATION', specification).replace('PROCESS_ID', str(expected['pid']))
    powershell = Path(os.environ['SystemRoot']) / 'System32/WindowsPowerShell/v1.0/powershell.exe'
    result = subprocess.run([str(powershell), '-NoLogo', '-NoProfile', '-NonInteractive', '-Mta', '-Command', script],
                            capture_output=True, timeout=15, creationflags=subprocess.CREATE_NO_WINDOW)
    if result.returncode:
        raise RuntimeError('LOCAL_UI_AUTOMATION_FAILED: ' + result.stderr.decode('utf-8', errors='replace'))
    after = aime.process_info(expected['pid'])
    if (after is None and action != 'close') or (after is not None and any(
            str(after[key]) != str(expected[key]) for key in ('creation_filetime', 'executable'))):
        raise ValueError('LOCAL_UI_PROCESS_IDENTITY')
    return json.loads(result.stdout.decode('utf-8-sig'))

def module_origins(modules: list[dict], package: Path, system_allowlist: dict[str, str], required: set[str],
                   *, payload_inventory: dict[str, str], host_shell_extensions: dict | None = None) -> dict:
    """Require exact payload/system paths and hashes, including the actual requested modules."""
    _, checked = aime.dev_paths('default')
    package = checked.checked_absolute(package)
    system_root = Path(os.environ['SystemRoot']).resolve(strict=True)
    seen, result, external = set(), [], []
    if not modules:
        raise ValueError('LOCAL_MODULE_SAMPLES_MISSING')
    for module in modules:
        path = Path(module['path'])
        if not path.is_absolute():
            raise ValueError('LOCAL_MODULE_ABSOLUTE_PATH')
        path = path.resolve(strict=True)
        digest = module['sha256']
        if path.is_relative_to(package):
            checked.checked_absolute(path)
            expected = payload_inventory.get(path.relative_to(package).as_posix())
            if expected is None or digest != expected or aime.sha(path) != expected:
                raise ValueError('LOCAL_MODULE_PAYLOAD_HASH')
            origin = 'payload'
        elif (system_allowlist.get(str(path)) == digest
              and (path.is_relative_to(system_root / 'System32') or path.is_relative_to(system_root / 'WinSxS'))):
            if aime.sha(path) != digest:
                raise ValueError('LOCAL_MODULE_SYSTEM_HASH')
            origin = 'approved-host-dependency'
        elif (host_shell_extensions or {}).get(str(path), {}).get('sha256') == digest:
            if aime.sha(path) != digest:
                raise ValueError('LOCAL_MODULE_SHELL_HASH')
            result.append({'path': str(path), 'sha256': digest, 'origin': 'registered-host-shell-extension',
                           'registration': host_shell_extensions[str(path)]})
            continue
        else:
            external.append(str(path))
            continue
        seen.add(path.name.lower())
        result.append({'path': str(path), 'sha256': digest, 'origin': origin})
    if external:
        raise ValueError('LOCAL_MODULE_EXTERNAL_ORIGIN: ' + json.dumps(external, ensure_ascii=False))
    if not required <= seen:
        raise ValueError('LOCAL_MODULE_REQUIRED_MISSING')
    return {'result': 'passed', 'modules': result}


def lab_binding(package: Path, seal_file: Path) -> dict:
    """Bind the link-free extracted tree to the sealed ZIP, including manifest bytes."""
    _, checked = aime.dev_paths('default')
    package, seal_file = checked.checked_absolute(package), checked.checked_absolute(seal_file)
    seal = aime.read(seal_file)
    if seal.get('schema') != 'aime.v2.sealed-candidate.v1' or seal.get('status') != 'sealed-zip-candidate':
        raise ValueError('LOCAL_SEAL_IDENTITY')
    archive = checked.checked_absolute(Path(seal['archive']))
    if archive.stat().st_size != seal['zip']['size'] or aime.sha(archive) != seal['zip']['sha256']:
        raise ValueError('LOCAL_ZIP_DRIFT')
    manifest = aime.internal_archive_members(archive, distribution_status='signed-development-candidate')
    manifest_file = package / 'SHA256SUMS.json'
    if (aime.read(manifest_file) != manifest or aime.sha(manifest_file) != seal['payload_manifest']['sha256']
            or manifest_file.stat().st_size != seal['payload_manifest']['size']):
        raise ValueError('LOCAL_PAYLOAD_MANIFEST_DRIFT')
    expected = {name: value['sha256'] for name, value in manifest['files'].items()}
    expected['SHA256SUMS.json'] = seal['payload_manifest']['sha256']
    if aime.inventory(package, include_bytecode=True) != expected:
        raise ValueError('LOCAL_LAB_PAYLOAD_DRIFT')
    for name, value in manifest['files'].items():
        if (package / name).stat().st_size != value['size']:
            raise ValueError('LOCAL_LAB_PAYLOAD_DRIFT')
    release = aime.read(package / 'release.json')
    if any(release[key] != seal[key] for key in ('candidate_id', 'build_id', 'release_id')):
        raise ValueError('LOCAL_SEAL_RELEASE_IDENTITY')
    return {'seal_sha256': aime.sha(seal_file), 'zip_sha256': seal['zip']['sha256'],
            'payload_manifest_sha256': seal['payload_manifest']['sha256'],
            **{key: seal[key] for key in ('candidate_id', 'source_commit', 'build_id', 'release_id')},
            'inventory': expected}


def lab_environment(sid: str, profile: Path, *, observer_cwd: Path) -> dict:
    """Verify actual token and Known Folder, then create an explicit ordinary child environment."""
    _, checked = aime.dev_paths('default')
    windows = Path(os.environ['SystemRoot']).resolve(strict=True)
    who = subprocess.run([str(windows / 'System32/whoami.exe'), '/user', '/fo', 'csv', '/nh'],
                         capture_output=True, check=True, timeout=10, creationflags=subprocess.CREATE_NO_WINDOW)
    matches = re.findall(r'S-1-5-21(?:-[0-9]+){3}-[0-9]+', who.stdout.decode('utf-8', errors='replace'))
    if matches != [sid]:
        raise ValueError('LOCAL_LAB_ACTUAL_SID')
    groups = subprocess.run([str(windows / 'System32/whoami.exe'), '/groups', '/fo', 'csv', '/nh'],
                            capture_output=True, check=True, timeout=10, creationflags=subprocess.CREATE_NO_WINDOW)
    if b'S-1-5-32-544' in groups.stdout:
        raise ValueError('LOCAL_LAB_ADMIN_TOKEN')
    local = checked._known_folder()
    if not local.is_relative_to(checked.checked_absolute(profile)):
        raise ValueError('LOCAL_LAB_ACTUAL_PROFILE')
    temporary = local / 'Temp'
    temporary.mkdir(parents=True, exist_ok=True)
    if not observer_cwd.is_dir():
        raise ValueError('LOCAL_LAB_OBSERVER_CWD')
    return {'SystemRoot': str(windows), 'WINDIR': str(windows), 'USERPROFILE': str(profile),
            'LOCALAPPDATA': str(local), 'TEMP': str(temporary), 'TMP': str(temporary),
            'PATH': str(windows / 'System32')}


def lab_readonly_probe(package: Path) -> dict:
    """Obtain the direct Windows create/write denial, without C runtime errno translation."""
    probe = package / ('.aime-readonly-' + uuid.uuid4().hex + '.tmp')
    kernel = ctypes.WinDLL('kernel32', use_last_error=True)
    kernel.CreateFileW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD,
                                  ctypes.c_void_p, wintypes.DWORD, wintypes.DWORD, wintypes.HANDLE]
    kernel.CreateFileW.restype = wintypes.HANDLE
    kernel.CloseHandle.argtypes = [wintypes.HANDLE]
    kernel.CloseHandle.restype = wintypes.BOOL
    kernel.DeleteFileW.argtypes = [wintypes.LPCWSTR]
    kernel.DeleteFileW.restype = wintypes.BOOL
    handle = kernel.CreateFileW(str(probe), 0x40000000, 0, None, 1, 0x80, None)
    if handle == ctypes.c_void_p(-1).value:
        code = ctypes.get_last_error()
        if code != 5:
            raise ctypes.WinError(code)
        return {'path': str(probe), 'result': 'access-denied', 'winerror': code}
    if not kernel.CloseHandle(handle):
        raise ctypes.WinError(ctypes.get_last_error())
    if not kernel.DeleteFileW(str(probe)):
        raise ctypes.WinError(ctypes.get_last_error())
    return {'path': str(probe), 'result': 'unexpectedly-writable'}


def lab_trust(package: Path, phase: str, powershell: Path) -> dict:
    """Run in a new standard-user process for each real Windows trust phase."""
    if phase not in ('T0', 'T1', 'T2'):
        raise ValueError('LOCAL_TRUST_PHASE')
    identity = package / 'licenses/signing/development-identity.json'
    expected = '0x00000000' if phase == 'T1' else '0x800B0109'
    signatures = {}
    for name in ('AIMe.exe', 'core/AIMeCore.exe'):
        value = aime.signature_check(package / name, identity, powershell=str(powershell))
        if value['windows_status'] != expected:
            raise ValueError('LOCAL_TRUST_WINDOWS_STATUS')
        signatures[name] = value
    pin = aime.read(identity)
    thumbprint = pin['thumbprint']
    if not re.fullmatch('[A-F0-9]{40}', thumbprint):
        raise ValueError('LOCAL_TRUST_PIN')
    script = ("$ErrorActionPreference='Stop';[Console]::OutputEncoding=[Text.UTF8Encoding]::new($false);"
              "$env:PSModulePath=[IO.Path]::Combine($PSHOME,'Modules')+';'+[IO.Path]::Combine($env:ProgramFiles,'WindowsPowerShell','Modules');"
              "$rows=@();foreach($name in @('My','Root','TrustedPublisher')){"
              "$certs=@(Get-ChildItem -LiteralPath ('Cert:\\CurrentUser\\'+$name) | Where-Object {$_.Thumbprint -ceq '" + thumbprint + "'});"
              "$values=@();foreach($c in $certs){$h=[Security.Cryptography.SHA256]::Create();try{"
              "$values+=@{has_private_key=$c.HasPrivateKey;der_sha256=([BitConverter]::ToString($h.ComputeHash($c.RawData))).Replace('-','').ToLowerInvariant()}}"
              "finally{$h.Dispose()}};$rows+=@{store=$name;certificates=$values}};ConvertTo-Json -InputObject $rows -Depth 6 -Compress")
    observer = Path(os.environ['SystemRoot']) / 'System32/WindowsPowerShell/v1.0/powershell.exe'
    result = subprocess.run([str(observer), '-NoLogo', '-NoProfile', '-NonInteractive', '-Command', script],
                            capture_output=True, timeout=15, creationflags=subprocess.CREATE_NO_WINDOW)
    if result.returncode:
        detail = result.stderr.decode('utf-8-sig', errors='replace').strip()
        raise RuntimeError(f'LOCAL_TRUST_STORE_OBSERVATION({result.returncode}): {detail}')
    stores = json.loads(result.stdout.decode('utf-8-sig'))
    if len(stores) != 3 or {value['store'] for value in stores} != {'My', 'Root', 'TrustedPublisher'}:
        raise ValueError('LOCAL_TRUST_STORE_SET')
    for store in stores:
        certificates = store['certificates']
        if store['store'] == 'Root' and phase == 'T1':
            if (len(certificates) != 1 or certificates[0]['has_private_key'] is not False
                    or certificates[0]['der_sha256'] != pin['certificate_der_sha256']):
                raise ValueError('LOCAL_TRUST_ROOT_PIN')
        elif certificates:
            raise ValueError('LOCAL_TRUST_UNEXPECTED_STORE')
    return {'result': 'passed', 'phase': phase, 'signatures': signatures, 'user_stores': stores}


def lab_system_modules(modules: list[dict], closure: dict) -> dict[str, str]:
    """A finite native policy covers Windows transitive imports and the actual display driver."""
    transitive = set(('kernelbase win32u gdi32full combase shcore profapi bcryptprimitives cryptbase cryptsp rsaenh sechost msvcp_win sxs mskeyprotect msls31 '
        'msasn1 clbcatq windows.storage textinputframework inputhost coremessaging coreuicomponents '
        'twinapi.appcore msctf wintrust imagehlp cfgmgr32 devobj ntmarta wldp sspicli cryptnet cryptui '
        'dpapi schannel dhcpcsvc dhcpcsvc6 nsi mswsock nlansp_c fwpuclnt winrnr napinsp winnsi '
        'srvcli netutils apphelp windowscodecs explorerframe edputil d3d10warp hid msimg32 avrt wintypes icu icuin icudt '
        'kernel.appcore umpdc windows.ui windows.ui.immersive directxdatabasehelper dataexchange input ktmw32 textshaping onecorecommonproxystub '
        'psapi drvstore mfcore rtworkq gpapi oleacc networkexplorer dui70 duser thumbcache policymanager msvcp110_win '
        'windows.ui.fileexplorer xmllite windows.fileexplorer.common iertutil atlthunk msiltcfg msi structuredquery '
        'windows.storage.search iconcodecservice cldapi linkinfo ntshrui cscapi coml2 twinapi actxprxy mfc140u ehstorshell '
        'urlmon windows.system.launcher windows.staterepositorycore windows.staterepositoryps zipfldr').split())
    native = {name.lower() + '.dll' for name in closure['system_dlls']} | {name + '.dll' for name in transitive}
    drivers = {name.lower() for name in closure['driver_dlls']} | {
        'nvapi64.dll', 'nvwgf2umx.dll', 'nvgpucomp64.dll', 'nvcuda64.dll', 'nvdxgdmal64.dll',
        'nvldumdx.dll', 'nvmemmapstoragex.dll', 'nvppex.dll'}
    windows = Path(os.environ['SystemRoot']).resolve(strict=True)
    approved = {}
    for module in modules:
        path = Path(module['path']).resolve(strict=True)
        if path.parent == windows / 'System32' and path.name.lower() in native | drivers:
            approved[str(path)] = aime.sha(path)
        elif (path.is_relative_to(windows / 'WinSxS') and (
                path.name.lower() == 'comctl32.dll' and 'microsoft.windows.common-controls' in path.parent.name.lower()
                or path.name.lower() == 'gdiplus.dll' and 'microsoft.windows.gdiplus' in path.parent.name.lower())):
            approved[str(path)] = aime.sha(path)
        elif (path.is_relative_to(windows / 'System32/DriverStore/FileRepository')
              and path.name.lower() in drivers and path.parent.name.lower().startswith('nv')):
            approved[str(path)] = aime.sha(path)
    return approved


def lab_shell_extensions(modules: list[dict], role: str) -> dict:
    """Bind this host's observed file-dialog extensions to exact bytes, signer and Shell registration."""
    if role != 'gui-recovered':
        return {}
    import winreg
    policy = {
        'idmshellext64.dll': ('{CDC95B92-E27C-4745-A8C5-64A52A78855D}', '64C026FC83C3575D0A9948CD28A4BBC52FE23B7E', '48e5c5916f100880e68c9e667c4457eb0065c5c7ab40fb6d85028fd23d3e4838'),
        'yunshellextv164.dll': ('{2433C980-3DAB-43CA-99EB-01D5771054D0}', '2C84136BC977C46EC8144CDD45A56FBBFAA86E95', '5155cdb4759557c4e51d01b1f1688e936fbd8742b125d861b5944727ee1a6bc8'),
        'coresync_x64.dll': ('{AB9CF9F8-8A96-4F9D-BF21-CE85714C3A47}', 'D782F88F1BB6E0ADC3E9E98A0BADA643FD7F1E5D', 'ac35bd17d90a80bc463ab7b414dee00548cf570b3a55f345362e4c454425071a'),
        'nutstoreshell.dll': ('{5D652B62-B702-496A-92BC-92C308251FEA}', 'D9D4C2A141042794B84446F83B03B79273C32174', 'b522cca33a221c688f6ed31c3942dcd1f0a33c3626c274fabaff576b669de2ec'),
        'acsignicon.dll': ('{36A21736-36C2-4C11-8ACB-D4136F2B57BD}', '0EED7BDE30B520D241B29B47A7B168742C70F036', 'bd4592d232c17ee4d5a278fc38f9c08336be7c3544900e2a3a6c96dfd8aabc9f'),
    }
    candidates = [module for module in modules if Path(module['path']).name.lower() in policy]
    if not candidates:
        return {}
    overlays = set()
    with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r'SOFTWARE\Microsoft\Windows\CurrentVersion\Explorer\ShellIconOverlayIdentifiers') as key:
        for index in range(winreg.QueryInfoKey(key)[0]):
            with winreg.OpenKey(key, winreg.EnumKey(key, index)) as item:
                overlays.add(str(winreg.QueryValueEx(item, '')[0]).upper())
    approved = {}
    for module in candidates:
        path = Path(module['path']).resolve(strict=True)
        match = policy.get(path.name.lower())
        if match is None:
            continue
        clsid, pin, digest = match
        with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, 'SOFTWARE\\Classes\\CLSID\\' + clsid + '\\InprocServer32') as key:
            registered = os.path.expandvars(str(winreg.QueryValueEx(key, '')[0])).strip('"')
        registered_path = Path(registered)
        if not registered_path.is_absolute():
            if registered.lower() != path.name.lower():
                raise ValueError('LOCAL_SHELL_REGISTRATION_PATH')
            registered_path = Path(os.environ['SystemRoot']) / 'System32' / registered
        if (clsid not in overlays or registered_path.resolve(strict=True) != path
                or module['sha256'] != digest or aime.sha(path) != digest):
            raise ValueError('LOCAL_SHELL_REGISTRATION_OR_HASH')
        encoded = base64.b64encode(str(path).encode('utf-8')).decode('ascii')
        script = ("$ErrorActionPreference='Stop';$env:PSModulePath=Join-Path $PSHOME 'Modules';"
                  "[Console]::OutputEncoding=[Text.UTF8Encoding]::new($false);"
                  "$p=[Text.Encoding]::UTF8.GetString([Convert]::FromBase64String('" + encoded + "'));"
                  "$s=Get-AuthenticodeSignature -LiteralPath $p;"
                  "@{status=$s.Status.ToString();thumbprint=$s.SignerCertificate.Thumbprint;subject=$s.SignerCertificate.Subject}|ConvertTo-Json -Compress")
        powershell = Path(os.environ['SystemRoot']) / 'System32/WindowsPowerShell/v1.0/powershell.exe'
        run = subprocess.run([str(powershell), '-NoLogo', '-NoProfile', '-NonInteractive', '-Command', script],
                             capture_output=True, timeout=15, creationflags=subprocess.CREATE_NO_WINDOW)
        if run.returncode:
            raise RuntimeError('LOCAL_SHELL_SIGNATURE_OBSERVATION: ' + run.stderr.decode('utf-8', errors='replace'))
        signature = json.loads(run.stdout.decode('utf-8-sig'))
        if signature['status'] != 'Valid' or signature['thumbprint'] != pin or aime.sha(path) != digest:
            raise ValueError('LOCAL_SHELL_SIGNATURE_IDENTITY')
        approved[str(path)] = {'sha256': digest, 'clsid': clsid, 'signature': signature,
                               'scope': 'current host native file dialog; not a packaged business dependency'}
    return approved




def lab_control(core: dict, data: Path, package: Path, command: str) -> dict:
    """Use the existing retained-HANDLE client and its strict authenticated framing."""
    if command not in ('get_status', 'get_tracking_parameters', 'shutdown'):
        raise ValueError('LOCAL_CONTROL_COMMAND')
    sys.path.insert(0, str(ROOT / 'workspace/benchmark'))
    sys.path.insert(0, str(ROOT / 'workspace/tools'))
    import WorkerControl
    if Path(core['core_exe']) != package / 'core/AIMeCore.exe' or core['namespace_id'] != 'default':
        raise ValueError('LOCAL_CONTROL_CORE_SCOPE')
    credentials = aime.read(data / 'state/instances' / core['instance_id'] / 'credentials.json')
    if (set(credentials) != {'schema', 'namespace_id', 'instance_id', 'auth_token'}
            or credentials['schema'] != 'aime.v2.credentials.v1' or credentials['namespace_id'] != 'default'
            or credentials['instance_id'] != core['instance_id']
            or not isinstance(credentials['auth_token'], str)
            or not re.fullmatch('[A-Za-z0-9_-]{43}', credentials['auth_token'])):
        raise ValueError('LOCAL_CONTROL_CREDENTIAL_SCOPE')
    decoded = base64.urlsafe_b64decode(credentials['auth_token'] + '=')
    if len(decoded) != 32 or base64.urlsafe_b64encode(decoded).decode('ascii').rstrip('=') != credentials['auth_token']:
        raise ValueError('LOCAL_CONTROL_CREDENTIAL_SCOPE')
    process = WorkerControl.NativeProcess(core)
    try:
        client = WorkerControl.ControlClient({'launch': {'core_identity': core}, 'context': {'instance_id': core['instance_id']},
                                             'auth_token': credentials['auth_token'], 'process': process})
        reply = client.request(command, timeout=3)
        if reply is None or reply.get('ok') is not True:
            raise ValueError('LOCAL_CONTROL_ACK')
        return reply
    finally:
        process.close()


def observed_json(path: Path) -> dict:
    deadline = time.monotonic() + 1.0
    while True:
        try:
            return aime.read(path)
        except PermissionError:
            if time.monotonic() >= deadline:
                raise
            time.sleep(.01)


def finalized_cache(before: dict, after: dict) -> dict:
    if (set(after) != set(before)
            or any(after[key] != value for key, value in before.items() if key not in ('initialized', 'artifact_count'))
            or after.get('initialized') is not True
            or type(after.get('artifact_count')) is not int or after['artifact_count'] < 1):
        raise ValueError('LOCAL_CACHE_GENERATION')
    return after


def lab_port_owner(core: dict) -> dict:
    port = core['control_port']
    if type(port) is not int or not 0 < port <= 65535 or port == 47639:
        raise ValueError('LOCAL_CONTROL_PORT')
    script = ("$ErrorActionPreference='Stop';[Console]::OutputEncoding=[Text.UTF8Encoding]::new($false);"
        f"ConvertTo-Json -InputObject @(Get-NetTCPConnection -State Listen -LocalPort {port} -ErrorAction Stop | "
        "Where-Object {$_.LocalAddress -ceq '127.0.0.1'} | ForEach-Object {[long]$_.OwningProcess}) -Compress")
    powershell = Path(os.environ['SystemRoot']) / 'System32/WindowsPowerShell/v1.0/powershell.exe'
    result = subprocess.run([str(powershell), '-NoLogo', '-NoProfile', '-NonInteractive', '-Command', script],
                            capture_output=True, timeout=15, creationflags=subprocess.CREATE_NO_WINDOW)
    if result.returncode:
        raise RuntimeError('LOCAL_CONTROL_PORT_OBSERVATION')
    owners = json.loads(result.stdout.decode('utf-8-sig'))
    if owners != [core['core_pid']]:
        raise ValueError('LOCAL_CONTROL_PORT_OWNER')
    return {'host': '127.0.0.1', 'port': port, 'pid': core['core_pid']}


def local_runtime(package: Path, evidence: Path, seal_file: Path, sid: str, profile: Path) -> dict:
    """DD07/DD08 use the real ordinary GUI and one standard-user release slot."""
    package, evidence = lab_paths(package, evidence)
    binding = lab_binding(package, seal_file)
    release = aime.read(package / 'release.json')
    state_file = ROOT / 'build/verification' / binding['candidate_id'] / 'candidate-state.json'
    state = aime.read(state_file)
    if state.get('source_commit') != binding['source_commit']:
        raise ValueError('LOCAL_EVIDENCE_SOURCE_COMMIT')
    closure = state['steps']['R06']['complete_dependency_closure']
    unrelated = evidence / '无关 工作目录'
    unrelated.mkdir(exist_ok=True)
    environment = lab_environment(sid, profile, observer_cwd=unrelated)
    data = Path(environment['LOCALAPPDATA']) / 'AIMe2/releases' / release['release_id']
    if data.exists():
        raise ValueError('LOCAL_RELEASE_SLOT_NOT_FRESH')
    # This collector controls resume. Keep actual CS2 input outside the local acceptance session.
    game = subprocess.run([str(Path(environment['SystemRoot']) / 'System32/tasklist.exe'), '/fi',
        'IMAGENAME eq cs2.exe', '/fo', 'csv', '/nh'], capture_output=True, check=True, timeout=10)
    if b'cs2.exe' in game.stdout.lower():
        raise ValueError('LOCAL_ACCEPTANCE_CS2_ACTIVE')
    sys.path.insert(0, str(ROOT / 'workspace/benchmark'))
    sys.path.insert(0, str(ROOT / 'workspace/tools'))
    import RuntimeContext
    import WorkerControl
    import BenchmarkContracts
    report = {'schema': 'aime.v2.local-runtime.v1', 'result': 'in-progress',
              'scope': 'ordinary release; real standard-user Profile and Known Folder',
              'binding': {k: v for k, v in binding.items() if k != 'inventory'},
              'user_sid': sid, 'profile': str(profile), 'data_root': str(data),
              'gui_command': [str(package / 'AIMe.exe')], 'working_directory': str(unrelated),
              'environment': environment, 'rounds': [], 'processes': [], 'samples': [],
              'module_observations': [], 'cache_observations': [], 'idle_snapshots': {}, 'cleanup_errors': []}
    output = evidence / 'runtime-result.json'
    watched, errors = {}, []
    finished_workers = set()
    lock = threading.RLock()
    done = threading.Event()
    gui = None
    core = None
    processes = []
    started = time.monotonic()

    def save():
        with lock:
            aime.write(output, report)

    def identity(pid, executable):
        actual = aime.process_info(pid)
        if actual is None or Path(actual['executable']) != executable:
            raise ValueError('LOCAL_OWNED_PROCESS_IMAGE')
        return {'pid': pid, 'creation_filetime': str(actual['creation_filetime']), 'executable': str(executable)}

    def wait(predicate, seconds, code):
        deadline = min(started + 1800, time.monotonic() + seconds)
        while time.monotonic() < deadline:
            if errors:
                raise RuntimeError('LOCAL_RESOURCE_OBSERVATION_FAILED: ' + errors[0])
            value = predicate()
            if value:
                return value
            time.sleep(.1)
        raise TimeoutError(code)

    def sampler():
        while not done.is_set():
            tick = time.monotonic()
            with lock:
                actors = list(watched.items())
            for role, expected in actors:
                try:
                    value = sample_process(expected)
                    value['role'] = role
                    with lock:
                        report['samples'].append(value)
                except (OSError, ValueError, RuntimeError, subprocess.SubprocessError) as error:
                    with lock:
                        if watched.get(role) != expected:
                            # Every unwatch follows confirmed ordinary process exit.
                            report['samples'].append({**expected, 'role': role, 'state': 'exited',
                                'observed_monotonic': time.monotonic(), 'reason': 'confirmed exit during observation',
                                'observation_error': str(error)})
                            continue
                    errors.append(str(error))
                    done.set()
                    break
            done.wait(max(0, 2 - (time.monotonic() - tick)))

    def launch_gui():
        report['gui_started_monotonic'] = time.monotonic()
        child = subprocess.Popen([str(package / 'AIMe.exe')], cwd=unrelated, env=environment,
            stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        processes.append(child)
        expected = identity(child.pid, package / 'AIMe.exe')
        report['processes'].append({**expected, 'role': 'gui'})
        with lock:
            watched['gui'] = expected
        save()
        def window_ready():
            if child.poll() is not None:
                raise RuntimeError('LOCAL_ORDINARY_GUI_EXITED')
            try:
                return ui_action(expected, 'read', object_name='startCoreButton')
            except RuntimeError as error:
                if 'LOCAL_UI_WINDOW_MISSING_OR_AMBIGUOUS' not in str(error):
                    raise
                report['last_gui_observation_error'] = str(error)
                return False
        wait(window_ready, 10, 'LOCAL_ORDINARY_GUI_READY_TIMEOUT')
        return child, expected

    def button(expected, name):
        wait(lambda: ui_action(expected, 'read', object_name=name)['enabled'], 10, 'LOCAL_UI_BUTTON_NOT_READY:' + name)
        return ui_action(expected, 'invoke', object_name=name)

    def request(command):
        return lab_control(core, data, package, command)

    def observe_modules(role, expected, required):
        value = sample_process(expected, modules=True)
        if value['state'] != 'alive':
            raise ValueError('LOCAL_MODULE_PROCESS_EXITED')
        observation = {'role': role, 'process': expected, 'observed_monotonic': value['observed_monotonic'],
                       'result': 'in-progress', 'modules': value['modules']}
        report['module_observations'].append(observation)
        save()
        checked = module_origins(value['modules'], package, lab_system_modules(value['modules'], closure), required,
                                 payload_inventory=binding['inventory'],
                                 host_shell_extensions=lab_shell_extensions(value['modules'], role))
        observation.update(checked)
        save()

    def start_core(expected, warm):
        nonlocal core
        launch_time = time.monotonic() if warm else report['gui_started_monotonic']
        existing = {file.parent.name for file in (data / 'state/instances').glob('*/instance.json')} if warm else set()
        if warm:
            button(expected, 'startCoreButton')
        def ready():
            live = []
            for file in (data / 'state/instances').glob('*/instance.json'):
                if file.parent.name in existing:
                    continue
                value = observed_json(file)
                actual = aime.process_info(value['core_pid'])
                if actual is None or str(actual['creation_filetime']) != value['process_creation_filetime']:
                    continue
                if value['stage'] == 'ready':
                    context = RuntimeContext.load_context(file.with_name('launch-context.json'),
                        consumer_file=package / 'core/AIMeCore.exe', consumer='core')
                    WorkerControl.verify_identity(value, context, release)
                    if Path(actual['executable']) != package / 'core/AIMeCore.exe':
                        raise ValueError('LOCAL_CORE_IMAGE')
                    live.append(value)
                elif value['stage'] in ('failed', 'exited'):
                    raise RuntimeError('LOCAL_CORE_INITIALIZATION_FAILED')
            if len(live) > 1:
                raise ValueError('LOCAL_CORE_MULTIPLE_ACTIVE')
            return live[0] if live else False
        core = wait(ready, 125, 'LOCAL_CORE_INITIALIZATION_TIMEOUT')
        expected_core = identity(core['core_pid'], package / 'core/AIMeCore.exe')
        with lock:
            watched['core'] = expected_core
        report['processes'].append({**expected_core, 'role': 'core', 'instance_id': core['instance_id']})
        wait(lambda: request('get_status')['gpu_mode_self_test_passed'], 5, 'LOCAL_CORE_SELF_TEST')
        status = request('get_status')
        context = RuntimeContext.load_context(data / 'state/instances' / core['instance_id'] / 'launch-context.json',
            consumer_file=package / 'core/AIMeCore.exe', consumer='core')
        WorkerControl.verify_runtime_cache(status, context)
        if status.get('cache_reused') is not warm:
            raise ValueError('LOCAL_CACHE_REUSE')
        cache = aime.read(Path(context['paths']['cache_root']) / status['cache_compatibility_id'] / 'status.json')
        report['cache_observations'].append({'instance_id': core['instance_id'], 'phase': 'active', 'cache': cache})
        save()
        value = {'instance': core, 'start_seconds': time.monotonic() - launch_time,
                 'cache': cache, 'cache_reused': warm, 'self_test': True, 'port_owner': lab_port_owner(core)}
        observe_modules('core', expected_core, {'onnxruntime.dll', 'onnxruntime_providers_nv_tensorrt_rtx.dll',
                                               'ibinputsimulator.dll', 'vcruntime140.dll'})
        save()
        return value

    def stop_core(expected):
        nonlocal core
        context = RuntimeContext.load_context(data / 'state/instances' / core['instance_id'] / 'launch-context.json',
            consumer_file=package / 'core/AIMeCore.exe', consumer='core')
        status = request('get_status')
        cache_file = Path(context['paths']['cache_root']) / status['cache_compatibility_id'] / 'status.json'
        cache_before = aime.read(cache_file)
        begin = time.monotonic()
        button(expected, 'stopCoreButton')
        wait(lambda: aime.process_info(core['core_pid']) is None, max(.1, 5 - (time.monotonic() - begin)), 'LOCAL_CORE_STOP_TIMEOUT')
        exit_seconds = time.monotonic() - begin
        exited = aime.read(data / 'state/instances' / core['instance_id'] / 'instance.json')
        if exited['stage'] != 'exited':
            raise ValueError('LOCAL_CORE_NORMAL_EXIT')
        with lock:
            watched.pop('core', None)
        exit_ui = wait(lambda: (value if '退出码 0' in (value := ui_action(expected, 'read', object_name='operationState'))['name'] else False),
                       2, 'LOCAL_CORE_GUI_EXIT_CODE')
        if '强制终止' in exit_ui['name']:
            raise ValueError('LOCAL_CORE_FORCED_EXIT')
        cache_after = aime.read(cache_file)
        report['cache_observations'].append({'instance_id': core['instance_id'], 'phase': 'stopped', 'cache': cache_after})
        save()
        finalized_cache(cache_before, cache_after)
        core = None
        return {'seconds': exit_seconds, 'stage': exited['stage'], 'exit_code': 0, 'exit_ui': exit_ui['name'], 'forced': False,
                'shutdown_path': 'ordinary GUI stop and Core exited publication', 'cache': cache_after}

    def close_gui(child, expected):
        begin = time.monotonic()
        ui_action(expected, 'close')
        if child.wait(timeout=max(.1, 5 - (time.monotonic() - begin))) != 0:
            raise ValueError('LOCAL_GUI_EXIT_CODE')
        with lock:
            watched.pop('gui', None)
        return time.monotonic() - begin

    def idle(label, expected):
        wait(lambda: not [file for file in (data / 'state/benchmarks').glob('*/benchmark-session.json')
            if file.parent.name not in finished_workers and aime.process_info(observed_json(file)['pid']) is not None],
             10, 'LOCAL_WORKER_RESIDUAL')
        sample = sample_process(expected)
        if sample['state'] != 'alive':
            raise ValueError('LOCAL_IDLE_GUI_MISSING')
        with lock:
            report['samples'].append({**sample, 'role': 'gui'})
            report['idle_snapshots'][label] = sample
        save()

    def benchmark(expected, cancelled):
        ui_action(expected, 'select', name='Benchmark')
        ui_action(expected, 'value', object_name='benchmark_duration_minutes', value='1')
        existing = {file.parent.name for file in (data / 'state/benchmarks').glob('*/benchmark-session.json')}
        begin = time.monotonic()
        button(expected, 'startBenchmarkButton')
        def worker_ready():
            fresh = [file for file in (data / 'state/benchmarks').glob('*/benchmark-session.json') if file.parent.name not in existing]
            if len(fresh) > 1:
                raise ValueError('LOCAL_WORKER_MULTIPLE_NEW_SESSIONS')
            if not fresh:
                return False
            value = observed_json(fresh[0])
            if value['state'] in ('failed', 'interrupted'):
                raise ValueError('LOCAL_WORKER_INITIALIZATION')
            return (fresh[0], value) if value['state'] in ('warmup', 'recording') else False
        file, session = wait(worker_ready, 35, 'LOCAL_WORKER_READY_TIMEOUT')
        if session['instance_id'] != core['instance_id'] or session['namespace_id'] != 'default':
            raise ValueError('LOCAL_WORKER_SCOPE')
        expected_worker = identity(session['pid'], package / 'runtime/benchmark/python/python.exe')
        if expected_worker['creation_filetime'] != session['process_creation_filetime']:
            raise ValueError('LOCAL_WORKER_PID_REUSE')
        with lock:
            watched['worker'] = expected_worker
        report['processes'].append({**expected_worker, 'role': 'worker', 'session_id': session['session_id']})
        observe_modules('worker', expected_worker, {'python314.dll', '_ctypes.pyd'})
        if cancelled:
            begin = time.monotonic()
            button(expected, 'stopBenchmarkButton')
        terminal = wait(lambda: (value if (value := observed_json(file))['state'] in ('complete', 'interrupted', 'failed') else False),
                        10 if cancelled else 160, 'LOCAL_WORKER_TERMINAL_TIMEOUT')
        wanted = 'interrupted' if cancelled else 'complete'
        if terminal['state'] != wanted:
            raise ValueError('LOCAL_WORKER_TERMINAL_STATE')
        wait(lambda: aime.process_info(session['pid']) is None, max(.1, 10 - (time.monotonic() - begin)) if cancelled else 5,
             'LOCAL_WORKER_EXIT_TIMEOUT')
        finished_workers.add(session['session_id'])
        with lock:
            watched.pop('worker', None)
        wait(lambda: not request('get_tracking_parameters')['locked'], 5, 'LOCAL_WORKER_LEASE_RESIDUAL')
        # The immutable launch contract bounds the actual timestamped report directory.
        output_root = Path(aime.read(file.with_name('worker-context.json'))['output_dir'])
        runs = [path for path in output_root.glob('*/run.json') if path.parent.name != 'latest']
        if len(runs) != 1:
            raise ValueError('LOCAL_WORKER_OUTPUT_COUNT')
        directory = runs[0].parent
        run = aime.read(runs[0])
        if (run['state'] != wanted or run['source']['producer_id'] != release['components']['benchmark']['component_id']
                or run['source']['instance_id'] != core['instance_id']):
            raise ValueError('LOCAL_WORKER_OUTPUT_IDENTITY')
        BenchmarkContracts.validate_versions(run.get('benchmark_versions'),
            BenchmarkContracts.load_registry(package / 'tools/benchmark/payload/benchmark/contracts'))
        saved_run = evidence / 'benchmark-reports' / directory.name / 'run.json'
        saved_run.parent.mkdir(parents=True)
        shutil.copyfile(runs[0], saved_run)
        if aime.sha(saved_run) != aime.sha(runs[0]):
            raise ValueError('LOCAL_WORKER_EVIDENCE_COPY')
        if not run['legacy_payload']['tracking_parameter_lock']['release_ok']:
            raise ValueError('LOCAL_WORKER_LEASE_RELEASE')
        if not cancelled:
            ui_action(expected, 'select', name='Benchmark')
            wait(lambda: '报告状态：完成' in ui_action(expected, 'read', object_name='benchmarkResultState')['name'],
                 10, 'LOCAL_GUI_REPORT_READBACK')
            versions = ui_action(expected, 'read', object_name='benchmarkResultVersions')['name']
            if not all(family + ':' in versions for family in run['benchmark_versions']):
                raise ValueError('LOCAL_GUI_REPORT_VERSIONS')
        save()
        return {'session_id': session['session_id'], 'state': wanted, 'seconds': time.monotonic() - begin,
                'output': str(directory), 'versions': run['benchmark_versions'], 'worker_exited': True, 'lease_released': True,
                'run_evidence': {'path': str(saved_run), 'sha256': aime.sha(saved_run)}}

    thread = threading.Thread(target=sampler, name='AIMe local resource observer', daemon=True)
    save()
    thread.start()
    try:
        report['readonly_probe'] = lab_readonly_probe(package)
        if report['readonly_probe']['result'] != 'access-denied':
            raise ValueError('LOCAL_PROGRAM_NOT_READ_ONLY')
        gui, expected_gui = launch_gui()
        gui_modules = {'qt6core.dll', 'qt6gui.dll', 'qt6widgets.dll', 'qwindows.dll', 'vcruntime140.dll'}
        observe_modules('gui', expected_gui, gui_modules)
        first = start_core(expected_gui, False)
        wait(lambda: not request('get_status')['paused'], 10, 'LOCAL_INITIAL_CONFIGURATION_RESUME')
        button(expected_gui, 'pauseCoreButton')
        wait(lambda: request('get_status')['paused'], 3, 'LOCAL_PAUSE_ACK')
        button(expected_gui, 'resumeCoreButton')
        wait(lambda: not request('get_status')['paused'], 3, 'LOCAL_RESUME_ACK')
        before_close = dict(watched['core'])
        first['gui_close_seconds'] = close_gui(gui, expected_gui)
        if identity(core['core_pid'], package / 'core/AIMeCore.exe') != before_close:
            raise ValueError('LOCAL_GUI_CLOSE_CORE_CHANGED')
        gui, expected_gui = launch_gui()
        wait(lambda: '已连接' in ui_action(expected_gui, 'read', object_name='connectionState')['name'], 10, 'LOCAL_GUI_RECONNECT')
        if identity(core['core_pid'], package / 'core/AIMeCore.exe') != before_close:
            raise ValueError('LOCAL_GUI_RECONNECT_CORE_CHANGED')
        first['gui_reconnected_instance'] = ui_action(expected_gui, 'read', name='实例：' + core['instance_id'])['name']
        first['same_instance_reconnected'] = True
        observe_modules('gui-reconnected', expected_gui, gui_modules)
        for name in ('运行与状态', '实时预览', '跟踪诊断', 'Benchmark', '热键与日志'):
            ui_action(expected_gui, 'select', name=name)
        first['stop'] = stop_core(expected_gui)
        report['rounds'].append(first)
        idle('B0', expected_gui)
        second = start_core(expected_gui, True)
        if second['cache']['generation'] != first['cache']['generation']:
            raise ValueError('LOCAL_WARM_CACHE_GENERATION')
        wait(lambda: not request('get_status')['paused'], 10, 'LOCAL_WARM_CONFIGURATION_RESUME')
        second['cancel'] = benchmark(expected_gui, True)
        second['complete'] = benchmark(expected_gui, False)
        second['stop'] = stop_core(expected_gui)
        report['rounds'].append(second)
        idle('B1', expected_gui)
        third = start_core(expected_gui, True)
        third['faults'] = local_io_faults(expected_gui, data, second['complete']['output'], sid, evidence)
        observe_modules('gui-recovered', expected_gui, gui_modules)
        third['stop'] = stop_core(expected_gui)
        report['rounds'].append(third)
        idle('B2', expected_gui)
        gui_samples = sorted((value for value in report['samples'] if value.get('role') == 'gui'
            and value.get('state') == 'alive' and value['pid'] == expected_gui['pid']), key=lambda x: x['observed_monotonic'])
        report['resource_budgets'] = resource_budgets(report['idle_snapshots'], gui_samples)
        if report['resource_budgets']['result'] != 'passed':
            # One same-process repeat distinguishes the first native Shell initialization from ongoing growth.
            original = report['resource_budgets']
            review = {'scope': 'single review; stopped Core; same valid native report opened twice',
                      'snapshots': {'R0': report['idle_snapshots']['B2']}}
            report['resource_review'] = review
            save()
            report_file = Path(second['complete']['output']) / 'analysis_package.zip'
            report_sha = aime.sha(report_file)
            for index in (1, 2):
                ui_action(expected_gui, 'select', name='Benchmark')
                ui_action(expected_gui, 'invoke', object_name='benchmarkOpenReportButton')
                ui_action(expected_gui, 'file', value=str(report_file))
                wait(lambda: '报告状态：完成' in ui_action(expected_gui, 'read', object_name='benchmarkResultState')['name'],
                     10, 'LOCAL_RESOURCE_REVIEW_REPORT_READBACK')
                time.sleep(2)
                sample = sample_process(expected_gui)
                if sample['state'] != 'alive' or aime.sha(report_file) != report_sha:
                    raise ValueError('LOCAL_RESOURCE_REVIEW_IDENTITY_OR_HISTORY')
                report['samples'].append({**sample, 'role': 'gui'})
                review['snapshots']['R' + str(index)] = sample
                save()
            review_samples = sorted((value for value in report['samples'] if value.get('role') == 'gui'
                and value.get('state') == 'alive' and value['pid'] == expected_gui['pid']
                and value['observed_monotonic'] >= review['snapshots']['R0']['observed_monotonic']), key=lambda x: x['observed_monotonic'])
            review['budgets'] = resource_budgets({'B' + str(n): review['snapshots']['R' + str(n)] for n in range(3)}, review_samples)
            save()
            if review['budgets']['result'] != 'passed':
                raise ValueError('LOCAL_RESOURCE_BUDGET_REPEAT_FAILED')
            report['resource_budgets'] = {'result': 'passed', 'initial': original, 'review': review,
                                          'resolution': 'bounded native file-dialog initialization step; repeated same-state checks passed'}
        report['final_gui_close_seconds'] = close_gui(gui, expected_gui)
        done.set()
        thread.join(timeout=10)
        if thread.is_alive() or errors:
            raise RuntimeError('LOCAL_RESOURCE_OBSERVER_NOT_SETTLED')
        if aime.inventory(package, include_bytecode=True) != binding['inventory']:
            raise ValueError('LOCAL_LAB_PAYLOAD_DRIFT')
        report.update(result='passed', payload_unchanged=True, elapsed_seconds=time.monotonic() - started)
        return report
    except (OSError, ValueError, RuntimeError, KeyError, TypeError, subprocess.SubprocessError) as error:
        report.update(result='failed', error=str(error))
        raise
    finally:
        done.set()
        thread.join(timeout=10)
        if gui and gui.poll() is None:
            try:
                ui_action(identity(gui.pid, package / 'AIMe.exe'), 'close')
                gui.wait(timeout=5)
            except (OSError, ValueError, RuntimeError, subprocess.SubprocessError) as error:
                report['cleanup_errors'].append(str(error))
        if core:
            try:
                actual = aime.process_info(core['core_pid'])
                if actual and str(actual['creation_filetime']) == core['process_creation_filetime']:
                    request('shutdown')
                    wait(lambda: aime.process_info(core['core_pid']) is None, 5, 'LOCAL_FINAL_CORE_RESIDUAL')
            except (OSError, ValueError, RuntimeError, subprocess.SubprocessError) as error:
                report['cleanup_errors'].append(str(error))
        if report['result'] == 'in-progress':
            report.update(result='failed', error='LOCAL_RUNTIME_INTERRUPTED')
        if report['cleanup_errors'] or thread.is_alive():
            report['result'] = 'failed'
        save()



def local_io_faults(gui: dict, data: Path, report_directory: str, sid: str, evidence: Path) -> dict:
    """Exercise corrupt report input and two actual I/O failures in the disposable user slot."""
    _, checked = aime.dev_paths('default')
    data = checked.checked_absolute(data)
    settings = checked.checked_absolute(data / 'settings.json')
    good_report = checked.checked_absolute(Path(report_directory) / 'analysis_package.zip')
    if not good_report.is_relative_to(data):
        raise ValueError('LOCAL_FAULT_DATA_BOUNDARY')
    saved_report_sha = aime.sha(good_report)
    ui_action(gui, 'select', name='Benchmark')
    old_path = ui_action(gui, 'read', object_name='benchmarkResultPath')['name']
    bad = data / '临时损坏报告.json'
    with bad.open('xb') as stream:
        stream.write(b'{"schema":')
    ui_action(gui, 'invoke', object_name='benchmarkOpenReportButton')
    ui_action(gui, 'file', value=str(bad))
    deadline = time.monotonic() + 10
    rejection = None
    while time.monotonic() < deadline:
        state = ui_action(gui, 'read', object_name='benchmarkResultState')['name']
        if '上次打开的报告' in state:
            rejection = state
            break
        time.sleep(.1)
    if not rejection or ui_action(gui, 'read', object_name='benchmarkResultPath')['name'] != old_path:
        raise ValueError('LOCAL_CORRUPT_REPORT_NOT_PRESERVED')
    result = {'corrupt_input': {'rejected': True, 'gui_message': rejection, 'previous_report_preserved': True}}
    powershell = Path(os.environ['SystemRoot']) / 'System32/WindowsPowerShell/v1.0/powershell.exe'
    def ps(script, path=settings):
        encoded_path = base64.b64encode(str(path).encode('utf-8')).decode('ascii')
        command = ("$ErrorActionPreference='Stop';$env:PSModulePath=Join-Path $PSHOME 'Modules';"
                   "[Console]::OutputEncoding=[Text.UTF8Encoding]::new($false);"
                   "function AccessSddl($acl){$raw=[Security.AccessControl.RawSecurityDescriptor]::new("
                   "$acl.GetSecurityDescriptorSddlForm([Security.AccessControl.AccessControlSections]::Access));"
                   "$raw.SetFlags($raw.ControlFlags -band (-bnot [Security.AccessControl.ControlFlags]::DiscretionaryAclAutoInherited));"
                   "$raw.GetSddlForm([Security.AccessControl.AccessControlSections]::Access)};"
                   "Add-Type -TypeDefinition 'using System;using System.IO;using System.ComponentModel;"
                   "using System.Security.AccessControl;using System.Runtime.InteropServices;"
                   "public static class AIMeFaultDacl {"
                   "[DllImport(\"advapi32.dll\",CharSet=CharSet.Unicode,SetLastError=true)] static extern bool SetFileSecurityW("
                   "string path,uint info,byte[] descriptor);"
                   "public static void Set(string path,string sddl){var sd=new RawSecurityDescriptor(sddl);"
                   "if(!Path.IsPathRooted(path)||sd.DiscretionaryAcl==null)throw new ArgumentException(\"DACL boundary\");"
                   "var bytes=new byte[sd.BinaryLength];sd.GetBinaryForm(bytes,0);"
                   "if(!SetFileSecurityW(path,4,bytes))throw new Win32Exception(Marshal.GetLastWin32Error());}}';"
                   "function SetAccessSddl($s){[AIMeFaultDacl]::Set($p,$s)};"
                   "$p=[Text.Encoding]::UTF8.GetString([Convert]::FromBase64String('" + encoded_path + "'));" + script)
        run = subprocess.run([str(powershell), '-NoLogo', '-NoProfile', '-NonInteractive', '-Command', command],
                             capture_output=True, timeout=10, creationflags=subprocess.CREATE_NO_WINDOW)
        if run.returncode:
            raise RuntimeError('LOCAL_FAULT_ACL_COMMAND_FAILED: ' + run.stderr.decode('utf-8', errors='replace'))
        return json.loads(run.stdout.decode('utf-8-sig')) if run.stdout.strip() else None

    def failed_save():
        before = settings.read_bytes()
        ui_action(gui, 'select', name='运行与状态')
        ui_action(gui, 'invoke', object_name='restoreDefaultsButton')
        deadline = time.monotonic() + 30
        message = None
        while time.monotonic() < deadline:
            state = ui_action(gui, 'read', object_name='saveState')['name']
            if any(fragment in state for fragment in ('未保存', '失败', 'STORE_', 'STORAGE_')):
                message = state
                break
            time.sleep(.1)
        if not message or settings.read_bytes() != before:
            raise ValueError('LOCAL_IO_FAILURE_NOT_REJECTED')
        return message

    def recover_save():
        before_sequence = aime.read(settings)['commit_sequence']
        ui_action(gui, 'select', name='跟踪诊断')
        ui_action(gui, 'invoke', object_name='restoreSavedSettingsButton')
        deadline = time.monotonic() + 30
        while time.monotonic() < deadline:
            value = aime.read(settings)
            if value['commit_sequence'] > before_sequence:
                return {'commit_sequence': value['commit_sequence'], 'settings_sha256': aime.sha(settings)}
            time.sleep(.1)
        raise TimeoutError('LOCAL_IO_RETRY_COMMIT_TIMEOUT')

    entries = []
    for path, rights in ((settings, 'Write,Delete'), (data, 'CreateFiles,DeleteSubdirectoriesAndFiles')):
        original = ps("AccessSddl (Get-Acl -LiteralPath $p)|ConvertTo-Json -Compress", path)
        changed = ps("$a=Get-Acl -LiteralPath $p;$a.AddAccessRule([Security.AccessControl.FileSystemAccessRule]::new("
                     "[Security.Principal.SecurityIdentifier]::new('" + sid + "'),'" + rights + "','Deny'));"
                     "AccessSddl $a|ConvertTo-Json -Compress", path)
        entries.append({'path': str(path), 'original': original, 'changed': changed})
    record = {'schema': 'aime.v2.local-fault-acl.v1', 'sid': sid, 'entries': entries}
    aime.write(evidence / 'fault-acl.json', record)
    try:
        for entry in entries:
            sddl = base64.b64encode(entry['changed'].encode('utf-8')).decode('ascii')
            ps("SetAccessSddl ([Text.Encoding]::UTF8.GetString([Convert]::FromBase64String('" + sddl + "')))", Path(entry['path']))
        try:
            with settings.open('wb'):
                pass
            raise ValueError('LOCAL_ACL_WRITE_NOT_DENIED')
        except PermissionError:
            pass
        result['write_denial'] = {'rejected': True, 'gui_message': failed_save()}
    finally:
        for entry in reversed(entries):
            path = Path(entry['path'])
            current = ps("AccessSddl (Get-Acl -LiteralPath $p)|ConvertTo-Json -Compress", path)
            if current not in (entry['original'], entry['changed']):
                raise ValueError('LOCAL_FAULT_ACL_EXTERNAL_CHANGE')
            if current != entry['original']:
                prior = base64.b64encode(entry['original'].encode('utf-8')).decode('ascii')
                ps("SetAccessSddl ([Text.Encoding]::UTF8.GetString([Convert]::FromBase64String('" + prior + "')))", path)
            restored = ps("AccessSddl (Get-Acl -LiteralPath $p)|ConvertTo-Json -Compress", path)
            if restored != entry['original']:
                raise ValueError('LOCAL_FAULT_ACL_RESTORE')
        record['restored'] = True
        aime.write(evidence / 'fault-acl.json', record)
    result['write_denial']['recovery'] = recover_save()
    kernel = ctypes.WinDLL('kernel32', use_last_error=True)
    kernel.CreateFileW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, ctypes.c_void_p,
                                  wintypes.DWORD, wintypes.DWORD, wintypes.HANDLE]
    kernel.CreateFileW.restype = wintypes.HANDLE
    kernel.CloseHandle.argtypes = [wintypes.HANDLE]
    kernel.CloseHandle.restype = wintypes.BOOL
    # Read access, no sharing: the GUI's independent file job must receive ERROR_SHARING_VIOLATION.
    handle = kernel.CreateFileW(str(settings), 0x80000000, 0, None, 3, 0x80, None)
    if handle == ctypes.c_void_p(-1).value:
        raise ctypes.WinError(ctypes.get_last_error())
    try:
        # Reading the locked file is intentionally performed through this held handle, not another open.
        before_sha = result['write_denial']['recovery']['settings_sha256']
        ui_action(gui, 'select', name='运行与状态')
        ui_action(gui, 'invoke', object_name='restoreDefaultsButton')
        deadline = time.monotonic() + 30
        message = None
        while time.monotonic() < deadline:
            state = ui_action(gui, 'read', object_name='saveState')['name']
            if any(fragment in state for fragment in ('未保存', '失败', 'STORE_', 'STORAGE_')):
                message = state
                break
            time.sleep(.1)
        if not message:
            raise ValueError('LOCAL_SHARING_FAILURE_NOT_REJECTED')
        result['sharing_conflict'] = {'rejected': True, 'gui_message': message}
    finally:
        if not kernel.CloseHandle(handle):
            raise ctypes.WinError(ctypes.get_last_error())
    if aime.sha(settings) != before_sha:
        raise ValueError('LOCAL_SHARING_CHANGED_VALID_SETTINGS')
    result['sharing_conflict']['recovery'] = recover_save()
    ui_action(gui, 'select', name='Benchmark')
    ui_action(gui, 'invoke', object_name='benchmarkOpenReportButton')
    ui_action(gui, 'file', value=str(good_report))
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline:
        if '报告状态：完成' in ui_action(gui, 'read', object_name='benchmarkResultState')['name']:
            break
        time.sleep(.1)
    else:
        raise ValueError('LOCAL_VALID_REPORT_RETRY_FAILED')
    if aime.sha(good_report) != saved_report_sha:
        raise ValueError('LOCAL_HISTORY_FIXTURE_DRIFT')
    bad.unlink()
    result.update(valid_report_readback=True, history_bytes_preserved=True)
    return result


def local_rollback(package: Path, previous: Path, previous_zip: Path, evidence: Path, sid: str, profile: Path) -> dict:
    """Run old -> new -> old complete programs, valid preferences and exact Core ports."""
    import zipfile
    sys.path.insert(0, str(ROOT / 'workspace/tools'))
    sys.path.insert(0, str(ROOT / 'workspace/benchmark'))
    import RuntimeContext
    import WorkerControl
    package, evidence = lab_paths(package, evidence)
    previous, _ = lab_paths(previous, evidence)
    current, old = aime.read(package / 'release.json'), aime.read(previous / 'release.json')
    if (old['release_id'] != 'v2.0-bc14fa1eb92ecc20f' or old['distribution_status'] != 'unsigned-internal-candidate'
            or old['release_id'] == current['release_id'] or old['build_id'] == current['build_id']):
        raise ValueError('LOCAL_ROLLBACK_REFERENCE_IDENTITY')
    manifest = aime.internal_archive_members(previous_zip, distribution_status=old['distribution_status'], app_version=old['app_version'])
    expected = {key: value['sha256'] for key, value in manifest['files'].items()}
    with zipfile.ZipFile(previous_zip) as archive:
        expected['SHA256SUMS.json'] = hashlib.sha256(archive.read(aime.package_name(old['app_version']) + '/SHA256SUMS.json')).hexdigest()
    if aime.inventory(previous, include_bytecode=True) != expected:
        raise ValueError('LOCAL_ROLLBACK_OLD_PAYLOAD_DRIFT')
    work = evidence / '无关 工作目录'
    environment = lab_environment(sid, profile, observer_cwd=work)
    root = Path(environment['LOCALAPPDATA']) / 'AIMe2/releases'
    new_data, old_data = root / current['release_id'], root / old['release_id']
    if not new_data.is_dir() or old_data.exists():
        raise ValueError('LOCAL_ROLLBACK_DATA_BASELINE')
    report = {'schema': 'aime.v2.local-rollback.v1', 'result': 'in-progress', 'old_release_id': old['release_id'],
              'new_release_id': current['release_id'], 'old_zip_sha256': aime.sha(previous_zip), 'checks': []}
    output = evidence / 'rollback-result.json'
    child, active_core, active_tree, active_data = None, None, None, None

    def wait(predicate, seconds, code):
        deadline = time.monotonic() + seconds
        while time.monotonic() < deadline:
            if child and child.poll() is not None:
                raise RuntimeError('LOCAL_ROLLBACK_GUI_EXIT')
            value = predicate()
            if value:
                return value
            time.sleep(.1)
        raise TimeoutError(code)

    def visit(tree, data, label, scenario, save_preference):
        nonlocal child, active_core, active_tree, active_data
        active_tree, active_data = tree, data
        existing = {file.parent.name for file in (data / 'state/instances').glob('*/instance.json')}
        child = subprocess.Popen([str(tree / 'AIMe.exe')], cwd=work, env=environment,
            stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        expected_gui = aime.process_info(child.pid)
        if expected_gui is None or Path(expected_gui['executable']) != tree / 'AIMe.exe':
            raise ValueError('LOCAL_ROLLBACK_GUI_IDENTITY')
        wait(lambda: (data / 'settings.json').is_file(), 15, 'LOCAL_ROLLBACK_SLOT_TIMEOUT')
        release = aime.read(tree / 'release.json')
        def button(name):
            wait(lambda: ui_action(expected_gui, 'read', object_name=name)['enabled'], 10, 'LOCAL_ROLLBACK_BUTTON:'+name)
            ui_action(expected_gui, 'invoke', object_name=name)
        def ready():
            peers = []
            for file in (data / 'state/instances').glob('*/instance.json'):
                if file.parent.name in existing:
                    continue
                value = observed_json(file)
                actual = aime.process_info(value['core_pid'])
                if actual is None or str(actual['creation_filetime']) != value['process_creation_filetime']:
                    continue
                if value['stage'] == 'ready':
                    context = RuntimeContext.load_context(file.with_name('launch-context.json'),
                        consumer_file=tree / 'core/AIMeCore.exe', consumer='core')
                    WorkerControl.verify_identity(value, context, release)
                    if Path(actual['executable']) != tree / 'core/AIMeCore.exe':
                        raise ValueError('LOCAL_ROLLBACK_CORE_IMAGE')
                    peers.append(value)
                elif value['stage'] in ('failed', 'exited'):
                    raise ValueError('LOCAL_ROLLBACK_CORE_START_FAILURE')
            if len(peers) > 1:
                raise ValueError('LOCAL_ROLLBACK_MULTIPLE_CORES')
            return peers[0] if peers else False
        active_core = wait(ready, 125, 'LOCAL_ROLLBACK_CORE_READY')
        wait(lambda: lab_control(active_core, data, tree, 'get_status')['gpu_mode_self_test_passed'],
             5, 'LOCAL_ROLLBACK_CORE_SELF_TEST')
        endpoint = lab_port_owner(active_core)
        ui_action(expected_gui, 'select', name='Benchmark')
        if save_preference:
            before = aime.read(data / 'settings.json')['commit_sequence']
            ui_action(expected_gui, 'type', object_name='benchmark_scenario', value=scenario)
            button('saveBenchmarkDraftButton')
            wait(lambda: (value if (value := aime.read(data / 'settings.json'))['commit_sequence'] > before
                and value['values']['benchmark_draft']['scenario'] == scenario else False), 30, 'LOCAL_ROLLBACK_COMMIT')
        wait(lambda: ui_action(expected_gui, 'read', object_name='benchmark_scenario').get('value') == scenario,
             10, 'LOCAL_ROLLBACK_PREFERENCE_READBACK')
        if aime.read(data / 'settings.json')['values']['benchmark_draft']['scenario'] != scenario:
            raise ValueError('LOCAL_ROLLBACK_SETTINGS_VALUE')
        begin = time.monotonic()
        button('stopCoreButton')
        wait(lambda: aime.process_info(active_core['core_pid']) is None, max(.1, 5 - (time.monotonic() - begin)),
             'LOCAL_ROLLBACK_CORE_STOP')
        exit_seconds = time.monotonic() - begin
        stopped = aime.read(data / 'state/instances' / active_core['instance_id'] / 'instance.json')
        if stopped['stage'] != 'exited':
            raise ValueError('LOCAL_ROLLBACK_CORE_FORCED')
        wait(lambda: '退出码 0' in ui_action(expected_gui, 'read', object_name='operationState')['name'],
             2, 'LOCAL_ROLLBACK_CORE_EXIT_CODE')
        record = {'step': label, 'program': str(tree / 'AIMe.exe'), 'core_exe': active_core['core_exe'],
                  'release_id': release['release_id'], 'data_root': str(data), 'scenario_readback': scenario,
                  'instance_id': active_core['instance_id'], 'port_owner': endpoint, 'exit_code': 0,
                  'stop_seconds': exit_seconds, 'settings_sha256': aime.sha(data / 'settings.json')}
        active_core = None
        begin = time.monotonic()
        ui_action(expected_gui, 'close')
        if child.wait(timeout=max(.1, 5 - (time.monotonic() - begin))):
            raise ValueError('LOCAL_ROLLBACK_GUI_CLOSE')
        report['checks'].append(record)
        aime.write(output, report)

    try:
        new_before = aime.inventory(new_data, include_bytecode=True)
        visit(previous, old_data, 'old', '旧版本 回退验证', True)
        if aime.inventory(new_data, include_bytecode=True) != new_before:
            raise ValueError('LOCAL_ROLLBACK_NEW_SLOT_CHANGED')
        old_before = aime.inventory(old_data, include_bytecode=True)
        visit(package, new_data, 'new', '新版本 回退验证', True)
        if aime.inventory(old_data, include_bytecode=True) != old_before:
            raise ValueError('LOCAL_ROLLBACK_OLD_SLOT_CHANGED')
        new_after = aime.inventory(new_data, include_bytecode=True)
        visit(previous, old_data, 'old-restored', '旧版本 回退验证', False)
        if aime.inventory(new_data, include_bytecode=True) != new_after:
            raise ValueError('LOCAL_ROLLBACK_NEW_SLOT_CHANGED')
        if aime.inventory(previous, include_bytecode=True) != expected:
            raise ValueError('LOCAL_ROLLBACK_OLD_PAYLOAD_DRIFT')
        report.update(result='passed', old_slot_preserved_during_new_run=True,
                      new_slot_preserved_during_old_runs=True, old_preference_restored=True, old_payload_unchanged=True)
        return report
    except (OSError, ValueError, RuntimeError, KeyError, TypeError, subprocess.SubprocessError) as error:
        report.update(result='failed', error=str(error))
        raise
    finally:
        if active_core:
            try:
                lab_control(active_core, active_data, active_tree, 'shutdown')
            except (OSError, ValueError, RuntimeError, subprocess.SubprocessError) as error:
                report.update(result='failed', cleanup_error=str(error))
        if child and child.poll() is None:
            actual = aime.process_info(child.pid)
            if actual is not None and Path(actual['executable']) in (package / 'AIMe.exe', previous / 'AIMe.exe'):
                try:
                    ui_action(actual, 'close')
                    child.wait(timeout=5)
                except (OSError, ValueError, RuntimeError, subprocess.SubprocessError) as error:
                    report.update(result='failed', cleanup_error=str(error))
        if report['result'] == 'in-progress':
            report.update(result='failed', error='LOCAL_ROLLBACK_INTERRUPTED')
        aime.write(output, report)

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--package', type=Path, required=True)
    parser.add_argument('--check-lab-paths', action='store_true')
    parser.add_argument('--evidence', type=Path)
    parser.add_argument('--bind-lab-payload', action='store_true')
    parser.add_argument('--local-runtime', action='store_true')
    parser.add_argument('--local-rollback', action='store_true')
    parser.add_argument('--local-trust', choices=('T0', 'T1', 'T2'))
    parser.add_argument('--seal', type=Path)
    parser.add_argument('--sid')
    parser.add_argument('--profile', type=Path)
    parser.add_argument('--powershell', type=Path)
    parser.add_argument('--previous-package', type=Path)
    parser.add_argument('--previous-zip', type=Path)
    args = parser.parse_args()
    actions = (args.check_lab_paths, args.bind_lab_payload, args.local_runtime, args.local_rollback, bool(args.local_trust))
    if sum(bool(value) for value in actions) > 1:
        parser.error('Choose one lab operation')
    if args.bind_lab_payload:
        if args.seal is None or args.evidence is None:
            parser.error('--bind-lab-payload requires --seal and --evidence')
        package, _ = lab_paths(args.package, args.evidence)
        binding = lab_binding(package, args.seal)
        print(json.dumps({'result': 'passed', **{key: value for key, value in binding.items() if key != 'inventory'},
                          'inventory_sha256': hashlib.sha256(aime.canonical(binding['inventory'])).hexdigest()}))
        return
    if args.local_runtime or args.local_rollback or args.local_trust:
        if args.sid is None or args.profile is None or args.evidence is None:
            parser.error('Local acceptance requires --sid, --profile and --evidence')
        lab_paths(args.package, args.evidence)
        if args.local_runtime:
            if args.seal is None:
                parser.error('--local-runtime requires --seal')
            result = local_runtime(args.package, args.evidence, args.seal, args.sid, args.profile)
        elif args.local_rollback:
            if args.previous_package is None or args.previous_zip is None:
                parser.error('--local-rollback requires --previous-package and --previous-zip')
            result = local_rollback(args.package, args.previous_package, args.previous_zip,
                                    args.evidence, args.sid, args.profile)
        else:
            if args.powershell is None:
                parser.error('--local-trust requires --powershell')
            lab_environment(args.sid, args.profile, observer_cwd=args.evidence)
            result = lab_trust(args.package, args.local_trust, args.powershell)
        if result.get('result') != 'passed':
            raise RuntimeError('LOCAL_ACCEPTANCE_RESULT_NOT_PASSED')
        print(json.dumps({'result': 'passed', 'operation': args.local_trust or ('runtime' if args.local_runtime else 'rollback'),
                          **result}, ensure_ascii=False))
        return
    if args.check_lab_paths:
        if args.evidence is None:
            parser.error('--check-lab-paths requires --evidence')
        package, evidence = lab_paths(args.package, args.evidence)
        print(json.dumps({'result': 'passed', 'package': str(package), 'evidence': str(evidence)}))
        return
    if args.evidence is not None:
        parser.error('--evidence requires --check-lab-paths')
    package = args.package
    before = aime.inventory(package, include_bytecode=True)
    run_id = 'a29-' + uuid.uuid4().hex
    instance = str(uuid.uuid4())
    core_file, context, core = aime.candidate_test_context(package, 'core', run_id, instance)
    parameter_manifest_path = package / 'contracts/TRACKING_PARAMETERS.json'
    if aime.sha(parameter_manifest_path) != context['build_snapshot']['contracts']['parameters']:
        raise RuntimeError('CANDIDATE_PARAMETER_MANIFEST_IDENTITY')
    parameter_manifest = aime.read(parameter_manifest_path)
    parameter_names = {entry['name'] for entry in parameter_manifest['parameter_entries']}
    if len(parameter_names) != parameter_manifest['parameter_count']:
        raise RuntimeError('CANDIDATE_PARAMETER_MANIFEST_COUNT')
    desktop_file, _, desktop = aime.candidate_test_context(package, 'desktop', run_id, instance)
    benchmark_file, _, _ = aime.candidate_test_context(package, 'benchmark', run_id, instance)
    temporary = Path(context['paths']['temp_root'])
    temporary.mkdir(parents=True)
    logs = Path(context['paths']['logs_root'])
    logs.mkdir(parents=True)
    environment = {key: os.environ[key] for key in ('SystemRoot', 'WINDIR', 'USERPROFILE', 'LOCALAPPDATA') if key in os.environ}
    environment.update(PATH=str(Path(os.environ['SystemRoot']) / 'System32'), TEMP=str(temporary), TMP=str(temporary),
                       QT_PLUGIN_PATH=str(temporary / 'external-plugins'), QT_QPA_PLATFORM='invalid-a29-platform',
                       QT_QPA_PLATFORM_PLUGIN_PATH=str(temporary / 'external-platforms'),
                       PYTHONPATH=str(temporary), PYTHONHOME=str(temporary))
    def launch(command, timeout=30):
        return subprocess.run([str(x) for x in command], cwd=temporary, env=environment, capture_output=True,
                              timeout=timeout, creationflags=subprocess.CREATE_NO_WINDOW)
    result = launch([desktop, '--context', desktop_file, '--workspace', ROOT, '--smoke-test'])
    if result.returncode:
        raise RuntimeError('CANDIDATE_GUI_SMOKE: ' + str(result.returncode))
    payload = package / 'tools/benchmark/payload'
    python = Path(context['paths']['runtime_root']) / 'python/python.exe'
    result = launch([python, '-I', '-B', '-X', 'utf8', '-X', 'pycache_prefix=' + str(payload / '.bytecode'),
                     payload / 'benchmark/WorkerBootstrap.py', '--context', benchmark_file, '--developer-root', ROOT])
    if result.returncode:
        raise RuntimeError('CANDIDATE_WORKER_PROBE: ' + result.stderr.decode('utf-8', errors='replace'))
    probe = json.loads(result.stdout)
    if probe['producer_id'] != context['build_snapshot']['components']['benchmark'] or probe['site_loaded']:
        raise RuntimeError('CANDIDATE_WORKER_IDENTITY')
    report = {'result': 'in-progress', 'package': str(package), 'test_run_id': run_id,
              'gui_clean_environment': True, 'worker_isolated': True, 'supplier_inputs_unchanged': False}
    output = ROOT / 'build/verification' / ('A29-runtime-' + run_id + '.json')
    with (logs / 'core.stdout.log').open('wb') as stdout, (logs / 'core.stderr.log').open('wb') as stderr:
        child = subprocess.Popen([str(core), '--context', str(core_file), '--workspace', str(ROOT),
                                  '--name', 'cs2', '--target', 'ct_head'], cwd=temporary, env=environment,
                                 stdin=subprocess.DEVNULL, stdout=stdout, stderr=stderr, creationflags=subprocess.CREATE_NO_WINDOW)
        state = Path(context['paths']['state_root']) / 'instance.json'
        credentials = None
        identity = None
        try:
            deadline = time.monotonic() + 120
            while time.monotonic() < deadline:
                if child.poll() is not None:
                    raise RuntimeError('CANDIDATE_CORE_EXIT: ' + str(child.returncode) + '; logs=' + str(logs))
                identity = aime.read(state) if state.is_file() else {}
                if identity.get('stage') == 'ready':
                    break
                time.sleep(0.1)
            else:
                raise RuntimeError('CANDIDATE_CORE_READY_TIMEOUT')
            if identity['core_pid'] != child.pid or identity['instance_id'] != instance:
                raise RuntimeError('CANDIDATE_CORE_IDENTITY')
            credentials = aime.read(context['paths']['credentials_file'])
            powershell = Path(os.environ['SystemRoot']) / 'System32/WindowsPowerShell/v1.0/powershell.exe'
            result = launch([powershell, '-NoProfile', '-NonInteractive', '-Command',
                '[Console]::OutputEncoding=[System.Text.UTF8Encoding]::new($false); '
                '(Get-Process -Id ' + str(child.pid) + ' -ErrorAction Stop).Modules | ForEach-Object { $_.FileName } | ConvertTo-Json -Compress'])
            if result.returncode:
                raise RuntimeError('CANDIDATE_MODULE_ENUMERATION')
            modules = json.loads(result.stdout.decode('utf-8-sig'))
            _, checked = aime.dev_paths('default')
            for file in modules:
                path = Path(file).resolve(strict=True)
                # Windows servicing uses legitimate hardlinks for system DLLs.
                # Payload files still pass the stricter project path validator.
                if path.is_relative_to(Path(os.environ['SystemRoot']).resolve(strict=True)):
                    continue
                if not checked.within(path, package):
                    raise RuntimeError('CANDIDATE_EXTERNAL_LOADED_MODULE: ' + file)
            loaded = {Path(file).name.lower() for file in modules}
            if not {'onnxruntime.dll', 'onnxruntime_providers_nv_tensorrt_rtx.dll', 'ibinputsimulator.dll'} <= loaded:
                raise RuntimeError('CANDIDATE_DYNAMIC_MODULE_MISSING')
            report['loaded_module_origins'] = modules
            control_report = logs / 'desktop-control.json'
            result = launch([desktop, '--context', desktop_file, '--workspace', ROOT, '--control-smoke',
                             '--control-smoke-output', control_report])
            check = aime.read(control_report)
            if result.returncode or check['result'] != 'passed' or not check['status']['paused']:
                raise RuntimeError('CANDIDATE_CONTROL_SMOKE: ' + str(check.get('error_code')))
            if (set(check['parameters']['parameters']) != parameter_names
                    or check['parameters']['manifest_sha256'].lower()
                    != context['build_snapshot']['contracts']['parameters']):
                raise RuntimeError('CANDIDATE_PARAMETER_COUNT')
            report.update(core_ready=True, core_paused=True, control_and_parameters=True,
                          parameter_count=len(parameter_names), control_report=str(control_report))
        finally:
            try:
                if child.poll() is None and credentials and identity:
                    packet = {'protocol_schema': 'aime.v2.control.v1', 'instance_id': instance,
                              'request_id': 'a29-' + uuid.uuid4().hex, 'auth_token': credentials['auth_token'], 'command': 'shutdown'}
                    with socket.create_connection(('127.0.0.1', identity['control_port']), timeout=5) as connection:
                        connection.sendall(json.dumps(packet).encode('utf-8') + b'\n')
                        reply = json.loads(connection.makefile('rb').readline(1048577))
                        if not reply.get('ok'):
                            raise RuntimeError('CANDIDATE_SHUTDOWN')
                    if child.wait(timeout=20):
                        raise RuntimeError('CANDIDATE_CORE_EXIT_CODE')
            finally:
                if child.poll() is None:
                    child.terminate()
                    child.wait(timeout=10)
    if aime.inventory(package, include_bytecode=True) != before:
        raise RuntimeError('CANDIDATE_PAYLOAD_CHANGED_DURING_SMOKE')
    report.update(result='passed', supplier_inputs_unchanged=True, owned_core_exit_code=child.returncode)
    aime.write(output, report)
    print(json.dumps({'result': 'passed', 'evidence': str(output)}))


if __name__ == '__main__':
    main()
