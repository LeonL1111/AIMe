"""Incremental build, immutable test snapshot and resumable private GitHub sync."""
from __future__ import annotations

import argparse
import base64
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time
import zipfile
import uuid
from datetime import datetime, timezone

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / 'build'
META = ROOT / 'AIMe.json'
CMAKE = Path('D:/VSBuildTools/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe')
NINJA = CMAKE.parents[2] / 'Ninja/ninja.exe'
VCVARS = Path('D:/VSBuildTools/VC/Auxiliary/Build/vcvars64.bat')
SEVENZIP = Path('D:/DevTools/7-Zip/7zr.exe')


def read(path):
    return json.loads(Path(path).read_text(encoding='utf-8-sig'))


def write(path, value):
    _, context = dev_paths('default')
    path = context.checked_absolute(path)
    context.require_unprotected(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary = path.with_name(path.name + '.' + uuid.uuid4().hex + '.tmp')
    try:
        with temporary.open('x', encoding='utf-8', newline='\n') as stream:
            stream.write(json.dumps(value, ensure_ascii=False, indent=2) + '\n')
        temporary.replace(path)
    finally:
        if temporary.exists():
            temporary.unlink()


def sha(path):
    with Path(path).open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def run(args, *, cwd=ROOT, env=None, log=None, timeout=None):
    args = [str(arg) for arg in args]
    if log:
        Path(log).parent.mkdir(parents=True, exist_ok=True)
        with Path(log).open('w', encoding='utf-8') as output:
            result = subprocess.run(args, cwd=cwd, env=env, stdout=output, stderr=subprocess.STDOUT, timeout=timeout)
        if result.returncode:
            raise RuntimeError(f'{Path(args[0]).name} failed ({result.returncode}); see {log}')
        return ''
    return subprocess.run(args, cwd=cwd, env=env, check=True, capture_output=True,
                          text=True, encoding='utf-8', errors='replace', timeout=timeout).stdout.strip()


def identifier(value):
    if not re.fullmatch(r'v[0-9]+(?:\.[0-9]+)*(?:-[A-Za-z0-9.-]+)?', value):
        raise ValueError('Invalid version; use v1.23 or v1.24-test1')
    return value


def package_name(app_version=None):
    return f'AIMe-{identifier(read(META)["version"] if app_version is None else app_version)}-win-x64'


def inventory(directory, *, include_bytecode=False):
    return {p.relative_to(directory).as_posix(): sha(p)
            for p in sorted(directory.rglob('*')) if p.is_file()
            and (include_bytecode or '__pycache__' not in p.parts and p.suffix != '.pyc')}


def build():
    return dev_build('affected')


def canonical(value):
    return json.dumps(value, ensure_ascii=False, sort_keys=True, separators=(',', ':')).encode('utf-8')


def signing_identity(initialize=False):
    """Explicit PKI initialization, or read-only validation of the pinned CNG key."""
    sys.path.insert(0, str(ROOT / 'tools'))
    from PeReleaseChecks import signing_policy
    signing_policy()
    powershell = shutil.which('pwsh')
    if not powershell:
        raise RuntimeError('SIGNING_POWERSHELL7_REQUIRED')
    try:
        result = json.loads(run([powershell, '-NoProfile', '-NonInteractive', '-File', ROOT / 'tools/SigningIdentity.ps1',
                                 '-Action', 'Initialize' if initialize else 'Check']))
    except subprocess.CalledProcessError as error:
        raise RuntimeError('SIGNING_IDENTITY: ' + error.stderr.strip()) from error
    if result.get('result') != 'passed':
        raise ValueError('SIGNING_IDENTITY_CHECK')
    return result


def python_producer():
    sys.path.insert(0, str(ROOT / 'tools'))
    from WorkerRuntime import source_manifest
    value = source_manifest()
    component = value['component_id']
    artifact = BUILD / 'metadata/benchmark/source-manifest.json'
    if not artifact.is_file() or read(artifact) != value:
        write(artifact, value)
    return {'component_id': component, 'artifact_sha256': sha(artifact), 'file': str(artifact)}


def candidate_copy(source, destination, expected=None, *, output_root):
    """Copy a checked original file into a fresh candidate tree."""
    _, context = dev_paths('default')
    source = context.checked_absolute(source)
    destination = context.checked_absolute(destination)
    context.require_unprotected(source)
    context.require_unprotected(destination)
    if not context.within(destination, context.checked_absolute(output_root)):
        raise ValueError('CANDIDATE_OUTPUT_BOUNDARY')
    digest = sha(source)
    if expected is not None and digest != expected:
        raise ValueError('CANDIDATE_SOURCE_HASH: ' + str(source))
    if destination.exists():
        if sha(destination) != digest:
            raise ValueError('CANDIDATE_FILENAME_COLLISION: ' + str(destination))
        return digest
    destination.parent.mkdir(parents=True, exist_ok=True)
    with destination.open('xb') as output, source.open('rb') as input_file:
        shutil.copyfileobj(input_file, output)
    if sha(destination) != digest or sha(source) != digest:
        raise ValueError('CANDIDATE_SOURCE_CHANGED: ' + str(source))
    return digest


def candidate_inputs(destination):
    """Freeze tracked/new project inputs and only the locked runtime members."""
    import importlib.util
    names = run(['git', 'ls-files', '--cached', '--others', '--exclude-standard', '--',
                 'AIMe.json', 'LICENSE', 'workspace', 'tools', 'shared/*.json',
                 'shared/third_party', 'shared/toolchain-licenses', 'docs/RELEASE_README.zh-CN.md', 'docs/signing']).splitlines()
    spec = importlib.util.spec_from_file_location('candidate_runtime_checks', ROOT / 'tools/RuntimeChecks.py')
    checks = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(checks)
    checks.ROOT = ROOT
    source_runtime = checks.verify(scope='source')
    locked = read(ROOT / 'shared/r2.lock.json')['files']
    files = {}
    for name in sorted(set(names)):
        if '__pycache__' in Path(name).parts or Path(name).suffix in ('.pyc', '.log', '.pdb', '.obj'):
            raise ValueError('CANDIDATE_SOURCE_INVENTORY: ' + name)
        files[name] = candidate_copy(ROOT / name, destination / name, output_root=destination)
    for name, record in locked.items():
        files[name] = candidate_copy(ROOT / name, destination / name, record['sha256'], output_root=destination)
        if (destination / name).stat().st_size != record['size']:
            raise ValueError('CANDIDATE_SOURCE_SIZE: ' + name)
    isolation = 'shared/runtime/r2/python/python314._pth'
    files[isolation] = candidate_copy(ROOT / 'workspace/benchmark/python314._pth', destination / isolation, output_root=destination)
    # The same member rules become strict after freezing; source bytecode is omitted.
    checks.ROOT = destination
    verification = checks.verify(scope='frozen')
    return {'files': files, 'omitted_generated_bytecode': source_runtime['generated_bytecode'],
            'runtime_check': verification}



def candidate_pe_dependencies(file, tools):
    dumpbin = Path(tools['tools']['msvc']['root']) / 'bin/Hostx64/x64/dumpbin.exe'
    result = run([dumpbin, '/nologo', '/headers', '/dependents', file],
                 env={**os.environ, 'VSLANG': '1033'})
    if not re.search(r'8664 machine \(x64\)', result, re.IGNORECASE):
        raise ValueError('CANDIDATE_PE_ARCHITECTURE: ' + str(file))
    return sorted({line.strip().lower() for line in result.splitlines()
                   if re.fullmatch(r'\s+[A-Za-z0-9_.-]+\.dll\s*', line, re.IGNORECASE)})


def candidate_dependencies(package, inputs, tools, supplier_files, dynamic_libraries, *, scan_root=None):
    """Close actual normal/delay imports plus the explicit EP/Input seeds."""
    lock = read(inputs / 'shared/r2.lock.json')
    native = {Path(record['path']).name.lower(): inputs / record['path']
              for record in lock['pe_files'] if '/python/' not in record['path']}
    crt = {p.name.lower(): p for folder in (tools['crt']['root'], tools['crt']['openmp_root'])
           for p in Path(folder).glob('*.dll')}
    seeds = {Path(name).name.lower() for name in dynamic_libraries}
    if not seeds <= set(native):
        raise ValueError('CANDIDATE_DYNAMIC_DEPENDENCY_MISSING')
    for name in seeds:
        file = native[name]
        target = package / 'core' / file.name
        supplier_files[target.relative_to(package).as_posix()] = candidate_copy(file, target,
            lock['files'][file.relative_to(inputs).as_posix()]['sha256'], output_root=package)
    system = set(('advapi32 bcrypt comctl32 comdlg32 crypt32 d3d9 d3d11 d3d12 dbghelp dwmapi dxgi '
                  'gdi32 imm32 iphlpapi kernel32 mf mfplat mfreadwrite mpr msvcrt netapi32 ntdll '
                  'ole32 oleaut32 powrprof propsys rpcrt4 setupapi shell32 shlwapi secur32 user32 '
                  'userenv uxtheme version winmm winspool ws2_32 wtsapi32 wsock32 dnsapi winhttp '
                  'wininet dwrite d2d1 dxcore dcomp d3dcompiler_47 normaliz ucrtbase '
                  'authz icuuc ncrypt uiautomationcore').split())
    external = {'nvcuda.dll', 'nvml.dll'}
    python = package / 'runtime/benchmark/python'
    queue = [p for p in (scan_root or package).rglob('*') if p.is_file() and p.suffix.lower() in ('.exe', '.dll', '.pyd')]
    inspected, edges = set(), {}
    while queue:
        file = queue.pop()
        if file in inspected:
            continue
        if len(inspected) >= 256:
            raise ValueError('CANDIDATE_PE_LIMIT')
        inspected.add(file)
        imports = candidate_pe_dependencies(file, tools)
        edges[file.relative_to(package).as_posix()] = imports
        for name in imports:
            if name.startswith(('api-ms-win-', 'ext-ms-win-')) or name in external or name[:-4] in system:
                continue
            candidates = [file.parent / name]
            if file.is_relative_to(python):
                candidates += [python / name, python / 'DLLs' / name]
            elif file.is_relative_to(package / 'core'):
                candidates += [package / 'core' / name]
            else:
                candidates += [package / name]
            # Windows file names are case insensitive; Path resolves on Windows.
            dependency = next((p for p in candidates if p.is_file()), None)
            if dependency is None:
                source = crt.get(name) or (native.get(name) if file.is_relative_to(package / 'core') else None)
                if source is None:
                    raise ValueError('CANDIDATE_DEPENDENCY_MISSING: ' + file.name + ' -> ' + name)
                root = python if file.is_relative_to(python) else package / 'core' if file.is_relative_to(package / 'core') else package
                dependency = root / source.name
                supplier_files[dependency.relative_to(package).as_posix()] = candidate_copy(source, dependency, output_root=package)
            queue.append(dependency)
    return {'pe_files': len(inspected), 'imports_and_delay_imports': edges,
            'system_dlls': sorted(system), 'driver_dlls': sorted(external),
            'explicit_dynamic_loads': sorted(native[name].name for name in seeds)}


def candidate_licenses(package, inputs, tools, supplier_files):
    _, context = dev_paths('default')
    runtime = read(inputs / 'shared/r2.lock.json')
    dependencies = read(inputs / 'shared/native-dependencies.lock.json')
    records = []
    for record in runtime['components']:
        context._identifier(record['id'])
        licenses = []
        for name in record['licenses']:
            target = package / 'licenses' / record['id'] / Path(name).name
            candidate_copy(context._child(inputs, name), target, output_root=package)
            licenses.append(target.relative_to(package).as_posix())
        original_names = {Path(name).name for name in runtime['files']
                          if 'root' in record and name.startswith(record['root'] + '/')}
        records.append({key: record[key] for key in ('id', 'version', 'upstream', 'source_commit', 'license_note') if key in record}
                       | {'licenses': licenses, 'files': sorted(name for name in supplier_files if Path(name).name in original_names)})
    for record in dependencies['components']:
        context._identifier(record['name'])
        licenses = []
        for name in record['license_files']:
            target = package / 'licenses' / record['name'] / name
            candidate_copy(context._child(context._child(inputs, record['path']), name), target, output_root=package)
            licenses.append(target.relative_to(package).as_posix())
        records.append({'id': record['name'], 'version': record['version'], 'upstream': record['url'],
                        'source_commit': record['source_commit'], 'source_sha256': record['archive_sha256'], 'licenses': licenses,
                        'linked_into': ['AIMe.exe', 'core/AIMeCore.exe'] if record['name'] == 'spdlog' else ['AIMe.exe']})
    for folder in ('qt', 'msvc'):
        for file in (inputs / 'shared/toolchain-licenses' / folder).rglob('*'):
            if file.is_file():
                candidate_copy(file, package / 'licenses' / folder / file.name, output_root=package)
    qt = tools['tools']['qt']
    for file in (Path(qt['root']) / 'sbom').rglob('*'):
        if file.is_file():
            candidate_copy(file, package / 'licenses/qt/sbom' / file.relative_to(Path(qt['root']) / 'sbom'), output_root=package)
    qt_sources = [{key: item[key] for key in ('module', 'url', 'filename', 'sha256') if key in item}
                  for item in tools['qt_archives'] if 'source' in item['local_path']]
    records += [{'id': 'qt', 'version': qt['version'], 'upstream': qt['repository'],
                 'source_archives': qt_sources, 'licenses': ['licenses/qt/' + Path(name).name for name in qt['license_materials']],
                 'linkage': 'dynamic; replacement of Qt DLLs/plugins is permitted; modified environments require separate validation'},
                {'id': 'msvc-crt', 'version': tools['crt']['version'], 'upstream': tools['crt']['redistribution_source'],
                 'licenses': tools['crt']['license_sources']}]
    for source, name in [('LICENSE', 'maintenance-MIT.txt'), ('workspace/LICENSE', 'application-PolyForm-Noncommercial.txt'),
                         ('workspace/deps/nlohmann_json/LICENSE.MIT', 'nlohmann-json-MIT.txt')]:
        candidate_copy(inputs / source, package / 'licenses' / name, output_root=package)
    candidate_copy(inputs / 'shared/third_party/CLI11/LICENSE', package / 'licenses/CLI11/LICENSE', output_root=package)
    candidate_copy(inputs / dependencies['bundled_fmt']['path'] / 'format.h', package / 'licenses/fmt/format.h', output_root=package)
    records += [{'id': 'CLI11', 'version': re.search(r'#define CLI11_VERSION "([^"]+)"',
                 (inputs / 'shared/third_party/CLI11/include/CLI/Version.hpp').read_text(encoding='utf-8')).group(1),
                 'upstream': 'https://github.com/CLIUtils/CLI11', 'licenses': ['licenses/CLI11/LICENSE'], 'linked_into': ['core/AIMeCore.exe']},
                {'id': 'fmt', 'version': dependencies['bundled_fmt']['version'],
                 'upstream': 'https://github.com/fmtlib/fmt', 'licenses': ['licenses/fmt/format.h'],
                 'linked_into': ['AIMe.exe', 'core/AIMeCore.exe']}]
    json_header = (inputs / 'workspace/deps/nlohmann_json/single_include/nlohmann/json.hpp').read_text(encoding='utf-8')
    json_version = '.'.join(re.search(r'#define NLOHMANN_JSON_VERSION_' + part + r'\s+(\d+)', json_header).group(1)
                            for part in ('MAJOR', 'MINOR', 'PATCH'))
    records.append({'id': 'nlohmann-json', 'version': json_version, 'upstream': 'https://github.com/nlohmann/json',
                    'licenses': ['licenses/nlohmann-json-MIT.txt'], 'linked_into': ['AIMe.exe', 'core/AIMeCore.exe']})
    signatures = {Path(x['path']).name.lower(): x['signature_status'] for x in runtime['pe_files']}
    powershell = Path(os.environ['SystemRoot']) / 'System32/WindowsPowerShell/v1.0/powershell.exe'
    script = ("$ErrorActionPreference='Stop'; [Console]::OutputEncoding=[System.Text.UTF8Encoding]::new($false); "
              "Import-Module (Join-Path $PSHOME 'Modules/Microsoft.PowerShell.Security/Microsoft.PowerShell.Security.psd1'); "
              "ConvertTo-Json -Compress -InputObject @(Get-ChildItem -LiteralPath '" + str(package).replace("'", "''") + "' -Recurse -File | "
              "Where-Object { $_.Extension -in '.exe','.dll','.pyd' } | ForEach-Object { "
              "$s=Get-AuthenticodeSignature -LiteralPath $_.FullName; "
              "[pscustomobject]@{file=$_.FullName;status=$s.Status.ToString()} })")
    signature_environment = dict(os.environ)
    signature_environment.pop('PSModulePath', None)
    actual_signatures = {Path(item['file']).relative_to(package).as_posix(): item['status']
                         for item in json.loads(run([powershell, '-NoProfile', '-NonInteractive', '-Command', script],
                                                    env=signature_environment))}
    write(package / 'licenses/provenance.json', {'components': records,
        'supplier_files': {name: {'sha256': digest, 'original_signature_status': actual_signatures.get(name,
                                signatures.get(Path(name).name.lower(), 'not a PE file'))}
                           for name, digest in sorted(supplier_files.items())}})
    (package / 'licenses/THIRD_PARTY_NOTICES.md').write_text(
        '# AIMe ' + identifier(read(inputs / 'AIMe.json')['version']) + ' 组件许可\n\n应用采用 PolyForm Noncommercial 1.0.0；维护工具根目录采用 MIT。'
        '供应商与静态依赖分别遵循原文许可。\n\n'
        '组件版本、公开来源、原始签名状态、载荷 SHA-256 和对应源码信息见 [provenance.json](provenance.json)。'
        'Qt 使用动态 LGPL 模块，允许替换动态库；对应版本源码公开下载地址与摘要随组件记录提供。'
        '原始 Qt 第三方 SBOM 位于 qt/sbom。\n\n'
        'NVIDIA SLA 及模型 AGPL 原文仅提供来源材料；分发许可和 Benchmark 外部披露条件须通过发布门禁。\n', encoding='utf-8', newline='\n')


def candidate_members(package, runtime_lock):
    """Inspect the full inventory, preserving locked public Python fixtures."""
    _, context = dev_paths('default')
    for file in package.rglob('*'):
        context.checked_absolute(file)
    members = inventory(package, include_bytecode=True)
    forbidden = []
    for name in members:
        path = Path(name)
        suffix = path.suffix.lower()
        private_python = name.startswith('runtime/benchmark/python/')
        if (suffix in ('.pyc', '.key', '.pfx', '.p12') or '__pycache__' in path.parts
                or path.name in ('AIMe.json', 'CMakeCache.txt', 'MISSION_CONTROL.md', 'Qt6Test.dll')
                or any(part in ('dev-data', '.git') for part in path.parts)
                or not private_python and suffix in ('.pdb', '.obj', '.lib', '.cmd', '.ps1', '.pem')):
            forbidden.append(name)
        if private_python and suffix == '.pem':
            raw = (package / name).read_bytes()
            if b'PRIVATE KEY' not in raw:
                continue
            source = 'shared/runtime/r2/python/' + name.removeprefix('runtime/benchmark/python/')
            # The upstream negative fixture contains two malformed, non-base64
            # key blocks. Keep its exact locked bytes; valid keys always fail.
            blocks = list(re.finditer(rb'-----BEGIN ([A-Z ]*PRIVATE KEY)-----\s*(.*?)\s*-----END \1-----', raw, re.DOTALL))
            malformed = 0
            for block in blocks:
                try:
                    base64.b64decode(re.sub(rb'\s+', b'', block.group(2)), validate=True)
                except ValueError:
                    malformed += 1
            if (path.name != 'badkey.pem' or len(blocks) != 2 or malformed != 2
                    or source not in runtime_lock['files'] or members[name] != runtime_lock['files'][source]['sha256']):
                forbidden.append(name)
    if forbidden:
        raise ValueError('CANDIDATE_FORBIDDEN_MEMBERS: ' + ', '.join(sorted(set(forbidden))))
    return members


def release_candidate(candidate_id=None):
    """R01–R06: form a fresh, complete unsigned internal candidate payload."""
    sys.path.insert(0, str(ROOT / 'tools'))
    import WorkerRuntime as worker
    import ToolchainChecks
    import DependencyChecks
    candidate_id = candidate_id or 'candidate-' + uuid.uuid4().hex
    if not re.fullmatch(r'[A-Za-z0-9][A-Za-z0-9._-]{0,63}', candidate_id):
        raise ValueError('CANDIDATE_ID')
    _, context = dev_paths('default')
    context._identifier(candidate_id)
    inputs = context.checked_absolute(BUILD / 'release-inputs' / candidate_id)
    tree = context.checked_absolute(BUILD / 'full-release' / candidate_id)
    staging = context.checked_absolute(BUILD / 'staging' / candidate_id)
    evidence = context.checked_absolute(BUILD / 'verification' / candidate_id)
    for path in (inputs, tree, staging, evidence):
        context.require_unprotected(path)
        if path.exists():
            raise ValueError('CANDIDATE_ALREADY_EXISTS: ' + str(path))
    state = {'candidate_id': candidate_id, 'status': 'in-progress', 'steps': {},
             'source_commit': run(['git', 'rev-parse', 'HEAD'])}
    evidence.mkdir(parents=True)
    def checkpoint(step, result):
        state['steps'][step] = result
        write(evidence / 'candidate-state.json', state)
    try:
        checkpoint('preflight', {'toolchain': ToolchainChecks.verify(True), 'native': DependencyChecks.verify(),
                                 'signing_identity': signing_identity()})
        frozen = candidate_inputs(inputs)
        if (read(inputs / 'docs/signing/development-identity.json') !=
                state['steps']['preflight']['signing_identity']['identity']):
            raise ValueError('CANDIDATE_SIGNING_IDENTITY_CHANGED')
        if sha(inputs / 'docs/signing/development.cer') != read(inputs / 'docs/signing/development-identity.json')['certificate_der_sha256']:
            raise ValueError('CANDIDATE_SIGNING_CER')
        tools = read(inputs / 'shared/toolchain.lock.json')
        producer = worker.source_manifest(inputs / 'workspace')
        import importlib.util
        spec = importlib.util.spec_from_file_location('candidate_benchmark_contracts', inputs / 'workspace/benchmark/BenchmarkContracts.py')
        contracts = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(contracts)
        contracts.load_registry(inputs / 'workspace/benchmark/contracts')
        environment = dict(os.environ, AIME_CANDIDATE_ID=candidate_id)
        preset = read(inputs / 'workspace/CMakePresets.json')['configurePresets'][0]
        environment.update({key: value.replace('$penv{PATH}', os.environ.get('PATH', ''))
                            for key, value in preset['environment'].items()})
        run([CMAKE, '--preset', 'full-release', '-B', tree,
             '-DAIME_RELEASE_WORKSPACE_ROOT=' + str(ROOT)], cwd=inputs / 'workspace', env=environment,
            log=evidence / 'configure.log')
        owner = read(inputs / 'AIMe.json')
        contract = read(inputs / 'workspace/contracts/MODEL_CONTRACT.json')
        snapshot = {'components': {role: sha(tree / 'metadata' / (role + '.inputs.json')) for role in ('desktop', 'core')}
                    | {'benchmark': producer['component_id']},
                    'contracts': {'model': sha(inputs / 'workspace/contracts/MODEL_CONTRACT.json'),
                                  'parameters': sha(inputs / 'workspace/contracts/TRACKING_PARAMETERS.json'),
                                  'settings': sha(inputs / 'workspace/defaults/settings.template.json')},
                    'runtime_lock_sha256': sha(inputs / 'shared/r2.lock.json'),
                    'model_sha256': sha(inputs / contract['model_path'])}
        build_id = hashlib.sha256(canonical(snapshot)).hexdigest()
        checkpoint('R01', {**frozen, 'build_snapshot': snapshot, 'build_id': build_id,
                           'release_id': owner['version'] + '-b' + build_id[:16]})
        run([CMAKE, '--build', tree, '--target', 'AIMeDesktop', 'AIMeCore', '--parallel', '6'],
            env=environment, log=evidence / 'build.log')
        for name, expected in frozen['files'].items():
            if sha(inputs / name) != expected:
                raise ValueError('CANDIDATE_FROZEN_INPUT_CHANGED: ' + name)
        records = {role: read(tree / 'bin' / role / (target + '.build.json'))
                   for role, target in [('desktop', 'AIMeDesktop'), ('core', 'AIMeCore')]}
        if any(records[role]['component_id'] != snapshot['components'][role] for role in records):
            raise ValueError('CANDIDATE_ADOPTED_COMPONENT_CHANGED')
        checkpoint('R02', {'components': records, 'source_verified': True})
        package = staging / package_name()
        package.mkdir(parents=True)
        run([CMAKE, '--install', tree, '--prefix', package, '--component', 'Runtime'], log=evidence / 'install.log')
        if set(inventory(package)) != {'AIMe.exe', 'core/AIMeCore.exe'}:
            raise ValueError('CANDIDATE_INSTALL_INVENTORY')
        for role, filename in [('desktop', 'AIMe.exe'), ('core', 'core/AIMeCore.exe')]:
            if sha(package / filename) != records[role]['artifact_sha256']:
                raise ValueError('CANDIDATE_INSTALLED_ARTIFACT_HASH')
        from PeReleaseChecks import verify_package
        checkpoint('R03', {'files': inventory(package), 'pe_resources': verify_package(package, inputs)})
        generated = (tree / 'generated/GeneratedInferenceInputs.hpp').read_text(encoding='utf-8')
        adopted = re.search(r'libraries = R"aime\((.*?)\)aime";', generated, re.DOTALL)
        if adopted is None:
            raise ValueError('CANDIDATE_DYNAMIC_INPUTS')
        dynamic_libraries = [record['path'] for record in json.loads(adopted.group(1)).values()]
        dynamic_libraries.append('IbInputSimulator.dll')
        suppliers = {}
        checkpoint('R04', candidate_dependencies(package, inputs, tools, suppliers, dynamic_libraries,
                                                 scan_root=package / 'core'))
        qt = Path(tools['tools']['qt']['root'])
        run([qt / 'bin/windeployqt.exe', *tools['tools']['qt']['deploy_options'], '--dir', package,
             package / 'AIMe.exe'], log=evidence / 'qt-deploy.log')
        for name in inventory(package):
            if name in ('AIMe.exe', 'core/AIMeCore.exe') or name in suppliers:
                continue
            origin = runtime_origin(name, tools)
            if origin is not None and sha(origin) != sha(package / name):
                raise ValueError('CANDIDATE_QT_SUPPLIER_CHANGED: ' + name)
            suppliers[name] = sha(package / name)
        (package / 'qt.conf').write_text('[Paths]\nPrefix=.\nPlugins=.\nTranslations=translations\n', encoding='utf-8', newline='\n')
        checkpoint('R05', {'deploy_options': tools['tools']['qt']['deploy_options'], 'files': dict(suppliers)})
        runtime = read(inputs / 'shared/r2.lock.json')
        for name, entry in runtime['files'].items():
            if name.startswith('shared/runtime/r2/python/'):
                target = package / 'runtime/benchmark/python' / name.removeprefix('shared/runtime/r2/python/')
                suppliers[target.relative_to(package).as_posix()] = candidate_copy(inputs / name, target, entry['sha256'], output_root=package)
        candidate_copy(inputs / 'workspace/benchmark/python314._pth', package / 'runtime/benchmark/python/python314._pth', output_root=package)
        model = contract['model_path'].removeprefix('shared/')
        suppliers[model] = candidate_copy(inputs / contract['model_path'], package / model, snapshot['model_sha256'], output_root=package)
        closure = candidate_dependencies(package, inputs, tools, suppliers, dynamic_libraries)
        for directory in ('contracts', 'defaults'):
            for file in (tree / directory).rglob('*'):
                if file.is_file():
                    candidate_copy(file, package / directory / file.relative_to(tree / directory), output_root=package)
        artifact = package / 'tools/benchmark/source-manifest.json'
        write(artifact, producer)
        worker.freeze_payload(package / 'tools/benchmark/payload', artifact, source_root=inputs / 'workspace')
        candidate_licenses(package, inputs, tools, suppliers)
        from PeReleaseChecks import signing_policy
        policy = signing_policy(inputs)
        for source, destination in [('shared/signing-policy.json', 'signing-policy.json'),
                                    ('docs/signing/development-identity.json', 'development-identity.json'),
                                    ('docs/signing/development.cer', 'development.cer'),
                                    ('docs/signing/README.zh-CN.md', 'README.zh-CN.md')]:
            candidate_copy(inputs / source, package / 'licenses/signing' / destination, output_root=package)
        identity = read(inputs / 'docs/signing/development-identity.json')
        manifest = {'layout_schema': 'aime.v2.package.v1', 'application_id': owner['application_id'],
                    'app_version': owner['version'], 'runtime_id': owner['runtime'], 'workspace_id': owner['workspace_id'],
                    'candidate_id': candidate_id, 'release_id': state['steps']['R01']['release_id'],
                    'build_id': build_id, 'build_snapshot': snapshot,
                    'components': {role: {'component_id': snapshot['components'][role],
                                         'artifact_sha256': sha(package / name), 'path': name}
                                   for role, name in [('desktop', 'AIMe.exe'), ('core', 'core/AIMeCore.exe'),
                                                      ('benchmark', 'tools/benchmark/source-manifest.json')]},
                    'paths': {'core_exe': 'core/AIMeCore.exe', 'runtime_root': 'runtime/benchmark',
                              'model_file': model, 'contracts_dir': 'contracts'},
                    'dependency_locks': {name: sha(inputs / 'shared' / name) for name in
                                         ('r2.lock.json', 'toolchain.lock.json', 'native-dependencies.lock.json')},
                    'benchmark_registry': read(inputs / 'workspace/benchmark/contracts/registry.json'),
                    'provenance': 'licenses/provenance.json', 'distribution_status': 'unsigned-internal-candidate',
                    'signature_policy_id': policy['policy_id'],
                    'signing_identity': {'policy': 'licenses/signing/signing-policy.json',
                        'public_certificate': 'licenses/signing/development.cer',
                        'certificate_der_sha256': identity['certificate_der_sha256'],
                        'subject_public_key_info_sha256': identity['subject_public_key_info_sha256']}}
        write(package / 'release.json', manifest)
        candidate_copy(inputs / 'docs/RELEASE_README.zh-CN.md', package / 'README.zh-CN.md', output_root=package)
        for name, digest in suppliers.items():
            if sha(package / name) != digest:
                raise ValueError('CANDIDATE_SUPPLIER_CHANGED: ' + name)
        for role in ('desktop', 'core'):
            if manifest['components'][role]['artifact_sha256'] != records[role]['artifact_sha256']:
                raise ValueError('CANDIDATE_FIRST_PARTY_CHANGED')
        members = candidate_members(package, runtime)
        checkpoint('R06', {'files': len(members), 'supplier_files': len(suppliers), 'complete_dependency_closure': closure,
                           'toolchain_recheck': ToolchainChecks.verify(True),
                           'inventory_sha256': hashlib.sha256(canonical(members)).hexdigest()})
        state.update(status='payload-ready', package=str(package), next_step='R07')
        write(evidence / 'candidate-state.json', state)
        return {key: state[key] for key in ('candidate_id', 'status', 'package', 'next_step')}
    except (OSError, ValueError, RuntimeError, subprocess.SubprocessError) as error:
        state.update(status='failed', error=str(error))
        write(evidence / 'candidate-state.json', state)
        raise


def signature_check(file, identity_path, *, source_root=ROOT, powershell=None):
    """Check Windows' file digest, then the pinned CMS/RFC3161 signatures."""
    import ctypes
    from ctypes import wintypes
    _, context = dev_paths('default')
    sys.path.insert(0, str(ROOT / 'workspace/benchmark'))
    # Reuse the existing Windows SDK ABI used for NVIDIA tool verification.
    from WorkerControl import Guid, TrustFile, TrustData
    file = context.checked_absolute(file)
    identity_path = context.checked_absolute(identity_path)
    context.require_unprotected(file)
    trust = ctypes.WinDLL(str(Path(os.environ['SystemRoot']) / 'System32/wintrust.dll'), use_last_error=True)
    trust.WinVerifyTrust.argtypes = [wintypes.HWND, ctypes.POINTER(Guid), ctypes.POINTER(TrustData)]
    trust.WinVerifyTrust.restype = wintypes.LONG
    action = Guid.from_buffer_copy(uuid.UUID('00aac56b-cd44-11d0-8cc2-00c04fc295ee').bytes_le)
    subject = TrustFile(ctypes.sizeof(TrustFile), str(file), None, None)
    data = TrustData()
    data.size, data.ui, data.choice, data.action = ctypes.sizeof(TrustData), 2, 1, 1
    data.file, data.flags = ctypes.pointer(subject), 0x1000
    try:
        status = trust.WinVerifyTrust(None, ctypes.byref(action), ctypes.byref(data)) & 0xffffffff
    finally:
        data.action = 2
        trust.WinVerifyTrust(None, ctypes.byref(action), ctypes.byref(data))
    if status not in (0, 0x800b0109):
        raise ValueError(f'SIGNATURE_WINDOWS_STATUS: 0x{status:08X}')
    powershell = powershell or shutil.which('pwsh')
    if not powershell:
        raise RuntimeError('SIGNING_POWERSHELL7_REQUIRED')
    try:
        result = json.loads(run([powershell, '-NoProfile', '-NonInteractive', '-File',
            source_root / 'tools/SignatureChecks.ps1', '-FilePath', file, '-IdentityPath', identity_path], timeout=90))
    except subprocess.CalledProcessError as error:
        raise ValueError('SIGNATURE_CHECK: ' + error.stderr.strip()) from error
    if result.get('result') != 'passed' or result.get('file_sha256') != sha(file):
        raise ValueError('SIGNATURE_CHECK_RESULT')
    return {**result, 'windows_status': f'0x{status:08X}'}


def signing_tool(source_root):
    lock = read(source_root / 'shared/toolchain.lock.json')
    tool = Path(lock['tools']['windows_sdk']['signtool'])
    records = [entry for entry in lock['pe_metadata'] if Path(entry['path']) == tool]
    if len(records) != 1 or not tool.is_absolute() or not tool.is_file() or sha(tool) != records[0]['sha256']:
        raise ValueError('SIGNATURE_TOOL_LOCK')
    return tool


def signed_inventory(original, package, first_party, runtime):
    members = candidate_members(package, runtime)
    if set(members) != set(original):
        raise ValueError('SIGNATURE_MEMBER_SET_CHANGED')
    allowed = set(first_party) | {'release.json'}
    changed = [name for name in members if name not in allowed and members[name] != original[name]]
    if changed:
        raise ValueError('SIGNATURE_SUPPLIER_OR_PAYLOAD_CHANGED: ' + ', '.join(changed))
    return members


def sign_candidate(candidate_id):
    """R07/R08: sign an independent payload for subsequent sealing and local acceptance."""
    sys.path.insert(0, str(ROOT / 'tools'))
    from PeReleaseChecks import signing_policy, verify_package
    _, context = dev_paths('default')
    context._identifier(candidate_id)
    inputs = context.checked_absolute(BUILD / 'release-inputs' / candidate_id)
    evidence = context.checked_absolute(BUILD / 'verification' / candidate_id)
    state_file = evidence / 'candidate-state.json'
    state = context.read_json(state_file)
    unsigned = context.checked_absolute(BUILD / 'staging' / candidate_id / package_name())
    if (state.get('candidate_id') != candidate_id or state.get('status') != 'payload-ready'
            or state.get('next_step') != 'R07' or Path(state['package']) != unsigned):
        raise ValueError('SIGNATURE_CANDIDATE_STATE')
    private = context.checked_absolute(evidence / 'signing')
    package = context.checked_absolute(BUILD / 'staging' / candidate_id / 'signed' / package_name())
    for path in (private, package):
        context.require_unprotected(path)
        if path.exists():
            raise ValueError('SIGNATURE_ALREADY_ATTEMPTED')
    runtime = read(inputs / 'shared/r2.lock.json')
    original = candidate_members(unsigned, runtime)
    if hashlib.sha256(canonical(original)).hexdigest() != state['steps']['R06']['inventory_sha256']:
        raise ValueError('SIGNATURE_UNSIGNED_PAYLOAD_CHANGED')
    for name, digest in state['steps']['R01']['files'].items():
        if sha(inputs / name) != digest:
            raise ValueError('SIGNATURE_FROZEN_INPUT_CHANGED: ' + name)
    policy = signing_policy(inputs)
    identity = signing_identity()['identity']
    if identity != read(unsigned / policy['public_identity']):
        raise ValueError('SIGNATURE_IDENTITY_CHANGED')
    if (read(unsigned / 'licenses/signing/signing-policy.json') != policy
            or sha(unsigned / policy['public_certificate']) != identity['certificate_der_sha256']):
        raise ValueError('SIGNATURE_PUBLIC_POLICY_CHANGED')
    tool = signing_tool(inputs)
    verify_package(unsigned, inputs)
    metadata = read(unsigned / 'release.json')
    first_party = {entry['path']: entry['role'] for entry in policy['first_party']}
    if (metadata.get('distribution_status') != 'unsigned-internal-candidate'
            or metadata.get('candidate_id') != candidate_id
            or any(metadata['components'][role]['path'] != name or
                   metadata['components'][role]['artifact_sha256'] != original[name] for name, role in first_party.items())):
        raise ValueError('SIGNATURE_UNSIGNED_METADATA')
    suppliers = read(unsigned / 'licenses/provenance.json')['supplier_files']
    if (set(suppliers) & set(first_party) or not set(suppliers) <= set(original)
            or any(original[name] != entry['sha256'] for name, entry in suppliers.items())):
        raise ValueError('SIGNATURE_SUPPLIER_PROVENANCE')
    private.mkdir()
    result = {'candidate_id': candidate_id, 'status': 'in-progress', 'unsigned_package': str(unsigned),
              'signed_package': str(package), 'signtool': str(tool), 'signtool_sha256': sha(tool), 'files': {}}
    def checkpoint():
        write(private / 'result.json', result)
        write(state_file, state)
    checkpoint()
    try:
        python = ROOT / 'shared/runtime/r2/python/python.exe'
        run([python, '-I', '-B', '-X', 'utf8', ROOT / 'workspace/tests/CandidateRuntimeChecks.py',
             '--package', unsigned], log=private / 'R07-runtime.log', timeout=180)
        if candidate_members(unsigned, runtime) != original:
            raise ValueError('SIGNATURE_UNSIGNED_PAYLOAD_CHANGED')
        state['steps']['R07'] = {'result': 'passed', 'log': str(private / 'R07-runtime.log'),
                                'inventory_sha256': state['steps']['R06']['inventory_sha256']}
        for name, digest in original.items():
            candidate_copy(unsigned / name, package / name, digest, output_root=package)
        for name, role in first_party.items():
            attempts = []
            for attempt in range(1, 4):
                file = private / f'{role}-attempt-{attempt}.exe'
                candidate_copy(unsigned / name, file, original[name], output_root=private)
                log = private / f'{role}-attempt-{attempt}.log'
                try:
                    run([tool, 'sign', '/v', '/fd', 'SHA256', '/sha1', identity['thumbprint'], '/s', 'My',
                         '/tr', policy['timestamp_url'], '/td', 'SHA256', file], log=log, timeout=90)
                except (RuntimeError, subprocess.TimeoutExpired) as error:
                    attempts.append({'attempt': attempt, 'result': 'failed', 'error': str(error), 'log': str(log)})
                    result['files'][name] = {'attempts': attempts}
                    checkpoint()
                    if attempt == 3:
                        raise RuntimeError('SIGNATURE_TIMESTAMP_ATTEMPTS_EXHAUSTED: ' + name) from error
                    continue
                checks = signature_check(file, package / policy['public_identity'], source_root=inputs)
                file.replace(package / name)
                attempts.append({'attempt': attempt, 'result': 'passed', 'log': str(log)})
                result['files'][name] = {'checks': checks, 'unsigned_sha256': original[name], 'attempts': attempts}
                metadata['components'][role]['artifact_sha256'] = checks['file_sha256']
                checkpoint()
                break
        metadata['distribution_status'] = 'signed-development-candidate'
        write(package / 'release.json', metadata)
        members = signed_inventory(original, package, first_party, runtime)
        verify_package(package, inputs)
        run([python, '-I', '-B', '-X', 'utf8', ROOT / 'workspace/tests/CandidateRuntimeChecks.py',
             '--package', package], log=private / 'signed-runtime.log', timeout=180)
        if signed_inventory(original, package, first_party, runtime) != members:
            raise ValueError('SIGNATURE_SIGNED_PAYLOAD_CHANGED')
        if candidate_members(unsigned, runtime) != original:
            raise ValueError('SIGNATURE_UNSIGNED_PAYLOAD_CHANGED')
        result.update(status='signed-candidate-ready', runtime_result='passed',
                      suppliers_unchanged=len(suppliers), inventory_sha256=hashlib.sha256(canonical(members)).hexdigest(),
                      release_metadata_sha256=members['release.json'], next_step='signed-zip')
        state['steps']['R08'] = dict(result)
        state.update(status=result['status'], next_step='signed-zip')
        checkpoint()
        return result
    except (OSError, ValueError, RuntimeError, subprocess.SubprocessError) as error:
        result.update(status='failed', error=str(error))
        state.update(status='failed', next_step='R08', error=str(error))
        checkpoint()
        raise


def internal_archive_members(archive, *, distribution_status='unsigned-internal-candidate', app_version=None):
    """Validate every ZIP64 member before any extraction or execution."""
    _, context = dev_paths('default')
    if distribution_status not in ('unsigned-internal-candidate', 'signed-development-candidate'):
        raise ValueError('ZIP_DISTRIBUTION_STATUS')
    root = package_name(app_version) + '/'
    members, total = {}, 0
    with zipfile.ZipFile(archive) as bundle:
        entries = bundle.infolist()
        if not 1 <= len(entries) <= 10000:
            raise ValueError('INTERNAL_ZIP_MEMBER_LIMIT')
        seen = set()
        for item in entries:
            name = item.orig_filename
            if not name.startswith(root) or chr(92) in name or item.is_dir() or item.flag_bits & 1:
                raise ValueError('INTERNAL_ZIP_MEMBER_PATH')
            relative = name[len(root):]
            context._child(ROOT / 'build/zip-member-boundary', relative)
            if relative.casefold() in seen:
                raise ValueError('INTERNAL_ZIP_DUPLICATE')
            seen.add(relative.casefold())
            mode = item.external_attr >> 16
            if mode & 0o170000 not in (0, 0o100000):
                raise ValueError('INTERNAL_ZIP_LINK')
            total += item.file_size
            if item.file_size > 1024**3 or total > 4 * 1024**3:
                raise ValueError('INTERNAL_ZIP_SIZE_LIMIT')
            members[relative] = item
        if 'SHA256SUMS.json' not in members:
            raise ValueError('INTERNAL_ZIP_HASH_MANIFEST')
        hash_member = members['SHA256SUMS.json']
        if hash_member.file_size > 4 * 1024**2:
            raise ValueError('INTERNAL_ZIP_HASH_MANIFEST_SIZE')
        try:
            manifest = json.loads(bundle.read(hash_member).decode('utf-8'), object_pairs_hook=context._pairs,
                                  parse_constant=lambda _: context.fail('CTX_JSON_INVALID'))
            context._json_values(manifest)
        except (UnicodeError, json.JSONDecodeError, RecursionError) as error:
            raise ValueError('INTERNAL_ZIP_HASH_MANIFEST') from error
        if not isinstance(manifest, dict):
            raise ValueError('INTERNAL_ZIP_HASH_MANIFEST')
        if (set(manifest) != {'schema', 'distribution_status', 'files'}
                or manifest['schema'] != 'aime.v2.hash-manifest.v1'
                or manifest['distribution_status'] != distribution_status
                or not isinstance(manifest['files'], dict)
                or set(manifest['files']) != set(members) - {'SHA256SUMS.json'}):
            raise ValueError('INTERNAL_ZIP_HASH_MANIFEST')
        for name, record in manifest['files'].items():
            item = members[name]
            if (not isinstance(record, dict) or set(record) != {'size', 'sha256'}
                    or type(record['size']) is not int or record['size'] != item.file_size
                    or not isinstance(record['sha256'], str) or not re.fullmatch('[0-9a-f]{64}', record['sha256'])):
                raise ValueError('INTERNAL_ZIP_HASH_RECORD')
            with bundle.open(item) as stream:
                if hashlib.file_digest(stream, 'sha256').hexdigest() != record['sha256']:
                    raise ValueError('INTERNAL_ZIP_HASH_MISMATCH: ' + name)
    return manifest


def extract_internal_archive(archive, destination, *, distribution_status='unsigned-internal-candidate', app_version=None):
    """Extract a verified single-root archive into a new isolated directory."""
    manifest = internal_archive_members(archive, distribution_status=distribution_status, app_version=app_version)
    _, context = dev_paths('default')
    destination = context.checked_absolute(destination)
    context.require_unprotected(destination)
    if destination.exists():
        raise ValueError('INTERNAL_ZIP_DESTINATION_EXISTS')
    destination.mkdir(parents=True)
    with zipfile.ZipFile(archive) as bundle:
        for item in bundle.infolist():
            target = context._child(destination, item.filename)
            target.parent.mkdir(parents=True, exist_ok=True)
            with bundle.open(item) as source, target.open('xb') as output:
                shutil.copyfileobj(source, output)
    package = destination / package_name(app_version)
    expected = {name: record['sha256'] for name, record in manifest['files'].items()}
    actual = inventory(package, include_bytecode=True)
    actual.pop('SHA256SUMS.json')
    if actual != expected:
        raise ValueError('INTERNAL_ZIP_EXTRACTED_HASH')
    return package


def release_layout(members):
    if any(Path(name).parts[0] not in ('core', 'runtime', 'tools', 'models', 'contracts', 'defaults', 'licenses',
            'platforms', 'styles', 'imageformats', 'tls', 'translations', 'iconengines', 'networkinformation', 'generic')
            and name not in ('AIMe.exe', 'release.json', 'README.zh-CN.md', 'qt.conf')
            and not (len(Path(name).parts) == 1 and Path(name).suffix.lower() == '.dll') for name in members):
        raise ValueError('INTERNAL_ZIP_LAYOUT')


def check_signed_payload(unsigned, package, inputs, signing, *, unsigned_inventory_sha256):
    """Bind actual signed bytes and static metadata to the unchanged unsigned inventory."""
    sys.path.insert(0, str(ROOT / 'tools'))
    from PeReleaseChecks import signing_policy, verify_package
    _, context = dev_paths('default')
    policy = signing_policy(inputs)
    first_party = {entry['path'] for entry in policy['first_party']}
    if set(signing.get('files', {})) != first_party or signing.get('runtime_result') != 'passed':
        raise ValueError('SEALED_SIGNATURE_EVIDENCE')
    runtime = read(inputs / 'shared/r2.lock.json')
    original = candidate_members(unsigned, runtime)
    if hashlib.sha256(canonical(original)).hexdigest() != unsigned_inventory_sha256:
        raise ValueError('SEALED_UNSIGNED_INVENTORY')
    members = signed_inventory(original, package, first_party, runtime)
    release_layout(members)
    if hashlib.sha256(canonical(members)).hexdigest() != signing.get('inventory_sha256'):
        raise ValueError('SEALED_SIGNED_INVENTORY')
    expected = context.read_json(unsigned / 'release.json')
    actual = context.read_json(package / 'release.json')
    for component in expected['components'].values():
        if component['path'] in first_party:
            component['artifact_sha256'] = members[component['path']]
    expected['distribution_status'] = 'signed-development-candidate'
    if expected != actual or members['release.json'] != signing.get('release_metadata_sha256'):
        raise ValueError('SEALED_STATIC_METADATA')
    for component in actual['components'].values():
        if members.get(component['path']) != component['artifact_sha256']:
            raise ValueError('SEALED_COMPONENT_ARTIFACT')
    verify_package(package, inputs)
    checks = {}
    for name in sorted(first_party):
        if original[name] != signing['files'][name]['unsigned_sha256']:
            raise ValueError('SEALED_UNSIGNED_ARTIFACT_CHANGED')
        checks[name] = signature_check(package / name, package / policy['public_identity'], source_root=inputs)
        if checks[name]['file_sha256'] != signing['files'][name]['checks']['file_sha256']:
            raise ValueError('SEALED_SIGNATURE_CHANGED')
    return members, checks


def signed_zip(candidate_id):
    """Seal verified signed payload bytes; acceptance remains a separate local transaction."""
    _, context = dev_paths('default')
    context._identifier(candidate_id)
    evidence = context.checked_absolute(BUILD / 'verification' / candidate_id)
    state_file = evidence / 'candidate-state.json'
    state = context.read_json(state_file)
    if (state.get('candidate_id') != candidate_id or state.get('status') != 'signed-candidate-ready'
            or state.get('next_step') != 'signed-zip'):
        raise ValueError('SEALED_CANDIDATE_STATE')
    inputs = context.checked_absolute(BUILD / 'release-inputs' / candidate_id)
    unsigned = context.checked_absolute(BUILD / 'staging' / candidate_id / package_name())
    package = context.checked_absolute(BUILD / 'staging' / candidate_id / 'signed' / package_name())
    signing = state['steps']['R08']
    if (Path(signing['signed_package']) != package or Path(signing['unsigned_package']) != unsigned
            or signing.get('status') != 'signed-candidate-ready'):
        raise ValueError('SEALED_CANDIDATE_PATH')
    for name, digest in state['steps']['R01']['files'].items():
        if sha(context._child(inputs, name)) != digest:
            raise ValueError('SEALED_FROZEN_INPUT_CHANGED: ' + name)
    if not re.fullmatch('[0-9a-f]{40}', state.get('source_commit', '')):
        raise ValueError('SEALED_SOURCE_COMMIT')
    output = context.checked_absolute(ROOT / 'dist/local' / candidate_id)
    private = context.checked_absolute(evidence / 'signed-zip')
    for path in (output, private):
        context.require_unprotected(path)
        if path.exists():
            raise ValueError('SEALED_OUTPUT_EXISTS')
    private.mkdir(parents=True)
    archive = private / ((package_name() + '-') + candidate_id + '.zip')
    pending = output.with_name('.' + candidate_id + '-' + uuid.uuid4().hex + '.tmp')
    context.require_unprotected(pending)
    result = {'schema': 'aime.v2.sealed-candidate.v1', 'candidate_id': candidate_id, 'status': 'sealing'}
    write(private / 'result.json', result)
    try:
        members, signatures = check_signed_payload(unsigned, package, inputs, signing,
            unsigned_inventory_sha256=state['steps']['R06']['inventory_sha256'])
        metadata = context.read_json(package / 'release.json')
        if metadata.get('candidate_id') != candidate_id or 'README.zh-CN.md' not in members:
            raise ValueError('SEALED_PACKAGE_IDENTITY')
        manifest = {'schema': 'aime.v2.hash-manifest.v1', 'distribution_status': 'signed-development-candidate',
                    'files': {name: {'size': (package / name).stat().st_size, 'sha256': digest}
                              for name, digest in sorted(members.items())}}
        manifest_bytes = canonical(manifest) + b'\n'
        with zipfile.ZipFile(archive, 'x', zipfile.ZIP_DEFLATED, allowZip64=True, compresslevel=6) as bundle:
            for name in sorted([*members, 'SHA256SUMS.json']):
                if name == 'SHA256SUMS.json':
                    bundle.writestr((package_name() + '/') + name, manifest_bytes)
                else:
                    bundle.write(package / name, (package_name() + '/') + name)
        if internal_archive_members(archive, distribution_status='signed-development-candidate') != manifest:
            raise ValueError('SEALED_ARCHIVE_MANIFEST')
        if candidate_members(package, read(inputs / 'shared/r2.lock.json')) != members:
            raise ValueError('SEALED_PAYLOAD_CHANGED')
        with zipfile.ZipFile(archive) as bundle:
            if bundle.read((package_name() + '/SHA256SUMS.json')) != manifest_bytes:
                raise ValueError('SEALED_MANIFEST_BYTES')
        result.update(status='sealed-zip-candidate', source_commit=state['source_commit'],
                      input_manifest_sha256=hashlib.sha256(canonical(state['steps']['R01']['files'])).hexdigest(),
                      build_id=metadata['build_id'], release_id=metadata['release_id'],
                      components=metadata['components'], release_metadata_sha256=members['release.json'],
                      signed_inventory_sha256=hashlib.sha256(canonical(members)).hexdigest(),
                      signatures=signatures, supplier_files_unchanged=signing['suppliers_unchanged'],
                      signature_evidence_sha256=sha(evidence / 'signing/result.json'),
                      runtime_lock_sha256=sha(inputs / 'shared/r2.lock.json'),
                      zip={'name': archive.name, 'size': archive.stat().st_size, 'sha256': sha(archive)},
                      payload_manifest={'path': 'SHA256SUMS.json', 'size': len(manifest_bytes),
                                        'sha256': hashlib.sha256(manifest_bytes).hexdigest()},
                      archive=str(output / archive.name), next_step='local-verifying')
        output.parent.mkdir(parents=True, exist_ok=True)
        pending.mkdir()
        copied = pending / archive.name
        shutil.copyfile(archive, copied)
        if sha(copied) != result['zip']['sha256'] or copied.stat().st_size != result['zip']['size']:
            raise ValueError('SEALED_PUBLISH_HASH')
        internal_archive_members(copied, distribution_status='signed-development-candidate')
        write(pending / 'SEALED_CANDIDATE.json', result)
        (pending / (archive.name + '.sha256')).write_text(result['zip']['sha256'] + '  ' + archive.name + '\n', encoding='ascii')
        # Windows same-volume rename refuses an existing destination; never replace a release.
        pending.rename(output)
        state.update(status=result['status'], next_step='local-verifying', seal=str(output / 'SEALED_CANDIDATE.json'),
                     seal_sha256=sha(output / 'SEALED_CANDIDATE.json'))
        write(state_file, state)
        write(private / 'result.json', result)
        return result
    except (OSError, ValueError, RuntimeError, zipfile.BadZipFile, KeyboardInterrupt) as error:
        result.update(status='failed', error=str(error), retained_temporary=str(pending))
        state.update(status='failed', next_step='signed-zip', error=str(error))
        write(private / 'result.json', result)
        write(state_file, state)
        raise


def verify_local(candidate_id, previous_zip=None, *, allow_interactive_trust=False, lab_directory=None, recover=False):
    """One sealed-byte standard-user transaction, with an explicit recovery-only entry."""
    _, context = dev_paths('default')
    context._identifier(candidate_id)
    state_file = context.checked_absolute(BUILD / 'verification' / candidate_id / 'candidate-state.json')
    state = context.read_json(state_file)
    seal_path = context.checked_absolute(ROOT / 'dist/local' / candidate_id / 'SEALED_CANDIDATE.json')
    seal = context.read_json(seal_path) if not recover else None
    archive = context.checked_absolute(Path(seal['archive'])) if not recover else None
    if not recover and (state.get('candidate_id') != candidate_id or state.get('seal') != str(seal_path)
            or state.get('seal_sha256') != sha(seal_path) or seal.get('candidate_id') != candidate_id
            or seal.get('status') != 'sealed-zip-candidate' or sha(archive) != seal['zip']['sha256']
            or archive.stat().st_size != seal['zip']['size']):
        raise ValueError('LOCAL_LAB_SEAL_BINDING')
    if not recover and state.get('status') not in ('sealed-zip-candidate', 'local-verifying'):
        raise ValueError('LOCAL_LAB_STATE')
    pending = state.get('local_lab')
    if recover:
        if not pending or lab_directory is None:
            raise ValueError('LOCAL_LAB_RECOVERY_DIRECTORY_REQUIRED')
        evidence = context.checked_absolute(lab_directory)
        if str(evidence) != pending.get('evidence_directory'):
            raise ValueError('LOCAL_LAB_RECOVERY_DIRECTORY_MISMATCH')
        receipt = context.read_json(evidence / 'trust-result.json')
        if (receipt.get('candidate_seal') != str(seal_path)
                or receipt.get('evidence_directory') != str(evidence)
                or receipt.get('package_directory') != pending.get('package_directory')):
            raise ValueError('LOCAL_LAB_RECOVERY_BINDING')
        pin = {'thumbprint': receipt['expected_thumbprint']}
    else:
        if not allow_interactive_trust:
            raise ValueError('LOCAL_LAB_ATTENDED_TRUST_REQUIRED')
        if pending and pending.get('cleanup_complete') is not True:
            raise ValueError('LOCAL_LAB_RECOVERY_REQUIRED')
        if previous_zip is None:
            raise ValueError('LOCAL_LAB_PREVIOUS_ZIP_REQUIRED')
        previous_zip = context.checked_absolute(previous_zip)
        if not previous_zip.is_relative_to(ROOT / 'dist/internal'):
            raise ValueError('LOCAL_LAB_PREVIOUS_ZIP_BOUNDARY')
        reference = context.read_json(previous_zip.parent / 'INTERNAL_CANDIDATE.json')
        if (reference.get('candidate_id') != 'a30-20261006-02' or reference.get('status') != 'internal-zip-ready'
                or reference.get('zip') != str(previous_zip) or reference.get('zip_sha256') != sha(previous_zip)):
            raise ValueError('LOCAL_LAB_PREVIOUS_ZIP_IDENTITY')
        internal_archive_members(previous_zip, app_version='v2.0')
        base = context.checked_absolute(BUILD / 'verification' / candidate_id / 'local' / uuid.uuid4().hex)
        context.require_unprotected(base)
        current = extract_internal_archive(archive, base / '程序 目录', distribution_status='signed-development-candidate')
        previous = extract_internal_archive(previous_zip, base / '旧版 程序', app_version='v2.0')
        evidence = base / 'evidence'; evidence.mkdir()
        public_identity = current / 'licenses/signing/development-identity.json'
        if state['status'] == 'sealed-zip-candidate':
            state = local_candidate_transition(candidate_id, 'local-verifying')
        state['local_lab'] = {'evidence_directory': str(evidence), 'package_directory': str(current),
                              'previous_package': str(previous), 'previous_zip': str(previous_zip),
                              'previous_zip_sha256': sha(previous_zip), 'cleanup_complete': False}
        write(state_file, state)
    if not recover:
        pin = context.read_json(public_identity)
    if not re.fullmatch('[A-F0-9]{40}', pin.get('thumbprint', '')):
        raise ValueError('LOCAL_LAB_PUBLIC_PIN')
    shell = Path(os.environ['SystemRoot']) / 'System32/WindowsPowerShell/v1.0/powershell.exe'
    pwsh = shutil.which('pwsh')
    if not recover and not pwsh:
        raise RuntimeError('LOCAL_LAB_POWERSHELL7_REQUIRED')
    command = [shell, '-NoLogo', '-NoProfile', '-File', ROOT / 'tools/SignatureTrustLab.ps1',
               '-Directory', evidence, '-ExpectedThumbprint', pin['thumbprint']]
    if not recover:
        command += ['-SignTool', signing_tool(ROOT / 'build/release-inputs' / candidate_id)]
    if allow_interactive_trust:
        command += ['-AllowInteractiveTrust']
    if recover:
        command += ['-Recover']
    else:
        command += ['-PackageDirectory', current, '-FullLocalAcceptance', '-CandidateSeal', seal_path,
                    '-PreviousPackageDirectory', previous, '-PreviousZip', previous_zip, '-PowerShell7', pwsh]
    try:
        run(command, log=evidence / ('recovery.log' if recover else 'acceptance.log'))
    finally:
        receipt_file = evidence / 'trust-result.json'
        if receipt_file.is_file():
            receipt = context.read_json(receipt_file)
            state = context.read_json(state_file)
            state['local_lab'].update(cleanup_complete=receipt.get('cleanup_complete') is True,
                                      trust_result=str(receipt_file), trust_result_sha256=sha(receipt_file))
            write(state_file, state)
    receipt = context.read_json(evidence / 'trust-result.json')
    if receipt.get('cleanup_complete') is not True:
        raise ValueError('LOCAL_LAB_RESTORATION_INCOMPLETE')
    if recover:
        return {'result': 'restored', 'evidence_directory': str(evidence), 'validation_completed': False}
    if (receipt.get('result') != 'passed' or receipt.get('payload_unchanged') is not True
            or receipt.get('full_local_acceptance') is not True or receipt.get('user_is_admin') is not False):
        raise ValueError('LOCAL_LAB_ACCEPTANCE_INCOMPLETE')
    identity = {key: seal[key] for key in ('candidate_id', 'build_id', 'release_id', 'source_commit', 'input_manifest_sha256')}
    identity.update(zip_sha256=seal['zip']['sha256'], payload_manifest_sha256=seal['payload_manifest']['sha256'])
    if any(receipt['binding'].get(key) != identity[key] for key in ('candidate_id', 'build_id', 'release_id',
                                                                 'source_commit', 'zip_sha256', 'payload_manifest_sha256')):
        raise ValueError('LOCAL_LAB_RESULT_BINDING')
    if len(receipt['runtime'].get('rounds', [])) != 3 or receipt['runtime']['resource_budgets']['result'] != 'passed':
        raise ValueError('LOCAL_LAB_RUNTIME_EVIDENCE')
    if any(receipt.get(phase, {}).get('phase') != phase or receipt[phase].get('result') != 'passed' for phase in ('T0','T1','T2')):
        raise ValueError('LOCAL_LAB_TRUST_EVIDENCE')
    if receipt.get('rollback', {}).get('result') != 'passed':
        raise ValueError('LOCAL_LAB_ROLLBACK_EVIDENCE')
    common = {'trust_result': str(evidence / 'trust-result.json'), 'trust_result_sha256': sha(evidence / 'trust-result.json'),
              'user_sid': receipt['user_sid'], 'profile_path': receipt['profile_path']}
    for task, details in (
            ('DD07', {'runtime_binding': receipt['runtime']['binding'], 'gui_command': receipt['runtime']['gui_command'],
                      'environment': receipt['runtime']['environment'], 'modules': receipt['runtime']['module_observations'],
                      'data_root': receipt['runtime']['data_root'], 'readonly_probe': receipt['runtime']['readonly_probe'], 'T0': receipt['T0']}),
            ('DD08', {'runtime': receipt['runtime']}),
            ('DD09', {'T0': receipt['T0'], 'T1': receipt['T1'], 'T2': receipt['T2'], 'rollback': receipt['rollback'],
                      'restoration': {key: receipt[key] for key in ('cleanup_complete','account_removed','profile_removed','root_restored',
                          'directory_dacl_restored','desktop_dacl_restored','owned_processes_exited','host_stores_unchanged','my_private_key_preserved')}})):
        write(evidence / (task + '-result.json'), {'task_id': task, 'status': 'complete', **identity, **common, 'details': details})
    return {'result': 'passed', **identity, 'evidence_directory': str(evidence), 'next_step': 'DD10'}


def local_candidate_transition(candidate_id, target, acceptance_path=None):
    """Advance sealed bytes only with the matching final acceptance and restoration evidence."""
    _, context = dev_paths('default')
    context._identifier(candidate_id)
    before = {'local-verifying': 'sealed-zip-candidate', 'local-complete': 'local-verifying'}
    if target not in before:
        raise ValueError('LOCAL_STATE_TARGET')
    state_file = context.checked_absolute(BUILD / 'verification' / candidate_id / 'candidate-state.json')
    state = context.read_json(state_file)
    if state.get('candidate_id') != candidate_id or state.get('status') != before[target]:
        raise ValueError('LOCAL_STATE_ORDER')
    seal_path = context.checked_absolute(ROOT / 'dist/local' / candidate_id / 'SEALED_CANDIDATE.json')
    if state.get('seal') != str(seal_path) or state.get('seal_sha256') != sha(seal_path):
        raise ValueError('LOCAL_SEAL_PATH')
    seal = context.read_json(seal_path)
    archive = context.checked_absolute(seal_path.parent / seal['zip']['name'])
    if (seal.get('candidate_id') != candidate_id or seal.get('status') != 'sealed-zip-candidate'
            or str(archive) != seal.get('archive') or sha(archive) != seal['zip']['sha256']
            or archive.stat().st_size != seal['zip']['size']):
        raise ValueError('LOCAL_SEALED_BYTES_CHANGED')
    internal_archive_members(archive, distribution_status='signed-development-candidate')
    with zipfile.ZipFile(archive) as bundle:
        manifest_bytes = bundle.read((package_name() + '/SHA256SUMS.json'))
    if (len(manifest_bytes) != seal['payload_manifest']['size']
            or hashlib.sha256(manifest_bytes).hexdigest() != seal['payload_manifest']['sha256']):
        raise ValueError('LOCAL_MANIFEST_BYTES_CHANGED')
    if target == 'local-complete':
        acceptance_path = context.checked_absolute(acceptance_path)
        if not acceptance_path.is_relative_to(seal_path.parent):
            raise ValueError('LOCAL_ACCEPTANCE_PATH')
        report = context.read_json(acceptance_path)
        if (report.get('schema') != 'aime.v2.local-acceptance.v1'
                or report.get('status') != 'local-complete'
                or report.get('candidate_id') != candidate_id
                or report.get('zip_sha256') != seal['zip']['sha256']
                or report.get('payload_manifest_sha256') != seal['payload_manifest']['sha256']
                or report.get('build_id') != seal['build_id'] or report.get('release_id') != seal['release_id']
                or report.get('source_commit') != seal['source_commit']
                or report.get('input_manifest_sha256') != seal['input_manifest_sha256']
                or any(report.get('gates', {}).get('DD' + str(n).zfill(2)) != 'pass' for n in range(1, 10))
                or report.get('restoration', {}).get('result') != 'passed'
                or any(report.get('restoration', {}).get(key) is not True for key in
                       ('account_removed', 'profile_removed', 'root_restored', 'directory_dacl_restored',
                        'owned_processes_exited', 'host_stores_unchanged', 'my_private_key_preserved'))
                or not isinstance(report.get('evidence'), list) or not report['evidence']):
            raise ValueError('LOCAL_ACCEPTANCE_INCOMPLETE')
        direct = set()
        for entry in report['evidence']:
            if (not isinstance(entry, dict) or not isinstance(entry.get('path'), str)
                    or not isinstance(entry.get('sha256'), str)
                    or not re.fullmatch('[0-9a-f]{64}', entry['sha256'])):
                raise ValueError('LOCAL_ACCEPTANCE_EVIDENCE_FORMAT')
            file = context.checked_absolute(entry['path'])
            if not file.is_relative_to(ROOT) or sha(file) != entry['sha256']:
                raise ValueError('LOCAL_ACCEPTANCE_EVIDENCE_CHANGED')
            task = entry.get('task_id')
            if task in ('DD07', 'DD08', 'DD09'):
                proof = context.read_json(file)
                if (task in direct or proof.get('task_id') != task or proof.get('status') != 'complete'
                        or any(proof.get(key) != report[key] for key in
                               ('candidate_id', 'build_id', 'release_id', 'zip_sha256', 'payload_manifest_sha256'))):
                    raise ValueError('LOCAL_ACCEPTANCE_DIRECT_RESULT')
                direct.add(task)
        if direct != {'DD07', 'DD08', 'DD09'}:
            raise ValueError('LOCAL_ACCEPTANCE_DIRECT_RESULTS_MISSING')
        state['acceptance'] = {'path': str(acceptance_path), 'sha256': sha(acceptance_path)}
    state.update(status=target, next_step='DD07-DD09' if target == 'local-verifying' else 'local-use')
    write(state_file, state)
    return state


def internal_zip(candidate_id):
    """Verify an unsigned payload, then publish its fully tested internal ZIP."""
    _, context = dev_paths('default')
    context._identifier(candidate_id)
    evidence = context.checked_absolute(BUILD / 'verification' / candidate_id)
    state_file = evidence / 'candidate-state.json'
    state = context.read_json(state_file)
    package = context.checked_absolute(BUILD / 'staging' / candidate_id / package_name())
    context.require_unprotected(package)
    if (state.get('candidate_id') != candidate_id or state.get('status') != 'payload-ready'
            or state.get('next_step') != 'R07' or Path(state['package']) != package):
        raise ValueError('INTERNAL_ZIP_CANDIDATE_STATE')
    runtime = read(BUILD / 'release-inputs' / candidate_id / 'shared/r2.lock.json')
    members = candidate_members(package, runtime)
    if hashlib.sha256(canonical(members)).hexdigest() != state['steps']['R06']['inventory_sha256']:
        raise ValueError('INTERNAL_ZIP_PAYLOAD_CHANGED')
    metadata = context.read_json(package / 'release.json')
    if metadata.get('distribution_status') != 'unsigned-internal-candidate' or 'README.zh-CN.md' not in members:
        raise ValueError('INTERNAL_ZIP_UNSIGNED_STATE')
    release_layout(members)
    private = evidence / 'internal-zip'
    if private.exists():
        raise ValueError('INTERNAL_ZIP_ALREADY_ATTEMPTED')
    private.mkdir()
    archive = private / ((package_name() + '-') + candidate_id + '-unsigned-internal.zip')
    result_file = private / 'result.json'
    result = {'candidate_id': candidate_id, 'status': 'in-progress', 'distribution_status': 'unsigned-internal-candidate'}
    write(result_file, result)
    try:
        python = ROOT / 'shared/runtime/r2/python/python.exe'
        run([python, '-I', '-B', '-X', 'utf8', ROOT / 'workspace/tests/CandidateRuntimeChecks.py', '--package', package],
            log=private / 'R07-runtime.log')
        if inventory(package, include_bytecode=True) != members:
            raise ValueError('INTERNAL_ZIP_PAYLOAD_CHANGED')
        hashes = {'schema': 'aime.v2.hash-manifest.v1', 'distribution_status': 'unsigned-internal-candidate',
                  'files': {name: {'size': (package / name).stat().st_size, 'sha256': digest} for name, digest in members.items()}}
        with zipfile.ZipFile(archive, 'x', zipfile.ZIP_DEFLATED, compresslevel=1, allowZip64=True) as bundle:
            for name in sorted([*members, 'SHA256SUMS.json']):
                if name == 'SHA256SUMS.json':
                    bundle.writestr((package_name() + '/') + name, json.dumps(hashes, ensure_ascii=False, indent=2) + '\n')
                else:
                    bundle.write(package / name, (package_name() + '/') + name)
        internal_archive_members(archive)
        run([python, '-I', '-B', '-X', 'utf8', ROOT / 'workspace/tests/InternalZipChecks.py', '--archive', archive,
             '--output', private / 'extracted-result.json'], log=private / 'extracted-runtime.log')
        extracted = read(private / 'extracted-result.json')
        if extracted.get('result') != 'passed':
            raise ValueError('INTERNAL_ZIP_RUNTIME_FAILED')
        if inventory(package, include_bytecode=True) != members:
            raise ValueError('INTERNAL_ZIP_PAYLOAD_CHANGED')
        dist = context.checked_absolute(ROOT / 'dist/internal' / candidate_id)
        context.require_unprotected(dist)
        if dist.exists():
            raise ValueError('INTERNAL_ZIP_DIST_EXISTS')
        digest = sha(archive)
        destination = dist / archive.name
        publication = private / 'publication'
        candidate_copy(archive, publication / archive.name, digest, output_root=publication)
        result.update(status='internal-zip-ready', zip=str(destination), zip_sha256=digest,
                      members=len(members) + 1, extraction_evidence=str(private / 'extracted-result.json'))
        write(publication / 'INTERNAL_CANDIDATE.json', result)
        dist.parent.mkdir(parents=True, exist_ok=True)
        publication.rename(dist)
        write(result_file, result)
        return result
    except (OSError, ValueError, RuntimeError, subprocess.SubprocessError) as error:
        result.update(status='failed', error=str(error))
        write(result_file, result)
        raise


def dev_build(target, explain=False):
    if target not in ('desktop', 'core', 'affected', 'python'):
        raise ValueError('Unknown development target')
    records = {}
    if target == 'python':
        records['benchmark'] = python_producer()
        return {'target': target, 'result': 'built', 'components': records, 'cmake_called': False}
    for path in (CMAKE, NINJA):
        if not path.is_file():
            raise FileNotFoundError(path)
    environment = dict(os.environ)
    environment['PATH'] = str(CMAKE.parent) + os.pathsep + environment.get('PATH', '')
    def changed(preset, role):
        manifest = BUILD / preset / 'metadata' / (role + '.inputs.json')
        if not manifest.is_file():
            return True
        inputs = read(manifest)
        tools = read(ROOT / 'shared/toolchain.lock.json')['tools']
        owner = read(META)
        if (inputs['app_version'] != owner['version'] or inputs['runtime'] != owner['runtime']
                or any(tools.get(key) != value for key, value in inputs['toolchain'].items())):
            return True
        if role == 'core':
            headers = [path for pattern in ('*.hpp', '*.h')
                       for path in (ROOT / 'workspace/include').rglob(pattern)]
            if any(path.relative_to(ROOT).as_posix() not in inputs['files'] for path in headers):
                return True
        return any(not (ROOT / file).is_file() or sha(ROOT / file) != expected
                   for file, expected in inputs['files'].items())
    if target == 'desktop':
        tasks = [('gui-dev', ['AIMeDesktop'])]
    elif target == 'core':
        tasks = [('dev', ['AIMeCore'])]
    else:
        tasks = []
        if changed('gui-dev', 'desktop'):
            tasks.append(('gui-dev', ['AIMeDesktop']))
        if changed('dev', 'core'):
            tasks.append(('dev', ['AIMeCore']))
    logs = []
    for preset, targets in tasks:
        tree = BUILD / preset
        if not (tree / 'CMakeCache.txt').is_file():
            run([CMAKE, '--preset', preset], cwd=ROOT / 'workspace', env=environment,
                log=BUILD / f'verification/dev-{preset}-configure.log')
        log = BUILD / f'verification/dev-build-{target}-{preset}.log'
        command = [CMAKE, '--build', '--preset', preset, '--target', *targets]
        if explain:
            command += ['--', '-d', 'explain']
        run(command, cwd=ROOT / 'workspace', env=environment, log=log)
        text = log.read_text(encoding='utf-8', errors='replace')
        logs.append({'path': str(log), 'no_work': 'no work to do' in text,
                     'compiled_objects': sum('Building CXX object' in line or 'Building CUDA object' in line
                                             for line in text.splitlines())})
        for executable in targets:
            role = 'desktop' if executable == 'AIMeDesktop' else 'core'
            record_file = tree / 'bin' / role / (executable + '.build.json')
            record = read(record_file)
            file = record_file.parent / ('AIMe.exe' if role == 'desktop' else 'AIMeCore.exe')
            if sha(file) != record['artifact_sha256']:
                raise RuntimeError('Development artifact differs from its adopted metadata')
            records[role] = {**record, 'file': str(file)}
    if target == 'affected':
        records['benchmark'] = python_producer()
    return {'target': target, 'result': 'built', 'components': records, 'logs': logs, 'cmake_called': bool(tasks)}


def dev_paths(channel):
    if not re.fullmatch(r'[A-Za-z0-9][A-Za-z0-9_-]{0,63}', channel):
        raise ValueError('Invalid development channel')
    sys.path.insert(0, str(ROOT / 'workspace/tools'))
    import RuntimeContext as context
    package = context.checked_absolute(BUILD / 'run' / ('dev-' + channel) / 'AIMe')
    context.require_unprotected(package)
    return package, context


def assert_replaceable(file):
    if not file.exists():
        return
    import ctypes
    from ctypes import wintypes
    kernel = ctypes.WinDLL('kernel32', use_last_error=True)
    kernel.CreateFileW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, ctypes.c_void_p,
                                  wintypes.DWORD, wintypes.DWORD, wintypes.HANDLE]
    kernel.CreateFileW.restype = wintypes.HANDLE
    kernel.CloseHandle.argtypes = [wintypes.HANDLE]
    handle = kernel.CreateFileW(str(file), 0x40000000, 1, None, 3, 0x00200000, None)
    if handle == ctypes.c_void_p(-1).value:
        raise RuntimeError(f'Running or protected development file cannot be replaced: {file}')
    kernel.CloseHandle(handle)


