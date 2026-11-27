"""Exercise the real shader's indexed surface loader with CPU-owned buffers.

The two GLSL sources execute with GLM and checked vector-backed storage. This
tests CPU-translated logic, not Vulkan descriptors, graph barriers or rendering.
"""
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest

ROOT=Path(__file__).resolve().parents[1]

SHIM=r'''
#include <glm/glm.hpp>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <vector>
using uint=unsigned int;
using glm::vec2;using glm::vec3;using glm::vec4;using glm::ivec2;using glm::uvec2;using glm::uvec3;using glm::uvec4;
using glm::any;using glm::all;using glm::equal;using glm::lessThan;using glm::greaterThan;using glm::greaterThanEqual;using glm::lessThanEqual;
using glm::isnan;using glm::isinf;using std::isnan;using std::isinf;
using glm::dot;using glm::fract;using glm::floor;using glm::inversesqrt;using glm::refract;using glm::exp;
using glm::min;using glm::max;using std::abs;
struct Buffer { std::vector<uint> words; };
Buffer waterReceiverVertices[2],waterReceiverIndices[2];
struct WaterReceiverParams {vec4 grid;uvec4 extent;uvec4 counts;vec4 extinction;};
WaterReceiverParams waterReceivers[2]{};
vec4 planar(0);
float uintBitsToFloat(uint v) {return std::bit_cast<float>(v);}
'''

