"""Exercise production wind GLSL through the tiny host adapter; no full build."""
import argparse
from pathlib import Path
import re
import shutil
import subprocess
import sys
import unittest

sys.dont_write_bytecode = True
from test_skinning_frame import ROOT, adapt_glsl, block, uncomment

SHADER = ROOT / "shaders/mesh.vert"
OUTPUT = ROOT.parent / "build-slice-checks/wind-frame"
WIND_PATTERN = r"if\s*\(\(pc\.featureFlags\s*&\s*256u\)\s*!=\s*0u\)"


def host_fixture(source):
    wind = block(uncomment(source), WIND_PATTERN)
    # Only adapt shader-owned input/output records; keep selection and arithmetic.
    wind = wind.replace("view.windParams.xyz", "wind").replace("view.windParams.w", "time")
    wind = wind.replace("view.gustParams.x", "gustStrength").replace("inInstPbrOverride.w", "bankSentinel")
    wind = wind.replace("1e-6", "1.0e-6")  # host adapter gives decimal literals float type
    helper = (ROOT / "shaders/lib/mesh_frame.glsl").read_text()
    helper += (ROOT / "shaders/lib/wind_frame.glsl").read_text()
    helper += "\nWindFrameSample evaluateWindFlags(unsigned flags, vec3 position, float localY,\n"
    helper += "mat3 frameLinearModel, vec3 wind, float time, float gustStrength=1.0, float bankSentinel=0.0) {\n"
    helper += "struct { unsigned featureFlags; } pc{flags};\n"
    helper += "struct { vec3 xyz; } worldPos{position};\n"
    helper += "struct { float y; } inPosition{localY};\n"
    helper += "if ((pc.featureFlags & 256u) != 0u) {\n" + wind + "\n}\n"
    helper += "WindFrameSample result; result.position=worldPos.xyz;\n"
    helper += "result.linearModel=frameLinearModel; return result; }\n"
    return adapt_glsl(helper)


class WindFrameContract(unittest.TestCase):
    def test_numerical_frames(self):
        compiler = shutil.which("g++")
        if compiler is None:
            self.skipTest("g++ unavailable; wind arithmetic not qualified")
        OUTPUT.mkdir(parents=True, exist_ok=True)
        (OUTPUT / "wind_frame_glsl.inc").write_text(host_fixture(SHADER.read_text()))
        binary = OUTPUT / "test_wind_frame"
        result = subprocess.run([
            compiler, "-std=c++17", "-O0", "-Wall", "-Wextra", "-Werror", "-I", str(OUTPUT),
            str(ROOT / "tests/test_wind_frame.cpp"),
            str(ROOT.parent / "3dEpiSculpTMorph/forest_opus/ForestOpusWind.cpp"),
            "-o", str(binary),
        ], text=True, capture_output=True, timeout=30)
        self.assertEqual(result.returncode, 0, result.stdout+result.stderr)
        result = subprocess.run([str(binary)], text=True, capture_output=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stdout+result.stderr)
        print(result.stdout.strip())

    def test_shader_wiring(self):
        source = uncomment(SHADER.read_text())
        wind = block(source, WIND_PATTERN)
        self.assertRegex(wind, r"bool transportFrame\s*=\s*\(pc.featureFlags & \(512u \| 1024u\)\) == 0u;")
        compact = " ".join(wind.split())
        self.assertIn("inInstPbrOverride.w<=-10000.0 ? view.windParams.xyz*", compact)
        self.assertIn("(pc.featureFlags & 8192u) != 0u, view.gustParams.x, transportFrame)", compact)
        self.assertIn("worldPos.xyz = windFrame.position;", wind)
        self.assertIn("frameLinearModel = windFrame.linearModel;", wind)
        self.assertRegex(source, r"transformWorldNormalCofactor\(frameLinearModel,\s*localNormal,\s*EPS\)")
        self.assertIn("vTangent = vec4(frameLinearModel * localTangent, inTangent.w);",
                      " ".join(source.split()))
        self.assertLess(source.index("previousWorldPos = worldPos"), source.index("sampleWindFrame("))
        self.assertIn("vPrevClipPos = view.prevViewProjection * previousWorldPos;", source)
        self.assertIn('"lib/wind_frame.glsl"', SHADER.read_text())

    def test_position_only_wind_wiring(self):
        helper = uncomment((ROOT / "shaders/lib/vertex_transform.glsl").read_text())
        self.assertIn('#include "wind_frame.glsl"', helper)
        self.assertRegex(helper, r"sampleWindFrame\(worldPos,\s*localPivotY,\s*mat3\(1\.0\),\s*windParams\.xyz,\s*windParams\.w,\s*gusts,\s*gustStrength,\s*false\)\.position")
        self.assertIn("applyFoliageWindOffset(worldPos, localPivotY, windParams, false, 0.0)", helper)

        full = {"shadow.vert", "shadow_opaque.vert"}
        compact = {"mesh_compact.vert", "shadow_compact.vert", "shadow_compact_opaque.vert",
                   "shadow_opaque_compact.vert"}
        for name in sorted(full | compact):
            with self.subTest(shader=name):
                source = uncomment((ROOT / "shaders" / name).read_text())
                self.assertIn('#include "lib/vertex_transform.glsl"', source)
                wind = " ".join(block(source, WIND_PATTERN).split())
                params = "windParams" if name in full else "view.windParams"
                call = ("worldPos.xyz = applyFoliageWindOffset(worldPos.xyz, inPosition.y, "
                        + params + ", (pc.featureFlags & 8192u) != 0u, view.gustParams.x);")
                self.assertIn(call, wind)
                if name in full:
                    cap = ("windParams.xyz *= min(1.0, max(-inInstPbrOverride.w - 10000.0, 0.0)"
                           " / max(length(windParams.xyz), 1e-6));")
                    self.assertIn("if (inInstPbrOverride.w <= -10000.0)", wind)
                    self.assertIn(cap, wind)
                    self.assertLess(wind.index(cap), wind.index(call))
                self.assertNotIn("float gustAmp", wind)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(add_help=False)
    parser.add_argument("--shader", type=Path, default=SHADER)
    options, remaining = parser.parse_known_args()
    SHADER = options.shader.resolve()
    unittest.main(argv=[__file__, *remaining])
