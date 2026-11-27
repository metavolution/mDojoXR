"""Execute production GLSL routing/shadow selection with instrumented buffers.

This host fixture checks reflected resource semantics, not native raster quality.
"""
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

from test_stage3_light_semantics import function

ROOT = Path(__file__).resolve().parents[2]
SHADERS = ROOT / "mGFX/shaders"

SHIM = r'''
#include <glm/glm.hpp>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <iostream>
#include <source_location>
#include <vector>
using namespace glm;
using uint = unsigned;
constexpr float EPS=1e-4f;
constexpr float kPointLightDefaultRadius=.04f;
#define MGFX_MESH_STABLE_BASE 1
constexpr bool kTranslucentSurface=false;
struct GPULight { vec4 positionKind,colorRadiance,spotParams,auxiliary,areaRight,areaUp; };
struct MeshSurfaceState {
    vec3 N{0,0,1},Ncc{N},baseAlbedo{1},sheenColor{0},T{1,0,0},B{0,1,0};
    float metallic=0,roughness=.5f,ccFactor=0,ccRoughness=.5f,sheenRough=0;
    float iridFactor=0,iridIor=1,iridThickness=0,anisoStr=0,anisoRot=0;
};
int clusterReads=0,cascadeReads=0,atlasReads=0,mainShadowReads=0;
struct ObservedFloat {
    float value;
    operator float() const { ++clusterReads; return value; }
};
template<class T> struct Buffer : std::vector<T> {
    using std::vector<T>::vector;
    T operator[](uint i) const { ++clusterReads; return this->at(i); }
    uint length() const { ++clusterReads; return this->size(); }
};
struct Cluster { uint offset=0,count=1; };
struct { Buffer<Cluster> clusters{1}; } clusterGrid;
struct { ObservedFloat depthScale{1},depthBias{1}; Buffer<uint> indices{0u}; } clusterIndices;
struct LightBuffer : std::vector<GPULight> { uint length() const { return size(); } };
struct { uint activeCount=2; LightBuffer lights; } lightsData;
struct { mat4 viewProjection{1}; mat4 lightSpaceMatrices[3]{mat4(1),mat4(1),mat4(1)}; } view;
struct { uint featureFlags=0; } pc;
struct { vec4 transmissionVolume{0}; } mat_;
vec4 planar(0,1,7,1),vClipPos(0,0,0,1);
vec3 vWorldPos(.1f,.2f,.3f),vReceiverSunTransmittance(1);
float vViewSpaceDist=0;
bool clusterDepthMappingValid(vec2) { return true; }
uint clusterDepthSlice(float,vec2) { return 0; }
bool clusterRequiresDirectLightSpan(uint count) { return count>128; }
bool receiverSurfaceCovered(vec3) { return false; }
float sampleShadowCascade(vec3,int cascade,float) { ++cascadeReads; return .2f*float(cascade+1); }
float sampleShadow(vec3,float,float) { ++mainShadowReads; return .9f; }
float sampleShadowAtlasTile(vec3,int,float,float) { ++atlasReads; return .25f; }
vec3 evaluateLight(GPULight light,vec3,vec3,vec3,vec3,vec3,vec3,float,float,
                  float,float,vec3,float,float,float,float,vec3,vec3,float,float) {
    return vec3(light.colorRadiance);
}
void require(bool value,std::source_location where=std::source_location::current()) {
    if(!value) { std::cerr << "reflected contract at " << where.line() << '\n';
        throw std::runtime_error("reflected contract"); }
}
'''

