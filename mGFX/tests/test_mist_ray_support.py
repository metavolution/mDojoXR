"""Compile the actual GLSL helper and compare it with the original sample loop.

Host arithmetic tests do not qualify Vulkan execution or GPU timing.
"""
import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
WORKSPACE = ROOT.parent


class MistRaySupport(unittest.TestCase):
    def test_actual_shader_against_sample_lattice(self):
        glm = Path(os.environ.get("MGFX_TEST_GLM_INCLUDE", ROOT / "build/_deps/glm-src"))
        if not (glm / "glm/glm.hpp").is_file():
            self.skipTest("GLM include path not available")
        compiler = shlex.split(os.environ.get("CXX", "c++"))
        self.assertTrue(compiler, "CXX must name a compiler")
        shader = (ROOT / "shaders/lib/mist_ray_support.glsl").read_text()
        # GLSL decimal literals are float; make C++ use the same type.
        shader = re.sub(r"(?<![\w.])(?:\d+\.\d*|\.\d+|\d+[eE][+-]?\d+)(?:[eE][+-]?\d+)?(?![\w.])",
                        lambda match: match.group(0) + "f", shader)
        scratch_root = WORKSPACE / ".work/TMPDIR"
        scratch_root.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix="mist-ray-support-", dir=scratch_root) as directory:
            scratch = Path(directory)
            environment = dict(os.environ, TMPDIR=str(scratch))
            (scratch / "mist_ray_support_fixture.inc").write_text(shader)
            binary = scratch / "fixture"
            subprocess.run(compiler + ["-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror",
                                      "-pedantic", "-ffp-contract=off", "-fsanitize=undefined",
                                      "-fno-sanitize-recover=undefined", "-I", str(glm),
                                      "-I", str(scratch), str(ROOT / "tests/test_mist_ray_support.cpp"),
                                      "-o", str(binary)], check=True, cwd=WORKSPACE,
                           env=environment, timeout=60)
            subprocess.run([str(binary)], check=True, cwd=WORKSPACE,
                           env=environment, timeout=60)


if __name__ == "__main__":
    unittest.main()
