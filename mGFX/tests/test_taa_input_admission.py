"""Exercise extracted TAA input admission against the real host RenderGraph."""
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
        raise AssertionError(f"unexpected status {result.returncode}: {shlex.join(command)}\n{result.stdout}{result.stderr}")
    if result.stdout:
        print(result.stdout.strip())
    if contains:
        print(f"negative control detected: {contains}")


def main():
    started = time.monotonic()
    source = (ROOT / "mGFX/src/PostProcessPipeline.cpp").read_text()
    header = (ROOT / "mGFX/src/PostProcessPipeline.h").read_text()
    bodies = "\n\n".join(block(source, name) for name in [
        "PostProcessPipeline::ColorSource PostProcessPipeline::resolveColorSource(",
        "std::size_t PostProcessPipeline::validateViewKey(",
        "void PostProcessPipeline::registerViewPasses(",
    ]) + "\n"
    color = block(header, "struct ColorSource {") + ";\n"
    prepare = '''        const auto history = m_taaPass->prepareView(
            frameIndex, viewSlot, view.renderSequence, view.targetGeneration,
            view.temporalHistoryValid && view.temporalHistory.allowsReprojection(),
            view.temporalHistory.allowsResolve(),
            hdr.view, velocity.view, depth.view,
            expectedDepth ? expectedDepth->view : VK_NULL_HANDLE);
'''
    early = replace_once(bodies, prepare, "")
    early = replace_once(early, "        // Names must identify the exact native images whose views TAA samples.\n", prepare + "        // Names must identify the exact native images whose views TAA samples.\n")
    read_swap = replace_once(bodies, ".read(hdrResource, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL", ".read(SWAPPED_RESOURCE, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL")
    read_swap = replace_once(read_swap, ".read(velocityResource, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL", ".read(hdrResource, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL")
    read_swap = replace_once(read_swap, "SWAPPED_RESOURCE", "velocityResource")
    controls = [
        ("velocity", replace_once(bodies, "const auto velocityResource = graph.requireImageBinding(\n            names.nameVelocity, velocity.image, VK_IMAGE_ASPECT_COLOR_BIT);", "const auto velocityResource = graph.getResourceId(names.nameVelocity);"), "binding-velocity-image", "binding-velocity-image: expected rejection"),
        ("order", early, "binding-depth-image", "binding-depth-image: mutation before refusal"),
        ("views", replace_once(bodies, "            hdr.view, velocity.view, depth.view,", "            velocity.view, hdr.view, depth.view,"), "success", "prepared view identities"),
        ("reads", read_swap, "success", "TAA graph read identities"),
        ("split", replace_once(bodies, "expectedDepthResource = graph.requireImageBinding(\n                names.nameExpectedPreviousDepth, expectedDepth->image, VK_IMAGE_ASPECT_COLOR_BIT);", "expectedDepthResource = graph.getResourceId(names.nameExpectedPreviousDepth);"), "binding-expected-depth-image", "binding-expected-depth-image: expected rejection"),
        ("bypass", replace_once(bodies, "    (void)graph.requireImageBinding(colorSource.resourceName(names), colorSource.image,\n                                    VK_IMAGE_ASPECT_COLOR_BIT);", "    // negative control"), "bypass-hdr", "bypass-hdr: expected rejection"),
    ]
    with tempfile.TemporaryDirectory(prefix="taa-input-admission-", dir=ROOT) as directory:
        out = Path(directory)
        (out / "taa_color_source.inc").write_text(color)
        compiler = shlex.split(os.environ.get("CXX", "c++"))
        flags = ["-std=c++23", "-O0", "-g", "-DNDEBUG", "-Wall", "-Wextra", "-Werror", "-Wno-missing-field-initializers", "-fsanitize=undefined", "-fno-sanitize-recover=undefined", "-ffunction-sections", "-fdata-sections", "-I", str(out), "-I", str(ROOT / "mGFX/include"), "-I", str(ROOT / "mGFX/src"), "-I", str(ROOT / "build/mgfx-core-system/_deps/glm-src")]
        graph = out / "render_graph.o"
        run(compiler + flags + ["-c", str(ROOT / "mGFX/src/vk/RenderGraph.cpp"), "-o", str(graph)], scratch=out)
        def build(name, body):
            (out / "taa_input_bodies.inc").write_text(body)
            binary = out / name
            run(compiler + flags + [str(ROOT / "mGFX/tests/test_taa_input_admission.cpp"), str(graph), "-Wl,--gc-sections", "-lvulkan", "-o", str(binary)], scratch=out)
            return str(binary)
        run([build("normal", bodies)], scratch=out)
        for name, body, selection, message in controls:
            run([build(name, body), selection], scratch=out, expected=1, contains=message)
    print(f"TAA input admission checks and {len(controls)} mutation controls passed ({time.monotonic()-started:.1f}s)")


if __name__ == "__main__":
    main()
