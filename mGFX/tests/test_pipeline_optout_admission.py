#!/usr/bin/env python3
"""Run real FrameDrawIndex admission with a tiny device-free single-TU fixture.

Run from the project root. No engine, shaders, Vulkan device, or CMake build.
"""
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile

ROOT = Path.cwd()
SOURCE = ROOT / 'mGFX'


def invoke(command, env, timeout=30):
    result = subprocess.run(command, cwd=ROOT, env=env, text=True,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                            timeout=timeout, check=False)
    return result


def main():
    header = (SOURCE / 'include/mgfx/FrameDrawIndex.h').read_text()
    guards = (
        'if (item.isCompact && !m_compactInstancePipelines) {',
        'if (item.alphaTestedShadow && !m_opaqueAlphaMaskPipelines) {',
    )
    if any(header.count(guard) != 1 for guard in guards):
        raise AssertionError('production opt-out guard boundary changed')
    with tempfile.TemporaryDirectory(prefix='.pipeline-admission-', dir=ROOT) as name:
        tmp = Path(name)
        env = dict(os.environ, TMPDIR=str(tmp))
        compiler = shlex.split(os.environ.get('CXX', 'c++'))
        flags = ['-std=c++23', '-O0', '-UNDEBUG', '-DGLM_ENABLE_EXPERIMENTAL',
                 '-ffunction-sections', '-fdata-sections', '-fsanitize=undefined',
                 '-fno-sanitize-recover=undefined', '-I' + str(SOURCE / 'include'),
                 '-I' + str(SOURCE / 'src'), '-I' + str(SOURCE / 'build/_deps/glm-src')]
        source = SOURCE / 'tests/test_terrain_draw_admission.cpp'
        for i, guard in enumerate((None, *guards)):
            includes = []
            if guard:
                overlay = tmp / f'overlay{i}'
                (overlay / 'mgfx').mkdir(parents=True)
                (overlay / 'mgfx/FrameDrawIndex.h').write_text(
                    header.replace(guard, guard.replace('if (', 'if (false && ', 1), 1))
                includes = ['-I' + str(overlay)]
            binary = tmp / f'admission{i}'
            result = invoke(compiler + includes + flags + [str(source), '-Wl,--gc-sections', '-o', str(binary)], env)
            if result.returncode:
                raise AssertionError(f'fixture compilation failed ({i}):\n{result.stdout}')
            result = invoke([str(binary)], env, timeout=10)
            if guard is None:
                if result.returncode:
                    raise AssertionError(f'production classifier fixture failed:\n{result.stdout}')
                print(result.stdout.strip())
            elif result.returncode == 0 or 'incorrect opt-out admission' not in result.stdout:
                raise AssertionError(f'guard-removal negative control {i} failed unexpectedly:\n{result.stdout}')
    print('PASS: both opt-out guard-removal controls detected')


if __name__ == '__main__':
    try:
        main()
    except (AssertionError, OSError, subprocess.SubprocessError) as exc:
        print(f'FAIL: {exc}', file=sys.stderr)
        sys.exit(1)