def copy_changed(source, target):
    _, context = dev_paths('default')
    source = context.checked_absolute(source)
    target = context.checked_absolute(target)
    context.require_unprotected(target)
    if target.is_file() and sha(target) == sha(source):
        return 0
    assert_replaceable(target)
    target.parent.mkdir(parents=True, exist_ok=True)
    temporary = target.with_name(target.name + '.' + uuid.uuid4().hex + '.tmp')
    try:
        shutil.copy2(source, temporary)
        if sha(temporary) != sha(source):
            raise RuntimeError('Development copy changed during transfer')
        temporary.replace(target)
    finally:
        if temporary.exists():
            temporary.unlink()
    return 1


def dev_artifacts():
    records = {}
    for role, target, filename, presets in [
            ('desktop', 'AIMeDesktop', 'AIMe.exe', ('gui-dev', 'dev')),
            ('core', 'AIMeCore', 'AIMeCore.exe', ('dev',))]:
        for preset in presets:
            file = BUILD / preset / 'bin' / role / filename
            record_file = file.parent / (target + '.build.json')
            if file.is_file() and record_file.is_file():
                record = read(record_file)
                if sha(file) != record['artifact_sha256']:
                    raise RuntimeError('Built component does not match its artifact record')
                records[role] = {**record, 'file': str(file)}
                break
    records['benchmark'] = python_producer()
    return records


