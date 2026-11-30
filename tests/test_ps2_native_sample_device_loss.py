"""Check the pinned sample lookup with CPU-only stand-ins for GPU operations."""

import os
from pathlib import Path
import shutil
import subprocess

import pytest

from decompnet.ps2_native.graphics_patch import _preserve_sample_device_loss
from tools.qualify_ps2_runtime import executable


TARGET_SOURCE = Path('src/gfx/backends/sdlgpu/sdlgpu_targets.cpp')


def sample_lookup(source):
    start = source.index('GsSurface *GsTargetCache::findSampleSource(')
    end = source.index('\n}\n', start) + len('\n}\n')
    return source[start:end]


def test_exported_sample_lookup_preserves_vulkan_device_loss(tmp_path):
    sdk = os.environ.get('DECOMP_PS2_PORT_SDK')
    if not sdk:
        pytest.skip('set the pinned PS2 source to qualify sample lookup')
    if not shutil.which('cmake'):
        pytest.fail('sample lookup qualification requires CMake and C++20')

    source = tmp_path / 'vendor' / TARGET_SOURCE
    source.parent.mkdir(parents=True)
    shutil.copyfile(Path(sdk) / TARGET_SOURCE, source)
    (tmp_path / 'stock.inc').write_text(sample_lookup(source.read_text(encoding='utf-8')), encoding='utf-8')
    _preserve_sample_device_loss(source)
    (tmp_path / 'patched.inc').write_text(sample_lookup(source.read_text(encoding='utf-8')), encoding='utf-8')

    fixture = Path(__file__).with_name('fixtures') / 'ps2_native_sample_device_loss.cpp'
    shutil.copyfile(fixture, tmp_path / 'main.cpp')
    (tmp_path / 'CMakeLists.txt').write_text('''cmake_minimum_required(VERSION 3.24)
project(SampleDeviceLoss LANGUAGES CXX)
add_executable(sample_device_loss main.cpp)
target_compile_features(sample_device_loss PRIVATE cxx_std_20)
''', encoding='utf-8')
    build = tmp_path / 'build'
    for command in (['cmake', '-S', tmp_path, '-B', build, '-DCMAKE_BUILD_TYPE=Release'],
                    ['cmake', '--build', build, '--config', 'Release', '--parallel', '2']):
        done = subprocess.run(list(map(str, command)), capture_output=True, text=True, timeout=60)
        assert done.returncode == 0, done.stdout + done.stderr
    done = subprocess.run([str(executable(build, 'sample_device_loss'))], capture_output=True, text=True, timeout=10)
    assert done.returncode == 0, done.stdout + done.stderr
    assert done.stdout.strip() == '3 terminal errors preserved; 7 stock fallback and healthy cases matched'