HARNESS = r'''
void reset() { clusterReads=cascadeReads=atlasReads=mainShadowReads=0; }
float shade() { return evaluateStage3ClusteredDirect(MeshSurfaceState{},vec3(0,0,1),vec3(1)).x; }
int main() try {
    GPULight sun{}; sun.positionKind=vec4(0,0,1,0); sun.colorRadiance=vec4(1); sun.areaUp.w=-1;
    GPULight point=sun; point.positionKind.w=1; point.areaUp.w=0;
    lightsData.lights.assign({sun,point});
    // Cascade0 doesn't cover this point. Cascade1 does; point uses its atlas.
    view.lightSpaceMatrices[0][3].x=10;
    reset(); require(std::abs(shade()-.65f)<1e-5f);
    require(clusterReads==0 && cascadeReads==1 && atlasReads==1 && mainShadowReads==0);
    // Admission holes cannot alias the descriptor's fallback cascade.
    planar.z=4; planar.w=0;
    reset(); require(std::abs(shade()-1.6f)<1e-5f);
    require(clusterReads==0 && cascadeReads==1 && atlasReads==0);
    planar.z=0;
    reset(); require(std::abs(shade()-2.f)<1e-5f && cascadeReads==0 && atlasReads==0);
    // Outside fitted coverage never clamps to an unrelated map edge.
    planar.z=7; vWorldPos.x=100;
    reset(); require(std::abs(shade()-2.f)<1e-5f && cascadeReads==0);
    vWorldPos.x=.1f;
    // Explicit no-shadows suppresses every map despite available descriptors.
    planar.w=1; pc.featureFlags=1;
    reset(); require(std::abs(shade()-2.f)<1e-5f && cascadeReads==0 && atlasReads==0);
    // The primary view retains cluster selection and its normal cascade path.
    pc.featureFlags=0; planar.y=0; vWorldPos=vec3(-.99f,-.99f,.3f);
    reset(); require(std::abs(shade()-.9f)<1e-5f);
    require(clusterReads>0 && mainShadowReads==1 && cascadeReads==0 && atlasReads==0);
} catch(...) { return 1; }
'''


class ReflectedLighting(unittest.TestCase):
    def test_real_routing_and_shadow_code(self):
        shader = (SHADERS / "lib/mesh_stage3_clustered.glsl").read_text()
        body = "\n".join(function(shader, signature) for signature in (
            "float sampleReflectedCascade(", "vec3 evaluateStage3ClusteredDirect("))
        body = body.replace("ndc.xy", "vec2(ndc)").replace("stage3Clip.xy", "vec2(stage3Clip)")
        body = body.replace("lightPos.xyz", "vec3(lightPos)")
        body = body.replace("lightsData.lights[0].positionKind.xyz", "vec3(lightsData.lights[0].positionKind)")
        body = body.replace("pk.xyz", "vec3(pk)")
        body = re.sub(r"(?<![\w.])\d+\.\d+(?![\w.])", lambda m: m[0] + "f", body)
        with tempfile.TemporaryDirectory(dir=ROOT / "mGFX/tests", prefix="reflection-") as tmp:
            directory = Path(tmp)
            def check(name, implementation, success):
                source, binary = directory / (name + ".cpp"), directory / name
                source.write_text(SHIM + implementation + HARNESS)
                subprocess.run(["c++", "-std=c++23", "-O2", "-Wall", "-Wextra", "-Werror",
                    "-I", str(ROOT / "mGFX/build/_deps/glm-src"), str(source), "-o", str(binary)], check=True)
                result = subprocess.run([str(binary)], capture_output=True, text=True)
                self.assertEqual(result.returncode == 0, success, result.stderr)
            check("production", body, True)
            mutant = body.replace("bool reflectedView = planar.y > 0.5f;", "bool reflectedView = false;")
            self.assertNotEqual(mutant, body)
            check("main_view_clusters", mutant, False)
            mutant = body.replace("if ((mask & (1u << uint(c))) == 0u) continue;", "if (mask == 99u) continue;")
            self.assertNotEqual(mutant, body)
            check("unadmitted_cascade", mutant, False)

    def test_physical_normal_facing(self):
        material = (SHADERS / "lib/mesh_material_eval.glsl").read_text()
        # Exercise the actual conditions used by ordinary, POM and unlit normals.
        conditions = re.findall(r"if \(([^\n]+)\) (?:unlitNg|pomNg|s\.Ng) = -", material)
        self.assertEqual(len(conditions), 3)
        for condition in conditions:
            translated = condition.replace("gl_FrontFacing", "front").replace("planar.y > 0.5", "reflected")
            translated = translated.replace("true", "True").replace("false", "False")
            for front, reflected in ((True, False), (False, False), (True, True), (False, True)):
                self.assertEqual(eval(translated, {"__builtins__": {}}, {"front": front, "reflected": reflected}),
                                 front == reflected)


if __name__ == "__main__":
    unittest.main()