def runtime_origin(relative, tools):
    parts = relative.split('/')
    if not parts or any(not part or part in ('.', '..') or ':' in part or '\\' in part for part in parts):
        raise ValueError('Invalid prepared runtime relative path')
    qt = Path(tools['tools']['qt']['root'])
    if relative == 'translations/qt_zh_CN.qm':
        # windeployqt merges the selected modules; this is not the SDK umbrella QM.
        return None
    if len(parts) == 1 and re.fullmatch(r'Qt6[A-Za-z0-9_]+\.dll', relative):
        return qt / 'bin' / relative
    if len(parts) == 1 or len(parts) == 2 and parts[0] == 'core':
        if not parts[-1].lower().endswith('.dll'):
            raise ValueError('Unsupported prepared CRT file')
        return Path(tools['crt']['root']) / parts[-1]
    if len(parts) == 2 and parts[-1].lower().endswith('.dll'):
        return qt / 'plugins' / relative
    raise ValueError('Unsupported prepared Qt runtime file')


def collect_dev_runtime(directory, desktop, tools):
    sys.path.insert(0, str(ROOT / 'tools'))
    from ToolchainChecks import tree_digest
    # Only initial collection or a damaged generated translation scans SDK trees.
    for root in (tools['tools']['qt']['root'], tools['crt']['root']):
        entry = next((item for item in tools['trees'] if item['path'] == root), None)
        if entry is None or tree_digest(Path(root)) != (entry['file_count'], entry['manifest_sha256']):
            raise RuntimeError(f'Locked runtime source tree changed: {root}')
    gui = directory / 'AIMe.exe'
    shutil.copy2(desktop, gui)
    qt = Path(tools['tools']['qt']['root'])
    run([qt / 'bin/windeployqt.exe', *tools['tools']['qt']['deploy_options'], '--dir', directory, gui],
        log=BUILD / 'verification/dev-prepare-qt.log')
    for file in Path(tools['crt']['root']).glob('*.dll'):
        copy_changed(file, directory / file.name)
        copy_changed(file, directory / 'core' / file.name)
    files = {}
    for file in sorted(directory.rglob('*')):
        if not file.is_file() or file.name == 'AIMe.exe':
            continue
        relative = file.relative_to(directory).as_posix()
        origin = runtime_origin(relative, tools)
        digest = sha(file)
        if origin is not None and sha(origin) != digest:
            raise RuntimeError(f'Deployment changed supplier bytes: {relative}')
        files[relative] = {'sha256': digest, 'source': str(origin) if origin else None}
    if not files or 'platforms/qwindows.dll' not in files:
        raise RuntimeError('Qt runtime collection is incomplete')
    return files


