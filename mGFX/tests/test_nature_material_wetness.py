"""Exercise the bake shader's wetness equations without a GPU or native build."""
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
SHADER = ROOT / "mGFX/shaders/island_material.comp"


def function(source, signature):
    start = source.index(signature)
    opening = source.index("{", start)
    depth = 1
    for end in range(opening + 1, len(source)):
        depth += (source[end] == "{") - (source[end] == "}")
        if not depth:
            return source[start:end + 1]
    raise AssertionError("unclosed shader function: " + signature)


class NatureMaterialWetness(unittest.TestCase):
    def test_push_layout_and_base_level_wiring(self):
        shader = SHADER.read_text()
        params = shader.split("uniform Params {", 1)[1].split("} pc;", 1)[0]
        fields = re.findall(r"\b(?:uint|float)\s+(\w+)\s*;", params)
        self.assertEqual(fields[-6:], ["brickAspect", "petrify", "corrosion",
                                      "damageUvX", "damageUvY", "wetness"])
        self.assertEqual(fields.index("wetness") * 4, 72)
        main = function(shader, "void main(")
        base = main.split("if (pc.baseLevel != 0u) {", 1)[1].split("} else {", 1)[0]
        wet = re.search(r"if\s*\(pc\.wetness\s*>\s*0\.0\)\s*\{([^{}]*)\}", base)
        self.assertIsNotNone(wet)
        self.assertEqual(re.sub(r"\s+", "", wet.group(1)),
                         "tint*=wetnessTintFactor(pc.wetness);"
                         "rough=wetnessRoughness(rough,pc.wetness);")
        self.assertLess(base.index("rough = clamp(mix(mix(rough, 0.92"), wet.start())
        self.assertLess(wet.end(), base.index("float alpha="))
        self.assertLess(wet.end(), base.index("packUnorm4x8(vec4(clamp(tint*"))
        self.assertIn("packUnorm4x8(vec4(1.0,rough,0.0,0.0))", base)
        self.assertIn("moments(dst,normal,roughnessMoment(rough))", base)
        self.assertEqual(main.count("pc.wetness"), 3)

    def test_actual_shader_equations_and_moments(self):
        compiler = shutil.which("c++")
        if not compiler:
            self.skipTest("C++ compiler unavailable")
        shader = SHADER.read_text()
        functions = "\n".join(function(shader, signature) for signature in
                              ("float wetnessTintFactor(", "float wetnessRoughness(",
                               "float roughnessMoment(", "float roughnessFromMoment("))
        # GLSL literals are floats; make that explicit for the C++ harness.
        functions = re.sub(r"(?<![\w.])(\d+\.\d+)(?![\w.])", r"\1f", functions)
        harness = r'''
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
using std::clamp; using std::min; using std::sqrt;
float mix(float x,float y,float a){return x*(1-a)+y*a;}
struct {std::uint32_t generatorVersion;} pc;
// ACTUAL_FUNCTIONS
bool near(float a,float b){return std::abs(a-b)<1e-6f;}
int main() {
  if(!near(wetnessTintFactor(0),1) || !near(wetnessTintFactor(.5f),.775f)
      || !near(wetnessTintFactor(1),.55f)) return 1;
  for(float r:{0.0f,.04f,.12f,.2f,.8f,1.0f}) {
    if(wetnessRoughness(r,0)!=r) return 2;
    float previousRough=r, previousTint=1;
    for(float wet:{0.0f,.25f,.5f,.75f,1.0f}) {
      float rough=wetnessRoughness(r,wet), tint=wetnessTintFactor(wet);
      if(rough>previousRough+1e-6f || rough>r+1e-6f || rough<0
          || tint>previousTint+1e-6f || tint<.55f-1e-6f) return 3;
      if(r<=.12f && !near(rough,r)) return 4;
      previousRough=rough; previousTint=tint;
    }
  }
  if(!near(wetnessRoughness(.8f,.5f),.46f)
      || !near(wetnessRoughness(.8f,1),.12f)) return 5;
  for(auto version:{3u,4u}) {
    pc.generatorVersion=version;
    float a=wetnessRoughness(.8f,.5f), b=wetnessRoughness(.2f,.5f);
    float m=(roughnessMoment(a)+roughnessMoment(b))*.5f;
    float expected=version==3u ? .1186f : .02271496f;
    if(!near(m,expected) || !near(roughnessFromMoment(m),
        std::pow(expected,version==3u ? .5f : .25f))) return 6;
  }
  std::cout << "Wetness equations and versioned moments passed\n";
}
'''.replace("// ACTUAL_FUNCTIONS", functions)
        build_dir = ROOT / "build-slice-checks/nature-wetness"
        build_dir.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix="test-", dir=build_dir) as tmp:
            path = Path(tmp)
            (path / "test.cpp").write_text(harness)
            subprocess.run([compiler, "-std=c++20", "-Wall", "-Wextra", "-Werror",
                            str(path / "test.cpp"), "-o", str(path / "test")], check=True)
            subprocess.run([str(path / "test")], check=True)


if __name__ == "__main__":
    unittest.main()
