"""Validate the explicit first-party PE resources before signing."""
from __future__ import annotations

import argparse
import ctypes
from ctypes import wintypes
import json
from pathlib import Path
import struct
import sys
import xml.etree.ElementTree as ET

sys.path.insert(0, str(Path(__file__).resolve().parent))
from aime import ROOT, read, sha


def signing_policy(source_root=ROOT):
    policy = read(source_root / 'shared/signing-policy.json')
    expected = [
        {'path': 'AIMe.exe', 'role': 'desktop', 'description': 'AIMe Desktop', 'internal_name': 'AIMe',
         'manifest_identity': 'AIMe2.Desktop', 'subsystem': 2},
        {'path': 'core/AIMeCore.exe', 'role': 'core', 'description': 'AIMe Core', 'internal_name': 'AIMeCore',
         'manifest_identity': 'AIMe2.Core', 'subsystem': 3}]
    if (policy.get('schema') != 'aime.v2.signing-policy.v1'
            or policy.get('policy_id') != 'aime.v2.development-authenticode.v1'
            or policy.get('first_party') != expected
            or policy.get('file_digest_algorithm') != 'SHA256'
            or policy.get('timestamp_protocol') != 'RFC3161'
            or policy.get('timestamp_digest_algorithm') != 'SHA256'
            or policy.get('public_identity') != 'licenses/signing/development-identity.json'
            or policy.get('public_certificate') != 'licenses/signing/development.cer'
            or policy.get('timestamp_url') != 'http://timestamp.digicert.com'):
        raise ValueError('SIGNING_POLICY')
    return policy


def pe_header(file, subsystem):
    with file.open('rb') as stream:
        if stream.read(2) != b'MZ':
            raise ValueError('PE_DOS_SIGNATURE')
        stream.seek(0x3c)
        offset = struct.unpack('<I', stream.read(4))[0]
        stream.seek(offset)
        if stream.read(4) != b'PE\0\0' or struct.unpack('<H', stream.read(2))[0] != 0x8664:
            raise ValueError('PE_ARCHITECTURE')
        stream.seek(offset + 24)
        if struct.unpack('<H', stream.read(2))[0] != 0x20b:
            raise ValueError('PE_OPTIONAL_HEADER')
        stream.seek(offset + 24 + 68)
        if struct.unpack('<H', stream.read(2))[0] != subsystem:
            raise ValueError('PE_SUBSYSTEM')


def manifest_identity(raw, expected, version):
    tree = ET.fromstring(raw)
    identity = tree.find('{urn:schemas-microsoft-com:asm.v1}assemblyIdentity')
    if identity is None or any(identity.get(k) != v for k, v in {
            'name': expected, 'version': version, 'processorArchitecture': 'amd64', 'type': 'win32'}.items()):
        raise ValueError('PE_MANIFEST_IDENTITY')
    levels = tree.findall('.//{urn:schemas-microsoft-com:asm.v3}requestedExecutionLevel')
    if len(levels) != 1 or levels[0].get('level') != 'asInvoker' or levels[0].get('uiAccess') != 'false':
        raise ValueError('PE_ASINVOKER')
    windows = tree.find('.//{urn:schemas-microsoft-com:asm.v3}windowsSettings')
    if windows is None or windows.findtext('{http://schemas.microsoft.com/SMI/2019/WindowsSettings}activeCodePage') != 'UTF-8':
        raise ValueError('PE_UTF8')
    if windows.findtext('{http://schemas.microsoft.com/SMI/2016/WindowsSettings}longPathAware') != 'true':
        raise ValueError('PE_LONG_PATH')
    if expected == 'AIMe2.Desktop' and windows.findtext(
            '{http://schemas.microsoft.com/SMI/2016/WindowsSettings}dpiAwareness') != 'PerMonitorV2':
        raise ValueError('PE_DPI')