def dev_prepare(channel):
    package, context = dev_paths(channel)
    package.mkdir(parents=True, exist_ok=True)
    context.checked_absolute(package)
    tools = read(ROOT / 'shared/toolchain.lock.json')
    lock_id = hashlib.sha256(canonical({'runtime': sha(ROOT / 'shared/r2.lock.json'),
                                      'tools': sha(ROOT / 'shared/toolchain.lock.json')})).hexdigest()
    preparation = package / 'dev-preparation.json'
    previous = read(preparation) if preparation.is_file() else {}
    cache = BUILD / 'prepare-cache' / lock_id
    context.checked_absolute(cache)
    context.require_unprotected(cache)
    cache.mkdir(parents=True, exist_ok=True)
    cache_manifest = cache / 'runtime-files.json'
    records = dev_artifacts()
    if 'desktop' not in records:
        raise RuntimeError('Build the desktop target before dev-prepare')
    collected = False
    repaired = 0
    if not cache_manifest.is_file():
        with tempfile.TemporaryDirectory(prefix='collect-', dir=cache.parent) as temporary:
            staging = Path(temporary)
            files = collect_dev_runtime(staging, records['desktop']['file'], tools)
            for relative in files:
                repaired += copy_changed(staging / relative, cache / relative)
        write(cache_manifest, {'schema': 'aime.v2.runtime-files.v1', 'lock_id': lock_id, 'files': files})
        collected = True
    manifest = read(cache_manifest)
    if (previous.get('lock_id') == lock_id and previous.get('source_manifest_sha256') is not None
            and previous['source_manifest_sha256'] != sha(cache_manifest)):
        raise RuntimeError('Prepared runtime source manifest changed; explicit lock review is required')
    files = manifest.get('files')
    if (manifest.get('schema') != 'aime.v2.runtime-files.v1' or manifest.get('lock_id') != lock_id
            or not isinstance(files, dict) or not 1 <= len(files) <= 256
            or 'platforms/qwindows.dll' not in files):
        raise RuntimeError('Prepared runtime source manifest is invalid')
    damaged = []
    for relative, entry in files.items():
        origin = runtime_origin(relative, tools)
        if (not isinstance(entry, dict) or entry.get('source') != (str(origin) if origin else None)
                or not isinstance(entry.get('sha256'), str)
                or not re.fullmatch(r'[0-9a-f]{64}', entry['sha256'])):
            raise RuntimeError('Prepared runtime source record is invalid')
        source = context.checked_absolute(cache / relative)
        if not source.is_file() or sha(source) != entry['sha256']:
            if origin is not None and sha(context.checked_absolute(origin)) != entry['sha256']:
                raise RuntimeError(f'Locked runtime repair source changed: {relative}')
            damaged.append((relative, origin))
    if any(origin is None for _, origin in damaged):
        with tempfile.TemporaryDirectory(prefix='repair-', dir=cache.parent) as temporary:
            staging = Path(temporary)
            generated = collect_dev_runtime(staging, records['desktop']['file'], tools)
            for relative, origin in damaged:
                source = origin or staging / relative
                if sha(source) != files[relative]['sha256'] or generated.get(relative) != files[relative]:
                    raise RuntimeError(f'Regenerated runtime does not match its locked source: {relative}')
            for relative, origin in damaged:
                repaired += copy_changed(origin or staging / relative, cache / relative)
        collected = True
    else:
        for relative, origin in damaged:
            repaired += copy_changed(origin, cache / relative)
    # Preflight all changed destinations before copying any runtime file.
    for relative, entry in files.items():
        target = context.checked_absolute(package / relative)
        if not target.is_file() or sha(target) != entry['sha256']:
            assert_replaceable(target)
    copied = sum(copy_changed(cache / relative, package / relative) for relative in files)
    value = {'schema': 'aime.v2.dev-preparation.v1', 'lock_id': lock_id, 'files': files,
             'source_manifest_sha256': sha(cache_manifest)}
    if previous != value:
        write(preparation, value)
    return {'result': 'prepared', 'channel': channel, 'copied_runtime_files': copied,
            'repaired_cache_files': repaired, 'collector_called': collected,
            'lock_changed': previous.get('lock_id') != lock_id, 'package': str(package)}


