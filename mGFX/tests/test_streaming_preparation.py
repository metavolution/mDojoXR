#!/usr/bin/env python3
"""Run only the real CPU streaming-preparation source closure, without Vulkan."""
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / 'mGFX'
FIXTURE = SOURCE / 'tests/test_streaming_preparation.cpp'
SOURCES = [
    SOURCE / 'src/core/TaskGraph.cpp',
    SOURCE / 'src/scene/UniversalAssetLoader.cpp',
    SOURCE / 'src/scene/AssetCapabilityGate.cpp',
    SOURCE / 'src/scene/AssetValidation.cpp',
    SOURCE / 'src/scene/GeometryProcessing.cpp',
    SOURCE / 'src/scene/SceneGeometryBounds.cpp',
    SOURCE / 'src/scene/TangentSpace.cpp',
    SOURCE / 'src/scene/BoundaryDropLogger.cpp',
    SOURCE / 'src/scene/TextureDecode.cpp',
    SOURCE / 'src/scene/TexturePayload.cpp',
    SOURCE / 'src/scene/asset_inspect/AutoFit.cpp',
    FIXTURE,
]


def run(command, env, description, timeout=45):
    result = subprocess.run(command, cwd=ROOT, env=env,
                            capture_output=True, text=True, timeout=timeout)
    if result.returncode:
        raise RuntimeError(description + ' failed:\n' + result.stdout + result.stderr)
    if result.stdout.strip():
        print(result.stdout.strip(), flush=True)


def main():
    glm = Path(os.environ.get('MGFX_TEST_GLM_INCLUDE', str(SOURCE / 'build/_deps/glm-src')))
    stb = Path(os.environ.get('MGFX_TEST_STB_INCLUDE', str(SOURCE / 'build/_deps/tinygltf-src')))
    mikk = Path(os.environ.get('MGFX_TEST_MIKKTSPACE_SOURCE',
                              str(SOURCE / 'build/_deps/mikktspace-src')))
    for header in (glm / 'glm/glm.hpp', stb / 'stb_image.h', mikk / 'mikktspace.h',
                   mikk / 'mikktspace.c'):
        if not header.is_file():
            raise RuntimeError('required local dependency unavailable: ' + str(header))
    cxx = shlex.split(os.environ.get('CXX', 'c++'))
    cc = shlex.split(os.environ.get('CC', 'cc'))
    flags = ['-O0', '-g0', '-UNDEBUG', '-fsanitize=undefined',
             '-fno-sanitize-recover=undefined', '-ffunction-sections', '-fdata-sections']
    cpp_flags = flags + ['-std=c++23', '-pthread', '-Wall', '-Wextra', '-Werror',
                         '-DGLM_FORCE_RADIANS', '-DGLM_FORCE_DEPTH_ZERO_TO_ONE',
                         '-DGLM_ENABLE_EXPERIMENTAL', '-I' + str(SOURCE / 'include'),
                         '-isystem', str(glm), '-isystem', str(stb), '-isystem', str(mikk)]
    with tempfile.TemporaryDirectory(prefix='.streaming-preparation-', dir=ROOT) as name:
        scratch = Path(name)
        env = dict(os.environ, TMPDIR=str(scratch))
        mikk_object = scratch / 'mikktspace.o'
        run(cc + flags + ['-std=c99', '-c', str(mikk / 'mikktspace.c'), '-o', str(mikk_object)],
            env, 'compile local MikkTSpace dependency')
        objects = [mikk_object]
        for source in SOURCES:
            obj = scratch / (source.stem + '.o')
            # Existing decoder helpers and fclose attributes trigger GCC warnings;
            # exemptions stay confined to this unchanged production translation unit.
            extra = ['-Wno-unused-function', '-Wno-ignored-attributes'] if source.name == 'TextureDecode.cpp' else []
            run(cxx + cpp_flags + extra + ['-c', str(source), '-o', str(obj)], env,
                'compile ' + source.name)
            objects.append(obj)
        binary = scratch / 'streaming_preparation'
        # Keep only the exercised loader/preparation/cleanup closure. No codec,
        # glTF/USD frontend, renderer or GPU implementation is linked.
        run(cxx + flags + ['-pthread'] + [str(obj) for obj in objects] +
            ['-Wl,--gc-sections', '-o', str(binary)], env, 'link streaming fixture')
        run([str(binary), str(FIXTURE)], env, 'streaming fixture', timeout=20)


if __name__ == '__main__':
    try:
        main()
    except (RuntimeError, OSError, subprocess.SubprocessError) as exc:
        print('FAIL: ' + str(exc), file=sys.stderr)
        sys.exit(1)
