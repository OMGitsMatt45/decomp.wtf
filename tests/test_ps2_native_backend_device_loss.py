"""Exercise the pinned backend's submission error path without a GPU."""

import os
from pathlib import Path
import shutil
import subprocess

import pytest

from decompnet.ps2_native.graphics_patch import _propagate_backend_device_loss
from tools.qualify_ps2_runtime import executable


BACKEND = Path('src/gfx/backends/sdlgpu/sdlgpu_backend.cpp')
METHODS = (
    ('    bool setError(std::string message) {\n', '\n    }\n'),
    ('    bool createDummyTexture() {\n', '\n    }\n'),
    ('void SdlGpuBackend::SubmitMany(', '\n}\n'),
)


def methods(source, output, arm):
    for index, (signature, close) in enumerate(METHODS):
        start = source.index(signature)
        end = source.index(close, start) + len(close)
        (output / f'{arm}-{index}.inc').write_text(source[start:end], encoding='utf-8')


def test_exported_backend_stops_on_vulkan_device_loss(tmp_path):
    sdk = os.environ.get('DECOMP_PS2_PORT_SDK')
    if not sdk:
        pytest.skip('set the pinned PS2 source to qualify backend submission')
    if not shutil.which('cmake'):
        pytest.fail('backend submission qualification requires CMake and C++20')

    source = tmp_path / BACKEND.name
    shutil.copyfile(Path(sdk) / BACKEND, source)
    methods(source.read_text(encoding='utf-8'), tmp_path, 'stock')
    _propagate_backend_device_loss(source)
    methods(source.read_text(encoding='utf-8'), tmp_path, 'patched')

    fixture = Path(__file__).with_name('fixtures')
    for name in ('ps2_native_backend_device_loss.cpp', 'ps2_native_backend_device_loss.inc'):
        shutil.copyfile(fixture / name, tmp_path / name)
    (tmp_path / 'CMakeLists.txt').write_text('''cmake_minimum_required(VERSION 3.24)
project(BackendDeviceLoss LANGUAGES CXX)
add_executable(backend_device_loss ps2_native_backend_device_loss.cpp)
target_compile_features(backend_device_loss PRIVATE cxx_std_20)
''', encoding='utf-8')
    build = tmp_path / 'build'
    for command in (['cmake', '-S', tmp_path, '-B', build, '-DCMAKE_BUILD_TYPE=Release'],
                    ['cmake', '--build', build, '--config', 'Release', '--parallel', '2']):
        done = subprocess.run(list(map(str, command)), capture_output=True, text=True, timeout=60)
        assert done.returncode == 0, done.stdout + done.stderr
    done = subprocess.run([str(executable(build, 'backend_device_loss'))],
                          capture_output=True, text=True, timeout=10)
    assert done.returncode == 0, done.stdout + done.stderr