def dev_sync(channel):
    package, context = dev_paths(channel)
    if not (package / 'dev-preparation.json').is_file():
        raise RuntimeError('Run dev-prepare before synchronizing development artifacts')
    artifacts = dev_artifacts()
    destinations = {'desktop': 'AIMe.exe', 'core': 'core/AIMeCore.exe',
                    'benchmark': 'tools/benchmark/source-manifest.json'}
    status_file = context.checked_absolute(package / 'dev-sync-status.json')
    status = {'schema': 'aime.v2.dev-sync-status.v1', 'result': 'synchronizing',
              'built_components': {role: record['component_id'] for role, record in artifacts.items()}}
    write(status_file, status)
    try:
        result = synchronize_dev_artifacts(channel, artifacts)
    except (OSError, ValueError, RuntimeError) as error:
        status['result'] = 'failed'
        status['error'] = str(error)
        status['actual_artifacts'] = {
            role: sha(context.checked_absolute(package / path)) if (package / path).is_file() else None
            for role, path in destinations.items()}
        write(status_file, status)
        raise RuntimeError('New artifacts are built; development synchronization failed. '
                           'Running instances retain their recorded component identity. '
                           f'Retry dev-sync after resolving the error: {error}') from error
    status.update(result='synchronized', build_id=result['build_id'])
    write(status_file, status)
    return result


