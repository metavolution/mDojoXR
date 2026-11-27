"""Run the actual CPU payload and GLSL observation/vertex decoding contracts.

GLSL is mechanically translated to the equivalent GLM subset; derivative-based
foam sampling and oceanMicroNormal are stubs. This does not qualify a GPU render.
All generated artifacts are placed in the selected project-local output folder.
"""
import argparse
from pathlib import Path
import re
import resource
import subprocess

ROOT = Path(__file__).resolve().parents[2]
GLM = ROOT / 'mGFX/build/_deps/glm-src'
if not (GLM / 'glm/glm.hpp').is_file():
    GLM = ROOT / 'build/mgfx-core-system/_deps/glm-src'


def translate(source):
    for before, after in [
        ('c.gbr', 'vec3(c.g,c.b,c.r)'),
        ('vColor.rgb', 'vec3(vColor)'),
        ('vColor.rg', 'vec2(vColor.x,vColor.y)'),
        ('vPbrOverride.xy', 'vec2(vPbrOverride.x,vPbrOverride.y)'),
        ('vWorldPos.xz', 'vec2(vWorldPos.x,vWorldPos.z)'),
        ('view.windParams.xyz', 'vec3(view.windParams)'),
        ('inout MeshWaterDetail d', 'MeshWaterDetail& d'),
        ('inout vec3 normal', 'vec3& normal'),
    ]:
        source = source.replace(before, after)
    return re.sub(r'(?<![A-Za-z0-9_.])(\d+\.\d+)(?![A-Za-z0-9_.])', r'\1f', source)


SHIM = r'''
#include <mgfx/ColorObservation.h>
#include <mgfx/MaterialFlagsContract.h>
#include <cassert>
#include <cmath>
#include <limits>
using uint=unsigned; using glm::vec2; using glm::vec3; using glm::vec4;
using glm::mix; using glm::clamp; using glm::any; using glm::isnan; using glm::isinf;
using glm::dot; using glm::pow; using glm::fract; using glm::max;
using std::isnan; using std::isinf; using std::exp;
struct { uint featureFlags=0; vec4 extraData=vec4(0); } pc;
struct { vec4 normalAlphaIor=vec4(0,0,1.33f,0), transmissionVolume=vec4(1,0,0,0); } mat_;
struct { vec4 windParams=vec4(1,0,0,3); } view;
vec4 vColor(0.2f,0.5f,0.8f,1), vPbrOverride(0.4f,0.9f,1,0.7f);
vec3 vWorldPos(1,0,2);
const uint MAT_FLAG_SCENE_DEPTH_WATER=MGFX_MATERIAL_FLAG_SCENE_DEPTH_WATER;
const uint MAT_TEX_WORLD_WETNESS=MGFX_MATERIAL_FLAG_WORLD_WETNESS;
int samples=0; float microTime=-1, foamTime=-1;
float waterPresentationTime(float time,vec4 p) {
    return p.z==12345.f && p.w==-23456.f && std::isfinite(p.y) ? max(p.y,0.f) : time;
}
float waterFoamCoverage(float f,vec2,vec3,float time,vec4,float,vec4) { ++samples; foamTime=time; return clamp(f,0.f,1.f)*0.5f; }
vec3 oceanMicroNormal(vec3 n,vec2,vec3,float time,float& variance) { microTime=time; variance=.01f; return n; }
'''

