"""Incremental build, immutable test snapshot and resumable private GitHub sync."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import time
import zipfile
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
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary = path.with_name(path.name + '.tmp')
    temporary.write_text(json.dumps(value, ensure_ascii=False, indent=2) + '\n', encoding='utf-8', newline='\n')
    temporary.replace(path)


def sha(path):
    with Path(path).open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def run(args, *, cwd=ROOT, env=None, log=None):
    args = [str(arg) for arg in args]
    if log:
        Path(log).parent.mkdir(parents=True, exist_ok=True)
        with Path(log).open('w', encoding='utf-8') as output:
            result = subprocess.run(args, cwd=cwd, env=env, stdout=output, stderr=subprocess.STDOUT)
        if result.returncode:
            raise RuntimeError(f'{Path(args[0]).name} failed ({result.returncode}); see {log}')
        return ''
    return subprocess.run(args, cwd=cwd, env=env, check=True, capture_output=True,
                          text=True, encoding='utf-8', errors='replace').stdout.strip()


def identifier(value):
    if not re.fullmatch(r'v[0-9]+(?:\.[0-9]+)*(?:-[A-Za-z0-9.-]+)?', value):
        raise ValueError('Invalid version; use v1.23 or v1.24-test1')
    return value


def inventory(directory):
    return {p.relative_to(directory).as_posix(): sha(p)
            for p in sorted(directory.rglob('*')) if p.is_file()
            and '__pycache__' not in p.parts and p.suffix != '.pyc'}


def build():
    for path in (CMAKE, NINJA, VCVARS):
        if not path.is_file():
            raise FileNotFoundError(path)
    environment = dict(os.environ, VSLANG='1033', PYTHONDONTWRITEBYTECODE='1')
    output = run(['cmd.exe', '/d', '/s', '/c', f'call {VCVARS} -vcvars_ver=14.44 >nul && set'], env=environment)
    for line in output.splitlines():
        if '=' in line and not line.startswith('='):
            key, value = line.split('=', 1)
            environment[key] = value
    runtime = read(META)['runtime']
    args = [CMAKE, '-S', ROOT / 'workspace', '-B', BUILD, '-G', 'Ninja',
            '-DCMAKE_BUILD_TYPE=Release', f'-DCMAKE_MAKE_PROGRAM={NINJA.as_posix()}',
            '-DCMAKE_CUDA_COMPILER=D:/deps/TensorRT RTX/CUDA 12.9/bin/nvcc.exe',
            '-DOpenCV_DIR=D:/deps/opencv/opencv/build',
            f'-DPython3_EXECUTABLE={(ROOT / "shared/runtime" / runtime / "python/python.exe").as_posix()}']
    print('Configuring fixed incremental build...', flush=True)
    run(args, env=environment, log=BUILD / 'migration/configure.log')
    print('Building AIMe...', flush=True)
    run([CMAKE, '--build', BUILD, '--target', 'AIMe', '--parallel', '6'],
        env=environment, log=BUILD / 'migration/build.log')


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
    parser.add_argument('action', choices=('build', 'version', 'sync'))
    parser.add_argument('--version')
    parser.add_argument('--inherit', type=Path)
    args = parser.parse_args()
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
        if args.action == 'build':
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
