#!/usr/bin/env python3
"""Run only the CPU auto-fit fixture, optionally checking error-map sensitivity."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile

ROOT = Path.cwd()
SOURCE = ROOT / 'mGFX'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--check-error-mapping', action='store_true',
                        help='also require an incorrect error-map mutant to fail')
    options = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='.asset-autofit-', dir=ROOT) as name:
        scratch = Path(name)
        env = dict(os.environ, TMPDIR=str(scratch))
        compiler = shlex.split(os.environ.get('CXX', 'c++'))
        glm = os.environ.get('MGFX_TEST_GLM_INCLUDE', str(SOURCE / 'build/_deps/glm-src'))
        command = compiler + ['-std=c++23', '-O0', '-UNDEBUG', '-DGLM_FORCE_DEPTH_ZERO_TO_ONE',
            '-DGLM_ENABLE_EXPERIMENTAL', '-fsanitize=undefined', '-fno-sanitize-recover=undefined',
            '-Wall', '-Wextra', '-Werror', '-I' + str(SOURCE / 'include'), '-I' + glm,
            str(SOURCE / 'src/scene/SceneGeometryBounds.cpp'),
            str(SOURCE / 'src/scene/asset_inspect/AutoFit.cpp'),
            str(SOURCE / 'tests/test_asset_auto_fit.cpp'), '-o', str(scratch / 'asset_auto_fit')]
        result = subprocess.run(command, cwd=ROOT, env=env, capture_output=True, text=True, timeout=45)
        if result.returncode:
            raise RuntimeError('fixture compilation failed:\n' + result.stdout + result.stderr)
        result = subprocess.run([str(scratch / 'asset_auto_fit')], cwd=ROOT, env=env,
                                capture_output=True, text=True, timeout=10)
        if result.returncode:
            raise RuntimeError('fixture failed:\n' + result.stdout + result.stderr)
        print(result.stdout.strip())

        if options.check_error_mapping:
            source = SOURCE / 'src/scene/asset_inspect/AutoFit.cpp'
            original = source.read_text()
            mapping = ('case SceneGeometryBoundsError::InvalidMeshReference: '
                       'return AutoFitError::InvalidMeshReference;')
            if original.count(mapping) != 1:
                raise RuntimeError('error-map negative control requires exactly one mesh-reference mapping')
            mutant = scratch / 'AutoFit-error-map-mutant.cpp'
            mutant.write_text(original.replace(mapping,
                'case SceneGeometryBoundsError::InvalidMeshReference: '
                'return AutoFitError::UnrepresentableBounds;'))
            mutant_command = list(command)
            mutant_command[mutant_command.index(str(source))] = str(mutant)
            mutant_binary = scratch / 'asset_auto_fit_error_map_mutant'
            mutant_command[-1] = str(mutant_binary)
            # Preserve the original translation unit's relative private includes.
            mutant_command.append('-I' + str(source.parent))
            result = subprocess.run(mutant_command, cwd=ROOT, env=env,
                                    capture_output=True, text=True, timeout=45)
            if result.returncode:
                raise RuntimeError('error-map mutant compilation failed:\n' + result.stdout + result.stderr)
            result = subprocess.run([str(mutant_binary)], cwd=ROOT, env=env,
                                    capture_output=True, text=True, timeout=10)
            if result.returncode != 1 or 'checked' not in result.stderr or 'invalid late mesh' not in result.stderr:
                raise RuntimeError('error-map mutant was not rejected by the checked mesh assertion:\n' +
                                   result.stdout + result.stderr)
            print('error-map negative control: incorrect mesh-reference mapping rejected')


if __name__ == '__main__':
    try:
        main()
    except (RuntimeError, OSError, subprocess.SubprocessError) as exc:
        print('FAIL: ' + str(exc), file=sys.stderr)
        sys.exit(1)
