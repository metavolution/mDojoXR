#!/usr/bin/env python3
"""Compile and run only the standard-library streaming timeline fixture."""
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]


def main():
    with tempfile.TemporaryDirectory(prefix='.streaming-timeline-', dir=ROOT) as name:
        scratch = Path(name)
        env = dict(os.environ, TMPDIR=str(scratch))
        binary = scratch / 'streaming_timeline'
        compiler = shlex.split(os.environ.get('CXX', 'c++'))
        command = compiler + [
            '-std=c++23', '-O0', '-UNDEBUG', '-Wall', '-Wextra', '-Werror',
            '-fsanitize=undefined', '-fno-sanitize-recover=undefined',
            str(ROOT / 'mGFX/tests/test_streaming_timeline.cpp'), '-o', str(binary),
        ]
        result = subprocess.run(command, cwd=ROOT, env=env,
                                capture_output=True, text=True, timeout=30)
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
