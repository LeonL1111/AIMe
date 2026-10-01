"""Verify the frozen native ZIP/compression/logging source inputs."""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from aime import ROOT, read, sha
from ToolchainChecks import tree_digest


def verify() -> dict:
    lock = read(ROOT / 'shared/native-dependencies.lock.json')
    if lock['schema'] != 'aime.v2.native-dependencies-lock.v1' or lock['status'] != 'complete':
        raise ValueError('Native dependency lock identity mismatch')
    total = 0
    for component in lock['components']:
        root = (ROOT / component['path']).resolve(strict=True)
        if not root.is_relative_to(ROOT / 'shared/third_party'):
            raise ValueError('Dependency root escapes third_party')
        count, digest = tree_digest(root)
        if count != component['source_files'] or digest != component['manifest_sha256']:
            raise ValueError(f'Frozen dependency source changed: {component["name"]}')
        for name in component['license_files']:
            if not (root / name).is_file():
                raise ValueError(f'Dependency license missing: {component["name"]}/{name}')
        total += count
    for name, expected in lock['project_file_sha256'].items():
        if sha(ROOT / name) != expected:
            raise ValueError(f'Frozen dependency configuration changed: {name}')
    return {'result': 'passed', 'components': len(lock['components']), 'source_files': total}


def self_check() -> None:
    from unittest.mock import patch
    verify()
    with patch(__name__ + '.tree_digest', return_value=(0, '0' * 64)):
        try:
            verify()
        except ValueError as error:
            if 'source changed' not in str(error):
                raise
        else:
            raise AssertionError('Changed dependency source was accepted')
    print('Dependency self-check passed: changed source fingerprints rejected.')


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
        print(f'Dependency verification failed: {error}', file=sys.stderr)
        raise SystemExit(1)
