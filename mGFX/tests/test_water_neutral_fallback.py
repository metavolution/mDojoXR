"""Exercise the real shader's no-hit medium decision with neutral controls.

The bounded GLSL expressions are compiled as C++ against GLM. This is not a
Vulkan filtering, image-binding, blending, or GPU numerical qualification.
"""
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


def function_source(source, signature):
    start = source.index(signature)
    opening = source.index("{", start)
    depth = 1
    for index in range(opening + 1, len(source)):
        depth += (source[index] == "{") - (source[index] == "}")
        if depth == 0:
            return source[start:index + 1]
    raise AssertionError("unclosed shader function: " + signature)


def cpp_floats(source):
    return re.sub(r"(?<![\w.])(\d+\.\d+(?:[eE][+-]?\d+)?)(?![\w.])", r"\1f", source)


SHIM = r'''
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>
using glm::vec3; using glm::vec4; using glm::any; using glm::lessThan;
using glm::clamp; using glm::mix; using glm::max; using glm::log; using glm::exp;
using std::pow;
struct { unsigned featureFlags; } pc;
struct { vec4 attenuationColor; } mat_;
'''

HARNESS = r'''
struct Result { vec3 through; bool contact; float fresnel; vec3 composition; };
Result evaluate(bool receiverFound, bool naturalWater, bool naturalMedium,
                vec3 color, vec3 behind, vec3 scatter, unsigned flags) {
    pc.featureFlags=flags; mat_.attenuationColor=vec4(color,1.0f);
    vec3 extinction=waterTransmittance(color, 2.0f, 1.0f);
    if(naturalWater && !naturalMedium)extinction=vec3(1.0f);
    // ACTUAL_MEDIUM_SECTION
    int opticalDebug=0;
    const bool contact = ACTUAL_CONTACT_CONDITION;
    const float fresnel=waterFresnel(1.333f,0.5f);
    return {through,contact,fresnel,mix(through,vec3(0.2f,0.3f,0.4f),fresnel)};
}
bool near(vec3 a,vec3 b) { return glm::length(a-b)<1e-5f; }
void require(bool ok,const char* message) { if(!ok)throw std::runtime_error(message); }
int main() {
    try {
        const vec3 behind(0.7f,0.4f,0.2f),scatter(0.08f,0.16f,0.24f),unit(1.0f);
        constexpr unsigned openBody=1u<<20;
        for(bool hit : {false,true}) {
            const auto enabled=evaluate(hit,true,true,unit,behind,scatter,openBody);
            const auto disabled=evaluate(hit,true,false,unit,behind,scatter,openBody);
            require(near(enabled.through,behind) && near(enabled.through,disabled.through) &&
                    near(enabled.composition,disabled.composition),
                    hit ? "unit medium valid-hit mismatch" : "unit medium rejected-foreground mismatch");
            require(enabled.fresnel>0.0f && enabled.fresnel<1.0f && !enabled.contact && !disabled.contact,
                    "neutral medium erased reflection or entered near-contact replacement");
        }
        const vec3 color(0.25f,0.64f,0.81f);
        const auto hit=evaluate(true,true,true,color,behind,scatter,openBody);
        const vec3 t(0.5f,0.8f,0.9f);
        require(near(hit.through,behind*t+scatter*(vec3(1.0f)-t)) && !hit.contact,
                "valid hit lost bounded Beer-Lambert transport");
        const auto miss=evaluate(false,true,true,color,behind,scatter,openBody);
        require(near(miss.through,scatter) && miss.contact,
                "nonzero extinction changed no-hit/contact fallback");
        const auto tank=evaluate(false,true,true,color,behind,scatter,0);
        require(near(tank.through,hit.through) && !tank.contact,
                "tank fallback was changed");
        const auto legacy=evaluate(false,false,true,color,behind,scatter,openBody);
        require(near(legacy.through,scatter) && !legacy.contact,
                "legacy open-water fallback was changed");
        std::cout<<"Actual shader neutral fallback controls passed\n";
    } catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
}
'''


class WaterNeutralFallback(unittest.TestCase):
    def test_actual_shader_medium_and_contact_decisions(self):
        compiler = shutil.which("c++")
        if not compiler:
            self.skipTest("C++ compiler unavailable")
        glm = os.environ.get("MGFX_TEST_GLM_INCLUDE")
        if not glm:
            local = ROOT.parent / "build/mgfx-launcher/_deps/glm-src"
            if not (local / "glm/glm.hpp").is_file():
                self.skipTest("GLM include path not provided")
            glm = str(local)
        mesh = (ROOT / "shaders/mesh.frag").read_text()
        optics = (ROOT / "shaders/lib/water_optics.glsl").read_text()
        begin = mesh.index("                vec3 through = behind * extinction")
        end = mesh.index("                // Disabled medium keeps", begin)
        medium = mesh[begin:end].replace("mat_.attenuationColor.xyz", "vec3(mat_.attenuationColor)")
        contact = re.search(r"if\s*\((!receiverFound\s*&&\s*naturalExtinction\s*&&\s*openBodyWater\s*&&\s*\(opticalDebug==0\s*\|\|\s*opticalDebug==4\))\)", mesh)
        self.assertIsNotNone(contact, "actual contact admission changed")
        functions = "\n".join(function_source(optics, signature) for signature in (
            "float waterFresnel(", "vec3 waterTransmittance("))
        def program(section, condition):
            body = HARNESS.replace("// ACTUAL_MEDIUM_SECTION", section).replace(
                "ACTUAL_CONTACT_CONDITION", "(" + condition + ")")
            return SHIM + cpp_floats(functions + body)
        source = program(medium, contact.group(1))
        with tempfile.TemporaryDirectory(prefix="water-neutral-", dir=ROOT / "tests") as directory:
            scratch = Path(directory)
            def run_variant(name, text, success, expected=""):
                src = scratch / (name + ".cpp")
                binary = scratch / name
                src.write_text(text)
                subprocess.run([compiler,"-std=c++20","-O2","-Wall","-Wextra","-Werror",
                                "-pedantic","-I",glm,str(src),"-o",str(binary)],check=True,timeout=30)
                result = subprocess.run([str(binary)],capture_output=True,text=True,timeout=30)
                self.assertEqual(result.returncode == 0, success, result.stderr)
                if expected:
                    self.assertIn(expected,result.stderr)
            run_variant("baseline",source,True)
            old_fallback = medium.replace("(!naturalWater || naturalExtinction)",
                                          "(!naturalWater || naturalMedium)")
            self.assertNotEqual(old_fallback,medium)
            run_variant("old-fallback",program(old_fallback,contact.group(1)),False,
                        "unit medium rejected-foreground mismatch")
            old_contact = contact.group(1).replace("naturalExtinction", "naturalWater && naturalMedium")
            run_variant("old-contact",program(medium,old_contact),False,
                        "entered near-contact replacement")


if __name__ == "__main__":
    unittest.main()