def synchronize_dev_artifacts(channel, artifacts):
    package, context = dev_paths(channel)
    if not (package / 'dev-preparation.json').is_file():
        raise RuntimeError('Run dev-prepare before synchronizing development artifacts')
    destinations = {'desktop': 'AIMe.exe', 'core': 'core/AIMeCore.exe',
                    'benchmark': 'tools/benchmark/source-manifest.json'}
    changes = [(Path(record['file']), package / destinations[role])
               for role, record in artifacts.items()]
    for source, target in changes:
        context.checked_absolute(target)
        if not target.is_file() or sha(source) != sha(target):
            assert_replaceable(target)
    copied = sum(copy_changed(source, target) for source, target in changes)
    owner = read(META)
    contract = read(ROOT / 'workspace/contracts/MODEL_CONTRACT.json')
    snapshot = {
        'components': {role: artifacts[role]['component_id'] if role in artifacts else None
                       for role in ('desktop', 'core', 'benchmark')},
        'contracts': {'model': sha(ROOT / 'workspace/contracts/MODEL_CONTRACT.json'),
                      'parameters': sha(ROOT / 'workspace/contracts/TRACKING_PARAMETERS.json'),
                      'settings': sha(ROOT / 'workspace/defaults/settings.template.json')},
        'runtime_lock_sha256': sha(ROOT / 'shared/r2.lock.json'),
        'model_sha256': sha(ROOT / contract['model_path']),
    }
    manifest = {'schema': 'aime.v2.dev-manifest.v1', 'application_id': owner['application_id'], 'app_version': owner['version'],
                'runtime_id': owner['runtime'], 'workspace_id': owner['workspace_id'], 'release_id': None,
                'build_id': hashlib.sha256(canonical(snapshot)).hexdigest(), 'build_snapshot': snapshot,
                'components': {role: {'component_id': artifacts[role]['component_id'],
                                     'artifact_sha256': sha(package / destinations[role]),
                                     'path': destinations[role]} if role in artifacts else None
                               for role in ('desktop', 'core', 'benchmark')},
                'paths': {'core_exe': 'core/AIMeCore.exe', 'runtime_root': 'runtime/r2',
                          'model_file': contract['model_path'].removeprefix('shared/'),
                          'contracts_dir': 'contracts'},
                'source': {'commit': run(['git', 'rev-parse', 'HEAD']),
                           'dirty': bool(run(['git', 'status', '--porcelain']))}}
    manifest_file = package / 'dev-manifest.json'
    if not manifest_file.is_file() or read(manifest_file) != manifest:
        write(manifest_file, manifest)
    return {'result': 'synchronized', 'copied_first_party_files': copied, 'build_id': manifest['build_id'],
            'components': snapshot['components'], 'channel': channel}


def dev_context(channel, role, instance_id=None):
    package, context = dev_paths(channel)
    if role not in ('desktop', 'core', 'benchmark'):
        raise ValueError('Unknown runtime-context consumer')
    status_file = package / 'dev-sync-status.json'
    if status_file.is_file() and read(status_file).get('result') != 'synchronized':
        raise RuntimeError('Development synchronization is incomplete; retry dev-sync before launching')
    manifest = read(package / 'dev-manifest.json')
    if manifest['components'][role] is None:
        raise RuntimeError(f'Build and synchronize the {role} component first')
    instance_id = instance_id or str(uuid.uuid4())
    uuid.UUID(instance_id)
    data = BUILD / 'dev-data' / manifest['workspace_id'] / channel
    state = data / 'state/instances' / instance_id
    program = manifest['paths']
    paths = {'core_exe': package / program['core_exe'], 'runtime_root': ROOT / 'shared' / program['runtime_root'],
             'model_file': ROOT / 'shared' / program['model_file'], 'contracts_dir': ROOT / 'workspace' / program['contracts_dir'],
             'data_root': data, 'state_root': state, 'logs_root': data / 'logs', 'benchmark_root': data / 'benchmarks',
             'cache_root': data / 'cache', 'temp_root': data / 'temp' / instance_id,
             'credentials_file': state / 'credentials.json'}
    value = {'schema': 'aime.v2.runtime-context.v1', 'mode': 'dev', 'artifact_origin': 'dev',
             'application_id': manifest['application_id'], 'app_version': manifest['app_version'], 'runtime_id': manifest['runtime_id'],
             'workspace_id': manifest['workspace_id'], 'dev_channel': channel, 'test_run_id': None, 'release_id': None,
             'build_id': manifest['build_id'], 'build_snapshot': manifest['build_snapshot'],
             'namespace_id': 'dev:' + manifest['workspace_id'] + ':' + channel, 'instance_id': instance_id,
             'manifest_file': str(package / 'dev-manifest.json'), 'package_root': str(package),
             'cache_policy': 'dev-compatible', 'settings_schema': 'aime.v2.desktop-settings.v1',
             'start_paused': True, 'launch_parameters': {}, 'paths': {key: str(path) for key, path in paths.items()}}
    file = state / ('launch-' + role + '-context.json')
    context.require_unprotected(file)
    write(file, value)
    executable = package / manifest['components'][role]['path']
    context.load_context(file, consumer_file=executable, consumer=role, developer_root=ROOT)
    return file, value, executable


