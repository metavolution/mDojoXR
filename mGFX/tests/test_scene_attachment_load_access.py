"""Compile ScenePass attachment declarations through the production graph, without a GPU."""
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
OUTPUT = ROOT / "build-slice-checks/scene-attachment-load-access"


def extract_declarations(source):
    # Fail closed if production changes shape: never silently test a stale copy.
    constant = re.search(r"constexpr VkAccessFlags2 loadedColorAccess\s*=\s*[^;]+;", source)
    if not constant:
        raise ValueError("ScenePass loadedColorAccess declaration not found")

    def section(start, end, offset=0):
        first = source.index(start, offset)
        last = source.index(end, first)
        return source[first:last]

    proc = section("        procPass\n", "        procPass.execute")
    late = section("        const auto& lateColor", "        latePass.execute")
    trans_start = source.index("            translucentPass\n                .read(m_singleSampleTranslucency")
    trans_hdr = section("            translucentPass\n                .read(m_singleSampleTranslucency",
                        "            // The refraction descriptor", trans_start)
    trans_extra = section("            if (plan.writeNormalGBuffer) {",
                          "            translucentPass.execute", trans_start)
    return constant.group(), proc, late, trans_hdr + trans_extra


def generated_header(source):
    constant, proc, late, trans = extract_declarations(source)
    old_constant = re.sub(r"\bVK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT\s*\|\s*", "", constant)
    if old_constant == constant:
        raise ValueError("negative control could not remove the loaded color read access")
    def declarations(namespace, access):
        return f"""
namespace {namespace} {{
{access}
void procedural(RenderGraph::PassBuilder& procPass, const View& view, const Plan& plan) {{
{proc}
}}
void late(RenderGraph::PassBuilder& latePass, const View& view, const Plan& plan) {{
{late}
}}
void translucent(RenderGraph::PassBuilder& translucentPass, const View& view, const Plan& plan) {{
{trans}
}}
}}
"""
    return declarations("production", constant) + declarations("write_only_control", old_constant)


class SceneAttachmentLoadAccess(unittest.TestCase):
    def test_scene_declarations_compile_to_load_visibility(self):
        compiler = shutil.which("g++")
        self.assertIsNotNone(compiler, "g++ unavailable; scene attachment graph unqualified")
        OUTPUT.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=OUTPUT) as folder:
            folder = Path(folder)
            (folder / "scene_attachment_declarations.h").write_text(
                generated_header((ROOT / "mGFX/src/ScenePass.cpp").read_text()))
            binary = folder / "scene-attachment-load-access"
            compiled = subprocess.run([
                compiler, "-std=c++23", "-O0", "-DNDEBUG", "-Wall", "-Wextra",
                "-Wno-missing-field-initializers", f"-I{folder}",
                f"-I{ROOT / 'mGFX/include'}", f"-I{ROOT / 'mGFX/src'}",
                f"-I{ROOT / 'build/mgfx-core-system/_deps/glm-src'}",
                str(ROOT / "mGFX/tests/test_scene_attachment_load_access.cpp"),
                str(ROOT / "mGFX/src/vk/RenderGraph.cpp"), "-lvulkan", "-o", str(binary),
            ], cwd=ROOT, capture_output=True, text=True, timeout=40)
            self.assertEqual(compiled.returncode, 0, compiled.stdout + compiled.stderr)
            checked = subprocess.run([str(binary)], cwd=ROOT, capture_output=True,
                                     text=True, timeout=5)
            self.assertEqual(checked.returncode, 0, checked.stdout + checked.stderr)
            print(checked.stdout.strip())


if __name__ == "__main__":
    unittest.main()
