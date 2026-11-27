"""Compile extracted production composition bodies against small host doubles."""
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


def replace_once(source, old, new):
    if source.count(old) != 1:
        raise AssertionError(f"mutation target is not unique: {old}")
    return source.replace(old, new, 1)


def run(command, *, scratch, expected=0, contains=None):
    result = subprocess.run(command, cwd=ROOT, env=dict(os.environ, TMPDIR=str(scratch)), text=True, capture_output=True, timeout=90)
    if result.returncode != expected or (contains is not None and contains not in result.stderr):
        raise AssertionError(f"unexpected result {result.returncode}: {shlex.join(command)}\n{result.stdout}{result.stderr}")
    if result.stdout:
        print(result.stdout.strip())
    if contains:
        print(f"negative control detected: {contains}")


def main():
    started = time.monotonic()
    pipeline = (ROOT / "mGFX/src/PostProcessPipeline.cpp").read_text()
    orchestrator = (ROOT / "mGFX/src/FrameOrchestrator.cpp").read_text()
    markers = [
        "PostProcessPipeline::ColorSource PostProcessPipeline::resolveColorSource(",
        "std::size_t PostProcessPipeline::validateViewKey(",
        "void PostProcessPipeline::validateViewFamily(",
        "std::array<PostProcessPipeline::CompositionInputs, PresentationResourceKey::kMaxViews>",
        "void PostProcessPipeline::validateCompositionFamily(",
        "void PostProcessPipeline::validateCompositionGraphFamily(",
        "void PostProcessPipeline::validateCompositionGraphInputs(",
        "void PostProcessPipeline::validateExposureGraphInputs(",
        "std::array<VkBuffer, 3> PostProcessPipeline::exposureGraphBuffers(",
        "void PostProcessPipeline::validateExposureGraphFamily(",
        "PostProcessPipeline::CompositionInputs PostProcessPipeline::resolveCompositionInputs(",
        "void PostProcessPipeline::prepareCompositionFamily(",
        "const vk::Image* PostProcessPipeline::validatePreparedCompositionTarget(",
        "void PostProcessPipeline::validatePreparedCompositionGraphFamily(",
        "void PostProcessPipeline::registerComposition(",
    ]
    source = "\n\n".join(block(pipeline, marker) for marker in markers)
    source += "\n\n" + block(orchestrator, "void FrameOrchestrator::recordPresentationPasses(") + "\n"
    controls = [
        ("exposure-family-early", "    postPipeline->validateExposureGraphFamily(*m_graph, fc, views);", "    // negative control: defer exposure admission", "exposure-buffer-kind", "exposure-buffer-kind: side effects before refusal"),
        ("early", "    postPipeline->validateCompositionGraphFamily(*m_graph, fc, views, plan.writeNormalGBuffer);", "    // negative control", "selected-color", "selected-color: side effects before refusal"),
        ("selected", "    (void)graph.requireImageBinding(inputs.color.resourceName(names), inputs.color.image,\n                                    VK_IMAGE_ASPECT_COLOR_BIT);", "    (void)inputs; // negative control", "selected-color", "selected-color: expected rejection"),
        ("exposure", "            (void)graph.requireImageBinding(view.names->nameHDRTarget, target.image,\n                                            VK_IMAGE_ASPECT_COLOR_BIT);", "            (void)target; (void)graph; // negative control", "exposure-hdr", "exposure-hdr: expected rejection"),
        ("target", "            (void)m_graph->validateImageRegistration(\n                view.names->nameTarget, view.targetImage,\n                VK_IMAGE_ASPECT_COLOR_BIT, targetEntryState);", "            // negative control", "target-preflight", "target-preflight: side effects before refusal"),
        ("target-view-alias", "                (!sameImage && views[j].targetImageView == view.targetImageView) ||\n", "", "target-view-alias", "target-view-alias: expected rejection"),
        ("bloom-graph", "        (void)graph.requireImageBinding(names.nameBloomTarget, bloom.image,\n                                        VK_IMAGE_ASPECT_COLOR_BIT);", "        (void)bloom; // negative control", "bloom-name", "bloom-name: expected rejection"),
        ("bloom-source", "        const auto bloom = m_bloomPass->prepareView(\n            fc.frameIndex, view.resourceViewSlot, inputs.color.view, inputs.color.extent);", "        const auto bloom = m_bloomPass->rawOutput(fc.frameIndex, view.resourceViewSlot);", "bloom-source", "bloom-source: expected rejection"),
        ("normal-graph", "        (void)graph.requireImageBinding(names.nameNormal, normal.image,\n                                        VK_IMAGE_ASPECT_COLOR_BIT);", "        // negative control", "normal-name", "normal-name: expected rejection"),
        ("normal-descriptor", "!m_postProcessPass->hasNormalsDescriptor(\n                {fc.frameIndex, view.resourceViewSlot}, normal.view, m_hdrPass->normalSampler())", "false", "normal-descriptor-view", "normal-descriptor-view: expected rejection"),
        ("normal-early-demand", "    postPipeline->validateCompositionGraphFamily(*m_graph, fc, views, plan.writeNormalGBuffer);", "    postPipeline->validateCompositionGraphFamily(*m_graph, fc, views, false);", "normal-name", "normal-name: side effects before refusal"),
        ("generation", "if (view.targetGeneration != m_targetGeneration)", "if (false)", "generation", "generation: side effects before refusal"),
        ("color", "inputs.color.image == VK_NULL_HANDLE ||", "false ||", "color-image", "color-image: expected rejection"),
        ("descriptor", "!m_postProcessPass->hasHdrDescriptor(key, inputs.color.view, m_hdrPass->hdrSampler())", "false", "hdr-descriptor", "hdr-descriptor: expected rejection"),
        ("depth", "committed.image != view.sceneTargets.depth.image ||", "false ||", "depth-image", "depth-image: expected rejection"),
    ]
    with tempfile.TemporaryDirectory(prefix="composition-admission-", dir=ROOT) as directory:
        out = Path(directory)
        first = pipeline.index('constexpr char kExposureHistogram[]')
        last = pipeline.index('}}};', pipeline.index('constexpr std::array<vk::ResourceState, 3> kExposureBufferEntries', first)) + len('}}};')
        (out / "composition_constants.inc").write_text(pipeline[first:last] + "\n")
        compiler = shlex.split(os.environ.get("CXX", "c++"))
        flags = ["-std=c++23", "-O0", "-g", "-DNDEBUG", "-Wall", "-Wextra", "-Werror", "-Wno-missing-field-initializers", "-fsanitize=undefined", "-fno-sanitize-recover=undefined", "-ffunction-sections", "-fdata-sections", "-I", str(out), "-I", str(ROOT / "mGFX/include"), "-I", str(ROOT / "mGFX/src"), "-I", str(ROOT / "build/mgfx-core-system/_deps/glm-src")]
        graph_object = out / "render_graph.o"
        run(compiler + flags + ["-c", str(ROOT / "mGFX/src/vk/RenderGraph.cpp"), "-o", str(graph_object)], scratch=out)
        def build(name, body):
            (out / "composition_admission.inc").write_text(body)
            binary = out / name
            run(compiler + flags + [str(ROOT / "mGFX/tests/test_composition_admission.cpp"), str(graph_object), "-Wl,--gc-sections", "-lvulkan", "-o", str(binary)], scratch=out)
            return str(binary)
        run([build("normal", source)], scratch=out)
        for name, old, new, selection, message in controls:
            if name == "generation":
                method = block(source, "PostProcessPipeline::CompositionInputs PostProcessPipeline::resolveCompositionInputs(")
                mutated = replace_once(source, method, replace_once(method, old, new))
            else:
                mutated = replace_once(source, old, new)
            binary = build(name, mutated)
            run([binary, selection], scratch=out, expected=1, contains=message)
        graph_family = block(source, "void PostProcessPipeline::validateCompositionGraphFamily(")
        indexed = replace_once(graph_family, "views[i], inputs[i], writeNormalGBuffer",
                               "views[i], inputs[views[i].resourceViewSlot], writeNormalGBuffer")
        run([build("snapshot-slot-index", replace_once(source, graph_family, indexed)), "family-snapshot"],
            scratch=out, expected=1, contains="family-snapshot: valid family rejected")
        repeated = replace_once(graph_family, "    const auto inputs = resolveCompositionFamily(fc, views);",
                                "    (void)resolveCompositionFamily(fc, views);\n    const auto inputs = resolveCompositionFamily(fc, views);")
        run([build("repeat-family-resolution", replace_once(source, graph_family, repeated)), "family-resolution-count"],
            scratch=out, expected=1, contains="family-resolution-count: expected one native resolution per member")
        interleaved = replace_once(graph_family,
            "    const auto inputs = resolveCompositionFamily(fc, views);\n    for (std::size_t i = 0; i < views.size(); ++i) {\n        validateCompositionGraphInputs(graph, fc, views[i], inputs[i], writeNormalGBuffer);\n    }",
            "    validateViewFamily(fc.frameIndex, views);\n    for (const auto& view : views) {\n        const auto inputs = resolveCompositionInputs({fc.frameIndex, view.resourceViewSlot}, view);\n        validateCompositionGraphInputs(graph, fc, view, inputs, writeNormalGBuffer);\n    }")
        run([build("interleaved-family", replace_once(source, graph_family, interleaved)), "family-error-order"],
            scratch=out, expected=1, contains="family-error-order: later native descriptor must win")
        reset = '        m_postProcessPass->beginFrame(fc.frameIndex);\n        throw;'
        mutated = replace_once(source, reset, '        // negative control: retain partial readiness\n        throw;')
        run([build("no-reset", mutated), "family-failure"], scratch=out,
            expected=1, contains="family-failure: readiness reset")
        prepare = '    postPipeline->prepareCompositionFamily(fc, views);\n'
        marker = '    m_graph->markStageBoundary(\n        static_cast<std::uint32_t>(vk::GpuStageMarker::SceneAndViewPostEnd));\n'
        mutated = replace_once(source, prepare, '')
        mutated = replace_once(mutated, marker, marker + prepare)
        run([build("late-preparation", mutated), "family-failure"], scratch=out,
            expected=1, contains="family-failure: presentation mutated")
        family = '    postPipeline->validatePreparedCompositionGraphFamily(*m_graph, fc, views);'
        mutated = replace_once(source, family, '    // negative control: no family preflight')
        run([build("no-intermediate-family", mutated), "prepared-graph"], scratch=out,
            expected=1, contains="prepared-graph: presentation mutated before refusal")
    print(f"composition admission checks and {len(controls) + 6} mutation controls passed ({time.monotonic() - started:.1f}s)")


if __name__ == "__main__":
    main()
