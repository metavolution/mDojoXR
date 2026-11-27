"""Run actual checked Drawable bodies with controlled host resource effects."""
from pathlib import Path
import argparse
import os
import shlex
import subprocess

from test_island_water_switch_admission import block

ROOT = Path(__file__).resolve().parents[2]


def extract():
    draw = (ROOT / "mGFX/src/Drawable.cpp").read_text()
    queue = (ROOT / "mGFX/src/DrawQueue.cpp").read_text()
    view = (ROOT / "mGFX/src/RenderBufferView.cpp").read_text()
    methods = [block(draw, "bool Drawable::" + name + "(") for name in (
        "prepareMesh", "prepareStream", "tryDrawMesh", "tryDrawTranslucentMesh",
        "tryDrawInstanceStream", "tryDrawTemporalInstances", "tryDrawVertexStream",
        "tryDrawVertexIndirect", "tryDrawTranslucentVertexStream",
        "tryDrawTranslucentVertexIndirect", "tryDrawIndexedIndirectImpl")]
    methods += [block(draw, "bool Drawable::tryDrawIndexedIndirect(\n    " + signature)
                for signature in ("const vk::Mesh& mesh", "std::shared_ptr<const vk::Mesh> mesh")]
    queue_methods = [block(queue, prefix) for prefix in (
                     "void DrawQueue::admitItems(",
                     "DrawQueue::MaterialDrawTraits DrawQueue::materialTraits(",
                     "void DrawQueue::applyMaterialTraits(",
                     "DrawQueue::Item DrawQueue::makeEncodedBaseItem(",
                     "void DrawQueue::setInstanceBounds(",
                     "bool DrawQueue::canDrawIndexedIndirect(",
                     "bool DrawQueue::canSubmitIndexedIndirect(",
                     "void DrawQueue::publishIndexedIndirect(")]
    queue_methods += [
                     block(queue, "void DrawQueue::drawExternalIndexedIndirect(\n"
                                  "    const vk::Mesh& mesh, MaterialHandle material,"),
                     block(queue, "bool DrawQueue::canDrawTemporalInstances(")]
    mesh = block((ROOT / "mGFX/src/MeshPass.cpp").read_text(),
                 "std::uint32_t MeshPass::indirectDrawCountLimit(")
    view_methods = [block(view, prefix) for prefix in (
        "VkDeviceSize RenderBufferView::elementSize(",
        "VkDeviceSize RenderBufferView::elementCount(",
        "bool RenderBufferView::validFor(", "bool RenderBufferView::retainAndDeclare(")]
    live = block((ROOT / "mGFX/include/mgfx/MaterialLibrary.h").read_text(),
                 "    [[nodiscard]] bool isLive(")
    return {"draw": methods, "queue": queue_methods, "mesh": [mesh],
            "queue_free": [block(queue, "[[nodiscard]] bool mayUseSceneDepthWater(")],
            "view": view_methods, "live": [live]}