def pe_resources(file, entry, version, icon):
    kernel = ctypes.WinDLL('kernel32', use_last_error=True)
    kernel.LoadLibraryExW.argtypes = [wintypes.LPCWSTR, wintypes.HANDLE, wintypes.DWORD]
    kernel.LoadLibraryExW.restype = wintypes.HMODULE
    kernel.FreeLibrary.argtypes = [wintypes.HMODULE]
    kernel.FindResourceW.argtypes = [wintypes.HMODULE, ctypes.c_void_p, ctypes.c_void_p]
    kernel.FindResourceW.restype = wintypes.HANDLE
    kernel.SizeofResource.argtypes = [wintypes.HMODULE, wintypes.HANDLE]
    kernel.SizeofResource.restype = wintypes.DWORD
    kernel.LoadResource.argtypes = [wintypes.HMODULE, wintypes.HANDLE]
    kernel.LoadResource.restype = wintypes.HANDLE
    kernel.LockResource.argtypes = [wintypes.HANDLE]
    kernel.LockResource.restype = ctypes.c_void_p
    handle = kernel.LoadLibraryExW(str(file), None, 0x2 | 0x20)
    if not handle:
        raise ctypes.WinError(ctypes.get_last_error())
    def resource(kind, number):
        item = kernel.FindResourceW(handle, number, kind)
        if not item:
            raise ValueError(f'PE_RESOURCE_MISSING: {kind}/{number}')
        size = kernel.SizeofResource(handle, item)
        pointer = kernel.LockResource(kernel.LoadResource(handle, item))
        if not size or not pointer:
            raise ValueError('PE_RESOURCE_READ')
        return ctypes.string_at(pointer, size)
    try:
        manifest_identity(resource(24, 1), entry['manifest_identity'], version)
        group = resource(14, 1)
        icon_bytes = icon.read_bytes()
        if struct.unpack_from('<HHH', group) != (0, 1, 4) or struct.unpack_from('<HHH', icon_bytes) != (0, 1, 4):
            raise ValueError('PE_ICON_COUNT')
        for index in range(4):
            descriptor = struct.unpack_from('<BBBBHHIH', group, 6 + index * 14)
            original = struct.unpack_from('<BBBBHHII', icon_bytes, 6 + index * 16)
            size, offset = original[-2:]
            if descriptor[:-1] != original[:-1] or resource(3, descriptor[-1]) != icon_bytes[offset:offset + size]:
                raise ValueError('PE_ICON_BYTES')
    finally:
        kernel.FreeLibrary(handle)
    api = ctypes.WinDLL('version', use_last_error=True)
    api.GetFileVersionInfoSizeW.argtypes = [wintypes.LPCWSTR, ctypes.POINTER(wintypes.DWORD)]
    api.GetFileVersionInfoSizeW.restype = wintypes.DWORD
    api.GetFileVersionInfoW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, ctypes.c_void_p]
    api.GetFileVersionInfoW.restype = wintypes.BOOL
    api.VerQueryValueW.argtypes = [ctypes.c_void_p, wintypes.LPCWSTR, ctypes.POINTER(ctypes.c_void_p), ctypes.POINTER(wintypes.UINT)]
    api.VerQueryValueW.restype = wintypes.BOOL
    size = api.GetFileVersionInfoSizeW(str(file), None)
    if not size:
        raise ValueError('PE_VERSIONINFO_MISSING')
    buffer = ctypes.create_string_buffer(size)
    if not api.GetFileVersionInfoW(str(file), 0, size, buffer):
        raise ctypes.WinError(ctypes.get_last_error())
    def query(name):
        pointer, length = ctypes.c_void_p(), wintypes.UINT()
        if not api.VerQueryValueW(buffer, name, ctypes.byref(pointer), ctypes.byref(length)):
            raise ValueError('PE_VERSIONINFO_FIELD: ' + name)
        return pointer, length.value
    pointer, size = query('\\')
    if size < 52:
        raise ValueError('PE_FIXED_VERSION_SIZE')
    fixed = struct.unpack('<13I', ctypes.string_at(pointer, 52))
    numbers = [int(n) for n in version.split('.')]
    encoded = (numbers[0] << 16 | numbers[1], numbers[2] << 16 | numbers[3])
    if fixed[0] != 0xfeef04bd or fixed[2:4] != encoded or fixed[4:6] != encoded or fixed[7] or fixed[9] != 1:
        raise ValueError('PE_FIXED_VERSION')
    values = {'CompanyName': 'AIMe', 'FileDescription': entry['description'], 'FileVersion': version,
              'InternalName': entry['internal_name'], 'OriginalFilename': Path(entry['path']).name,
              'ProductName': 'AIMe', 'ProductVersion': version, 'LegalCopyright': 'Copyright (c) 2026 AIMe'}
    for name, expected in values.items():
        pointer, length = query('\\StringFileInfo\\040904B0\\' + name)
        if ctypes.wstring_at(pointer, length).rstrip('\0') != expected:
            raise ValueError('PE_VERSIONINFO_VALUE: ' + name)
    return {'version': version, 'manifest_identity': entry['manifest_identity'], 'execution_level': 'asInvoker',
            'architecture': 'x64', 'subsystem': entry['subsystem'], 'icon_sizes': [16, 32, 48, 256], 'strings': values}


def verify_package(package, source_root=ROOT):
    policy = signing_policy(source_root)
    version = read(source_root / 'AIMe.json')['version'].removeprefix('v')
    parts = version.split('.')
    if not 2 <= len(parts) <= 4 or any(not n.isdigit() or int(n) > 65535 for n in parts):
        raise ValueError('PE_PRODUCT_VERSION')
    version = '.'.join(parts + ['0'] * (4 - len(parts)))
    sys.path.insert(0, str(ROOT / 'workspace/tools'))
    import RuntimeContext as context
    results = {}
    for entry in policy['first_party']:
        file = context.checked_absolute(package / entry['path'])
        pe_header(file, entry['subsystem'])
        results[entry['path']] = {'sha256': sha(file), **pe_resources(file, entry, version,
            source_root / 'workspace/resources/AIMe.ico')}
    return {'result': 'passed', 'policy_id': policy['policy_id'], 'files': results}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--package', type=Path, required=True)
    parser.add_argument('--source-root', type=Path, default=ROOT)
    args = parser.parse_args()
    print(json.dumps(verify_package(args.package, args.source_root), ensure_ascii=False))