HARNESS = r'''
bool near(float a,float b) { return std::abs(a-b)<0.00002f; }
bool near3(vec3 a,vec3 b) { return near(a.x,b.x)&&near(a.y,b.y)&&near(a.z,b.z); }
int main() {
 using mgfx::ColorObservation; using mgfx::ColorObservationStyle; using mgfx::OceanColorObservation;
 constexpr uint observation=1u<<12, ocean=1u<<27, surface=1u<<18, foam=1u<<29;
 const float nan=std::numeric_limits<float>::quiet_NaN(), inf=std::numeric_limits<float>::infinity();
 ColorObservation c{ColorObservationStyle::Subtractive, 2.f, 1.f};
 assert(c.valid() && c.extraData()==vec4(2,1,1,-1) && ColorObservation::validPayload(c.extraData()));
 assert(!ColorObservation::validPayload(vec4(2,1,1,0)));
 assert(!ColorObservation::validPayload(vec4(2,1,1.5f,-1)));
 assert(!ColorObservation::validPayload(vec4(nan,1,1,-1)));
 assert(!ColorObservation::validPayload(vec4(2,inf,1,-1)));
 assert(!ColorObservation::validPayload(vec4(65,1,1,-1)));
 assert(!ColorObservation::validPayload(vec4(2,0,1,-1)));
 OceanColorObservation oc{c, 7.5f}; assert(oc.valid() && oc.extraData().w==-9.5f);
 assert(OceanColorObservation::validPayload(oc.extraData()));
 assert(!OceanColorObservation::validPayload(c.extraData()));
 assert((!OceanColorObservation{c, -1.f}.valid()));
 assert((!OceanColorObservation{c, inf}.valid()));
 pc.extraData=vec4(1,1,0,0); pc.featureFlags=observation;
 assert(!meshColorObservationEnabled(0));
 assert(evaluateArcLengthSolitonMultiplier(vec2(.2f,.4f),false)!=1.f);
 pc.extraData=c.extraData(); assert(meshColorObservationEnabled(0));
 assert(evaluateArcLengthSolitonMultiplier(vec2(.2f,.4f),true)==1.f);
 for (uint bit : {6u,10u,13u,22u,23u,24u,25u,26u,30u,31u}) {
     pc.featureFlags=observation|(1u<<bit); assert(!meshColorObservationEnabled(0));
 }
 pc.featureFlags=observation; assert(!meshColorObservationEnabled(MAT_TEX_WORLD_WETNESS));
 pc.extraData=vec4(1,1,2,-2); assert(!meshColorObservationEnabled(0));
 pc.featureFlags|=ocean; assert(meshColorObservationEnabled(0));
 pc.extraData=vec4(1,1,2,-1.5f); assert(!meshColorObservationEnabled(0));
 for (float bad : {nan,inf,-inf}) { pc.extraData=vec4(1,1,0,bad); assert(!meshColorObservationEnabled(0)); }
 pc.extraData=vec4(1,1,1.01f,-1); assert(!meshColorObservationEnabled(0));
 pc.extraData=vec4(1,1,4,-1); assert(!meshColorObservationEnabled(0));
 pc.extraData=vec4(1,1,0,-1); vec3 input(.2f,.5f,.8f);
 assert(near3(observeMeshColor(input),input));
 pc.extraData.z=1; assert(near3(observeMeshColor(input),vec3(.165f,.36f,.744f)));
 pc.extraData.z=2; assert(near3(observeMeshColor(input),vec3(.2792f,.3808f,.6016f)));
 pc.extraData.z=3; float t=.45788f;
 assert(near3(observeMeshColor(input),vec3(.015f+.085f*t,.1f+.9f*t,.4f+.28f*t)*.8f));
 pc.extraData=vec4(.5f,2,0,-1); assert(near3(observeMeshColor(input),glm::sqrt(input*.5f)));
 pc.featureFlags=observation; pc.extraData=vec4(1,1,1,-1);
 auto d=evaluateMeshWaterDetail(0); assert(d.colorObservation && near3(d.vertexTint,vec3(.165f,.36f,.744f)));
 pc.featureFlags=foam|surface; d=evaluateMeshWaterDetail(0);
 assert(d.nativeFoam && d.waterIntent && d.vertexTint==vec3(1) && d.surfaceOverride==vec4(-1,-1,-1,0) && near(d.observedFoam,.35f));
 pc.featureFlags|=(1u<<28); d=evaluateMeshWaterDetail(32); assert(!d.nativeFoam && !d.waterIntent && d.surfaceOverride==vPbrOverride);
 pc.featureFlags=observation|ocean|surface|foam; pc.extraData=oc.extraData(); d=evaluateMeshWaterDetail(0);
 vec3 normal(0,1,0); applyMeshWaterMicroNormal(d,normal); assert(near(microTime,7.5f) && near(foamTime,7.5f));
 pc.extraData=vec4(5,1,12345,-23456); d=evaluateMeshWaterDetail(0);
 applyMeshWaterMicroNormal(d,normal); assert(near(microTime,1.f) && near(foamTime,1.f));
 pc.extraData=vec4(1,1,0,0); d=evaluateMeshWaterDetail(0);
 applyMeshWaterMicroNormal(d,normal); assert(near(microTime,3.f) && near(foamTime,3.f));
}
'''


def main():
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    parser = argparse.ArgumentParser()
    parser.add_argument('--output', type=Path, default=ROOT/'build-slice-checks/water-detail')
    parser.add_argument('--glm', type=Path, default=GLM)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    color = (ROOT/'mGFX/shaders/lib/mesh_color_observation.glsl').read_text()
    water = (ROOT/'mGFX/shaders/lib/mesh_water_detail.glsl').read_text()
    material = (ROOT/'mGFX/shaders/lib/mesh_material_eval.glsl').read_text()
    start = material.index('float evaluateArcLengthSolitonMultiplier(')
    end = material.index('\n}', start) + 2
    pulse = material[start:end]
    for name, actual_color in [('actual', color), ('missing_tag', color.replace('&& style && tag;', '&& style;', 1))]:
        if name == 'missing_tag' and actual_color == color:
            raise AssertionError('negative control did not mutate tag check')
        source = args.output/f'color_observation_{name}.cpp'
        binary = args.output/f'color_observation_{name}'
        source.write_text(SHIM + translate(actual_color + water + pulse) + HARNESS)
        subprocess.run(['c++', '-std=c++20', '-I', str(ROOT/'mGFX/include'), '-I', str(args.glm),
                        str(source), '-o', str(binary)], check=True)
        result = subprocess.run([str(binary)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        if (result.returncode == 0) != (name == 'actual'):
            raise AssertionError(f'{name}: unexpected exit {result.returncode}')
    print('PASS CPU tags, actual GLSL admission/styles/pulse/micro-time/vertex decoding; missing-tag negative control fails')


if __name__ == '__main__':
    main()