MAIN=r'''
void require(bool condition,const char* error) {if(!condition){std::cerr<<error<<'\n';std::exit(1);}}
void storeVertex(int i,vec3 p) {
    auto& v=waterReceiverVertices[0].words;
    v[12*i]=std::bit_cast<uint>(p.x);v[12*i+1]=std::bit_cast<uint>(p.y);v[12*i+2]=std::bit_cast<uint>(p.z);
}
int main() {
    auto& vertices=waterReceiverVertices[0].words;
    auto& indices=waterReceiverIndices[0].words;
    vertices.resize(6*12);indices={0,1,3,1,4,3, 1,2,4,2,5,4};
    for(int z=0;z<2;++z)for(int x=0;x<3;++x)storeVertex(z*3+x,vec3(x,0,z));
    waterReceivers[0]={vec4(0,0,1,1),uvec4(3,2,6,1),uvec4(6,12,0,0),vec4(.1f,.2f,.4f,1.333f)};
    const vec3 receiver(.1f,-1,.25f), sun(.6f,.8f,0);
    const vec3 actual=receiverSunTransmittance(receiver,sun);
    const float rayY=std::sqrt(1.0f-(.6f/1.333f)*(.6f/1.333f));
    const vec3 expected=glm::exp(-vec3(.1f,.2f,.4f)/rayY);
    require(glm::length(actual-expected)<1e-5f,"indexed surface analytic transmittance");
    require(receiverSurfaceCovered(receiver),"valid submerged receiver lacks coverage");
    require(!receiverSurfaceCovered(vec3(.1f,0,.25f)) && !receiverSurfaceCovered(vec3(.1f,1,.25f)),
            "surface/exposed receiver claimed coverage");
    indices={0,1,3,0,0,0,1,4,3,1,1,1, 1,2,4,1,1,1,2,5,4,2,2,2};
    waterReceivers[0].extent.z=12;waterReceivers[0].counts.y=24;
    require(glm::length(receiverSunTransmittance(receiver,sun)-expected)<1e-5f,"cut-index layout transmittance");
    require(receiverSurfaceCovered(receiver),"cut-index layout lost valid coverage");
    vertices.resize(9*12);
    storeVertex(6,vec3(0,1,0));storeVertex(7,vec3(1,1,0));storeVertex(8,vec3(0,1,1));
    waterReceivers[0].counts.x=9;indices[3]=6;indices[4]=7;indices[5]=8;
    require(!receiverSurfaceCovered(receiver),"conflicting overlapping surfaces claimed coverage");
    require(receiverSunTransmittance(receiver,sun)==vec3(1),"conflicting overlapping surfaces changed sun");
    indices[3]=indices[4]=indices[5]=0;vertices.resize(6*12);waterReceivers[0].counts.x=6;
    waterReceiverVertices[1].words=vertices;waterReceiverIndices[1].words=indices;
    waterReceivers[1]=waterReceivers[0];waterReceivers[0].extent.w=0;
    require(glm::length(receiverSunTransmittance(receiver,sun)-expected)<1e-5f,"second descriptor body selection");
    require(receiverSurfaceCovered(receiver),"second descriptor body lost coverage");
    waterReceivers[1].extent.w=0;waterReceivers[0].extent.w=1;
    indices={0,1,3,1,4,3, 1,2,4,2,5,4};
    waterReceivers[0].extent.z=6;waterReceivers[0].counts.y=12;
    planar.y=1;
    require(receiverSunTransmittance(receiver,sun)==vec3(1),"reflection did not disable receiver");
    planar.y=0;
    require(receiverSunTransmittance(receiver,vec3(0,-1,0))==vec3(1),"below-horizon sun accepted");
    auto original=indices;
    for(int i=0;i<6;++i)indices[i]=0;
    require(receiverSunTransmittance(receiver,sun)==vec3(1),"dry indexed cell did not fallback");
    require(!receiverSurfaceCovered(receiver),"dry indexed cell claimed coverage");
    indices=original;indices[0]=7;
    require(receiverSunTransmittance(receiver,sun)==vec3(1),"invalid index did not fallback");
    require(!receiverSurfaceCovered(receiver),"invalid index claimed coverage");
    indices=original;waterReceivers[0].counts.y=5;
    require(receiverSunTransmittance(receiver,sun)==vec3(1),"short index range did not fallback");
    waterReceivers[0].counts.y=12;
    storeVertex(0,vec3(-1,0,0));
    require(receiverSunTransmittance(receiver,sun)==vec3(1),"out-of-cell geometry did not fallback");
    storeVertex(0,vec3(0,0,0));
    waterReceivers[0].extent.w=0;
    require(receiverSunTransmittance(receiver,sun)==vec3(1),"disabled receiver not identity");
    // Real cell-centred coordinates and selected 6-index mesh: no synthetic
    // nominal-grid rounding is used to make triangle edges line up.
    constexpr int n=129;const float width=78.0f,cx=-30.7f,cz=62.3f;
    vertices.assign(n*n*12,0);indices.clear();
    auto point=[&](int x,int z) {return vec3((((float(x)+.5f)/n-.5f)*width)+cx,0,
                                            (((float(z)+.5f)/n-.5f)*width)+cz);};
    for(int z=0;z<n;++z)for(int x=0;x<n;++x)storeVertex(z*n+x,point(x,z));
    for(int z=0;z<n-1;++z)for(int x=0;x<n-1;++x) {
        uint a=z*n+x,b=a+1,d=a+n+1,e=a+n;
        for(uint id : {a,b,e,b,d,e})indices.push_back(id);
    }
    waterReceivers[0]={vec4(float(-30.7-39.0+78.0/(2.0*n)),float(62.3-39.0+78.0/(2.0*n)),
                             float(78.0/n),float(78.0/n)),uvec4(n,n,6,1),
                       uvec4(n*n,(n-1)*(n-1)*6,0,0),vec4(.1f,.2f,.4f,1.333f)};
    for(int z=10;z<110;z+=10)for(int x=10;x<110;x+=10) {
        vec3 a=point(x,z),b=point(x+1,z+1);
        vec3 probe(a.x+(b.x-a.x)*.33f,-1.5f,a.z+(b.z-a.z)*.41f);
        require(receiverSurfaceCovered(probe),"realistic grid covered receiver rejected");
        const vec3 transmission=receiverSunTransmittance(probe,vec3(.45f,.85f,.27f));
        require(transmission.x<.99f && transmission.y<.99f && transmission.z<.99f,
                "realistic grid sun path rejected");
    }
    // The actual central vertex of an odd 129-sample body is exactly (0,0).
    // Test outgoing ownership at an exact corner and immediately around it.
    auto centered=[&](int x,int z) {return vec3(((float(x)+.5f)/n-.5f)*width,0,
                                               ((float(z)+.5f)/n-.5f)*width);};
    for(int z=0;z<n;++z)for(int x=0;x<n;++x)storeVertex(z*n+x,centered(x,z));
    waterReceivers[0].grid=vec4(float(-39.0+78.0/(2.0*n)),float(-39.0+78.0/(2.0*n)),
                                float(78.0/n),float(78.0/n));
    const vec3 centerReceiver(0,-1.5f,0);
    require(receiverSurfaceCovered(centerReceiver),"central exact corner lost coverage");
    for(const vec3 direction : {vec3(1,1,0),vec3(-1,1,0),vec3(0,1,1),vec3(0,1,-1),
                                vec3(1,2,1),vec3(-1,2,-1),vec3(0,1,0)}) {
        const vec3 value=receiverSunTransmittance(centerReceiver,direction);
        require(value.x<.99f && value.y<.99f && value.z<.99f,"exact corner sun path rejected");
    }
    for(float dx : {-0.0001f,0.0001f})for(float dz : {-0.0001f,0.0001f}) {
        const vec3 nearCorner(dx,-1.5f,dz);
        require(receiverSurfaceCovered(nearCorner),"near-corner receiver lost coverage");
        require(receiverSunTransmittance(nearCorner,vec3(1,2,1)).x<.99f,"near-corner sun path rejected");
    }
    auto clearCell=[&](int x,int z) {
        const int offset=(z*(n-1)+x)*6;
        for(int j=0;j<6;++j)indices[offset+j]=0u;
    };
    const auto fullGrid=indices;
    clearCell(63,64);
    require(receiverSunTransmittance(centerReceiver,vec3(1,1,0)).x<.99f,
            "dry non-outgoing cell blocked wet outgoing side");
    require(receiverSunTransmittance(centerReceiver,vec3(-1,1,0))==vec3(1),
            "dry outgoing lower cell bridged");
    require(receiverSurfaceCovered(centerReceiver),"dry noncanonical cell blocked coverage");
    indices=fullGrid;clearCell(64,64);
    require(receiverSunTransmittance(centerReceiver,vec3(1,1,0))==vec3(1),
            "dry outgoing upper cell bridged");
    require(receiverSunTransmittance(centerReceiver,vec3(-1,1,0)).x<.99f,
            "dry non-outgoing upper cell blocked lower side");
    require(!receiverSurfaceCovered(centerReceiver),"dry canonical cell claimed coverage");
    indices=fullGrid;
    const vec3 cellCorner=centered(64,64),cellDiagonal=centered(65,65);
    const vec3 nearRay((cellCorner.x+cellDiagonal.x)*.5f,-1.5f,(cellCorner.z+cellDiagonal.z)*.5f);
    const vec3 nearSun(.5f,1.0f,.5000002f);
    require(receiverSunTransmittance(nearRay,nearSun).x<.99f,"wet near-corner sun path rejected");
    const vec3 unitSun=glm::normalize(nearSun);
    const vec3 refracted=-glm::refract(-unitSun,vec3(0,1,0),1.0f/1.333f);
    WaterSunWalk nearWalk;ivec2 nearCell;vec2 lo,hi;float begin,end;
    require(waterSunWalkBegin(nearRay,refracted,vec2(waterReceivers[0].grid.x,waterReceivers[0].grid.y),
        vec2(waterReceivers[0].grid.z,waterReceivers[0].grid.w),ivec2(n-1),nearWalk) &&
        receiverLocateCell(0,waterReceivers[0],vec2(nearRay.x,nearRay.z),vec2(nearWalk.direction.x,nearWalk.direction.z),nearWalk.cell,lo,hi) &&
        waterSunWalkNextBounds(nearWalk,lo,hi,nearCell,begin,end),"near-corner fixture setup");
    require(nearWalk.cell==ivec2(64,65),"near-corner fixture did not enter thin cell");
    clearCell(nearWalk.cell.x,nearWalk.cell.y);
    require(receiverSunTransmittance(nearRay,nearSun)==vec3(1),"near-corner dry thin cell bridged");
}
'''