def candidate_test_context(package, role, test_run_id, instance_id=None):
    """Create an explicit candidate test context outside its immutable payload."""
    _, context = dev_paths('default')
    package = context.checked_absolute(package)
    context.require_unprotected(package)
    context._identifier(test_run_id)
    if role not in ('desktop', 'core', 'benchmark'):
        raise ValueError('Unknown candidate test consumer')
    manifest = context.read_json(package / 'release.json')
    if manifest['workspace_id'] != read(META)['workspace_id']:
        raise ValueError('CANDIDATE_WORKSPACE_IDENTITY')
    instance_id = instance_id or str(uuid.uuid4())
    context._uuid(instance_id)
    data = context.checked_absolute(BUILD / 'test-data' / test_run_id)
    state = data / 'state/instances' / instance_id
    paths = {key: context._child(package, value) for key, value in manifest['paths'].items()}
    paths.update(data_root=data, state_root=state, logs_root=data / 'logs', benchmark_root=data / 'benchmarks',
                 cache_root=data / 'cache', temp_root=data / 'temp' / instance_id, credentials_file=state / 'credentials.json')
    value = {key: manifest[key] for key in ('application_id', 'app_version', 'runtime_id', 'workspace_id',
                                          'release_id', 'build_id', 'build_snapshot')}
    value.update(schema='aime.v2.runtime-context.v1', mode='test', artifact_origin='candidate', dev_channel=None,
                 test_run_id=test_run_id, namespace_id='test:' + manifest['workspace_id'] + ':' + test_run_id,
                 instance_id=instance_id, manifest_file=str(package / 'release.json'), package_root=str(package),
                 cache_policy='isolated-test', settings_schema='aime.v2.desktop-settings.v1',
                 start_paused=True, launch_parameters={}, paths={key: str(path) for key, path in paths.items()})
    file = state / ('launch-' + role + '-context.json')
    context.require_unprotected(file)
    write(file, value)
    executable = context._child(package, manifest['components'][role]['path'])
    context.load_context(file, consumer_file=executable, consumer=role, developer_root=ROOT)
    return file, value, executable


def process_info(pid):
    if not isinstance(pid, int) or isinstance(pid, bool) or not 0 < pid <= 0xffffffff:
        raise ValueError('Invalid development process PID')
    import ctypes
    from ctypes import wintypes
    kernel = ctypes.WinDLL('kernel32', use_last_error=True)
    kernel.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
    kernel.OpenProcess.restype = wintypes.HANDLE
    kernel.CloseHandle.argtypes = [wintypes.HANDLE]
    kernel.WaitForSingleObject.argtypes = [wintypes.HANDLE, wintypes.DWORD]
    kernel.WaitForSingleObject.restype = wintypes.DWORD
    kernel.GetProcessTimes.argtypes = [wintypes.HANDLE, *([ctypes.POINTER(wintypes.FILETIME)] * 4)]
    kernel.QueryFullProcessImageNameW.argtypes = [wintypes.HANDLE, wintypes.DWORD, wintypes.LPWSTR, ctypes.POINTER(wintypes.DWORD)]
    handle = kernel.OpenProcess(0x00101000, False, int(pid))
    if not handle:
        error = ctypes.get_last_error()
        if error == 87:
            return None
        raise RuntimeError(f'Cannot verify development process handle (PID={pid}, WinError={error})')
    try:
        wait = kernel.WaitForSingleObject(handle, 0)
        if wait == 0:
            return None
        if wait != 258:
            raise RuntimeError('Cannot verify development process wait state')
        created, exited, user, system = (wintypes.FILETIME() for _ in range(4))
        if not kernel.GetProcessTimes(handle, created, exited, user, system):
            if kernel.WaitForSingleObject(handle, 100) == 0:
                return None
            raise RuntimeError('Cannot verify development process creation time')
        image = ctypes.create_unicode_buffer(32768)
        size = wintypes.DWORD(len(image))
        if not kernel.QueryFullProcessImageNameW(handle, 0, image, size):
            if kernel.WaitForSingleObject(handle, 100) == 0:
                return None
            raise RuntimeError('Cannot verify development process image')
        if kernel.WaitForSingleObject(handle, 0) == 0:
            return None
        return {'pid': int(pid), 'creation_filetime': str((created.dwHighDateTime << 32) | created.dwLowDateTime),
                'executable': str(Path(image.value).resolve())}
    finally:
        kernel.CloseHandle(handle)


def stop_owned_gui(record, namespace):
    if record.get('namespace_id') != namespace or record.get('role') != 'desktop':
        raise RuntimeError('Development restart does not own this GUI namespace')
    actual = process_info(record['pid'])
    if actual is None:
        return
    if any(actual[key] != record[key] for key in ('pid', 'creation_filetime', 'executable')):
        raise RuntimeError('Development restart process identity changed')
    if sha(Path(actual['executable'])) != record['artifact_sha256']:
        raise RuntimeError('Development restart executable identity changed')
    import ctypes
    from ctypes import wintypes
    kernel = ctypes.WinDLL('kernel32', use_last_error=True)
    kernel.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
    kernel.OpenProcess.restype = wintypes.HANDLE
    kernel.TerminateProcess.argtypes = [wintypes.HANDLE, wintypes.UINT]
    kernel.WaitForSingleObject.argtypes = [wintypes.HANDLE, wintypes.DWORD]
    kernel.CloseHandle.argtypes = [wintypes.HANDLE]
    handle = kernel.OpenProcess(0x00101001, False, actual['pid'])
    if not handle:
        raise RuntimeError('Cannot open the owned development GUI for restart')
    try:
        verified = process_info(actual['pid'])
        if verified != actual or not kernel.TerminateProcess(handle, 0) or kernel.WaitForSingleObject(handle, 3000) != 0:
            raise RuntimeError('Owned development GUI restart failed')
    finally:
        kernel.CloseHandle(handle)


def dev_run(channel, role, restart_gui=False, smoke=False):
    package, context = dev_paths(channel)
    owner = read(META)
    data = BUILD / 'dev-data' / owner['workspace_id'] / channel
    registry_file = data / 'state/dev-processes.json'
    processes = read(registry_file) if registry_file.is_file() else {}
    namespace = 'dev:' + owner['workspace_id'] + ':' + channel
    live = {}
    for name, record in processes.items():
        expected = package / ('AIMe.exe' if name == 'desktop' else 'core/AIMeCore.exe')
        if (name not in ('desktop', 'core') or record.get('role') != name
                or record.get('namespace_id') != namespace
                or record.get('executable') != str(expected.resolve())):
            raise RuntimeError('Development process registry does not match this namespace')
        actual = process_info(record['pid'])
        if actual and all(actual[key] == record[key] for key in ('pid', 'creation_filetime', 'executable')):
            if sha(expected) != record.get('artifact_sha256'):
                raise RuntimeError('Running development component differs from its recorded artifact')
            live[name] = record
    if restart_gui:
        if role != 'desktop':
            raise ValueError('GUI restart only applies to the desktop role')
        if 'desktop' in live:
            stop_owned_gui(live['desktop'], namespace)
            del live['desktop']
    elif role in live:
        built = dev_artifacts().get(role)
        update = bool(built and (built['component_id'] != live[role]['component_id']
                               or built['artifact_sha256'] != live[role]['artifact_sha256']))
        return {'result': 'already-running-old-artifact' if update else 'already-running',
                'process': live[role], 'core_preserved': 'core' in live, 'update_available': update,
                'built_component_id': built['component_id'] if built else None,
                'message': 'New artifact is built; the running instance still uses its recorded old artifact.'
                           if update else 'The recorded development component is already running.'}
    dev_sync(channel)
    existing_core = live.get('core')
    file, value, executable = dev_context(channel, role, existing_core['instance_id'] if role == 'desktop' and existing_core else None)
    for directory in (value['paths']['temp_root'], value['paths']['logs_root']):
        context.require_unprotected(Path(directory))
        Path(directory).mkdir(parents=True, exist_ok=True)
    command = [str(executable), '--context', str(file), '--workspace', str(ROOT)]
    if role == 'desktop':
        if smoke:
            command.append('--smoke-test')
    else:
        command += ['--name', 'cs2', '--target', 'ct_head']
        if smoke:
            command.append('--inference-smoke')
    environment = {key: os.environ[key] for key in ('SystemRoot', 'WINDIR', 'USERPROFILE', 'LOCALAPPDATA') if key in os.environ}
    environment.update(PATH=str(Path(os.environ['SystemRoot']) / 'System32'),
                       TEMP=value['paths']['temp_root'], TMP=value['paths']['temp_root'])
    child = subprocess.Popen(command, cwd=package, env=environment, stdin=subprocess.DEVNULL,
                             stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                             close_fds=True, creationflags=subprocess.CREATE_NO_WINDOW)
    if smoke:
        try:
            result = child.wait(timeout=180)
        except subprocess.TimeoutExpired:
            child.terminate()
            child.wait(timeout=10)
            raise RuntimeError('Owned development smoke exceeded its deadline')
        if result:
            raise RuntimeError(f'Development {role} smoke failed ({result})')
        write(registry_file, live)
        return {'result': 'smoke-passed', 'role': role, 'build_id': value['build_id'], 'core_preserved': bool(existing_core)}
    try:
        actual = process_info(child.pid)
        if actual is None:
            raise RuntimeError(f'Development {role} exited during launch')
        record = {**actual, 'namespace_id': namespace, 'role': role, 'instance_id': value['instance_id'],
                  'artifact_sha256': sha(executable), 'component_id': value['build_snapshot']['components'][role],
                  'context_file': str(file), 'build_id': value['build_id']}
        live[role] = record
        write(registry_file, live)
    except (OSError, ValueError, RuntimeError):
        if child.poll() is None:
            child.terminate()
            child.wait(timeout=10)
        raise
    return {'result': 'running', 'process': record, 'core_preserved': bool(existing_core)}


def inherit_configuration(source, destination, app):
    destination.mkdir(parents=True, exist_ok=True)
    if source is None:
        return
    settings = read(source / 'settings.json')
    old_profile = Path(settings['tracking_profile_path'])
    # A restored version may retain its previous absolute path; use its own copy.
    candidates = [source / 'AIMeTrackingProfile.json', source / old_profile.name]
    profile = next((p for p in candidates if p.is_file()), None)
    if profile is None:
        raise FileNotFoundError('Inherited active profile is missing')
    sys.path.insert(0, str(app))
    from TrackingProfile import load_tracking_manifest, load_tracking_profile
    manifest = load_tracking_manifest(app / 'TRACKING_PARAMETERS.json')
    parsed = load_tracking_profile(profile, manifest)
    if parsed.profile_sha256.upper() != settings['tracking_profile_sha256'].upper():
        raise ValueError('Inherited profile hash mismatch')
    target = destination / 'AIMeTrackingProfile.json'
    shutil.copy2(profile, target)
    settings['tracking_profile_path'] = str(target)
    write(destination / 'settings.json', settings)


def create_version(version, inherit):
    if read(META).get('application_id') == 'AIMe2':
        raise RuntimeError('Use the v2 release-candidate workflow after A29; legacy snapshots are incompatible')
    target = ROOT / 'versions' / version
    if target.exists():
        raise FileExistsError(f'{target} exists; use sync to retry its upload')
    metadata = read(META)
    metadata['version'] = version
    write(META, metadata)
    before = inventory(ROOT / 'workspace')
    build()
    if inventory(ROOT / 'workspace') != before:
        raise RuntimeError('Source changed during build; retry with a stable workspace')
    stage = BUILD / 'staging' / version
    if stage.exists():
        raise FileExistsError(f'Previous incomplete staging preserved at {stage}; inspect and rename it before retrying')
    app = stage / 'app'
    app.mkdir(parents=True)
    source = ROOT / 'workspace'
    shutil.copytree(source, stage / 'source', ignore=shutil.ignore_patterns('__pycache__', '*.pyc'))
    for path in (source / 'tools').iterdir():
        if path.is_file() and path.suffix != '.pyc':
            shutil.copy2(path, app / path.name)
    for name in ('MODEL_CONTRACT.json', 'TRACKING_PARAMETERS.json', 'LICENSE'):
        shutil.copy2(source / name, app / name)
    shutil.copy2(BUILD / 'bin/Release/AIMe.exe', app / 'AIMe.exe')
    metadata.update(created=datetime.now(timezone.utc).isoformat(), source_tag=version,
                    source_sha256=inventory(stage / 'source'), executable_sha256=sha(app / 'AIMe.exe'))
    write(stage / 'VERSION.json', metadata)
    if inherit is None:
        previous = sorted((ROOT / 'versions').glob('*/VERSION.json'), key=lambda p: read(p).get('created', ''))
        inherit = previous[-1].parent / 'data' if previous else None
    inherit_configuration(inherit, stage / 'data', app)
    original_settings = read(stage / 'data/settings.json') if (stage / 'data/settings.json').exists() else None
    original_profile = (stage / 'data/AIMeTrackingProfile.json').read_bytes() if original_settings else None
    (stage / 'benchmarks').mkdir()
    (stage / 'LaunchAIMe.cmd').write_bytes(b'@echo off\r\ncall "%~dp0app\\LaunchAIMeControlPanel.cmd"\r\n')
    python = ROOT / 'shared/runtime' / metadata['runtime'] / 'python/python.exe'
    print('Checking normal GPU + panel startup, connection and shutdown...', flush=True)
    run([python, '-B', source / 'tests/FinalGpuSmoke.py', '--tool-dir', app,
         '--output', stage / 'verification'], log=BUILD / 'migration/smoke.log')
    # Restore the initial effective configuration after the smoke session.
    if original_settings:
        write(stage / 'data/settings.json', original_settings)
        (stage / 'data/AIMeTrackingProfile.json').write_bytes(original_profile)
    settings = read(stage / 'data/settings.json')
    settings['tracking_profile_path'] = str(target / 'data/AIMeTrackingProfile.json')
    write(stage / 'data/settings.json', settings)
    metadata['verification'] = read(stage / 'verification/result.json')
    write(stage / 'VERSION.json', metadata)
    panel_log = stage / 'data/panel.log'
    if panel_log.exists():
        panel_log.rename(stage / 'verification/panel-smoke.log')
    target.parent.mkdir(exist_ok=True)
    stage.rename(target)
    write(target / 'verification/sync.json', {'state': 'pending'})
    print(f'Local version ready: {target}', flush=True)
    return target


def gh(*args):
    return run(['gh', *args])


def api(path):
    return json.loads(gh('api', path))


def require_private(repo):
    info = json.loads(gh('repo', 'view', repo, '--json', 'isPrivate,defaultBranchRef'))
    if not info['isPrivate'] or info['defaultBranchRef']['name'] != 'main':
        raise RuntimeError('Upload stopped: repository must be private with default branch main')


def release(repo, tag, commit):
    releases = json.loads(gh('release', 'list', '--repo', repo, '--limit', '1000', '--json', 'tagName'))
    if not any(item['tagName'] == tag for item in releases):
        require_private(repo)
        gh('release', 'create', tag, '--repo', repo, '--target', commit, '--prerelease',
           '--title', f'AIMe {tag}', '--notes', 'AIMe test snapshot. Restore with the source tag and the dependency assets referenced in VERSION.json.')
    result = api(f'repos/{repo}/releases/tags/{tag}')
    if not result['prerelease']:
        raise RuntimeError(f'{tag} exists but is not a pre-release; refusing to modify it')
    return result


