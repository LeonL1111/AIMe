"""Cross-language runtime-context cases; all files belong to the native isolated fixture root."""
import argparse
import copy
import importlib.util
import io
import json
from pathlib import Path
from types import SimpleNamespace
from unittest import mock

source = Path(__file__).resolve().parents[1] / 'tools/RuntimeContext.py'
spec = importlib.util.spec_from_file_location('aime_v2_context', source)
context = importlib.util.module_from_spec(spec)
spec.loader.exec_module(context)


def rejects(operation, code):
    try:
        operation()
    except ValueError as error:
        assert str(error).startswith(code), (str(error), code)
    else:
        raise AssertionError('Invalid context accepted')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cases', required=True, type=Path)
    args = parser.parse_args()
    fixture_root = args.cases.resolve().parent
    project_root = Path(__file__).resolve().parents[2]
    assert context.within(fixture_root, project_root / 'build'), 'Fixture input must stay in v2 build'
    cases = json.loads(args.cases.read_text(encoding='utf-8'))
    assert len(cases) == 4
    for letter in reversed('ABCDEFGHIJKLMNOPQRSTUVWXYZ'):
        missing = Path(letter + ':/AIMe')
        if not Path(missing.anchor).exists():
            context.require_unprotected(fixture_root, (missing,))
            break
    for case in cases:
        options = {key: case[key] for key in ('consumer_file', 'developer_root', 'local_app_data_override')}
        value = context.load_context(case['file'], **options)
        assert value['build_id'] == case['expected_build_id']
        for key in ('data_root', 'state_root'):
            assert context.within(value['paths'][key], case['expected_' + key])
            assert context.within(case['expected_' + key], value['paths'][key])
        context.require_writable(value, Path(value['paths']['data_root']) / 'settings.json')
        rejects(lambda: context.require_writable(value, 'D:/AIMe/forbidden.json'), 'CTX_PROTECTED_ROOT')
        rejects(lambda: context.require_writable(value, Path(value['package_root']) / 'AIMe.exe'), 'CTX_WRITE_BOUNDARY')
    folder = fixture_root
    sample = cases[0]
    assert context.within(sample['file'], fixture_root), 'Fixture edit must stay in isolated root'
    original = Path(sample['file']).read_bytes()
    negative = Path(sample['file']).with_name('python-negative-context.json')
    assert context.within(negative, fixture_root)
    options = {key: sample[key] for key in ('consumer_file', 'developer_root', 'local_app_data_override')}
    try:
        value = json.loads(original)
        bad = copy.deepcopy(value)
        bad['app_version'] = 'v2.0'
        negative.write_text(json.dumps(bad), encoding='utf-8')
        rejects(lambda: context.load_context(negative, **options), 'CTX_APPLICATION_IDENTITY')
        bad = copy.deepcopy(value)
        bad['start_paused'] = False
        negative.write_text(json.dumps(bad), encoding='utf-8')
        rejects(lambda: context.load_context(negative, **options), 'CTX_START_PAUSED')
        bad = copy.deepcopy(value)
        bad['namespace_id'] = 'default'
        negative.write_text(json.dumps(bad), encoding='utf-8')
        rejects(lambda: context.load_context(negative, **options), 'CTX_NAMESPACE')
        bad = copy.deepcopy(value)
        bad['build_id'] = '0' * 64
        negative.write_text(json.dumps(bad), encoding='utf-8')
        rejects(lambda: context.load_context(negative, **options), 'CTX_BUILD_IDENTITY')
        bad = copy.deepcopy(value)
        bad['launch_parameters']['nested'] = {'AUTH_TOKEN': 'synthetic-public-test-value'}
        negative.write_text(json.dumps(bad), encoding='utf-8')
        rejects(lambda: context.load_context(negative, **options), 'CTX_INLINE_CREDENTIAL')
        bad = copy.deepcopy(value)
        bad['instance_id'] = '00000000-0000-0000-0000-000000000000'
        negative.write_text(json.dumps(bad), encoding='utf-8')
        rejects(lambda: context.load_context(negative, **options), 'CTX_UUID')
        negative.write_bytes(b'{"mode":"dev",' + original[1:])
        rejects(lambda: context.load_context(negative, **options), 'CTX_JSON_DUPLICATE_KEY')
    finally:
        if negative.exists():
            negative.unlink()
    rejects(lambda: context.checked_absolute(str(folder) + '/./file'), 'CTX_PATH_COMPONENT')
    rejects(lambda: context.checked_absolute(str(folder) + '/../file'), 'CTX_PATH_COMPONENT')
    rejects(lambda: context.checked_absolute('D:relative'), 'CTX_ABSOLUTE_PATH')
    for device in ('COM¹.txt', 'COM²', 'LPT³'):
        rejects(lambda: context.checked_absolute(str(folder / device)), 'CTX_PATH_COMPONENT')
    rejects(lambda: context.checked_absolute('\\\\?\\D:\\AIMe2.0'), 'CTX_DEVICE_PATH')
    oversized = folder / 'oversized-json.json'
    try:
        oversized.write_bytes(b' ' * (context.DOCUMENT_LIMIT + 1))
        rejects(lambda: context.read_json(oversized), 'CTX_FILE_SIZE')
    finally:
        oversized.unlink()
    growing = mock.Mock()
    growing.stat.return_value = SimpleNamespace(st_size=3)
    growing.open.side_effect = lambda *_: io.BytesIO(b'abcd')
    with mock.patch.object(context, 'checked_absolute', return_value=growing):
        rejects(lambda: context._bytes(folder / 'growth-fixture', 3), 'CTX_FILE_CHANGED')
    print('C++/Python runtime-context parity passed: four modes, identities, Unicode and rejected writes.')


if __name__ == '__main__':
    main()
