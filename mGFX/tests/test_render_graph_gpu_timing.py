"""Run the production timing collector against deterministic Vulkan query stubs."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

PROJECT = Path(__file__).resolve().parents[1]


def definition(source, marker):
    """Extract one complete production definition, preserving its actual body."""
    start = source.index(marker)
    body = source.index("{", start)
    depth = 0
    for index in range(body, len(source)):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                return source[start:index + 1]
    raise ValueError(f"unclosed definition: {marker}")


class RenderGraphGpuTimingTest(unittest.TestCase):
    def test_collector(self):
        compiler = shutil.which("g++")
        self.assertIsNotNone(compiler, "g++ required")
        source = (PROJECT / "src/vk/RenderGraph.cpp").read_text()
        markers = (
            "RenderGraph::RenderGraph(RenderGraphCapacity capacity)",
            "RenderGraph::~RenderGraph()",
            "void RenderGraph::initWithCapacity(",
            "bool RenderGraph::enableGpuTiming(",
            "void RenderGraph::disableGpuTiming(",
            "void RenderGraph::setGpuTimingCpuTiming(",
            "void RenderGraph::markGpuTimingSubmitted(",
            "void RenderGraph::collectGpuTiming(",
            "void RenderGraph::requireCompiled(",
            "void RenderGraph::execute(VkCommandBuffer cmd,\n                          StageBoundaryCallback",
            "void RenderGraph::clearCallbacks()",
        )
        with tempfile.TemporaryDirectory(dir=PROJECT / "tests") as folder:
            folder = Path(folder)
            (folder / "gpu_timing_methods.inc").write_text(
                "\n\n".join(definition(source, marker) for marker in markers))
            stub = folder / "mgfx/vk/FrameGpuTiming.h"
            stub.parent.mkdir(parents=True)
            stub.write_text("#pragma once\nnamespace mgfx::vk { inline constexpr unsigned kGpuBoundaryCount = 32; }\n")
            binary = folder / "collector"
            build = subprocess.run([
                compiler, "-std=c++23", "-O0", "-Wall", "-Wextra",
                "-Wno-missing-field-initializers", f"-I{folder}", f"-I{PROJECT / 'include'}",
                f"-I{PROJECT / 'src'}",
                str(PROJECT / "tests/test_render_graph_gpu_timing.cpp"), "-o", str(binary),
            ], cwd=PROJECT, capture_output=True, text=True, timeout=40)
            self.assertEqual(build.returncode, 0, build.stdout + build.stderr)
            run = subprocess.run([str(binary)], cwd=PROJECT, capture_output=True,
                                 text=True, timeout=5)
            self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
            print(run.stdout.strip())


if __name__ == "__main__":
    unittest.main()
