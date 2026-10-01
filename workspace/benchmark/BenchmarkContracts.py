# Required Notice: Copyright (c) 2026 AIMe
# Full license: PolyForm Noncommercial License 1.0.0
# Complete license text located at workspace/LICENSE
# https://polyformproject.org/licenses/noncommercial/1.0.0
"""Offline Benchmark contract identity and read-only legacy evidence checks."""
from __future__ import annotations

import hashlib
import json
import math
from pathlib import Path, PurePosixPath
import re

CONTRACT_ROOT = Path(__file__).resolve().parent / 'contracts'
DOCUMENT_LIMIT = 1_048_576
_PRE_RELEASE = r'(?:0|[1-9][0-9]*|[0-9]*[A-Za-z-][0-9A-Za-z-]*)'
SEMVER_PATTERN = (r'(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)'
                  + rf'(?:-{_PRE_RELEASE}(?:\.{_PRE_RELEASE})*)?'
                  + r'(?:\+[0-9A-Za-z-]+(?:\.[0-9A-Za-z-]+)*)?')
FAMILIES = {
    'samples': 'aime.benchmark.samples',
    'result': 'aime.benchmark.result',
    'metrics_spec': 'aime.benchmark.metrics',
    'package': 'aime.benchmark.analysis-package',
}


class ContractError(ValueError):
    """Stable contract validation diagnostic."""


def _fail(code):
    raise ContractError(code)


