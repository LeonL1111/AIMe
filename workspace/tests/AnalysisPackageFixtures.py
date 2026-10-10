"""Build isolated V1.23 analysis-package fixtures for regression tests."""

from __future__ import annotations

import copy
import argparse
import hashlib
import json
import random
import struct
import sys
import zipfile
import csv
from pathlib import Path

if __name__ == "__main__":
    sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import TrackingProfile as profile


MAIN_OVERRIDES: dict[str, float] = {
    "confidence.high": 0.55,
    "motion.observer_maneuver_innovation": 2.5,
    "control.normal_bandwidth_base": 62.0,
    "control.normal_bandwidth_center_coefficient": 3.0,
    "fire.bandwidth_base": 68.0,
    "fire.bandwidth_center_coefficient": 2.0,
    "fire.damping_base": 0.93,
    "fire.damping_center_coefficient": 0.02,
    "observer.maneuver_spectral_density": 48_000_000.0,
    "observer.maneuver_confidence_cap": 0.4,
    "observer.direction_change_confidence_cap": 0.0,
    "observer.direction_change_speed": 40.0,
    "observer.maneuver_duration": 60.0,
    "observer.confidence_recovery": 30.0,
    "prediction.actuation_delay": 24.0,
    "prediction.maximum_horizon": 36.0,
    "control.normal_damping_base": 0.88,
    "control.normal_damping_center_coefficient": 0.02,
    "gmc.velocity_full_residual": 0.25,
    "gmc.velocity_zero_residual": 0.5,
    "control.cs2_jacobian_calibration_x": 1.0,
    "control.cs2_jacobian_calibration_y": 0.94,
}

MEASUREMENT_OVERRIDES: dict[str, float] = {
    "observer.measurement_scale_max": 1.0,
    "observer.measurement_std_x_base": 0.5,
    "observer.measurement_std_y_base": 0.3,
}


def _write_analysis_zip(
    path: Path,
    profile_document: dict[str, object],
    manifest: profile.TrackingParameterManifest,
) -> None:
    profile_bytes = profile.encode_json_document(profile_document)
    package = {
        "schema": profile.ANALYSIS_PACKAGE_SCHEMA,
        "version": profile.VERSION_ID,
        "manifest_sha256": manifest.sha256,
        "files": [
            {
                "path": profile.PROFILE_MEMBER_NAME,
                "sha256": profile.sha256_bytes(profile_bytes),
                "size": len(profile_bytes),
            }
        ],
    }
    with zipfile.ZipFile(path, "w", compression=zipfile.ZIP_DEFLATED) as archive:
        archive.writestr(
            profile.PACKAGE_MANIFEST_NAME,
            profile.encode_json_document(package),
        )
        archive.writestr(profile.PROFILE_MEMBER_NAME, profile_bytes)


def create_analysis_package_fixtures(
    directory: Path,
    manifest: profile.TrackingParameterManifest,
) -> tuple[Path, Path]:
    """Create current-schema fixtures without copying a prior-version ZIP."""
    directory.mkdir(parents=True, exist_ok=True)
    default = profile.build_default_tracking_profile(
        manifest, created_at="2026-08-09T00:00:00+08:00"
    ).document()
    main = copy.deepcopy(default)
    for name, value in MAIN_OVERRIDES.items():
        if name not in main["parameters"]:
            raise AssertionError(f"fixture parameter is missing: {name}")
        if main["parameters"][name] == value:
            raise AssertionError(f"fixture override does not change its default: {name}")
        main["parameters"][name] = value
    main["profile_sha256"] = profile.tracking_profile_sha256(
        main["parameters"], manifest
    )

    measurement = copy.deepcopy(main)
    for name, value in MEASUREMENT_OVERRIDES.items():
        if measurement["parameters"][name] == value:
            raise AssertionError(f"measurement override does not change main: {name}")
        measurement["parameters"][name] = value
    measurement["profile_sha256"] = profile.tracking_profile_sha256(
        measurement["parameters"], manifest
    )

    main_path = directory / "AIMe-v1.23-test-main-22.analysis.zip"
    measurement_path = directory / "AIMe-v1.23-test-main-22-plus-3.analysis.zip"
    _write_analysis_zip(main_path, main, manifest)
    _write_analysis_zip(measurement_path, measurement, manifest)
    return main_path, measurement_path


