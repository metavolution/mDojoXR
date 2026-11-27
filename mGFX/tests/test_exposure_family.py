"""Run production exposure declarations, command bodies and graph barriers on host doubles."""
from pathlib import Path
import os
import shlex
import subprocess
import sys
import tempfile
import time

sys.dont_write_bytecode = True
from test_island_water_switch_admission import block

ROOT = Path(__file__).resolve().parents[2]


def replace_once(text, old, new):
    if text.count(old) != 1:
        raise AssertionError(f"mutation target is not unique: {old}")
    return text.replace(old, new, 1)


def run(command, *, scratch, expected=0, contains=None):
    result = subprocess.run(command, cwd=ROOT, env=dict(os.environ, TMPDIR=str(scratch)), capture_output=True, text=True, timeout=90)
    if result.returncode != expected or (contains is not None and contains not in result.stderr):
        raise AssertionError(f"unexpected status {result.returncode}: {shlex.join(command)}\n{result.stdout}{result.stderr}")
    if result.stdout:
        print(result.stdout.strip())
    if contains:
        print(f"negative control detected: {contains}")


def main():
    started = time.monotonic()
    pipeline = (ROOT / "mGFX/src/PostProcessPipeline.cpp").read_text()
    exposure = (ROOT / "mGFX/src/AutoExposurePass.cpp").read_text()
    barriers = block(exposure, "void memoryBarrier(")
    start = exposure.index("constexpr VkPipelineStageFlags2 kPriorSlotStages")
    end = exposure.index("} // namespace", start)
    barriers = "namespace {\n" + barriers + "\n" + exposure[start:end] + "}\n"
    bodies = [block(pipeline, marker) for marker in [
        "std::size_t PostProcessPipeline::validateViewKey(",
        "void PostProcessPipeline::validateViewFamily(",
        "void PostProcessPipeline::validateExposureFamily(",
        "void PostProcessPipeline::validateExposureGraphInputs(",
        "std::array<VkBuffer, 3> PostProcessPipeline::exposureGraphBuffers(",
        "void PostProcessPipeline::validateExposureGraphFamily(",
        "void PostProcessPipeline::registerExposurePasses(",
    ]]
    bodies += [block(exposure, marker) for marker in [
        "bool AutoExposurePass::hasHdrDescriptor(",
        "void AutoExposurePass::seedExposure(",
        "void AutoExposurePass::publishExposure(",
        "void AutoExposurePass::resetHistogram(",
        "void AutoExposurePass::recordHistogram(",
        "void AutoExposurePass::recordAverage(",
        "void AutoExposurePass::executeHistogram(",
        "void AutoExposurePass::executeAverage(",
        "void AutoExposurePass::executeNeutral(",
        "void AutoExposurePass::settleFrame(",
        "void AutoExposurePass::recordCompute(",
        "void AutoExposurePass::execute(VkCommandBuffer",
    ]]
    source = "\n\n".join(bodies) + "\n"
    controls = [
        ("reset", "if (adaptationEnabled) m_autoExposurePass->resetHistogram(cmd, frameIndex);", "if (false) m_autoExposurePass->resetHistogram(cmd, frameIndex);", "stereo command count"),
        ("per-eye-reset", "    // Bind pipeline and descriptor set\n    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_histogramPipeline->handle());", "    resetHistogram(cmd, frameIndex);\n    // Bind pipeline and descriptor set\n    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_histogramPipeline->handle());", "stereo command count"),
        ("eye", "    for (const auto& view : views) {\n        graph.addPass(view.names->nameAutoExposure)", "    for (const auto& view : views.first(1)) {\n        graph.addPass(view.names->nameAutoExposure)", "stereo pass count"),
        ("dependency", ".writeBuffer(kExposureHistogram, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, computeReadWrite)\n            .execute", ".writeBuffer(kExposureHistogram, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT)\n            .execute", "prepare-to-eye histogram dependency"),
        ("history", "vkCmdCopyBuffer(cmd, m_exposureHistory->handle(), slot->handle(), 1, &region);", "vkCmdCopyBuffer(cmd, slot->handle(), m_exposureHistory->handle(), 1, &region);", "seed history identity"),
        ("second-eye-snapshot", "m_autoExposurePass->recordHistogram(cmd, frameIndex, viewSlot, hdrExtent, pc);", "m_autoExposurePass->recordHistogram(cmd, frameIndex, viewSlot, hdrExtent, viewSlot == 0 ? pc : pbr::packAutoExposurePushConstants(-2.0f, 2.0f, 0.0f));", "shared family exposure snapshot"),
        ("target-setting", "m_runtimeSettings.autoExposureTargetLuminance", "pbr::kDefaultAutoExposureTargetLuminance", "declared exposure inputs must stay frozen"),
    ]
    with tempfile.TemporaryDirectory(prefix="exposure-family-", dir=ROOT) as directory:
        out = Path(directory)
        (out / "exposure_barriers.inc").write_text(barriers)
        names_start = pipeline.index('constexpr char kExposureHistogram[]')
        names_end = pipeline.index('constexpr vk::ResourceState kComposedTargetEntry', names_start)
        arrays_start = pipeline.index('constexpr std::array<std::string_view, 3> kExposureBufferNames', names_end)
        arrays_end = pipeline.index(';', pipeline.index('constexpr std::array<vk::ResourceState, 3> kExposureBufferEntries', arrays_start)) + 1
        (out / "exposure_constants.inc").write_text(pipeline[names_start:names_end] + pipeline[arrays_start:arrays_end] + "\n")
        compiler = shlex.split(os.environ.get("CXX", "c++"))
        flags = ["-std=c++23", "-O0", "-g", "-DNDEBUG", "-Wall", "-Wextra", "-Werror", "-Wno-missing-field-initializers", "-fsanitize=undefined", "-fno-sanitize-recover=undefined", "-ffunction-sections", "-fdata-sections", "-I", str(out), "-I", str(ROOT / "mGFX/include"), "-I", str(ROOT / "mGFX/src"), "-I", str(ROOT / "build/mgfx-core-system/_deps/glm-src")]
        graph_object = out / "render_graph.o"
        run(compiler + flags + ["-c", str(ROOT / "mGFX/src/vk/RenderGraph.cpp"), "-o", str(graph_object)], scratch=out)
        def build(name, body):
            (out / "exposure_bodies.inc").write_text(body)
            binary = out / name
            run(compiler + flags + [str(ROOT / "mGFX/tests/test_exposure_family.cpp"), str(graph_object), "-Wl,--gc-sections", "-lvulkan", "-o", str(binary)], scratch=out)
            return str(binary)
        run([build("normal", source)], scratch=out)
        for name, old, new, message in controls:
            run([build(name, replace_once(source, old, new)), "stereo"], scratch=out, expected=1, contains=message)
        unchecked = replace_once(source, "    validateExposureGraphInputs(graph, fc, views);",
                                 "    // negative control: skip graph admission")
        run([build("unchecked-graph", unchecked), "graph-admission"], scratch=out,
            expected=1, contains="graph wrong image: expected rejection")
        unchecked_buffers = replace_once(source, "    validateExposureGraphFamily(graph, fc, views);",
                                         "    // negative control: skip buffer preflight")
        run([build("unchecked-buffers", unchecked_buffers), "buffer-preflight"], scratch=out,
            expected=1, contains="buffer-preflight: mutated before refusal")
    print(f"exposure family checks and {len(controls) + 2} mutation controls passed ({time.monotonic() - started:.1f}s)")


if __name__ == "__main__":
    main()
