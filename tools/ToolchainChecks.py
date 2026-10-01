"""Verify locked build tools and SDK input fingerprints without changing the environment."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from aime import ROOT, read, sha


def tree_digest(root: Path) -> tuple[int, str]:
    if not root.is_dir():
        raise ValueError(f'Tool tree missing: {root}')
    entries = {}
    def fail(error):
        raise error
    for base, dirs, names in os.walk(root, onerror=fail):
        for name in (*dirs, *names):
            path = Path(base) / name
            if path.is_symlink() or path.is_junction():
                raise ValueError(f'Linked tool input: {path}')
        for name in names:
            path = Path(base) / name
            if path.stat().st_nlink != 1:
                raise ValueError(f'Hardlinked tool input: {path}')
            entries[path.relative_to(root).as_posix()] = {
                'size': path.stat().st_size, 'sha256': sha(path)}
    content = json.dumps(entries, sort_keys=True, separators=(',', ':')).encode()
    return len(entries), hashlib.sha256(content).hexdigest()


def verify(include_trees: bool) -> dict:
    lock = read(ROOT / 'shared/toolchain.lock.json')
    if lock['schema'] != 'aime.v2.toolchain-lock.v1' or lock['status'] != 'complete':
        raise ValueError('Toolchain lock identity/status mismatch')
    for name, entry in lock['files'].items():
        path = Path(name)
        if path.stat().st_size != entry['size'] or sha(path) != entry['sha256']:
            raise ValueError(f'Toolchain input changed: {name}')
    for entry in lock['pe_metadata']:
        path = Path(entry['path'])
        if sha(path) != entry['sha256']:
            raise ValueError(f'Toolchain PE changed: {path}')
        with path.open('rb') as handle:
            if handle.read(2) != b'MZ':
                raise ValueError(f'Invalid PE input: {path}')
            handle.seek(0x3c)
            offset = struct.unpack('<I', handle.read(4))[0]
            handle.seek(offset)
            if handle.read(4) != b'PE\0\0' or struct.unpack('<H', handle.read(2))[0] != 0x8664:
                raise ValueError(f'Toolchain PE is not AMD64: {path}')
    if include_trees:
        for entry in lock['trees']:
            count, digest = tree_digest(Path(entry['path']))
            if count != entry['file_count'] or digest != entry['manifest_sha256']:
                raise ValueError(f'Toolchain tree changed: {entry["path"]}')
    return {'result': 'passed', 'files': len(lock['files']),
            'pe_files': len(lock['pe_metadata']),
            'trees': len(lock['trees']) if include_trees else 0}


def self_check() -> None:
    from unittest.mock import patch
    verify(False)
    with patch(__name__ + '.sha', return_value='0' * 64):
        try:
            verify(False)
        except ValueError as error:
            if 'input changed' not in str(error):
                raise
        else:
            raise AssertionError('Changed tool bytes were accepted')
    with patch(__name__ + '.tree_digest', return_value=(0, '0' * 64)):
        try:
            verify(True)
        except ValueError as error:
            if 'tree changed' not in str(error):
                raise
        else:
            raise AssertionError('Changed SDK tree was accepted')
    print('Toolchain self-check passed: changed files and SDK trees rejected.')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--trees', action='store_true', help='Also hash all SDK/compiler input trees')
    parser.add_argument('--self-check', action='store_true')
    args = parser.parse_args()
    try:
        if args.self_check:
            self_check()
        else:
            print(json.dumps(verify(args.trees)))
    except (OSError, ValueError, KeyError, struct.error) as error:
        print(f'Toolchain verification failed: {error}', file=sys.stderr)
        raise SystemExit(1)
