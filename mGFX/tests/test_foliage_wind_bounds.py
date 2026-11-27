#!/usr/bin/env python3
"""Compile the bounds fixture alone, with the production wind shader adapted for host use."""
import os
from pathlib import Path
import shlex
import subprocess
import sys

sys.dont_write_bytecode = True
from test_wind_frame import host_fixture

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / 'mGFX'
OUTPUT = ROOT / '.work/wind-bounds-p02c'
GLM = ROOT / 'build/mgfx-core-system/_deps/glm-src'


def main():
    if not (GLM / 'glm/glm.hpp').is_file():
        raise RuntimeError(f'checkout-local GLM unavailable: {GLM}')
    OUTPUT.mkdir(parents=True, exist_ok=True)
    (OUTPUT / 'wind_frame_glsl.inc').write_text(
        host_fixture((SOURCE / 'shaders/mesh.vert').read_text()))
    binary = OUTPUT / 'test_foliage_wind_bounds'
    command = shlex.split(os.environ.get('CXX', 'c++')) + [
        '-std=c++23', '-O0', '-UNDEBUG', '-fsanitize=undefined',
        '-fno-sanitize-recover=undefined', '-Wall', '-Wextra', '-Werror',
        '-I' + str(OUTPUT), '-I' + str(SOURCE / 'include'), '-I' + str(GLM),
        str(SOURCE / 'tests/test_foliage_wind_bounds.cpp'), '-o', str(binary)]
    result = subprocess.run(command, cwd=ROOT, capture_output=True, text=True, timeout=45)
    if result.returncode:
        raise RuntimeError('fixture compilation failed:\n' + result.stdout + result.stderr)
    result = subprocess.run([str(binary)], cwd=ROOT, capture_output=True, text=True, timeout=10)
    if result.returncode:
        raise RuntimeError('fixture failed:\n' + result.stdout + result.stderr)
    print(result.stdout.strip())


if __name__ == '__main__':
    try:
        main()
    except (RuntimeError, OSError, subprocess.SubprocessError) as exc:
        print('FAIL: ' + str(exc), file=sys.stderr)
        sys.exit(1)
