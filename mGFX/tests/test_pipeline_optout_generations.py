"""Exercise actual MeshPass construction and generation settlement with native doubles."""

import os
from pathlib import Path
import shlex
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / 'mGFX/src/MeshPass.cpp'
FIXTURE = ROOT / 'mGFX/tests/test_refraction_admission.cpp'


class PipelineOptoutGenerations(unittest.TestCase):
    def test_construction_rebuild_and_reload(self):
        output = ROOT / 'build-slice-checks/pipeline-optout-generations'
        output.mkdir(parents=True, exist_ok=True)
        compiler = shlex.split(os.environ.get('CXX', 'c++'))
        glm = os.environ.get('MGFX_TEST_GLM_INCLUDE', str(ROOT / 'mGFX/build/_deps/glm-src'))
        flags = ['-std=c++23', '-O0', '-UNDEBUG', '-DGLM_ENABLE_EXPERIMENTAL',
                 '-DMGFX_ENABLE_IMPLICIT_GBUFFER=0', '-DMGFX_TEST_PIPELINE_OPTOUT',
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
                return subprocess.run(command, cwd=ROOT, env=environment, capture_output=True,
                                      text=True, timeout=timeout)

            def compile_source(source, name):
                target = scratch / (name + '.o')
                result = run(compiler + flags + ['-c', str(source), '-o', str(target)], 45)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                return target

            fixture = compile_source(FIXTURE, 'fixture')

            def execute(source, label):
                mesh = compile_source(source, label)
                binary = scratch / label
                result = run(compiler + ['-fsanitize=undefined', '-fno-sanitize-recover=undefined',
                             str(mesh), str(fixture), '-Wl,--gc-sections', '-o', str(binary)], 20)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                return run([str(binary)], 10)

            baseline = execute(SOURCE, 'actual')
            self.assertEqual(baseline.returncode, 0, baseline.stdout + baseline.stderr)
            self.assertIn('Pipeline opt-outs: four configurations, format and literal generations passed',
                          baseline.stdout)
            print(baseline.stdout, end='')
            source = SOURCE.read_text()
            for name, before, after, diagnostic in (
                ('compact', 'if ((key & 2u) != 0u && !cfg.compactInstancePipelines) return false;',
                 'if (false && (key & 2u) != 0u && !cfg.compactInstancePipelines) return false;',
                 'solid pipeline selection changed'),
                ('mask', 'if (cfg.opaqueAlphaMaskPipelines) {',
                 'if (true) {', 'opaque mask pipeline selection changed'),
            ):
                self.assertIn(before, source)
                changed = scratch / (name + '.cpp')
                changed.write_text(source.replace(before, after, 1))
                result = execute(changed, name)
                self.assertNotEqual(result.returncode, 0, name + ' mutation escaped')
                self.assertIn(diagnostic, result.stderr)
                print(name + ' mutation: detected')


if __name__ == '__main__':
    unittest.main()
