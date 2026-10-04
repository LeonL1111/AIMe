"""Verify the independently frozen r2 runtime and model without reading v1 files."""
from __future__ import annotations

import argparse
import json
import os
from pathlib import Path, PurePosixPath, PureWindowsPath
import re
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from aime import ROOT, read, sha


def checked_path(name: str) -> Path:
    if (not isinstance(name, str) or '\\' in name
            or PureWindowsPath(name).is_absolute() or PurePosixPath(name).is_absolute()
            or '..' in PurePosixPath(name).parts):
        raise ValueError('Runtime lock contains an invalid relative path')
    path = ROOT.joinpath(*PurePosixPath(name).parts)
    if not path.resolve(strict=True).is_relative_to(ROOT / 'shared'):
        raise ValueError(f'Runtime path escapes shared: {name}')
    for parent in (path, *path.parents):
        if parent.is_symlink() or parent.is_junction():
            raise ValueError(f'Runtime path is linked: {name}')
        if parent == ROOT:
            break
    return path


def verify() -> dict:
    lock = read(ROOT / 'shared/r2.lock.json')
    metadata = read(ROOT / 'AIMe.json')
    if lock['schema'] != 'aime.v2.runtime-lock.v1' or lock['runtime_id'] != metadata['runtime']:
        raise ValueError('Runtime lock identity mismatch')
    if not isinstance(lock['files'], dict) or not lock['files']:
        raise ValueError('Runtime lock must contain a nonempty file map')
    expected = dict(lock['files'])
    # Exactly one first-party isolation file supplements the unchanged supplier lock.
    isolation = ROOT / 'workspace/benchmark/python314._pth'
    if isolation.read_bytes() != b'Lib\nDLLs\n':
        raise ValueError('Private Python isolation configuration changed')
    if 'shared/runtime/r2/python/python314._pth' in expected:
        raise ValueError('First-party isolation path collides with a supplier file')
    expected['shared/runtime/r2/python/python314._pth'] = {
        'size': isolation.stat().st_size, 'sha256': sha(isolation)}
    actual = set()
    for directory in ('shared/runtime/r2', 'shared/models'):
        for base, dirs, names in os.walk(ROOT / directory):
            for name in (*dirs, *names):
                checked_path((Path(base) / name).relative_to(ROOT).as_posix())
            actual.update((Path(base) / name).relative_to(ROOT).as_posix() for name in names)
    if actual != set(expected):
        raise ValueError('Runtime/model file set differs from the lock')
    for name, entry in expected.items():
        if (not isinstance(entry, dict) or type(entry['size']) is not int or entry['size'] < 0
                or not isinstance(entry['sha256'], str)
                or not re.fullmatch(r'[0-9a-f]{64}', entry['sha256'])):
            raise ValueError(f'Invalid size/SHA metadata: {name}')
        path = checked_path(name)
        stat = path.stat()
        if stat.st_nlink != 1 or stat.st_size != entry['size'] or sha(path) != entry['sha256']:
            raise ValueError(f'Runtime file identity mismatch: {name}')
    contract = read(ROOT / 'workspace/MODEL_CONTRACT.json')
    if (lock['model']['path'] != contract['model_path']
            or sha(ROOT / 'workspace/MODEL_CONTRACT.json') != lock['model']['contract_sha256']
            or expected[contract['model_path']]['sha256'].upper() != contract['model_sha256']):
        raise ValueError('Model contract differs from frozen model')
    return {'runtime_id': lock['runtime_id'], 'files': len(expected),
            'pe_files': len(lock['pe_files']), 'result': 'passed'}


def self_check() -> None:
    from unittest.mock import patch
    verify()
    lock = read(ROOT / 'shared/r2.lock.json')
    name = next(iter(lock['files']))
    original_sha = sha
    with patch(__name__ + '.sha', side_effect=lambda p: '0' * 64 if p == ROOT / name else original_sha(p)):
        try:
            verify()
        except ValueError as error:
            if 'file identity mismatch' not in str(error):
                raise
        else:
            raise AssertionError('Changed file digest was accepted')
    for invalid in ('../outside.dll', 'D:/AIMe/shared/runtime/r1/example.dll'):
        try:
            checked_path(invalid)
        except ValueError:
            continue
        raise AssertionError('Unsafe runtime path was accepted')
    # Deny old-root filesystem/DLL access for the rest of this short-lived check.
    old_root = Path('D:/AIMe')
    def deny_old_root(event, args):
        if event in ('open', 'os.listdir', 'os.scandir', 'ctypes.dlopen') and args:
            name = args[0]
            if isinstance(name, (str, bytes, os.PathLike)):
                if Path(os.fsdecode(name)).resolve().is_relative_to(old_root):
                    raise PermissionError('v1 root unavailable during isolated runtime check')
    sys.addaudithook(deny_old_root)
    try:
        (old_root / 'AIMe.json').read_bytes()
    except PermissionError:
        pass
    else:
        raise AssertionError('Old-root access was not blocked')
    assert Path(sys.executable).resolve() == ROOT / 'shared/runtime/r2/python/python.exe'
    assert Path(sys.prefix).resolve() == ROOT / 'shared/runtime/r2/python'
    import ctypes, socket, csv, statistics, zipfile, zlib, bz2, lzma, ssl, sqlite3, tkinter
    assert ssl.OPENSSL_VERSION and sqlite3.sqlite_version
    assert zlib.decompress(zlib.compress(b'r2')) == b'r2'
    assert bz2.decompress(bz2.compress(b'r2')) == b'r2'
    assert lzma.decompress(lzma.compress(b'r2')) == b'r2'
    tcl = tkinter.Tcl()
    assert tcl.eval('info patchlevel').startswith('8.6.')
    assert Path(tcl.eval('info library')).resolve().is_relative_to(ROOT / 'shared/runtime/r2/python')
    sys.path.insert(0, str(ROOT / 'workspace/tools'))
    import AIMePaths
    import V123RuntimeContract
    assert AIMePaths.ROOT == ROOT and AIMePaths.RUNTIME_ROOT == ROOT / 'shared/runtime/r2'
    V123RuntimeContract.validate_fixed_model_file()
    env = V123RuntimeContract.build_fixed_runtime_env({'PATH': str(Path(os.environ['SystemRoot']) / 'System32')})
    for key in ('AIME_ROOT', 'AIME_SHARED_ROOT', 'AIME_TRT_RTX_MODEL', 'AIME_ORT_ROOT', 'AIME_CUDA_ROOT'):
        assert Path(env[key]).is_relative_to(ROOT), key
    verify()
    print('Runtime self-check passed: digest/path rejection, Python/Tcl/stdlib and model resolution with v1 root blocked.')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--self-check', action='store_true')
    args = parser.parse_args()
    try:
        if args.self_check:
            self_check()
        else:
            print(json.dumps(verify()))
    except (OSError, ValueError, KeyError) as error:
        print(f'Runtime verification failed: {error}', file=sys.stderr)
        raise SystemExit(1)
