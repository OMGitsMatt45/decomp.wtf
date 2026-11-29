"""Exercise the pinned draw-environment packet builders and swap against a recording GS."""

import os
from pathlib import Path
import shutil
import subprocess

import pytest

from decompnet.ps2_native import runtime_patch
from tools.qualify_ps2_runtime import executable


RUNTIME = Path('thirdparty/PS2Recomp/ps2xRuntime')
STUBS = RUNTIME / 'src/lib/Kernel/Stubs'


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
    raise ValueError(f'Incomplete pinned declaration {signature}')


def pinned_draw_environment(source, support):
    # Compile the original structs and patched bodies. The fixture supplies
    # only guest memory and observable GS register writes.
    memory = ('GsGParam', 'GsDispEnvMem', 'GsGiftagMem', 'GsRegPairMem', 'GsDrawEnv1Mem', 'GsClearMem', 'GsDBuffMem')
    output = [declaration(support, 'struct ' + name + '\n', structure=True) for name in memory]
    output.append('GsGParam g_gparam{1, 2, 1, 3};')
    header_functions = (
        'static uint64_t makePmode(', 'static uint64_t makeDispFb(', 'static uint64_t makeDisplay(',
        'static uint64_t makeFrame(', 'static uint64_t makeZbuf(', 'static uint64_t makeXYOffset(',
        'static uint64_t makeScissor(', 'static uint64_t makeTest(', 'static uint64_t makeGiftagAplusD(',
        'static uint32_t readStackU32(', 'static bool readGsDBuff(', 'static bool writeGsDBuff(',
        'static void applyGsDispEnv(', 'static void applyGsRegPairs(', 'static void seedGsDrawEnv1(',
    )
    output.extend(declaration(support, signature) for signature in header_functions)
    output.append(declaration(source, 'struct GsTrailingArgs3\n', structure=True))
    stub_functions = (
        'uint64_t makeClearPrim(', 'uint64_t makeClearRgbaq(', 'uint64_t makeClearXyz(',
        'void seedGsClearPacket(', 'bool hasSeededGsClearPacket(', 'GsTrailingArgs3 decodeGsTrailingArgs3(',
        'void applyGsClearPacket(', 'void sceGsSetDefDBuff(', 'void sceGsSwapDBuff(',
    )
    output.extend(declaration(source, signature) for signature in stub_functions)
    return '\n\n'.join(output) + '\n'


def test_single_context_draw_environment_tags_and_swaps(tmp_path):
    sdk = os.environ.get('DECOMP_PS2_PORT_SDK')
    if not sdk:
        pytest.skip('set the pinned PS2 SDK for draw environment qualification')
    if not shutil.which('cmake'):
        pytest.fail('draw environment qualification requires CMake and C++20')
    sdk = Path(sdk)
    vendor = tmp_path / 'vendor'
    source = vendor / STUBS / 'GS.cpp'
    source.parent.mkdir(parents=True)
    shutil.copyfile(sdk / STUBS / 'GS.cpp', source)
    runtime_patch.patch_gs_draw_environment_tag(vendor)

    support = (sdk / STUBS / 'Helpers/Support.h').read_text(encoding='utf-8')
    source_text = source.read_text(encoding='utf-8')
    (tmp_path / 'draw_environment_runtime.inc').write_text(pinned_draw_environment(source_text, support), encoding='utf-8')
    fixture = Path(__file__).with_name('fixtures') / 'ps2_gs_draw_environment.cpp'
    shutil.copyfile(fixture, tmp_path / 'main.cpp')
    includes = (sdk / RUNTIME / 'include').as_posix()
    (tmp_path / 'CMakeLists.txt').write_text(f'''cmake_minimum_required(VERSION 3.24)
project(GsDrawEnvironment LANGUAGES CXX)
add_executable(gs_draw_environment main.cpp)
target_compile_features(gs_draw_environment PRIVATE cxx_std_20)
target_include_directories(gs_draw_environment PRIVATE "{includes}")
''', encoding='utf-8')
    build = tmp_path / 'build'
    for cmd in (['cmake', '-S', tmp_path, '-B', build, '-DCMAKE_BUILD_TYPE=Release'],
                ['cmake', '--build', build, '--config', 'Release', '--parallel', '2']):
        result = subprocess.run(list(map(str, cmd)), capture_output=True, text=True, timeout=60)
        assert result.returncode == 0, result.stdout + result.stderr
    result = subprocess.run([str(executable(build, 'gs_draw_environment'))], capture_output=True, text=True, timeout=10)
    assert result.returncode == 0, result.stdout + result.stderr
