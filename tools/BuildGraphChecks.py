"""Check the four configured v2 build trees and their linked component records."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import struct
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from aime import ROOT, NINJA, read, sha


def verify(candidate):
    if not re.fullmatch(r'[A-Za-z0-9][A-Za-z0-9._-]*', candidate):
        raise ValueError('Invalid candidate identifier')
    presets = read(ROOT / 'workspace/CMakePresets.json')['configurePresets']
    assert [p['name'] for p in presets if not p.get('hidden')] == [
        'gui-dev', 'dev', 'full-release', 'test-release']
    trees = ['gui-dev', 'dev', f'full-release/{candidate}', 'test-release']
    result = {}
    for name in trees:
        tree = ROOT / 'build' / name
        cache = (tree / 'CMakeCache.txt').read_text(encoding='utf-8')
        commands = read(tree / 'compile_commands.json')
        assert all(Path(c['directory']).resolve() == tree.resolve() for c in commands)
        assert all(str(tree.resolve()).replace('\\', '/') in c['command'].replace('\\', '/')
                   or 'CMakeFiles' in c['command'] for c in commands)
        assert (tree / 'generated/GeneratedTrackingConfig.hpp').is_file()
        assert (tree / 'desktop/AIMeDesktop_autogen').is_dir()
        if name == 'gui-dev':
            assert 'AIME_BUILD_CORE:BOOL=FALSE' in cache
            assert not (tree / 'generated/GeneratedModelContract.hpp').exists()
            assert not any(s in cache for s in ['CMAKE_CUDA_COMPILER:', 'OpenCV_DIR:', 'Python3_EXECUTABLE:'])
        else:
            assert 'CMAKE_CXX_FLAGS_RELEASE:STRING=/O2 /Ob2 /DNDEBUG' in cache
            assert 'CMAKE_CUDA_FLAGS_RELEASE:STRING=-Xcompiler="-O2 -Ob2" -DNDEBUG' in cache
            cuda = [c for c in commands if c['file'].endswith('.cu')]
            assert len(cuda) == 1 and 'compute_89' in cuda[0]['command']
            assert '-std=c++17' in cuda[0]['command']
        components = ['desktop'] if name == 'gui-dev' else ['desktop', 'core']
        for component in components:
            target = 'AIMeDesktop' if component == 'desktop' else 'AIMeCore'
            exe = tree / 'bin' / component / ('AIMe.exe' if component == 'desktop' else 'AIMeCore.exe')
            record = read(exe.parent / (target + '.build.json'))
            raw = (tree / 'metadata' / (component + '.inputs.json')).read_text(encoding='utf-8')
            inputs = json.loads(raw)
            assert all(p in inputs['files'] for p in [
                'workspace/common/RuntimeContext.cpp', 'workspace/common/RuntimeContext.hpp',
                'workspace/common/RuntimeLog.cpp', 'workspace/common/RuntimeLog.hpp',
                'workspace/common/CacheCompatibility.cpp', 'workspace/common/CacheCompatibility.hpp',
                'workspace/common/JsonSupport.hpp', 'workspace/common/WindowsPath.hpp',
                'workspace/contracts/RuntimeContext.schema.json',
                'workspace/contracts/MODEL_CONTRACT.json', 'workspace/contracts/TRACKING_PARAMETERS.json',
                'workspace/defaults/settings.template.json', 'workspace/defaults/profile.template.json'])
            for folder in ('contracts', 'defaults'):
                for asset in (ROOT / 'workspace' / folder).glob('*.json'):
                    assert sha(tree / folder / asset.name) == sha(asset)
            if component == 'desktop':
                assert 'workspace/include/TrackingConfig.hpp' in inputs['files']
                assert 'workspace/include/ProfileCodec.hpp' in inputs['files']
                assert 'workspace/src/ProfileCodec.cpp' in inputs['files']
                assert not any(p in inputs['files'] for p in [
                    'workspace/include/RuntimeControl.hpp', 'workspace/include/MouseController.hpp',
                    'workspace/include/CoreRuntime.hpp', 'workspace/include/detector/Detector.hpp'])
                assert all(p in inputs['files'] for p in [
                    'workspace/desktop/app/main.cpp', 'workspace/desktop/app/MainWindow.cpp',
                    'workspace/desktop/ui/Pages.cpp', 'workspace/desktop/ui/Theme.cpp',
                    'workspace/desktop/resources/theme.qss'])
                assert 'workspace/desktop/services/PathService.cpp' in inputs['files']
                assert all(p in inputs['files'] for p in [
                    'workspace/desktop/services/ControlClient.cpp',
                    'workspace/desktop/services/ControlClient.hpp',
                    'workspace/desktop/services/LogService.cpp',
                    'workspace/desktop/services/LogService.hpp',
                    'workspace/desktop/models/LogModel.cpp',
                    'workspace/desktop/models/LogModel.hpp',
                    'workspace/desktop/services/PreviewOptions.hpp',
                    'workspace/desktop/services/HotkeyCodec.cpp',
                    'workspace/desktop/services/HotkeyCodec.hpp',
                    'workspace/desktop/ui/HotkeyEditor.cpp',
                    'workspace/desktop/ui/HotkeyEditor.hpp',
                    'workspace/desktop/services/ProfileCoordinator.cpp',
                    'workspace/desktop/services/ProfileCoordinator.hpp'])
                assert all(p in inputs['files'] for p in [
                    'workspace/desktop/models/RuntimeStateModel.cpp',
                    'workspace/desktop/models/RuntimeStateModel.hpp'])
                assert all(p in inputs['files'] for p in [
                    'workspace/desktop/models/ParameterEditModel.cpp',
                    'workspace/desktop/models/ParameterEditModel.hpp',
                    'workspace/desktop/models/ParameterTableModel.cpp',
                    'workspace/desktop/models/ParameterTableModel.hpp',
                    'workspace/desktop/ui/ParameterValueDelegate.cpp',
                    'workspace/desktop/ui/ParameterValueDelegate.hpp'])
                assert all(p in inputs['files'] for p in [
                    'workspace/desktop/services/DataMigration.cpp',
                    'workspace/desktop/services/DataMigration.hpp'])
                assert all(p in inputs['files'] for p in [
                    'workspace/contracts/DesktopSettings.schema.json',
                    'workspace/desktop/services/StoreFiles.cpp',
                    'workspace/desktop/services/StoreFiles.hpp',
                    'workspace/desktop/services/ProfileService.cpp',
                    'workspace/desktop/services/ProfileService.hpp',
                    'workspace/desktop/services/ConfigurationService.cpp',
                    'workspace/desktop/services/ConfigurationService.hpp',
                    'workspace/desktop/services/AnalysisPackageReader.cpp',
                    'workspace/desktop/services/AnalysisPackageReader.hpp',
                    'workspace/desktop/services/SettingsStore.cpp',
                    'workspace/desktop/services/SettingsStore.hpp'])
            else:
                assert 'workspace/include/AutoAim.h' in inputs['files']
                declarations = (ROOT / 'workspace/common/InferenceSources.inc').read_text(encoding='utf-8').splitlines()
                for declaration in declarations:
                    match = re.fullmatch(r'AIME_INFERENCE_SOURCE\("([A-Za-z0-9_./]+)"\)', declaration)
                    assert match, f'Invalid inference input: {declaration}'
                    assert 'workspace/' + match[1] in inputs['files'], f'Unrecorded inference input: {match[1]}'
            assert record['component_id'] == hashlib.sha256(raw.encode()).hexdigest()
            assert record['artifact_sha256'] == sha(exe)
            owner = read(ROOT / 'AIMe.json')
            assert (record['app_version'], record['runtime'], record['component']) == (owner['version'], owner['runtime'], component)
            assert all(sha(ROOT / p) == digest for p, digest in inputs['files'].items())
            with exe.open('rb') as handle:
                handle.seek(0x3c)
                pe = struct.unpack('<I', handle.read(4))[0]
                handle.seek(pe)
                assert handle.read(4) == b'PE\0\0'
                assert struct.unpack('<H', handle.read(2))[0] == 0x8664
                handle.seek(pe + 24 + 68)
                assert struct.unpack('<H', handle.read(2))[0] == (2 if component == 'desktop' else 3)
        deps = subprocess.check_output([str(NINJA), '-C', str(tree), '-t', 'deps',
                                        'CMakeFiles/aime_runtime.dir/common/BuildInfo.cpp.obj'])
        assert b'BuildInfo.hpp' in deps and b'GeneratedProjectConfig.hpp' in deps
        result[name] = {'components': components, 'header_dependencies': 'passed'}
    return {'result': 'passed', 'trees': result}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--candidate-id', required=True)
    args = parser.parse_args()
    print(json.dumps(verify(args.candidate_id)))
