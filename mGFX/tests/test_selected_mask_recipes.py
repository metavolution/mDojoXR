"""Exercise selected opaque masks using the real MeshPass and native doubles."""

import os
from pathlib import Path
import shlex
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class SelectedMaskRecipes(unittest.TestCase):
    def test_assessment_construction_and_generations(self):
        output = ROOT / 'build-slice-checks/selected-mask-recipes'
        output.mkdir(parents=True, exist_ok=True)
        compiler = shlex.split(os.environ.get('CXX', 'c++'))
        glm = os.environ.get('MGFX_TEST_GLM_INCLUDE', str(ROOT / 'mGFX/build/_deps/glm-src'))
        flags = ['-std=c++23', '-O0', '-UNDEBUG', '-DGLM_ENABLE_EXPERIMENTAL',
                 '-DMGFX_ENABLE_IMPLICIT_GBUFFER=0', '-DMGFX_TEST_SELECTED_MASK_RECIPES',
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
            binary = scratch / 'selected-mask-recipes'
            run(compiler + ['-fsanitize=undefined', '-fno-sanitize-recover=undefined',
                            *objects, '-Wl,--gc-sections', '-o', str(binary)], 20)
            result = run([str(binary)], 10)
            self.assertIn('Selected mask recipes: assessment, construction and generations passed', result.stdout)


if __name__ == '__main__':
    unittest.main()
