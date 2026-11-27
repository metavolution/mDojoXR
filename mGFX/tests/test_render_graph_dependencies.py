"""Exercise production graph compilation without creating a Vulkan device."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
OUTPUT = ROOT / "build-slice-checks/render-graph-dependencies"


class RenderGraphDependencyContract(unittest.TestCase):
    def test_production_barrier_plans(self):
        compiler = shutil.which("g++")
        self.assertIsNotNone(compiler, "g++ unavailable; graph dependencies unqualified")
        OUTPUT.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=OUTPUT) as folder:
            binary = Path(folder) / "render-graph-dependencies"
            compiled = subprocess.run([
                compiler, "-std=c++23", "-O0", "-DNDEBUG", "-Wall", "-Wextra",
                "-Wno-missing-field-initializers",
                f"-I{ROOT / 'mGFX/include'}", f"-I{ROOT / 'mGFX/src'}",
                f"-I{ROOT / 'build/mgfx-core-system/_deps/glm-src'}",
                str(ROOT / "mGFX/tests/test_render_graph_dependencies.cpp"),
                str(ROOT / "mGFX/src/vk/RenderGraph.cpp"),
                "-lvulkan", "-o", str(binary),
            ], cwd=ROOT, capture_output=True, text=True, timeout=40)
            self.assertEqual(compiled.returncode, 0, compiled.stdout + compiled.stderr)
            checked = subprocess.run([str(binary)], cwd=ROOT, capture_output=True,
                                     text=True, timeout=5)
            self.assertEqual(checked.returncode, 0, checked.stdout + checked.stderr)
            print(checked.stdout.strip())


if __name__ == "__main__":
    unittest.main()