def translate(source):
    source="\n".join(line for line in source.splitlines() if not line.startswith("#"))
    source=re.sub(r"struct WaterReceiverParams \{[^}]*\};","",source)
    source=re.sub(r"layout\(set=0,binding=16,std140\) uniform PlanarReflectionParams \{[^}]*\};","",source,flags=re.S)
    source=re.sub(r"layout\(std430,set=0,binding=1[78]\) readonly buffer WaterReceiver(?:Vertices|Indices) \{ uint words\[\]; \} waterReceiver(?:Vertices|Indices)\[2\];","",source)
    source=re.sub(r"\b(?:inout|out)\s+(WaterSunWalk|ivec2|vec2|float|bool)\s+(\w+)",r"\1& \2",source)
    source=source.replace("p.grid.xy","vec2(p.grid.x,p.grid.y)").replace("p.grid.zw","vec2(p.grid.z,p.grid.w)")
    source=source.replace("p.extent.xy","uvec2(p.extent.x,p.extent.y)")
    source=source.replace("p.extinction.xyz","vec3(p.extinction.x,p.extinction.y,p.extinction.z)")
    for index in ("corner","diagonal"):
        token=f"receiverVertex(body,{index})"
        source=source.replace(token+".xz",f"vec2({token}.x,{token}.z)")
    source=re.sub(r"\b(\w+(?:\.\w+)*)\.xz\b",r"vec2(\1.x,\1.z)",source)
    source=re.sub(r"(?<![\w.])(\d+(?:\.\d*)?e[+-]?\d+)(?![\w.])",r"\1f",source)
    return re.sub(r"(?<![\w.])(\d+\.\d+(?:e[+-]?\d+)?)(?![\w.])",r"\1f",source)


