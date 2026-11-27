#!/usr/bin/env python3
"""Compile and run only the header-only CPU light-placement fixture."""
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / 'mGFX'


def main():
    with tempfile.TemporaryDirectory(prefix='.light-placement-', dir=ROOT) as name:
        scratch = Path(name)
        env = dict(os.environ, TMPDIR=str(scratch))
        compiler = shlex.split(os.environ.get('CXX', 'c++'))
        glm = os.environ.get('MGFX_TEST_GLM_INCLUDE', str(SOURCE / 'build/_deps/glm-src'))
        binary = scratch / 'light_placement'
        command = compiler + [
            '-std=c++23', '-O0', '-UNDEBUG', '-DGLM_FORCE_RADIANS', '-DGLM_FORCE_DEPTH_ZERO_TO_ONE',
            '-DGLM_ENABLE_EXPERIMENTAL', '-fsanitize=undefined',
            '-fno-sanitize-recover=undefined', '-Wall', '-Wextra', '-Werror',
            '-I' + str(SOURCE / 'include'), '-I' + glm,
            str(SOURCE / 'tests/test_light_placement.cpp'), '-o', str(binary),
        ]
        result = subprocess.run(command, cwd=ROOT, env=env,
                                capture_output=True, text=True, timeout=45)
        if result.returncode:
            raise RuntimeError('fixture compilation failed:\n' + result.stdout + result.stderr)
        result = subprocess.run([str(binary)], cwd=ROOT, env=env,
                                capture_output=True, text=True, timeout=10)
        if result.returncode:
            raise RuntimeError('fixture failed:\n' + result.stdout + result.stderr)
        print(result.stdout.strip())


if __name__ == '__main__':
    try:
        main()
    except (RuntimeError, OSError, subprocess.SubprocessError) as exc:
        print('FAIL: ' + str(exc), file=sys.stderr)
        sys.exit(1)