def create_native_reader_fixtures(directory: Path, baseline: Path) -> None:
    """Generate small deterministic ZIP/security fixtures and verify Python-readable positives."""
    directory.mkdir(parents=True, exist_ok=True)
    raw = baseline.read_bytes()
    document = json.loads(raw)
    manifest = profile.load_tracking_manifest()
    index: list[dict[str, object]] = []

    def write(name: str, extra: dict[str, bytes] | None = None,
              compression: int = zipfile.ZIP_STORED, change=None,
              package_bytes: bytes | None = None, profile_bytes: bytes = raw,
              additions: list[tuple[object, bytes]] | None = None, zip64: bool = False) -> Path:
        files = {profile.PROFILE_MEMBER_NAME: profile_bytes, **(extra or {})}
        package = {"schema": profile.ANALYSIS_PACKAGE_SCHEMA, "version": "v1.23",
                   "manifest_sha256": manifest.sha256,
                   "files": [{"path": key, "sha256": hashlib.sha256(value).hexdigest(),
                              "size": len(value)} for key, value in files.items()]}
        if change:
            change(package)
        path = directory / name
        with zipfile.ZipFile(path, "w", compression=compression) as archive:
            for key, data in {profile.PACKAGE_MANIFEST_NAME: package_bytes or profile.encode_json_document(package), **files}.items():
                info = zipfile.ZipInfo(key)
                info.compress_type = compression
                with archive.open(info, "w", force_zip64=zip64) as output:
                    output.write(data)
            for key, data in additions or []:
                archive.writestr(key, data)
        return path

    def record(path: Path, error: str = "", oracle: bool = False) -> None:
        if oracle:
            decoded = profile.load_tracking_profile(path, manifest)
            assert decoded.profile_sha256 == document["profile_sha256"]
        index.append({"path": path.name, "error": error, "oracle": oracle})

    def patch(path: Path, offset: int, fmt: str, value: int, signature: bytes = b"PK\x01\x02", all_entries: bool = False) -> None:
        data = bytearray(path.read_bytes())
        cursor = 0
        while (cursor := data.find(signature, cursor)) >= 0:
            struct.pack_into(fmt, data, cursor + offset, value)
            cursor += 4
            if not all_entries:
                break
        path.write_bytes(data)

    for method in [zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED, zipfile.ZIP_BZIP2,
                   zipfile.ZIP_LZMA, zipfile.ZIP_ZSTANDARD]:
        record(write(f"valid-method-{method}.zip", {"nested/trace.csv": b"x,y\n1,2\n"}, method), oracle=True)
    record(write("valid-zip64-local.zip", zip64=True), oracle=True)
    path = write("valid-zip64-eocd.zip")
    data = path.read_bytes(); offset = data.rfind(b"PK\x05\x06")
    _, _, _, count, _, size, start, _ = struct.unpack_from("<4s4H2LH", data, offset)
    record64 = struct.pack("<4sQ2H2L4Q", b"PK\x06\x06", 44, 45, 45, 0, 0, count, count, size, start)
    locator = struct.pack("<4sLQL", b"PK\x06\x07", 0, offset, 1)
    end = struct.pack("<4s4H2LH", b"PK\x05\x06", 0, 0, 65535, 65535, 0xffffffff, 0xffffffff, 0)
    path.write_bytes(data[:offset] + record64 + locator + end); record(path, oracle=True)
    record(write("valid-directories.zip", additions=[("nested/", b"")]), oracle=True)
    record(write("valid-optional-size.zip", change=lambda p: p["files"][0].pop("size")), oracle=True)
    record(write("valid-unicode.zip", {"报告.csv": b"x"}), oracle=True)
    path = write("valid-cp437.zip", {"x.txt": b"x"}, change=lambda p: p["files"][-1].update(path="é.txt"))
    path.write_bytes(path.read_bytes().replace(b"x.txt", b"\x82.txt")); record(path, oracle=True)
    large = random.Random(20261004).randbytes(2 * 1024 * 1024)
    record(write("valid-stream.zip", {"blob.bin": large}, zipfile.ZIP_DEFLATED), oracle=True)
    record(write("legacy-large-result.zip", {"run.json": large}), oracle=True)
    record(write("legacy-malformed-result.zip", {"performance_telemetry.json": b'{not JSON'}), oracle=True)
    path = write("valid-empty-blocks.zip", {"zz-empty.bin": b""})
    data = bytearray(path.read_bytes())
    central = data.index(b"PK\x01\x02"); local = data.rfind(b"PK\x03\x04", 0, central)
    start = local + 30 + struct.unpack_from("<H", data, local + 26)[0]
    payload = b"\x00\x00\x00\xff\xff" * (8 * 1024 * 1024) + b"\x03\x00"
    data[start:start] = payload; central += len(payload)
    struct.pack_into("<H", data, local + 8, 8); struct.pack_into("<L", data, local + 18, len(payload))
    cursor = central
    while data[cursor:cursor + 4] == b"PK\x01\x02":
        length = struct.unpack_from("<H", data, cursor + 28)[0]
        if data[cursor + 46:cursor + 46 + length] == b"zz-empty.bin":
            struct.pack_into("<H", data, cursor + 10, 8); struct.pack_into("<L", data, cursor + 20, len(payload))
        cursor += 46 + length + struct.unpack_from("<H", data, cursor + 30)[0] + struct.unpack_from("<H", data, cursor + 32)[0]
    struct.pack_into("<L", data, cursor + 16, central)
    path.write_bytes(data); record(path, oracle=True)
    for name in ["../outside", "/absolute", "C:/drive", "back\\slash", "x/../../escape"]:
        path = write(f"unsafe-{len(index)}.zip", additions=[(name, b"x")])
        if "\\" in name:
            path.write_bytes(path.read_bytes().replace(name.replace("\\", "/").encode(), name.encode()))
        record(path, "PACKAGE_PATH")
    record(write("duplicate.zip", additions=[("PACKAGE.JSON", b"x")]), "PACKAGE_DUPLICATE_MEMBER")
    record(write("duplicate-unicode.zip", additions=[("Straße.txt", b"x"), ("STRASSE.txt", b"x")]), "PACKAGE_DUPLICATE_MEMBER")
    path = write("nul-name.zip", additions=[("nulname", b"x")])
    path.write_bytes(path.read_bytes().replace(b"nulname", b"nul\x00ame")); record(path, "PACKAGE_PATH")
    path = write("utf8-name.zip", additions=[("名字", b"x")])
    name = "名字".encode(); path.write_bytes(path.read_bytes().replace(name, b"\xff" + name[1:])); record(path, "PACKAGE_PATH_ENCODING")
    symbolic = zipfile.ZipInfo("link"); symbolic.create_system = 3; symbolic.external_attr = 0o120777 << 16
    record(write("symlink.zip", additions=[(symbolic, b"target")]), "PACKAGE_SYMLINK")
    path = write("encrypted.zip"); patch(path, 8, "<H", 1); patch(path, 6, "<H", 1, b"PK\x03\x04"); record(path, "PACKAGE_ENCRYPTED")
    path = write("method.zip"); patch(path, 10, "<H", 98); record(path, "PACKAGE_METHOD")
    record(write("count.zip", additions=[(f"extra-{n}", b"") for n in range(127)]), "PACKAGE_MEMBER_COUNT")
    path = write("member-size.zip"); patch(path, 24, "<L", 2 * 1024**3 + 1); record(path, "PACKAGE_MEMBER_SIZE")
    path = write("total-size.zip", {"a": b"a", "b": b"b"})
    patch(path, 20, "<L", 2 * 1024**3, all_entries=True); patch(path, 24, "<L", 2 * 1024**3, all_entries=True); record(path, "PACKAGE_TOTAL_SIZE")
    record(write("ratio.zip", {"blob.bin": b"x" * (2 * 1024 * 1024)}, zipfile.ZIP_DEFLATED), "PACKAGE_COMPRESSION_RATIO")
    record(write("json-size.zip", package_bytes=b" " * (1024 * 1024 + 1)), "PACKAGE_JSON_SIZE")
    record(write("profile-size.zip", profile_bytes=b" " * (1024 * 1024 + 1)), "PACKAGE_JSON_SIZE")
    path = write("broken.zip"); path.write_bytes(path.read_bytes()[:-22]); record(path, "PACKAGE_ZIP_OPEN")
    path = write("local-name.zip"); data = bytearray(path.read_bytes()); data[30] = ord("X"); path.write_bytes(data); record(path, "PACKAGE_LOCAL_HEADER")
    path = write("crc.zip"); patch(path, 16, "<L", 0); record(path, "PACKAGE_MEMBER_CRC")
    path = write("trailing-bad-crc.zip", compression=zipfile.ZIP_DEFLATED)
    data = bytearray(path.read_bytes()); central = data.index(b"PK\x01\x02")
    size = struct.unpack_from("<L", data, central + 20)[0]; extra = data[30 + struct.unpack_from("<H", data, 26)[0] + size]
    struct.pack_into("<L", data, central + 20, size + 1); struct.pack_into("<L", data, 18, size + 1)
    struct.pack_into("<L", data, central + 16, 0); struct.pack_into("<L", data, 14, 0)
    assert extra == ord("P"); path.write_bytes(data); record(path, "PACKAGE_MEMBER_CRC")
    path = write("lzma-memory.zip", compression=zipfile.ZIP_LZMA)
    data = bytearray(path.read_bytes()); start = 30 + struct.unpack_from("<H", data, 26)[0]
    struct.pack_into("<L", data, start + 5, 0xffffffff); path.write_bytes(data); record(path, "PACKAGE_DECODER_MEMORY")
    record(write("manifest-hash.zip", change=lambda p: p.update(manifest_sha256="0" * 64)), "PACKAGE_PARAMETER_MANIFEST")
    record(write("member-hash.zip", change=lambda p: p["files"][0].update(sha256="0" * 64)), "PACKAGE_FILE_HASH")
    record(write("file-set.zip", additions=[("unlisted", b"x")]), "PACKAGE_FILE_SET")
    record(write("file-size.zip", change=lambda p: p["files"][0].update(size=0)), "PACKAGE_FILE_SIZE")
    record(write("size-bool.zip", change=lambda p: p["files"][0].update(size=True)), "PACKAGE_FILE_SIZE")
    record(write("version.zip", change=lambda p: p.update(version="v1.22")), "PACKAGE_VERSION")
    record(write("schema.zip", change=lambda p: p.update(schema="unknown")), "PACKAGE_SCHEMA")
    record(write("benchmark.zip", change=lambda p: p.update(schema="aime.benchmark.analysis-package", schema_version="1.0.0")), "BENCH_VERSIONS")
    record(write("duplicate-json.zip", package_bytes=b'{"schema":"a","schema":"b"}'), "PACKAGE_JSON_DUPLICATE_KEY")
    bad = json.loads(raw); bad["profile_sha256"] = "0" * 64
    record(write("profile-hash.zip", profile_bytes=profile.encode_json_document(bad)), "PROFILE_PROFILE_HASH_MISMATCH")
    legacy_root = Path(__file__).resolve().parents[2] / "docs/baseline/fixtures"
    legacy_manifest = profile.load_tracking_manifest(
        legacy_root / "TRACKING_PARAMETERS.json",
        expected_sha256="5F9DFC1FDAE53F8DA073ED9B4B7656CA457BE9BCDA08DD12BDE97BEC802794CC",
    )
    legacy_raw = (legacy_root / "default_profile.json").read_bytes()
    legacy_document = json.loads(legacy_raw)
    profile.validate_tracking_profile_document(legacy_document, legacy_manifest)
    (directory / "legacy-profile.json").write_bytes(legacy_raw)
    write("legacy-129.zip", profile_bytes=legacy_raw,
          change=lambda p: p.update(manifest_sha256=legacy_manifest.sha256))
    write("legacy-package-current-profile.zip",
          change=lambda p: p.update(manifest_sha256=legacy_manifest.sha256))
    write("current-package-legacy-profile.zip", profile_bytes=legacy_raw)
    corrupt = copy.deepcopy(legacy_document)
    corrupt["profile_sha256"] = "0" * 64
    (directory / "legacy-profile-bad-hash.json").write_bytes(profile.encode_json_document(corrupt))
    write("legacy-profile-bad-hash.zip", profile_bytes=profile.encode_json_document(corrupt),
          change=lambda p: p.update(manifest_sha256=legacy_manifest.sha256))
    write("legacy-file-bad-hash.zip", profile_bytes=legacy_raw,
          change=lambda p: (p.update(manifest_sha256=legacy_manifest.sha256),
                            p["files"][0].update(sha256="0" * 64)))
    write("legacy-unknown-manifest.zip", profile_bytes=legacy_raw,
          change=lambda p: p.update(manifest_sha256="0" * 64))
    for name, changes in (
        ("non-default", {"association.low_max_cost": 0.56}),
        ("head-body", {"selection.body_first_head_fallback_enabled": True,
                       "control.body_anchor_offset_ratio": 0.2}),
        ("derived", {"gmc.grid_size": 5, "gmc.max_features": 250}),
    ):
        variant = copy.deepcopy(legacy_document)
        variant["parameters"].update(changes)
        variant["profile_sha256"] = profile.tracking_profile_sha256(variant["parameters"], legacy_manifest)
        profile.validate_tracking_profile_document(variant, legacy_manifest)
        variant_raw = profile.encode_json_document(variant)
        (directory / ("legacy-" + name + ".json")).write_bytes(variant_raw)
        write("legacy-" + name + ".zip", profile_bytes=variant_raw,
              change=lambda p: p.update(manifest_sha256=legacy_manifest.sha256))
    (directory / "profile.json").write_bytes(raw)
    (directory / "index.json").write_text(json.dumps({"result": "passed", "profile_sha256": document["profile_sha256"],
        "profile_document_sha256": hashlib.sha256(raw).hexdigest(),
        "legacy_profile_sha256": legacy_document["profile_sha256"],
        "legacy_manifest_sha256": legacy_manifest.sha256,
        "legacy_profile_document_sha256": hashlib.sha256(legacy_raw).hexdigest(),
        "cases": index}, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(json.dumps({"result": "passed", "fixtures": len(index), "oracle_positive": sum(bool(i["oracle"]) for i in index)}))


def create_benchmark_reader_fixtures(directory: Path, baseline: Path) -> None:
    root = Path(__file__).resolve().parents[1]
    sys.path.insert(0, str(root / 'benchmark'))
    import BenchmarkContracts as contracts
    from BenchmarkResult import ResultWriter, SessionContractSnapshot
    snapshot = SessionContractSnapshot({'scenario': 'synthetic-reader-fixture'})
    source = contracts.read_document(root / 'benchmark/fixtures/result_1.0.0.json')['source']
    raw_profile = baseline.read_bytes()
    profile_document = contracts.decode_document(raw_profile)
    source.update(profile_document_sha256=contracts.sha256(raw_profile),
                  profile_canonical_sha256=profile_document['profile_sha256'].lower(),
                  parameter_manifest_sha256=profile_document['manifest_sha256'].lower())
    source['components']['benchmark'] = source['producer_id']
    streams = snapshot.definition('samples')['streams']
    collection = {'samples_schema_version': '1.0.0', 'stream_ids': [item['stream_id'] for item in streams],
                  'fields': {item['stream_id']: item['fields'] for item in streams}}
    writer = ResultWriter(directory / 'benchmark-writer', snapshot, source, collection, raw_profile)
    for stream in streams:
        with writer.path(stream['file']).open('w', encoding='utf-8-sig', newline='') as handle:
            csv.DictWriter(handle, fieldnames=stream['fields'], extrasaction='raise').writeheader()
    writer.write_json('parameter_snapshot.json', {'schema': 'aimer.v1.23.parameter-snapshot.v1', 'status': 'unavailable'})
    writer.publish_package({'status': 'complete', 'synthetic': True})
    names = [member['path'] for member in snapshot.definition('package')['members']]
    original = {name: writer.path(name).read_bytes() for name in names}
    manifest = contracts.read_document(writer.path('package.json'))
    cases = []

    def publish(name, change=None, error='', state='current', verified=True, metric_count=79):
        files = dict(original)
        package = copy.deepcopy(manifest)
        if change:
            change(files, package)
        if 'run.json' in files:
            run = json.loads(files['run.json'])
            for artifact in run.get('artifacts', []):
                data = files[artifact['path']]
                artifact.update(sha256=contracts.sha256(data), size=len(data))
            files['run.json'] = contracts.canonical(run)
            files['summary.md'] = ('# Synthetic Benchmark fixture\n\nsource run.json SHA: `' + contracts.sha256(files['run.json']) + '`\n').encode()
        for member in package['members']:
            data = files[member['path']]
            member.update(sha256=contracts.sha256(data), size=len(data))
        path = directory / name
        with zipfile.ZipFile(path, 'w', compression=zipfile.ZIP_DEFLATED) as archive:
            archive.writestr('package.json', contracts.canonical(package))
            for file, data in files.items():
                archive.writestr(file, data)
        cases.append({'path': name, 'error': error, 'state': state, 'verified': verified, 'metric_count': metric_count})

    def future(files, package, major=False):
        versions = copy.deepcopy(package['benchmark_versions'])
        for family, reference in versions.items():
            reference.update(schema_version='2.0.0' if major else '1.1.0', definition_sha256='a' * 64)
        package.update(schema_version='2.0.0' if major else '1.1.0', benchmark_versions=versions)
        for name, data in list(files.items()):
            if not name.endswith('.json') or name in ('parameter_profile.json', 'parameter_snapshot.json'):
                continue
            value = json.loads(data)
            if 'benchmark_versions' in value:
                value['benchmark_versions'] = versions
            if 'schema_version' in value:
                value['schema_version'] = '2.0.0' if major else '1.1.0'
            if 'collection' in value:
                value['collection']['samples_schema_version'] = '2.0.0' if major else '1.1.0'
            if name == 'run.json':
                if major:
                    value['metrics'] = 'opaque future metrics'
                else:
                    value['optional_extension'] = {'retained': True}
                    value['metrics']['future_metric'] = {'value': 22.5, 'status': 'available', 'unit': 'ms', 'valid_sample_count': None}
            if name == 'metrics_spec.json' and not major:
                value['metrics'].append({'metric_id': 'future_metric', 'unit': 'ms',
                    'expression': '__import__("pathlib").Path("' + str(directory / 'executed-marker').replace('\\', '/') + '").touch()'})
            files[name] = contracts.canonical(value)

    publish('b03-current.zip')
    publish('b03-minor.zip', lambda files, package: future(files, package), verified=False, metric_count=80)
    def optional_stream(files, package):
        future(files, package)
        samples = json.loads(files['samples_spec.json'])
        stream = {'stream_id': 'future_trace', 'file': 'future_trace.csv', 'fields': ['sample', 'value']}
        samples['streams'].append(stream)
        files['samples_spec.json'] = contracts.canonical(samples)
        files['future_trace.csv'] = b'\xef\xbb\xbfsample,value\r\n1,2\r\n'
        run = json.loads(files['run.json'])
        run['collection']['stream_ids'].append('future_trace')
        run['collection']['fields']['future_trace'] = stream['fields']
        run['artifacts'].extend([{'path': 'future_trace.csv', 'role': 'csv', 'sha256': None, 'size': None},
                                {'path': 'future_trace.csv.meta.json', 'role': 'csv-meta', 'sha256': None, 'size': None}])
        files['run.json'] = contracts.canonical(run)
        performance = json.loads(files['performance_telemetry.json'])
        performance['collection'] = run['collection']
        files['performance_telemetry.json'] = contracts.canonical(performance)
        sidecar = json.loads(files['metrics.csv.meta.json'])
        sidecar.update(stream_id='future_trace', file='future_trace.csv', fields=stream['fields'],
                       csv_sha256=contracts.sha256(files['future_trace.csv']), csv_size=len(files['future_trace.csv']))
        files['future_trace.csv.meta.json'] = contracts.canonical(sidecar)
        package['members'].extend([{'path': 'future_trace.csv', 'role': 'csv', 'schema': None},
                                  {'path': 'future_trace.csv.meta.json', 'role': 'csv-meta', 'schema': 'aime.benchmark.samples'}])
    publish('b03-minor-stream.zip', optional_stream, verified=False, metric_count=80)
    def orphan_sidecar(files, package):
        future(files, package)
        name = 'orphan.csv.meta.json'
        files[name] = b'not JSON'
        package['members'].append({'path': name, 'role': 'csv-meta', 'schema': 'aime.benchmark.samples'})
        run = json.loads(files['run.json'])
        run['artifacts'].append({'path': name, 'role': 'csv-meta', 'sha256': None, 'size': None})
        files['run.json'] = contracts.canonical(run)
    publish('b03-orphan-sidecar.zip', orphan_sidecar, error='PACKAGE_CSV_METADATA', verified=False)
    publish('b03-major.zip', lambda files, package: future(files, package, True), state='unsupported', verified=False, metric_count=0)
    def opaque_major(files, package):
        future(files, package, True)
        files.clear()
        files['result-v2.json'] = b'opaque future format'
        package['members'] = [{'path': 'result-v2.json', 'role': 'future', 'schema': 'future.result',
                               'sha256': contracts.sha256(files['result-v2.json']), 'size': len(files['result-v2.json'])}]
    publish('b03-major-layout.zip', opaque_major, state='unsupported', verified=False, metric_count=0)
    publish('b03-version-hash.zip', lambda files, package: package['benchmark_versions']['result'].update(definition_sha256='0' * 64), error='BENCH_DEFINITION_HASH')
    publish('b03-definition-bytes.zip', lambda files, package: files.update({'metrics_spec.json': files['metrics_spec.json'] + b' '}), error='BENCH_METRIC_DEFINITION_HASH')
    def bad_sidecar(files, package):
        value = json.loads(files['metrics.csv.meta.json'])
        value['csv_sha256'] = '0' * 64
        files['metrics.csv.meta.json'] = contracts.canonical(value)
    publish('b03-sidecar.zip', bad_sidecar, error='PACKAGE_CSV_METADATA')
    publish('b03-role.zip', lambda files, package: package['members'][0].update(role='csv'), error='PACKAGE_MEMBER_ROLE')
    legacy_raw = (Path(__file__).resolve().parents[2] / "docs/baseline/fixtures/default_profile.json").read_bytes()
    legacy_document = json.loads(legacy_raw)
    def legacy(files, package, field=None):
        files['parameter_profile.json'] = legacy_raw
        legacy_source = copy.deepcopy(package['source'])
        legacy_source.update(profile_document_sha256=contracts.sha256(legacy_raw),
                             profile_canonical_sha256=legacy_document['profile_sha256'].lower(),
                             parameter_manifest_sha256=legacy_document['manifest_sha256'].lower())
        if field:
            legacy_source[field] = '0' * 64
        package['source'] = legacy_source
        for name, data in list(files.items()):
            if not name.endswith('.json') or name in ('parameter_profile.json', 'parameter_snapshot.json'):
                continue
            value = json.loads(data)
            if 'source' in value:
                value['source'] = legacy_source
                files[name] = contracts.canonical(value)
    publish('b03-legacy-129.zip', legacy)
    for field in ('profile_document_sha256', 'profile_canonical_sha256', 'parameter_manifest_sha256'):
        publish('b03-legacy-' + field + '.zip',
                lambda files, package, field=field: legacy(files, package, field),
                error='PACKAGE_PROFILE_IDENTITY')
    def legacy_raw_tamper(files, package):
        legacy(files, package)
        files['parameter_profile.json'] += b' '
    publish('b03-legacy-raw-tamper.zip', legacy_raw_tamper, error='PACKAGE_PROFILE_IDENTITY')
    (directory / 'benchmark-index.json').write_bytes(contracts.canonical({'cases': cases}))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="Generate native-reader regression fixtures")
    parser.add_argument("--native-reader-fixtures", type=Path, required=True)
    parser.add_argument("--baseline", type=Path, required=True)
    args = parser.parse_args()
    create_native_reader_fixtures(args.native_reader_fixtures, args.baseline)
    create_benchmark_reader_fixtures(args.native_reader_fixtures, args.baseline)