class WaterReceiverLighting(unittest.TestCase):
    def run_shader(self,mutation=None):
        compiler=shutil.which("c++")
        if not compiler:self.skipTest("C++ compiler unavailable")
        glm=os.environ.get("MGFX_TEST_GLM_INCLUDE") or str(ROOT.parent / "build/mgfx-launcher/_deps/glm-src")
        if not (Path(glm)/"glm/glm.hpp").is_file():self.skipTest("GLM include path not provided")
        geometry=(ROOT/"shaders/lib/water_receiver_sun_path.glsl").read_text()
        buffers=(ROOT/"shaders/lib/water_receiver_buffers.glsl").read_text()
        lighting=(ROOT/"shaders/lib/water_receiver_lighting.glsl").read_text()
        coverage=(ROOT/"shaders/lib/water_receiver_coverage.glsl").read_text()
        if mutation=="nominal-grid":
            old="waterSunWalkNextBounds(walk,actualMin,actualMax,cell,begin,end)"
            self.assertEqual(lighting.count(old),1)
            lighting=lighting.replace(old,"waterSunWalkNext(walk,cell,begin,end)",1)
        if mutation=="barycentric-edge":
            old=("bool inside=waterSunClipEdge(a.xz,b.xz,c.xz,origin.xz,d,l,h,validClip) &&\n"
                 "            waterSunClipEdge(b.xz,c.xz,a.xz,origin.xz,d,l,h,validClip) &&\n"
                 "            waterSunClipEdge(c.xz,a.xz,b.xz,origin.xz,d,l,h,validClip);")
            self.assertEqual(geometry.count(old),1)
            geometry=geometry.replace(old,"bool inside=waterSunClip(u0,du,l,h,validClip) && waterSunClip(v0,dv,l,h,validClip) && waterSunClip(w0,dw,l,h,validClip);",1)
        if mutation=="grid-line-rejection":
            old="    vec2 grid=(origin.xz-gridOrigin)/cellSize;"
            self.assertEqual(geometry.count(old),1)
            geometry=geometry.replace(old,old+"\n    vec2 f=fract(grid); if(any(lessThanEqual(f,vec2(1e-5))) || any(greaterThanEqual(f,vec2(1.0-1e-5)))) return false;",1)
        if mutation=="near-corner-rejection":
            old="    float boundaryT=min(tx,tz);"
            self.assertEqual(geometry.count(old),1)
            geometry=geometry.replace(old,old+"\n    if (tx!=tz && abs(tx-tz)<=1e-6*max(1.0,boundaryT)) return false;",1)
        with tempfile.TemporaryDirectory(prefix="water-lighting-",dir=ROOT/"tests") as directory:
            scratch=Path(directory)
            (scratch/"test.cpp").write_text(SHIM+translate(geometry)+translate(buffers)+translate(lighting)+translate(coverage)+MAIN)
            binary=scratch/"test"
            subprocess.run([compiler,"-std=c++20","-O2","-D_GLIBCXX_ASSERTIONS","-Wall","-Wextra","-Werror","-pedantic",
                            "-I",glm,str(scratch/"test.cpp"),"-o",str(binary)],check=True,timeout=30)
            result=subprocess.run([str(binary)],capture_output=True,text=True,timeout=30)
            if mutation:
                self.assertEqual(result.returncode,1,result.stderr)
                expected={"nominal-grid":"realistic grid sun path rejected",
                          "barycentric-edge":"realistic grid sun path rejected",
                          "grid-line-rejection":"exact corner sun path rejected",
                          "near-corner-rejection":"wet near-corner sun path rejected"}[mutation]
                self.assertIn(expected,result.stderr)
            else:
                self.assertEqual(result.returncode,0,result.stderr)

    def test_actual_indexed_shader_loader(self):
        self.run_shader()

    def test_nominal_grid_negative_control(self):
        self.run_shader("nominal-grid")

    def test_barycentric_edge_negative_control(self):
        self.run_shader("barycentric-edge")

    def test_grid_line_rejection_negative_control(self):
        self.run_shader("grid-line-rejection")

    def test_near_corner_rejection_negative_control(self):
        self.run_shader("near-corner-rejection")

if __name__=="__main__":unittest.main()
