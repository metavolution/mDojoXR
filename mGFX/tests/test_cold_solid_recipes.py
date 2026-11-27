"""Exercise cold solid preparation through the actual MeshPass native-double fixture."""

import os
from pathlib import Path
import shlex
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class ColdSolidRecipes(unittest.TestCase):
    def test_candidates_and_publication(self):
        output = ROOT / 'build-slice-checks/cold-solid-recipes'
        output.mkdir(parents=True, exist_ok=True)
        compiler = shlex.split(os.environ.get('CXX', 'c++'))
        glm = os.environ.get('MGFX_TEST_GLM_INCLUDE', str(ROOT / 'mGFX/build/_deps/glm-src'))
        flags = ['-std=c++23', '-O0', '-UNDEBUG', '-DGLM_ENABLE_EXPERIMENTAL',
                 '-DMGFX_ENABLE_IMPLICIT_GBUFFER=1', '-DMGFX_TEST_COLD_SOLID_RECIPES',
                 '-ffunction-sections', '-fdata-sections', '-fsanitize=undefined',
                 '-fno-sanitize-recover=undefined',
                 '-I' + str(ROOT / 'mGFX/tests/buffer_fixture'),
                 '-I' + str(ROOT / 'mGFX/tests'), '-I' + str(ROOT / 'mGFX/include'),
                 '-I' + str(ROOT / 'mGFX/src'), '-I' + glm]
        if native := os.environ.get('MGFX_TEST_VULKAN_INCLUDE'):
            flags.append('-I' + native)
        with tempfile.TemporaryDirectory(dir=output) as directory:
            scratch = Path(directory)
            environment = dict(os.environ, TMPDIR=str(scratch))

            def run(command, timeout):
                result = subprocess.run(command, cwd=ROOT, env=environment, capture_output=True,
                                        text=True, timeout=timeout)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                return result

            objects = []
            for source, name in ((ROOT / 'mGFX/src/MeshPass.cpp', 'mesh'),
                                 (ROOT / 'mGFX/tests/test_refraction_admission.cpp', 'fixture')):
                target = scratch / (name + '.o')
                run(compiler + flags + ['-c', str(source), '-o', str(target)], 45)
                objects.append(str(target))
            binary = scratch / 'cold-solid'
            run(compiler + ['-fsanitize=undefined', '-fno-sanitize-recover=undefined'] + objects +
                ['-Wl,--gc-sections', '-o', str(binary)], 20)
            result = run([str(binary)], 10)
            self.assertIn('Cold solid recipes: candidate and publication checks passed', result.stdout)


if __name__ == '__main__':
    unittest.main()
