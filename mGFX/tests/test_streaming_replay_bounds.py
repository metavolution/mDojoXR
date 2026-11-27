#!/usr/bin/env python3
"""Compile and run the standalone replay distance fixture and mutation controls."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / 'mGFX/demo/streaming_showcase'
HEADER = SOURCE / 'ReplayBounds.h'
FIXTURE = ROOT / 'mGFX/tests/test_streaming_replay_bounds.cpp'


def execute(command, env, expected=None):
    result = subprocess.run(command, cwd=ROOT, env=env, capture_output=True,
                            text=True, timeout=45, check=False)
    output = result.stdout + result.stderr
    if expected is None and result.returncode:
        raise RuntimeError(f'command failed ({result.returncode}):\n{output}')
    if expected is not None and (result.returncode == 0 or expected not in output):
        raise RuntimeError(f'control missed expected failure ({result.returncode}):\n{output}')
    return output


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--compiler', default=os.environ.get('CXX', 'c++'))
    parser.add_argument('--control', action='store_true')
    args = parser.parse_args()
    (ROOT / '.work').mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='streaming-bounds-', dir=ROOT / '.work') as name:
        work = Path(name)
        poison = work / 'poison'
        for header in ('glm/glm.hpp', 'vulkan/vulkan.h'):
            path = poison / header
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text('#error "replay bounds must not include SDK headers"\n')
        environment = dict(os.environ, TMPDIR=str(work))
        binary, dependencies = work / 'fixture', work / 'fixture.d'

        def compile_and_run(include, expected=None):
            command = shlex.split(args.compiler) + [
                '-std=c++23', '-O0', '-g0', '-UNDEBUG', '-Wall', '-Wextra', '-Werror',
                '-fsanitize=undefined', '-fno-sanitize-recover=undefined',
                '-I' + str(poison), '-I' + str(include), '-MD', '-MF', str(dependencies),
                str(FIXTURE), '-o', str(binary)]
            execute(command, environment)
            for dep in shlex.split(dependencies.read_text().replace('\\\n', ' ').split(':', 1)[1]):
                if {part.lower() for part in Path(dep).parts} & {'glm', 'vulkan'}:
                    raise RuntimeError('unexpected SDK dependency: ' + dep)
            return execute([str(binary)], environment, expected)

        print(compile_and_run(SOURCE).strip())
        if args.control:
            original = HEADER.read_text()
            overlay = work / 'overlay'
            overlay.mkdir()
            for old, new, expected in (
                ('squared += delta * delta;', 'squared = delta * delta;', 'face distance uses nearest point'),
                ('bounds.minimum[axis] > bounds.maximum[axis]', 'false', 'reversed bounds rejected'),
            ):
                if original.count(old) != 1:
                    raise RuntimeError('mutation boundary changed: ' + old)
                (overlay / HEADER.name).write_text(original.replace(old, new, 1))
                compile_and_run(overlay, expected)
                print('mutation control detected: ' + expected)


if __name__ == '__main__':
    main()
