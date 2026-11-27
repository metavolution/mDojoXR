"""Exercise the real light packer and Stage 3 GLSL light calculation.

The BRDF is a unit response to isolate packed radiance and attenuation. This
is a host arithmetic fixture, not a native lighting or shader-performance run.
"""
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


def function(source, signature):
    start = source.index(signature)
    brace = source.index("{", start)
    depth = 1
    for end in range(brace + 1, len(source)):
        depth += (source[end] == "{") - (source[end] == "}")
        if not depth:
            return source[start:end + 1]
    raise AssertionError("unclosed function " + signature)


SHIM = r'''
#include <mgfx/pbr/Light.h>
#include <glm/glm.hpp>
#include <cmath>
#include <stdexcept>
using glm::vec3;using glm::vec4;using glm::dot;using glm::normalize;using glm::max;using glm::min;using glm::smoothstep;
using std::pow;using std::sqrt;
using GPULight=mgfx::pbr::GPULightBlock;
constexpr float EPS=1e-4f;
vec3 evaluateBRDF(vec3,vec3,vec3,vec3,vec3,vec3,float,float,float,float,
                  vec3,float,float,float,float,vec3,vec3,float,float) { return vec3(1.0f); }
int pickCascade(float viewDist) { return viewDist < 10.0f ? 0 : 1; }
float sampleShadowCascade(vec3, int cascade, float) { return cascade==0 ? .75f : .35f; }
'''


HARNESS = r'''
void require(bool value,const char* message) { if(!value)throw std::runtime_error(message); }
bool close(vec3 a,vec3 b) { return glm::length(a-b)<1e-5f; }
vec3 shade(GPULight light) {
    vec3 n=normalize(vec3(light.positionKind)),zero(0);
    return evaluateLight(light,n,n,n,zero,vec3(1),vec3(1),0,0,0,0,zero,0,0,0,0,zero,zero,0,0);
}
int main() try {
    using namespace mgfx::pbr;
    LightDescriptor light;light.kind=LightKind::Directional;
    light.positionOrDirection=vec3(0,0,-1);light.color=vec3(.2f,.4f,.6f);light.radiance=2.0f;
    const vec3 radiance(.4f,.8f,1.2f);
    // Alpha is exponent, not a second radiance multiplier, including zero.
    for(float exponent : {0.0f,1.0f,2.0f,3.0f}) {
        light.falloffExponent=exponent;GPULight packed=LightSourceRegistry::packSlot(light);
        require(close(vec3(packed.colorRadiance),radiance) && packed.colorRadiance.a==exponent,"packer contract");
        require(close(shade(packed),radiance),"directional radiance depends on exponent");
    }
    light.kind=LightKind::Point;light.positionOrDirection=vec3(0,0,2);
    for(float exponent : {1.0f,2.0f,3.0f}) {
        light.falloffExponent=exponent;GPULight packed=LightSourceRegistry::packSlot(light);
        require(close(shade(packed),radiance/(1.0f+std::pow(2.0f,exponent))),"point attenuation or radiance");
    }
    light.kind=LightKind::Spot;light.spotDirection=vec3(0,0,-1);light.falloffExponent=2.0f;
    require(close(shade(LightSourceRegistry::packSlot(light)),radiance/5.0f),"spot radiance or cone");
    // Actual shader fallback constructors, checked against the prior visible
    // intensity (old RGB * alpha), independently of the new storage choice.
    // FALLBACK_CONSTRUCTORS
    require(close(shade(key),vec3(2.5f,2.4f,2.2f)),"fallback key changed");
    require(close(shade(fill),vec3(.33f,.372f,.51f)),"fallback fill changed");
    require(close(shade(top),vec3(.4f)),"fallback top changed");
    require(std::abs(sampleShadow(vec3(0),5.0f,.5f)-.75f)<1e-6f &&
            std::abs(sampleShadow(vec3(0),15.0f,.5f)-.35f)<1e-6f,"cascade shadow identity");
} catch (const std::exception&) { return 1; }
'''


class Stage3LightSemantics(unittest.TestCase):
    def test_packer_shader_and_fallback(self):
        compiler=shutil.which("c++")
        if not compiler:
            self.skipTest("C++ compiler unavailable")
        shader=(ROOT/"mGFX/shaders/lib/mesh_stage3_clustered.glsl").read_text()
        light=function(shader,"vec3 evaluateLight(")
        shadow=function(shader,"float sampleShadow(")
        begin=shader.index("        GPULight key  =")
        end=shader.index("        direct += evaluateLight(key",begin)
        fallback=shader[begin:end]
        combined=light+"\n"+shadow+"\n"+HARNESS.replace("// FALLBACK_CONSTRUCTORS",fallback)
        combined=combined.replace("light.positionKind.xyz","vec3(light.positionKind)")
        combined=combined.replace("light.spotParams.xyz","vec3(light.spotParams)")
        combined=combined.replace("light.colorRadiance.rgb","vec3(light.colorRadiance)")
        combined=re.sub(r"(?<![\w.])\d+\.\d+(?:[eE][+-]?\d+)?(?![\w.])",lambda m:m.group(0)+"f",combined)
        with tempfile.TemporaryDirectory(prefix="stage3-light-",dir=ROOT/"mGFX/tests") as tmp:
            directory=Path(tmp)
            def run(name,body,expected):
                src=directory/(name+".cpp");binary=directory/name
                src.write_text(SHIM+body)
                subprocess.run([compiler,"-std=c++20","-O2","-Wall","-Wextra","-Werror",
                    "-I",str(ROOT/"mGFX/include"),"-I",str(ROOT/"mGFX/build/_deps/glm-src"),
                    str(src),str(ROOT/"mGFX/src/pbr/Light.cpp"),"-o",str(binary)],check=True)
                result=subprocess.run([str(binary)],capture_output=True,text=True)
                self.assertEqual(result.returncode==0,expected,result.stderr)
            run("correct",combined,True)
            bad=combined.replace("vec3(light.colorRadiance) * attenuation",
                                 "vec3(light.colorRadiance) * light.colorRadiance.a * attenuation")
            self.assertNotEqual(bad,combined)
            run("old_multiplier",bad,False)
            wrongShadow=combined.replace("return sampleShadowCascade(worldPos, c, nDotL);",
                                         "return min(0.5f, sampleShadowCascade(worldPos, c, nDotL));")
            self.assertNotEqual(wrongShadow,combined)
            run("nonneutral_mask",wrongShadow,False)


if __name__=="__main__":
    unittest.main()
