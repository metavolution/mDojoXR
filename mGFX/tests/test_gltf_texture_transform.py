"""Device-free checks for the glTF UV recipe implementation.

Run from any directory with ``python3 mGFX/tests/test_gltf_texture_transform.py``.
The compiled fixture uses the project's tinygltf and GLM headers only.
"""
from pathlib import Path
import os
import re
import shlex
import subprocess
import unittest

ROOT = Path(__file__).resolve().parents[2]
DEPS = ROOT / "build/mgfx-core-system/_deps"
SCRATCH = ROOT / "build-slice-checks/gltf-texture-transform"


class GltfTextureTransformTest(unittest.TestCase):
    def test_device_free_cpp_fixture(self):
        SCRATCH.mkdir(parents=True, exist_ok=True)
        env = os.environ.copy()
        env["TMPDIR"] = str(SCRATCH)
        source = (ROOT / "mGFX/src/scene/gltf/GLTFLoader.cpp").read_text()
        before_helper = source.split('#include "GLTFUVTransform.h"', 1)[0]
        after_tiny = before_helper.split('#include "tiny_gltf.h"', 1)[1]
        for macro in ("TINYGLTF_IMPLEMENTATION", "STB_IMAGE_IMPLEMENTATION"):
            self.assertRegex(after_tiny, rf"(?m)^\s*#\s*undef\s+{macro}\b")
        registry = source.split("inline constexpr KhrTextureField kKhrTextureSlots[] = {", 1)[1].split("\n};", 1)[0]
        slots = re.findall(r'\{\s*"(KHR_materials_[^"]+)"\s*,\s*"([^"]+)"', registry)
        self.assertGreaterEqual(len(slots), 1)
        block = source.split("    detail::UVRecipeSelector uvSelector;", 1)[1].split("\n    return out;", 1)[0]
        self.assertIn("for (const auto& slot : kKhrTextureSlots)", block)
        self.assertIn("ctx.uvTransformCache.emplace(materialId, uvT)", source)
        self.assertIn("ctx.uvTransformCache.find(prim.material)", source)
        self.assertIn("applyUVTransform(uvs, it->second)", source)
        # Compile the literal loader block, using names from its existing registry.
        # Material extraction and GPU upload are outside this small fixture.
        generated = SCRATCH / "gltf_uv_slot_block.h"
        rows = "\n".join(f'    {{"{ext}", "{key}"}},' for ext, key in slots)
        generated.write_text(f'''namespace tg = tinygltf;
namespace detail = mgfx::scene::gltf::detail;
struct Slot {{ const char* extName; const char* texKey; }};
static constexpr Slot kKhrTextureSlots[] = {{
{rows}
}};
static detail::UVTransform resolveSlots(const tg::Material& m, std::vector<std::string>& drops) {{
    (void)drops;
    const auto& pbr = m.pbrMetallicRoughness;
    [[maybe_unused]] const std::string assetPath = "fixture";
    detail::UVTransform outUVTransform;
    detail::UVRecipeSelector uvSelector;{block}
    return outUVTransform;
}}
''')
        for logging in (0, 1):
            binary = SCRATCH / f"test_gltf_texture_transform_{logging}"
            subprocess.run([
                *shlex.split(os.environ.get("CXX", "c++")), "-std=c++23", "-Wall", "-Wextra",
                "-I", str(DEPS / "tinygltf-src"), "-I", str(DEPS / "glm-src"),
                "-I", str(ROOT / "mGFX/src/scene/gltf"), "-I", str(ROOT / "mGFX/include"),
                "-I", str(SCRATCH), f"-DMGFX_BOUNDARY_LOGGING={logging}",
                str(ROOT / "mGFX/tests/test_gltf_texture_transform.cpp"),
                "-o", str(binary),
            ], check=True, cwd=ROOT, env=env, timeout=60)
            subprocess.run([str(binary)], check=True, cwd=ROOT, env=env, timeout=15)


if __name__ == "__main__":
    unittest.main()