def _pairs(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            _fail('BENCH_JSON_DUPLICATE_KEY')
        result[key] = value
    return result


def _shape(value, depth=0):
    if depth > 32:
        _fail('BENCH_JSON_DEPTH')
    if isinstance(value, str):
        value.encode('utf-8', errors='strict')
    elif isinstance(value, dict):
        for key, item in value.items():
            key.encode('utf-8', errors='strict')
            _shape(item, depth + 1)
    elif isinstance(value, list):
        for item in value:
            _shape(item, depth + 1)
    elif isinstance(value, float) and not math.isfinite(value):
        _fail('BENCH_JSON_NONFINITE')


def decode_document(raw):
    if not isinstance(raw, bytes) or len(raw) > DOCUMENT_LIMIT:
        _fail('BENCH_JSON_SIZE')
    try:
        value = json.loads(raw.decode('utf-8-sig'), object_pairs_hook=_pairs,
                           parse_constant=lambda _: _fail('BENCH_JSON_NONFINITE'))
        _shape(value)
    except (UnicodeError, json.JSONDecodeError, RecursionError):
        _fail('BENCH_JSON_INVALID')
    if not isinstance(value, dict):
        _fail('BENCH_JSON_OBJECT')
    return value


def _read_bytes(file):
    try:
        with Path(file).open('rb') as stream:
            raw = stream.read(DOCUMENT_LIMIT + 1)
    except OSError:
        _fail('BENCH_FILE_READ')
    if len(raw) > DOCUMENT_LIMIT:
        _fail('BENCH_JSON_SIZE')
    return raw


def read_document(file):
    return decode_document(_read_bytes(file))


def sha256(raw):
    return hashlib.sha256(raw).hexdigest()


def canonical(value):
    try:
        return json.dumps(value, sort_keys=True, separators=(',', ':'), ensure_ascii=False,
                          allow_nan=False).encode('utf-8')
    except (TypeError, ValueError, UnicodeError):
        _fail('BENCH_CANONICAL_JSON')


def _hash(value):
    if not isinstance(value, str) or re.fullmatch('[0-9a-f]{64}', value) is None:
        _fail('BENCH_HASH')


def _file(root, relative):
    if not isinstance(relative, str) or '\\' in relative or ':' in relative:
        _fail('BENCH_CONTRACT_PATH')
    path = PurePosixPath(relative)
    if path.is_absolute() or any(part in ('', '.', '..') for part in relative.split('/')):
        _fail('BENCH_CONTRACT_PATH')
    result = Path(root) / path
    if result.is_symlink() or result.is_junction() or not result.resolve().is_relative_to(Path(root).resolve()):
        _fail('BENCH_CONTRACT_PATH')
    return result


def load_registry(root=CONTRACT_ROOT):
    root = Path(root)
    registry = read_document(root / 'registry.json')
    if registry.get('schema') != 'aime.benchmark.contract-registry.v1':
        _fail('BENCH_REGISTRY_SCHEMA')
    entries = registry.get('entries')
    if not isinstance(entries, list) or not entries or len(entries) > 128:
        _fail('BENCH_REGISTRY_ENTRIES')
    seen = set()
    families = set()
    for entry in entries:
        if not isinstance(entry, dict):
            _fail('BENCH_REGISTRY_ENTRY')
        family, version = entry.get('family'), entry.get('schema_version')
        if family not in FAMILIES or entry.get('schema') != FAMILIES[family]:
            _fail('BENCH_FAMILY')
        if not isinstance(version, str) or re.fullmatch(SEMVER_PATTERN, version) is None:
            _fail('BENCH_VERSION')
        key = (family, version)
        if key in seen:
            _fail('BENCH_REGISTRY_DUPLICATE')
        seen.add(key)
        families.add(family)
        files = entry.get('files')
        if not isinstance(files, list) or not 1 <= len(files) <= 32:
            _fail('BENCH_REGISTRY_FILES')
        paths = []
        for record in files:
            if not isinstance(record, dict) or set(record) != {'path', 'sha256'}:
                _fail('BENCH_REGISTRY_FILE')
            _hash(record['sha256'])
            file = _file(root, record['path'])
            raw = _read_bytes(file)
            if sha256(raw) != record['sha256']:
                _fail('BENCH_DEFINITION_CHANGED')
            decode_document(raw)
            paths.append(record['path'])
        if paths != sorted(paths) or len(set(paths)) != len(paths):
            _fail('BENCH_REGISTRY_FILES')
        if entry.get('schema_path') not in paths or entry.get('definition_path') not in paths:
            _fail('BENCH_REGISTRY_FILES')
        _hash(entry.get('definition_sha256'))
        if sha256(canonical(files)) != entry['definition_sha256']:
            _fail('BENCH_DEFINITION_CHANGED')
        definition = read_document(_file(root, entry['definition_path']))
        if definition.get('schema', definition.get('family')) != FAMILIES[family] or definition.get('schema_version') != version:
            _fail('BENCH_DEFINITION_IDENTITY')
    if families != set(FAMILIES):
        _fail('BENCH_REGISTRY_FAMILIES')
    legacy = registry.get('legacy')
    if not isinstance(legacy, dict) or legacy.get('package_schema') != 'aimer.v1.23.analysis-package.v1' or legacy.get('performance_schema') != 'aimer.v1.16.performance.v1':
        _fail('BENCH_LEGACY_SCHEMA')
    _hash(legacy.get('definition_sha256'))
    file = _file(root, legacy.get('definition_path'))
    raw = _read_bytes(file)
    if sha256(raw) != legacy['definition_sha256']:
        _fail('BENCH_DEFINITION_CHANGED')
    document = decode_document(raw)
    if document.get('definition_id') != legacy.get('trusted_definition_id') or document.get('new_metrics_version') is not None:
        _fail('BENCH_LEGACY_EVIDENCE')
    artifacts = legacy.get('trusted_artifacts', [])
    if not isinstance(artifacts, list) or len(artifacts) > 128:
        _fail('BENCH_LEGACY_EVIDENCE')
    hashes = set()
    for artifact in artifacts:
        if not isinstance(artifact, dict) or not isinstance(artifact.get('source_kind'), str):
            _fail('BENCH_LEGACY_EVIDENCE')
        _hash(artifact.get('sha256'))
        if artifact['sha256'] in hashes:
            _fail('BENCH_LEGACY_EVIDENCE')
        hashes.add(artifact['sha256'])
    return registry


def version_references(registry):
    references = {}
    for family in FAMILIES:
        matches = [entry for entry in registry['entries'] if entry['family'] == family and entry['schema_version'] == '1.0.0']
        if len(matches) != 1:
            _fail('BENCH_VERSION_UNSUPPORTED')
        references[family] = {key: matches[0][key] for key in ('schema', 'schema_version', 'definition_sha256')}
    return references


def validate_versions(references, registry):
    if not isinstance(references, dict) or set(references) != set(FAMILIES):
        _fail('BENCH_VERSION_REFERENCES')
    for family, reference in references.items():
        if not isinstance(reference, dict) or set(reference) != {'schema', 'schema_version', 'definition_sha256'}:
            _fail('BENCH_VERSION_REFERENCE')
        matches = [entry for entry in registry['entries'] if entry['family'] == family and entry['schema_version'] == reference['schema_version']]
        if len(matches) != 1:
            _fail('BENCH_VERSION_UNSUPPORTED')
        if any(reference[key] != matches[0][key] for key in reference):
            _fail('BENCH_VERSION_IDENTITY')


def classify_legacy(raw, registry):
    """Only exact local evidence mappings grant a frozen legacy definition identity."""
    value = decode_document(raw)
    identity = value.get('schema')
    legacy = registry['legacy']
    if identity not in (None, legacy['package_schema'], legacy['performance_schema']):
        _fail('BENCH_LEGACY_SCHEMA')
    raw_hash = sha256(raw)
    evidence = [item for item in legacy.get('trusted_artifacts', []) if item.get('sha256') == raw_hash]
    if len(evidence) > 1:
        _fail('BENCH_LEGACY_EVIDENCE')
    return {'classification': 'legacy_verified' if evidence else 'unversioned',
        'verification': 'baseline_verified' if evidence else 'definition_unverified',
        'metrics_version': None,
        'legacy_definition_id': legacy['trusted_definition_id'] if evidence else None,
        'legacy_definition_sha256': legacy['definition_sha256'] if evidence else None,
        'source_kind': evidence[0]['source_kind'] if evidence else 'unknown', 'raw_sha256': raw_hash}
