"""Adapt the validated v2 context to the existing benchmark's path interface."""
from __future__ import annotations

import os
from pathlib import Path
import sys
from types import ModuleType


def install_paths(context, payload):
    paths = context['paths']
    module = ModuleType('AIMePaths')
    module.ROOT = (Path(paths['runtime_root']).parents[2] if context['artifact_origin'] == 'dev'
                   else Path(context['package_root']))
    module.VERSION_ID = context['app_version']
    module.RUNTIME_ID = context['runtime_id']
    module.VERSION_ROOT = Path(context['package_root'])
    module.DATA_DIR = Path(paths['state_root'])
    module.BENCHMARK_ROOT = Path(paths['benchmark_root'])
    module.RUNTIME_ROOT = Path(paths['runtime_root'])
    module.MODEL_ROOT = Path(paths['model_file']).parent
    module.MODEL_FILE = Path(paths['model_file'])
    module.CACHE_ROOT = Path(paths['cache_root'])
    module.EXECUTABLE = Path(paths['core_exe'])
    module.OPENCV_RUNTIME_BIN = (module.EXECUTABLE.parent if context['artifact_origin'] == 'candidate'
                                 else module.RUNTIME_ROOT / 'opencv/bin')
    module.CONTRACT_DIR = Path(payload) / 'contracts'
    module.RUNTIME_CONTEXT = context

    def runtime_environment(base):
        env = dict(base)
        candidate = context['artifact_origin'] == 'candidate'
        runtime = module.EXECUTABLE.parent if candidate else module.RUNTIME_ROOT
        env.update(AIME_ROOT=str(module.ROOT), AIME_VERSION=module.VERSION_ID,
                   AIME_VERSION_ROOT=str(module.VERSION_ROOT), AIME_EXE=str(module.EXECUTABLE),
                   AIME_SHARED_ROOT=str(runtime), AIME_TRT_RTX_ROOT=str(runtime),
                   AIME_ORT_ROOT=str(runtime if candidate else runtime / 'onnxruntime-win-x64-1.25.1'),
                   AIME_TRT_RTX_EP_ROOT=str(runtime if candidate else runtime / 'TensorRT-RTX-EP-ABI-v0.3.0-cu12'),
                   AIME_CUDA_ROOT=str(runtime if candidate else runtime / 'CUDA 12.9'), PYTHONDONTWRITEBYTECODE='1')
        directories = [runtime] if candidate else [runtime / 'opencv/bin', runtime,
                       runtime / 'onnxruntime-win-x64-1.25.1/lib',
                       runtime / 'TensorRT-RTX-EP-ABI-v0.3.0-cu12', runtime / 'CUDA 12.9/bin']
        env['PATH'] = os.pathsep.join([*(str(path) for path in directories), env.get('PATH', '')])
        return env

    module.runtime_environment = runtime_environment
    sys.modules['AIMePaths'] = module
    return module


def bind_session(value):
    module = sys.modules['AIMePaths']
    module.WORKER_LAUNCH = value
    module.RUNTIME_CACHE_PATH = value['runtime_cache_path']
    module.DATA_DIR = value['session_root']
    module.BENCHMARK_ROOT = value['output_dir']
