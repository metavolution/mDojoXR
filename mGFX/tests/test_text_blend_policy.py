"""Exercise the actual text pipeline recipe and Vulkan blend-state construction."""
from pathlib import Path
import os
import shlex
import subprocess
import sys

sys.dont_write_bytecode = True
from test_island_water_switch_admission import block

ROOT = Path(__file__).resolve().parents[2]


def main():
    out = ROOT / "build-slice-checks/text-blend-policy"
    out.mkdir(parents=True, exist_ok=True)
    text_source = (ROOT / "mGFX/src/TextPass.cpp").read_text()
    (out / "text_pipeline.inc").write_text(
        block(text_source, "std::unique_ptr<vk::Pipeline> TextPass::createPipeline(") + "\n")
    pipeline_source = (ROOT / "mGFX/src/vk/Pipeline.cpp").read_text()
    start = "    VkPipelineColorBlendAttachmentState att{};"
    end = "    const std::uint32_t totalColorAttachments ="
    if pipeline_source.count(start) != 1 or pipeline_source.count(end) != 1:
        raise AssertionError("pipeline blend construction boundary changed")
    blend = pipeline_source.split(start, 1)[1].split(end, 1)[0]
    (out / "pipeline_blend.inc").write_text(start + blend + "    return att;\n")
    command = shlex.split(os.environ.get("CXX", "c++")) + [
        "-std=c++23", "-O0", "-Wall", "-Wextra", "-Werror",
        "-fsanitize=undefined", "-fno-sanitize-recover=undefined", "-I" + str(out),
        str(ROOT / "mGFX/tests/test_text_blend_policy.cpp"), "-o", str(out / "contract")]
    subprocess.run(command, cwd=ROOT, env=dict(os.environ, TMPDIR=str(out)), check=True, timeout=30)
    subprocess.run([str(out / "contract")], cwd=ROOT, check=True, timeout=5)


if __name__ == "__main__":
    main()
