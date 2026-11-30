"""Qualify actual pinned image descriptor/Store bodies against SDK block units."""

import os
from pathlib import Path
import shutil
import subprocess

import pytest

from decompnet import pc
from decompnet.ps2_native import runtime_patch
from tools.qualify_ps2_runtime import executable


RUNTIME = Path('thirdparty/PS2Recomp/ps2xRuntime')
STUBS = RUNTIME / 'src/lib/Kernel/Stubs'
OLD = 'uint32_t sbp = (static_cast<uint32_t>(img.vram_addr) * 2048u) / 256u;'


def declaration(source, signature, structure=False):
    assert source.count(signature) == 1, signature
    start = source.index(signature)
    body = source.index('{', start)
    depth = 0
    for index in range(body, len(source)):
        if source[index] == '{':
            depth += 1
        elif source[index] == '}':
            depth -= 1
            if depth == 0:
                return source[start:index + 1] + (';' if structure else '')
    raise ValueError('Incomplete pinned declaration: ' + signature)


def pinned_store_image(source, support):
    parts = [declaration(support, 'struct ' + name + '\n', True)
             for name in ('GsImageMem', 'GsSetDefImageArgs')]
    parts.extend(declaration(support, signature) for signature in (
        'static uint64_t makeGiftagAplusD(', 'static uint32_t readStackU32(',
        'static uint32_t bytesForPixels(', 'static GsSetDefImageArgs decodeGsSetDefImageArgs(',
        'static bool readGsImage(', 'static bool writeGsImage(',
    ))
    parts.extend(declaration(source, signature) for signature in (
        'void sceGsSetDefLoadImage(', 'void sceGsSetDefStoreImage(', 'void sceGsExecStoreImage(',
    ))
    return '\n\n'.join(parts) + '\n'


def test_store_units_patch_is_narrow_and_pinned(tmp_path):
    source = tmp_path / STUBS / 'GS.cpp'
    source.parent.mkdir(parents=True)
    load = 'uint32_t dbp = (static_cast<uint32_t>(img.vram_addr) * 2048u) / 256u;'
    source.write_text(f'        {OLD}\n        {load}\n', encoding='utf-8')
    runtime_patch.patch_gs_store_image_block_units(tmp_path)
    patched = source.read_text(encoding='utf-8')
    assert OLD not in patched and load in patched
    assert 'uint32_t sbp = static_cast<uint32_t>(img.vram_addr);' in patched
    with pytest.raises(pc.PCError, match='pinned PS2 integration site differs'):
        runtime_patch.patch_gs_store_image_block_units(tmp_path)


def test_store_image_packets_use_sdk_transfer_blocks(tmp_path):
    sdk = os.environ.get('DECOMP_PS2_PORT_SDK')
    if not sdk:
        pytest.skip('set the pinned PS2 SDK for image transfer qualification')
    if not shutil.which('cmake'):
        pytest.fail('image transfer qualification requires CMake and C++20')
    sdk = Path(sdk)
    vendor = tmp_path / 'vendor'
    source = vendor / STUBS / 'GS.cpp'
    source.parent.mkdir(parents=True)
    shutil.copyfile(sdk / STUBS / 'GS.cpp', source)
    support = (sdk / STUBS / 'Helpers/Support.h').read_text(encoding='utf-8')
    before = source.read_text(encoding='utf-8')
    runtime_patch.patch_gs_store_image_block_units(vendor)
    after = source.read_text(encoding='utf-8')
    (tmp_path / 'original_store_image_runtime.inc').write_text(pinned_store_image(before, support), encoding='utf-8')
    (tmp_path / 'store_image_runtime.inc').write_text(pinned_store_image(after, support), encoding='utf-8')
    fixture = Path(__file__).with_name('fixtures') / 'ps2_gs_store_image_units.cpp'
    shutil.copyfile(fixture, tmp_path / 'main.cpp')
    (tmp_path / 'CMakeLists.txt').write_text('''cmake_minimum_required(VERSION 3.24)
project(GsStoreImageUnits LANGUAGES CXX)
add_executable(gs_store_image_units main.cpp)
target_compile_features(gs_store_image_units PRIVATE cxx_std_20)
''', encoding='utf-8')
    build = tmp_path / 'build'
    for command in (['cmake', '-S', tmp_path, '-B', build, '-DCMAKE_BUILD_TYPE=Release'],
                    ['cmake', '--build', build, '--config', 'Release', '--parallel', '2']):
        done = subprocess.run(list(map(str, command)), capture_output=True, text=True, timeout=60)
        assert done.returncode == 0, done.stdout + done.stderr
    done = subprocess.run([str(executable(build, 'gs_store_image_units'))], capture_output=True, text=True, timeout=10)
    assert done.returncode == 0, done.stdout + done.stderr
    assert done.stdout.strip() == '72 exact Store packets; 6 unchanged error paths; SDK transfer blocks preserved'
