"""Numerical production relief-frame regressions without a renderer build."""
import argparse
from pathlib import Path
import re
import shutil
import subprocess
import sys
import unittest

sys.dont_write_bytecode = True
from test_skinning_frame import ROOT, adapt_glsl, block, uncomment

SHADER=ROOT / "shaders/mesh.vert"
OUTPUT=ROOT.parent / "build-slice-checks/relief-frame"
RELIEF=r"if\s*\(\(pc\.featureFlags\s*&\s*1024u\)\s*!=\s*0u\)"


def host_fixture(source):
    relief=block(uncomment(source),RELIEF)
    helper=(ROOT / "shaders/lib/mesh_frame.glsl").read_text()
    call=re.search(r"buildReliefMeshFrame\s*\([^;]+;",relief)
    if call:
        helper+=(ROOT / "shaders/lib/relief_frame.glsl").read_text()
        arithmetic=call.group()
    else:
        # Evaluate the actual old inline arithmetic for a failing before-image.
        arithmetic=re.search(r"vec3 dx\b[\s\S]*?localNormal\s*=\s*normalize\(cross\(dx, dy\)\);",relief).group()
    helper+="\nvoid evaluateReliefFrame(vec2 texelSize, float heightScale,\n"
    helper+="float h_l, float h_r, float h_d, float h_u, vec2 poincareGradient,\n"
    helper+="bool flattenedDisk, out vec3 localNormal, out vec3 localTangent) {\n"
    helper+="(void)flattenedDisk; localNormal=vec3(0,0,1); localTangent=vec3(1,0,0);\n"
    helper+=arithmetic+"\n}\n"
    return adapt_glsl(helper)


class ReliefFrameContract(unittest.TestCase):
    def test_surface_frames(self):
        compiler=shutil.which("g++")
        if compiler is None:
            self.skipTest("g++ unavailable; relief arithmetic not qualified")
        OUTPUT.mkdir(parents=True,exist_ok=True)
        (OUTPUT / "relief_frame_glsl.inc").write_text(host_fixture(SHADER.read_text()))
        binary=OUTPUT / "test_relief_frame"
        result=subprocess.run([
            compiler,"-std=c++17","-O0","-Wall","-Wextra","-Werror","-I",str(OUTPUT),
            str(ROOT / "tests/test_relief_frame.cpp"),"-o",str(binary),
        ],text=True,capture_output=True,timeout=30)
        self.assertEqual(result.returncode,0,result.stdout+result.stderr)
        result=subprocess.run([str(binary)],text=True,capture_output=True,timeout=10)
        self.assertEqual(result.returncode,0,result.stdout+result.stderr)
        print(result.stdout.strip())

    def test_shader_and_dense_grid_contract(self):
        source=uncomment(SHADER.read_text())
        relief=block(source,RELIEF)
        compact=" ".join(relief.split())
        self.assertIn("buildReliefMeshFrame( texelSize, heightScale, h_l, h_r, h_d, h_u, poincareGradient, flattenedDisk, localNormal, localTangent);",compact)
        self.assertIn("localPos.z = 0.0; flattenedDisk = true;",compact)
        self.assertIn("bool flattenedDisk = false;",relief)
        self.assertIn("localPos.z += h_c * heightScale;",relief)
        self.assertIn("localPos.z += z_poincare * curvaturePower;",relief)
        self.assertIn("/ max(z_poincare, 1e-4)",relief)
        self.assertIn('"lib/relief_frame.glsl"',SHADER.read_text())
        self.assertRegex(source,r"transformMeshFrame\(frameLinearModel,\s*localNormal,\s*localTangent,")
        grid=block(uncomment((ROOT / "src/vk/Mesh.cpp").read_text()),r"Mesh Mesh::makeDenseGrid\([^)]*\)")
        self.assertIn("float px = u * 2.0f - 1.0f;",grid)
        self.assertIn("float py = v * 2.0f - 1.0f;",grid)
        self.assertIn("vert.uv = math::vec2(u, v);",grid)


if __name__=="__main__":
    parser=argparse.ArgumentParser(add_help=False)
    parser.add_argument("--shader",type=Path,default=SHADER)
    options,remaining=parser.parse_known_args()
    SHADER=options.shader.resolve()
    unittest.main(argv=[__file__,*remaining])
