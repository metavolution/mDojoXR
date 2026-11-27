"""Bounded production-shader arithmetic, branch and isolated SPIR-V checks.

Run directly with Python; builds one tiny stdlib-only C++ fixture, not mGFX.
--shader permits a saved before-image to demonstrate failing regression checks.
"""
import argparse
from pathlib import Path
import re
import shutil
import subprocess
import unittest

ROOT = Path(__file__).resolve().parents[1]
SHADER = ROOT / "shaders/mesh.vert"
OUTPUT = ROOT.parent / "build-slice-checks/skinning-frame"


def uncomment(source):
    return re.sub(r"/\*.*?\*/|//[^\n]*", "", source, flags=re.S)


def block(source, pattern):
    match = re.search(pattern, source)
    if match is None:
        raise AssertionError("missing shader boundary: " + pattern)
    start = source.index("{", match.end())
    depth = 1
    for pos in range(start + 1, len(source)):
        depth += (source[pos] == "{") - (source[pos] == "}")
        if depth == 0:
            return source[start + 1:pos]
    raise AssertionError("unclosed shader boundary")


def adapt_glsl(source):
    # GLSL decimal literals are floats. Preserve threshold/rounding semantics
    # instead of accidentally evaluating the host fixture with C++ doubles.
    source = re.sub(r"\bout\s+(vec[34]|mat3)\s+(\w+)", r"\1& \2", source)
    return re.sub(r"(?<![\w.])(\d+\.\d*(?:[eE][+-]?\d+)?)(?![\w.])", r"\1f", source)


def host_fixture(source):
    """Keep production arithmetic verbatim; adapt only GLSL output parameters.

    Extract frame-only code after skinning's position write. This also accepts
    the old forward-normal branch so the numeric suite can reject a before-image.
    """
    source = uncomment(source)
    skin = block(source, r"if\s*\(\(pc\.featureFlags\s*&\s*512u\)\s*!=\s*0u\)")
    position = re.search(r"localPos\s*=\s*skinMat\s*\*\s*localPos\s*;", skin)
    if position is None:
        raise AssertionError("skinning position equation changed")
    frame_branch = skin[position.end():]
    call = re.search(r"transformMeshFrame\s*\([^;]+;", source).group()
    declaration = re.search(r"mat3\s+frameLinearModel\s*=\s*mat3\(model\)\s*;", source)
    helper = (ROOT / "shaders/lib/mesh_frame.glsl").read_text()
    fixture = helper + "\nvoid evaluateFrame(unsigned flags, mat3 model, mat3 skinMat,\n"
    fixture += "vec3 localNormal, vec3 localTangent, float handedness,\n"
    fixture += "out vec3 worldNormal, out vec4 worldTangent) {\n"
    fixture += "struct { unsigned featureFlags; } pc{flags};\n"
    if declaration:
        fixture += declaration.group() + "\n"
    fixture += "if ((pc.featureFlags & 512u) != 0u) {\n" + frame_branch + "\n}\n"
    fixture += call.replace("inTangent.w", "handedness").replace(
        "vWorldNormal", "worldNormal").replace("vTangent", "worldTangent") + "\n}\n"
    return adapt_glsl(fixture)


class SkinningFrameContract(unittest.TestCase):
    def test_affine_frames(self):
        compiler = shutil.which("g++")
        if compiler is None:
            self.skipTest("g++ unavailable; numerical shader arithmetic not qualified")
        OUTPUT.mkdir(parents=True, exist_ok=True)
        (OUTPUT / "skinning_frame_glsl.inc").write_text(host_fixture(SHADER.read_text()))
        binary = OUTPUT / "test_skinning_frame"
        result = subprocess.run([
            compiler, "-std=c++17", "-O0", "-Wall", "-Wextra", "-Werror",
            "-I", str(OUTPUT), str(ROOT / "tests/test_skinning_frame.cpp"),
            "-o", str(binary),
        ], text=True, capture_output=True, timeout=30)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        result = subprocess.run([str(binary)], text=True, capture_output=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        print(result.stdout.strip())

    def test_shader_contract(self):
        source = uncomment(SHADER.read_text())
        skin = block(source, r"if\s*\(\(pc\.featureFlags\s*&\s*512u\)\s*!=\s*0u\)")
        # Shader-owned selection: skin only, with wind/relief explicitly excluded.
        supported = block(skin, r"if\s*\(\(pc\.featureFlags\s*&\s*\(256u\s*\|\s*1024u\)\)\s*==\s*0u\)")
        self.assertRegex(supported, r"frameLinearModel\s*=\s*mat3\(model\)\s*\*\s*mat3\(skinMat\)\s*;")
        self.assertNotRegex(supported, r"local(?:Normal|Tangent)\s*=")
        self.assertRegex(source, r"transformMeshFrame\(frameLinearModel,\s*localNormal,\s*localTangent,\s*inTangent\.w,")
        self.assertEqual(len(re.findall(r"\btransformMeshFrame\s*\(", source)), 1)
        self.assertRegex(source, r"mat3\s+frameLinearModel\s*=\s*mat3\(model\)\s*;")
        self.assertRegex(skin, r"uint\s+jointOffset\s*=\s*floatBitsToUint\(inInstPbrOverride\.z\)\s*;")
        expected = " + ".join(f"inWeights.{c} * jointMatrices[jointOffset + inJoints.{c}]" for c in "xyzw")
        compact = " ".join(skin.split())
        self.assertIn("mat4 skinMat = " + expected + ";", compact)
        self.assertRegex(skin, r"localPos\s*=\s*skinMat\s*\*\s*localPos\s*;")
        self.assertRegex(source, r"vec4\s+worldPos\s*=\s*model\s*\*\s*localPos\s*;")
        self.assertIn("gl_Position      = view.viewProjection * worldPos;", source)
        self.assertIn("vPrevClipPos = view.prevViewProjection * previousWorldPos;", source)

    def test_vertex_variants(self):
        validator = shutil.which("glslangValidator")
        if validator is None:
            self.skipTest("glslangValidator unavailable; SPIR-V syntax not qualified")
        OUTPUT.mkdir(parents=True, exist_ok=True)
        for stable in (0, 1):
            with self.subTest(stable=stable):
                result = subprocess.run([
                    validator, "-V", "--target-env", "vulkan1.3", "-S", "vert",
                    "-I" + str(ROOT / "shaders"), f"-DMGFX_MESH_STABLE_BASE={stable}",
                    str(SHADER), "-o", str(OUTPUT / f"mesh-stable-{stable}.spv"),
                ], text=True, capture_output=True, timeout=30)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(add_help=False)
    parser.add_argument("--shader", type=Path, default=SHADER)
    options, remaining = parser.parse_known_args()
    SHADER = options.shader.resolve()
    unittest.main(argv=[__file__, *remaining])