def upload(repo, tag, paths):
    expected = {p.name: {'sha256': sha(p), 'size': p.stat().st_size} for p in paths}
    current = api(f'repos/{repo}/releases/tags/{tag}')
    assets = {a['name']: a for a in current['assets']}
    for path in paths:
        if path.stat().st_size >= 1024 ** 3:
            raise RuntimeError(f'Asset exceeds 1 GiB: {path.name}')
        if path.name not in assets:
            require_private(repo)
            print(f'Uploading {tag}/{path.name}...', flush=True)
            gh('release', 'upload', tag, str(path), '--repo', repo)
    actual = api(f'repos/{repo}/releases/tags/{tag}')
    assets = {a['name']: a for a in actual['assets']}
    for name, item in expected.items():
        remote = assets.get(name, {})
        if remote.get('size') != item['size'] or remote.get('digest') != 'sha256:' + item['sha256']:
            raise RuntimeError(f'Remote asset digest/size mismatch: {tag}/{name}; existing assets were not overwritten')
    return expected


def shared_assets(runtime):
    lock_path = ROOT / 'shared' / f'{runtime}.json'
    trees = [ROOT / 'shared/runtime' / runtime, ROOT / 'shared/models']
    files = {p.relative_to(ROOT).as_posix(): sha(p) for tree in trees for p in sorted(tree.rglob('*'))
             if p.is_file() and '__pycache__' not in p.parts and p.suffix != '.pyc'}
    lock = {'runtime': runtime, 'files': files}
    if lock_path.exists() and read(lock_path) != lock:
        raise RuntimeError(f'{runtime} dependencies changed; create a new runtime identifier, preserving the old tree')
    if not lock_path.exists():
        write(lock_path, lock)
    lock_hash = sha(lock_path)
    tag = f'shared-{runtime}-{lock_hash[:12]}'
    destination = BUILD / 'artifacts' / tag
    destination.mkdir(parents=True, exist_ok=True)
    marker = destination / 'complete.json'
    if marker.exists():
        saved = read(marker)
        if saved['lock_sha256'] != lock_hash or any(not (destination / n).is_file() or sha(destination / n) != h for n, h in saved['assets'].items()):
            raise RuntimeError('Cached shared archive failed verification')
        return tag, [destination / n for n in saved['assets']]
    if list(destination.glob('*.7z.*')):
        raise RuntimeError(f'Incomplete archive preserved at {destination}; inspect before retrying')
    if not SEVENZIP.is_file():
        raise FileNotFoundError(SEVENZIP)
    print('Archiving shared dependencies once...', flush=True)
    run([SEVENZIP, 'a', '-t7z', '-mx=1', '-mmt=2', '-v900m', '-bd',
         destination / 'AIMe-shared.7z', *[p.relative_to(ROOT) for p in trees],
         '-xr!__pycache__', '-xr!*.pyc'], log=destination / 'archive.log')
    paths = sorted(destination.glob('*.7z.*'))
    if not paths:
        raise RuntimeError('No shared archive volumes produced')
    hashes = {p.name: sha(p) for p in paths}
    write(destination / 'SHA256SUMS.json', hashes)
    paths.append(destination / 'SHA256SUMS.json')
    write(marker, {'lock_sha256': lock_hash, 'assets': {p.name: sha(p) for p in paths}})
    return tag, paths


def audit_source():
    """Reject private email, credentials and unintended first-party attribution."""
    suffixes = {'.py', '.pyw', '.ps1', '.cmd', '.cpp', '.hpp', '.h', '.cu', '.cmake', '.in', '.json', '.md', '.txt'}
    failures = []
    paths = [ROOT / 'README.md', ROOT / 'LICENSE', META, ROOT / '.gitignore']
    paths += [p for tree in ('workspace', 'tools', 'docs') for p in (ROOT / tree).rglob('*') if p.is_file()]
    for path in paths:
        relative = path.relative_to(ROOT)
        if 'deps' in relative.parts or '__pycache__' in relative.parts or path.name == 'LICENSE':
            continue
        if path.suffix not in suffixes:
            continue
        text = path.read_text(encoding='utf-8-sig')
        emails = re.findall(r'[\w.+-]+@[\w.-]+\.[A-Za-z]{2,}', text)
        if any(not address.endswith('@users.noreply.github.com') and address != 'git@github.com' for address in emails):
            failures.append(f'{relative}: email')
        if re.search(r'(?:gh[pousr]_[A-Za-z0-9]{30,}|github_pat_[A-Za-z0-9_]{40,}|-----BEGIN (?:RSA |EC |OPENSSH )?PRIVATE KEY-----)', text):
            failures.append(f'{relative}: credential')
        for owner in re.findall(r'Copyright \(c\) 2026 ([^\r\n]+)', text):
            if owner.strip() != 'AIMe':
                failures.append(f'{relative}: first-party attribution')
    if failures:
        raise RuntimeError('Privacy check failed (contents withheld): ' + '; '.join(failures))


def sync(target):
    repo = read(META).get('repository')
    if not isinstance(repo, str) or not repo.strip():
        raise ValueError('GitHub repository is not configured for this workspace')
    metadata = read(target / 'VERSION.json')
    version = identifier(metadata['version'])
    if metadata.get('repository') != repo:
        raise ValueError('Version repository does not match this workspace')
    require_private(repo)
    origin = run(['git', 'remote', 'get-url', 'origin'])
    if origin not in (f'https://github.com/{repo}.git', f'https://github.com/{repo}', f'git@github.com:{repo}.git'):
        raise RuntimeError('Git origin does not match the private repository in VERSION.json')
    if inventory(ROOT / 'workspace') != metadata['source_sha256']:
        raise RuntimeError('Workspace differs from this snapshot; restore its source before syncing')
    audit_source()
    state_path = target / 'verification/sync.json'
    state = read(state_path)
    shared_tag, shared_paths = shared_assets(metadata['runtime'])
    if not state.get('commit'):
        run(['git', 'fetch', 'origin', 'main'])
        if run(['git', 'branch', '--show-current']) != 'main':
            raise RuntimeError('Sync requires local main')
        run(['git', 'merge-base', '--is-ancestor', 'origin/main', 'HEAD'])
        run(['git', 'config', '--local', 'user.name', 'AIMe'])
        user = api('user')
        run(['git', 'config', '--local', 'user.email', f"{user['id']}+{user['login']}@users.noreply.github.com"])
        if run(['git', 'diff', '--cached', '--name-only']):
            raise RuntimeError('Index already contains staged changes; review before retrying')
        run(['git', 'add', '--', '.gitignore', '.gitattributes', 'AIMe.json', 'README.md', 'LICENSE', 'workspace', 'tools', 'docs', 'shared/third_party', f"shared/{metadata['runtime']}.json"])
        # These three small import libraries are vendored source inputs, not build output.
        run(['git', 'add', '-f', '--', *[f'workspace/deps/onnxruntime/lib/{name}.lib'
             for name in ('onnxruntime', 'onnxruntime_providers_cuda', 'onnxruntime_providers_shared')]])
        for name, expected in metadata['source_sha256'].items():
            staged_bytes = subprocess.run(['git', 'show', ':workspace/' + name], cwd=ROOT,
                                          check=True, capture_output=True).stdout
            if hashlib.sha256(staged_bytes).hexdigest() != expected:
                raise RuntimeError(f'Staged source differs from built snapshot: {name}')
        staged = run(['git', 'diff', '--cached', '--name-only']).splitlines()
        forbidden = [p for p in staged if any(x in p.split('/') for x in ('__pycache__', 'MISSION_CONTROL.md', '.env')) or p.endswith(('.pyc', '.log', '.pdb'))]
        if forbidden:
            raise RuntimeError('Forbidden staged files: ' + ', '.join(forbidden))
        # Preserve inherited source/third-party whitespace; check the new maintenance files.
        run(['git', '-c', 'core.whitespace=cr-at-eol', 'diff', '--cached', '--check', '--', 'tools', 'README.md',
             'docs/MIGRATION.md', 'docs/RESTORE.md', 'AIMe.json', '.gitignore', '.gitattributes'])
        # Save the complete staged diff locally for human review and later audit.
        run(['git', 'diff', '--cached'], log=BUILD / 'migration/staged.diff')
        if staged:
            run(['git', 'commit', '-m', f'AIMe {version}: migrated test snapshot'])
        state.update(commit=run(['git', 'rev-parse', 'HEAD']), state='pending')
        write(state_path, state)
    commit = state['commit']
    if run(['git', 'rev-parse', 'HEAD']) != commit or run(['git', 'branch', '--show-current']) != 'main':
        raise RuntimeError('Retry requires main at the recorded source commit')
    if run(['git', 'tag', '--list', version]):
        if run(['git', 'rev-list', '-n', '1', version]) != commit:
            raise RuntimeError('Existing local version tag conflicts')
    else:
        run(['git', 'tag', version, commit])
    require_private(repo)
    run(['git', 'push', 'origin', 'main', f'refs/tags/{version}'])
    remote = run(['git', 'ls-remote', 'origin', 'refs/heads/main', f'refs/tags/{version}'])
    if not all(line.split()[0] == commit for line in remote.splitlines()) or len(remote.splitlines()) != 2:
        raise RuntimeError('Remote main/tag verification failed')
    release(repo, shared_tag, commit)
    dependencies = upload(repo, shared_tag, shared_paths)
    metadata.update(source_commit=commit, shared_release=shared_tag, shared_assets=dependencies,
                    application_asset=f'AIMe-{version}.zip', checksums_asset='SHA256SUMS.json')
    write(target / 'VERSION.json', metadata)
    artifacts = BUILD / 'artifacts' / version
    artifacts.mkdir(parents=True, exist_ok=True)
    archive = artifacts / f'AIMe-{version}.zip'
    if not archive.exists():
        temporary = archive.with_suffix('.tmp')
        with zipfile.ZipFile(temporary, 'w', zipfile.ZIP_DEFLATED, compresslevel=1) as bundle:
            for path in sorted(target.rglob('*')):
                relative = path.relative_to(target)
                if not path.is_file():
                    continue
                allowed = relative.parts[0] == 'app' or relative.as_posix() in ('VERSION.json', 'LaunchAIMe.cmd', 'data/settings.json', 'data/AIMeTrackingProfile.json', 'verification/result.json')
                if allowed:
                    bundle.write(path, path.relative_to(ROOT))
        temporary.replace(archive)
    with zipfile.ZipFile(archive) as bundle:
        bundled = json.loads(bundle.read(f'versions/{version}/VERSION.json'))
        if bundled != metadata or bundle.testzip() is not None:
            raise RuntimeError('Existing version archive does not match metadata')
    write(artifacts / 'SHA256SUMS.json', {archive.name: sha(archive)})
    release_info = release(repo, version, commit)
    upload(repo, version, [archive, artifacts / 'SHA256SUMS.json'])
    require_private(repo)
    state.update(state='synced', url=release_info['html_url'], shared_release=shared_tag)
    write(state_path, state)
    print(json.dumps(state, ensure_ascii=False, indent=2), flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action', choices=('build', 'version', 'sync', 'dev-build', 'dev-prepare', 'dev-sync', 'dev-run', 'release-candidate', 'internal-zip', 'signing-identity', 'sign-candidate', 'signed-zip', 'verify-local', 'recover-local', 'finalize-local'))
    parser.add_argument('--initialize-signing-identity', action='store_true')
    parser.add_argument('target', nargs='?', choices=('desktop', 'core', 'affected', 'python'), default='affected')
    parser.add_argument('--explain', action='store_true')
    parser.add_argument('--channel', default='default')
    parser.add_argument('--component', choices=('desktop', 'core'), default='desktop')
    parser.add_argument('--restart-gui', action='store_true')
    parser.add_argument('--smoke', action='store_true')
    parser.add_argument('--version')
    parser.add_argument('--inherit', type=Path)
    parser.add_argument('--candidate-id')
    parser.add_argument('--acceptance', type=Path)
    parser.add_argument('--previous-zip', type=Path)
    parser.add_argument('--lab-directory', type=Path)
    parser.add_argument('--allow-interactive-trust', action='store_true')
    args = parser.parse_args()
    if args.initialize_signing_identity and args.action != 'signing-identity':
        parser.error('--initialize-signing-identity requires signing-identity')
    version = identifier(args.version or read(META)['version'])
    if not re.fullmatch(r'r[0-9]+', read(META)['runtime']):
        raise ValueError('Invalid runtime identifier')
    BUILD.mkdir(exist_ok=True)
    # One writer per checkout; OS releases the lock even after abnormal exit.
    import msvcrt
    with (BUILD / 'workflow.lock').open('a+b') as lock:
        lock.seek(0)
        if not lock.read(1):
            lock.write(b'0')
            lock.flush()
        lock.seek(0)
        msvcrt.locking(lock.fileno(), msvcrt.LK_NBLCK, 1)
        if args.action == 'signing-identity':
            print(json.dumps(signing_identity(args.initialize_signing_identity), ensure_ascii=False))
        elif args.action == 'sign-candidate':
            if not args.candidate_id:
                parser.error('sign-candidate requires --candidate-id')
            print(json.dumps(sign_candidate(args.candidate_id), ensure_ascii=False))
        elif args.action == 'signed-zip':
            if not args.candidate_id:
                parser.error('signed-zip requires --candidate-id')
            print(json.dumps(signed_zip(args.candidate_id), ensure_ascii=False))
        elif args.action in ('verify-local', 'recover-local'):
            if not args.candidate_id:
                parser.error('local acceptance requires --candidate-id')
            print(json.dumps(verify_local(args.candidate_id, args.previous_zip,
                allow_interactive_trust=args.allow_interactive_trust, lab_directory=args.lab_directory,
                recover=args.action == 'recover-local'), ensure_ascii=False))
        elif args.action == 'finalize-local':
            if not args.candidate_id or not args.acceptance:
                parser.error('finalize-local requires --candidate-id and --acceptance')
            print(json.dumps(local_candidate_transition(args.candidate_id, 'local-complete', args.acceptance), ensure_ascii=False))
        elif args.action == 'internal-zip':
            if not args.candidate_id:
                parser.error('internal-zip requires --candidate-id')
            print(json.dumps(internal_zip(args.candidate_id), ensure_ascii=False))
        elif args.action == 'release-candidate':
            print(json.dumps(release_candidate(args.candidate_id), ensure_ascii=False))
        elif args.action == 'dev-run':
            print(json.dumps(dev_run(args.channel, args.component, args.restart_gui, args.smoke), ensure_ascii=False))
        elif args.action == 'dev-sync':
            print(json.dumps(dev_sync(args.channel), ensure_ascii=False))
        elif args.action == 'dev-prepare':
            print(json.dumps(dev_prepare(args.channel), ensure_ascii=False))
        elif args.action == 'dev-build':
            print(json.dumps(dev_build(args.target, args.explain), ensure_ascii=False))
        elif args.action == 'build':
            build()
        elif args.action == 'version':
            create_version(version, args.inherit)
        else:
            sync(ROOT / 'versions' / version)


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, RuntimeError, subprocess.CalledProcessError) as error:
        print(f'AIMe operation failed: {error}', file=sys.stderr)
        sys.exit(1)