def write_fragments(output, fragments):
    for key, methods in fragments.items():
        (output / (key + "_bodies.inc")).write_text("\n".join(methods) + "\n")
        if key in ("draw", "queue", "mesh"):
            owner = {"draw": "Drawable::", "queue": "DrawQueue::", "mesh": "MeshPass::"}[key]
            declarations = "\n".join(
                body.split("{", 1)[0].replace(owner, "").strip() + ";"
                for body in methods)
            if key == "draw":
                # The public header supplies this default; definitions omit it.
                declarations = declarations.replace(
                    "std::shared_ptr<const vk::Mesh> mesh);\nbool tryDrawMesh",
                    "std::shared_ptr<const vk::Mesh> mesh = {});\nbool tryDrawMesh")
            (output / (key + "_declarations.inc")).write_text(declarations + "\n")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, default=ROOT / "build-slice-checks/drawable-admission")
    parser.add_argument("--negative-controls", action="store_true")
    args = parser.parse_args()
    output = args.output.resolve()
    output.relative_to(ROOT)
    output.mkdir(parents=True, exist_ok=True)
    production = extract()
    compiler = shlex.split(os.environ.get("CXX", "c++"))
    flags = ["-std=c++20", "-O0", "-UNDEBUG", "-Wall", "-Wextra", "-Werror",
             "-fsanitize=undefined", "-fno-sanitize-recover=undefined",
             f"-I{ROOT / 'mGFX/include'}", f"-I{output}"]
    for path in os.environ.get("MGFX_TEST_GLM_INCLUDE", "").split(";"):
        if path:
            flags.append("-I" + path)

    def variant(name, fragments, expected=None):
        write_fragments(output, fragments)
        binary = output / "contract"
        built = subprocess.run(compiler + flags + [
            str(ROOT / "mGFX/tests/test_drawable_admission.cpp"), "-o", str(binary)],
            cwd=ROOT, capture_output=True, text=True, timeout=45)
        if built.returncode:
            raise AssertionError("isolated fixture compile failed:\n" + built.stdout + built.stderr)
        result = subprocess.run([str(binary)], cwd=ROOT, capture_output=True, text=True, timeout=10)
        if expected:
            if result.returncode == 0 or expected not in result.stderr:
                raise AssertionError(name + " did not reject the intended defect:\n" + result.stdout + result.stderr)
            print(name + ": expected assertion rejected defect", flush=True)
        elif result.returncode:
            raise AssertionError(result.stdout + result.stderr)
        else:
            print(result.stdout.strip(), flush=True)

    try:
        variant("production", production)
        if args.negative_controls:
            controls = [
                ("opaque-preflight", "draw", "bool Drawable::tryDrawVertexIndirect(",
                 "        || !vertices.validFor(*m_engine) || !command.validFor(*m_engine)\n", "",
                 "invalid command prepared resources"),
                ("translucent-preflight", "draw", "bool Drawable::tryDrawTranslucentVertexIndirect(",
                 "        || !vertices.validFor(*m_engine) || !command.validFor(*m_engine)\n", "",
                 "invalid command prepared resources"),
                ("material-liveness", "draw", "bool Drawable::tryDrawMesh(",
                 "!m_engine->materials()->isLive(material)", "material >= m_engine->materials()->count()",
                 "released material admitted"),
                ("indexed-layout", "draw", "bool Drawable::tryDrawIndexedIndirectImpl(",
                 "mesh.vertexFormat() != vk::MeshVertexFormat::Canonical", "false",
                 "unsupported indexed topology admitted"),
                ("raw-indexed-layout", "queue", "bool DrawQueue::canSubmitIndexedIndirect(",
                 "mesh.vertexFormat() == vk::MeshVertexFormat::Canonical", "true",
                 "raw queue admitted unsupported topology"),
                ("checked-indexed-capacity", "draw", "bool Drawable::tryDrawIndexedIndirectImpl(",
                 "    if (!m_dq->canDrawIndexedIndirect(indirectOffset, drawCount,\n"
                 "            sizeof(VkDrawIndexedIndirectCommand))) return false;",
                 "", "over-capacity checked draw admitted"),
                ("raw-indexed-capacity", "queue", "bool DrawQueue::canSubmitIndexedIndirect(",
                 "canDrawIndexedIndirect(indirectOffset, drawCount, stride)",
                 "(static_cast<void>(indirectOffset), static_cast<void>(stride), true)",
                 "raw indexed refusal changed"),
                ("queue-capacity", "queue", "bool DrawQueue::canDrawIndexedIndirect(",
                 "drawCount == 0U || drawCount > capacity", "drawCount == 0U",
                 "over-capacity checked draw admitted"),
                ("disabled-multi-draw", "mesh", "std::uint32_t MeshPass::indirectDrawCountLimit(",
                 "m_ctx->device().supportsMultiDrawIndirect()", "true",
                 "device-qualified capacity changed"),
            ]
            for name, key, marker, old, new, expected in controls:
                fragments = {k: list(v) for k, v in production.items()}
                indices = [i for i, body in enumerate(fragments[key]) if body.startswith(marker)]
                if len(indices) != 1 or fragments[key][indices[0]].count(old) != 1:
                    raise AssertionError("mutation boundary changed: " + name)
                i = indices[0]
                fragments[key][i] = fragments[key][i].replace(old, new, 1)
                variant(name, fragments, expected)
    finally:
        # Even a failed defect control must leave the generated view of production intact.
        write_fragments(output, production)


if __name__ == "__main__":
    main()
