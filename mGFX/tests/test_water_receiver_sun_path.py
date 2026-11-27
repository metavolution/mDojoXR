"""Source-driven CPU checks of bounded GLSL receiver-to-sun geometry.

The helpers are translated only for GLSL syntax and run with GLM. Analytic
plane intersections and explicit missing triangles are independent oracles.
No buffer lifetime, frame graph, Vulkan execution or optical appearance is tested.
"""
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]

PREAMBLE = r'''
#include <glm/glm.hpp>
#include <cmath>
#include <iostream>
#include <limits>
using uint=unsigned int;
using glm::vec2;using glm::vec3;using glm::ivec2;
using glm::any;using glm::lessThan;using glm::greaterThanEqual;using glm::lessThanEqual;
using glm::isnan;using glm::isinf;using std::isnan;using std::isinf;
using glm::dot;using glm::fract;using glm::floor;using glm::inversesqrt;
using glm::min;using glm::max;using std::abs;
'''

MAIN = r'''
void require(bool condition,const char* what) { if(!condition) {std::cerr<<what<<'\n';std::exit(1);} }
void square(vec3* v,bool* p,float y) {
    for(int i=0;i<4;++i)p[i]=false;
    v[0]=vec3(0,y,0);v[1]=vec3(1,y,0);v[2]=vec3(0,y,1);
    v[3]=vec3(1,y,0);v[4]=vec3(1,y,1);v[5]=vec3(0,y,1);
    p[0]=p[1]=true;
}
int main() {
    WaterSunWalk walk; ivec2 cell;float begin,end,hit=0;
    vec3 v[12]{};bool present[4]{};square(v,present,0.0f);
    require(waterSunWalkBegin(vec3(.25f,-2,.75f),vec3(0,1,0),vec2(0),vec2(1),ivec2(1),walk),"vertical begin");
    require(waterSunWalkNext(walk,cell,begin,end),"vertical cell");
    require(waterSunResolveCell(walk.origin,walk.direction,begin,end,v,present,hit)==WATER_SUN_HIT &&
            std::abs(hit-2.0f)<1e-6f,"vertical analytic plane hit");
    require(!waterSunWalkBegin(vec3(.25f,0,.75f),vec3(0,-1,0),vec2(0),vec2(1),ivec2(1),walk),"negative ray accepted");
    require(waterSunWalkBegin(vec3(.25f,-1,.25f),vec3(1,1,1),vec2(0),vec2(1),ivec2(3),walk) &&
            waterSunWalkNext(walk,cell,begin,end) && walk.cell==ivec2(1,1),"exact corner did not advance both axes");
    require(waterSunWalkBegin(vec3(.5f,-1,.5f),vec3(1,1,1.0000002f),vec2(0),vec2(1),ivec2(3),walk) &&
            waterSunWalkNext(walk,cell,begin,end),"near-corner first interval");
    require(walk.cell==ivec2(0,1),"near-corner first crossing chose wrong cell");
    require(waterSunWalkNext(walk,cell,begin,end) && cell==ivec2(0,1) && end>begin &&
            walk.cell==ivec2(1,1),"near-corner positive thin interval skipped");
    const float nan=std::numeric_limits<float>::quiet_NaN();
    require(!waterSunWalkBegin(vec3(nan,-1,.5f),vec3(0,1,0),vec2(0),vec2(1),ivec2(1),walk),"NaN accepted");
    // At x+z=1 this path crosses the internal triangle edge before hitting y=0.
    require(waterSunWalkBegin(vec3(.1f,-.9f,.25f),vec3(.6f,.8f,0),vec2(0),vec2(1),ivec2(1),walk),"cross-triangle begin");
    require(waterSunWalkNext(walk,cell,begin,end),"cross-triangle cell");
    require(waterSunResolveCell(walk.origin,walk.direction,begin,end,v,present,hit)==WATER_SUN_HIT &&
            std::abs(hit-1.125f)<1e-5f,"cross-triangle analytic plane hit");
    present[1]=false;
    require(waterSunResolveCell(walk.origin,walk.direction,begin,end,v,present,hit)==WATER_SUN_REJECT,"dry hole bridged");
    present[0]=false;present[1]=true;
    require(waterSunResolveCell(walk.origin,walk.direction,begin,end,v,present,hit)==WATER_SUN_REJECT,"uncovered start bridged");
    // A shore-cut quadrilateral ending at x=.75: an exit before the cut is
    // admitted, while one beyond it must not invent surface over dry ground.
    square(v,present,0);v[1].x=.75f;v[3].x=.75f;v[4].x=.75f;
    require(waterSunWalkBegin(vec3(.1f,-.5f,.25f),vec3(.6f,.8f,0),vec2(0),vec2(1),ivec2(1),walk) &&
            waterSunWalkNext(walk,cell,begin,end),"cut hit setup");
    require(waterSunResolveCell(walk.origin,walk.direction,begin,end,v,present,hit)==WATER_SUN_HIT &&
            std::abs(hit-.625f)<1e-5f,"valid clipped-surface hit");
    require(waterSunWalkBegin(vec3(.1f,-1.0f,.25f),vec3(.6f,.8f,0),vec2(0),vec2(1),ivec2(1),walk) &&
            waterSunWalkNext(walk,cell,begin,end),"cut miss setup");
    require(waterSunResolveCell(walk.origin,walk.direction,begin,end,v,present,hit)==WATER_SUN_REJECT,"shore cut hole bridged");
    // Four triangles sharing a central point, as permitted by the 12-index layout.
    const vec3 center(.5f,0,.5f),corners[4]={vec3(0,0,0),vec3(1,0,0),vec3(1,0,1),vec3(0,0,1)};
    for(int j=0;j<4;++j) {v[3*j]=corners[j];v[3*j+1]=corners[(j+1)%4];v[3*j+2]=center;present[j]=true;}
    require(waterSunWalkBegin(vec3(.1f,-1,.2f),vec3(.6f,.8f,0),vec2(0),vec2(1),ivec2(1),walk) &&
            waterSunWalkNext(walk,cell,begin,end),"four-triangle setup");
    require(waterSunResolveCell(walk.origin,walk.direction,begin,end,v,present,hit)==WATER_SUN_HIT &&
            std::abs(hit-1.25f)<1e-5f,"four-triangle surface hit");
    // Plane y=x has an independently calculated intersection distance.
    square(v,present,0);for(int j=0;j<6;++j)v[j].y=v[j].x;
    const float rise=std::sqrt(.96f);
    require(waterSunWalkBegin(vec3(.2f,-.4f,.3f),vec3(.2f,rise,0),vec2(0),vec2(1),ivec2(1),walk) &&
            waterSunWalkNext(walk,cell,begin,end),"sloping plane setup");
    require(waterSunResolveCell(walk.origin,walk.direction,begin,end,v,present,hit)==WATER_SUN_HIT &&
            std::abs(hit-(.6f/(rise-.2f)))<1e-5f,"sloping plane analytic hit");
    square(v,present,0);v[6]=v[0]+vec3(0,1,0);v[7]=v[1]+vec3(0,1,0);v[8]=v[2]+vec3(0,1,0);present[2]=true;
    require(waterSunResolveCell(walk.origin,walk.direction,begin,end,v,present,hit)==WATER_SUN_REJECT,"overlapping surfaces accepted");
    present[2]=false;v[1]=v[0];
    require(waterSunResolveCell(walk.origin,walk.direction,begin,end,v,present,hit)==WATER_SUN_REJECT,"degenerate triangle accepted");
    square(v,present,0);
    require(waterSunResolveCell(vec3(.25f,0,.75f),vec3(0,1,0),0,2,v,present,hit)==WATER_SUN_REJECT,"receiver on surface accepted");
    require(waterSunResolveCell(vec3(.25f,1,.75f),vec3(0,1,0),0,2,v,present,hit)==WATER_SUN_REJECT,"receiver above surface accepted");
    require(waterSunWalkBegin(vec3(.25f,-1.6f,.25f),vec3(.6f,.8f,0),vec2(0),vec2(1),ivec2(3,1),walk),"multi-cell begin");
    bool reached=false;
    for(int n=0;n<8;++n) {
        require(waterSunWalkNext(walk,cell,begin,end),"multi-cell traversal failed");
        square(v,present,0);
        for(int j=0;j<6;++j)v[j].x+=float(cell.x);
        int status=waterSunResolveCell(walk.origin,walk.direction,begin,end,v,present,hit);
        require(status!=WATER_SUN_REJECT,"multi-cell valid coverage rejected");
        if(status==WATER_SUN_HIT) {reached=true;break;}
    }
    require(reached && std::abs(hit-2.0f)<1e-5f,"multi-cell analytic hit");
    // Eight full cells are allowed, but no ninth traversal can be reported.
    require(waterSunWalkBegin(vec3(.5f,-9,.5f),vec3(1,.1f,0),vec2(0),vec2(1),ivec2(20,1),walk),"bounded walk begin");
    for(int i=0;i<8;++i)require(waterSunWalkNext(walk,cell,begin,end),"walk stopped early");
    require(!waterSunWalkNext(walk,cell,begin,end),"cell budget exceeded");
    require(waterSunWalkBegin(vec3(.5f,-20,.5f),vec3(0,1,0),vec2(0),vec2(1),ivec2(1),walk) &&
            waterSunWalkNext(walk,cell,begin,end) && end==16.0f,"distance cap");
    square(v,present,0);
    require(waterSunResolveCell(walk.origin,walk.direction,begin,end,v,present,hit)==WATER_SUN_CONTINUE &&
            !waterSunWalkNext(walk,cell,begin,end),"no-hit cap failed to reject continuation");
    // Mirror the real cell-centred coastal export arithmetic, which rounds
    // vertex positions independently of the host's double-derived grid map.
    constexpr int n=129; const float width=78.0f;
    const float cx=-30.7f,cz=62.3f;
    const vec2 origin(float(-30.7-39.0+78.0/(2.0*n)),float(62.3-39.0+78.0/(2.0*n)));
    const vec2 spacing(float(78.0/n));
    auto gridpos=[&](int x,int z) {
        return vec3((((float(x)+.5f)/float(n)-.5f)*width)+cx,0,
                    (((float(z)+.5f)/float(n)-.5f)*width)+cz);
    };
    unsigned rejected=0;
    for(int z=10;z<110;z+=5)for(int x=10;x<110;x+=5) {
        const vec3 a=gridpos(x,z),b=gridpos(x+1,z+1);
        vec3 start(a.x+(b.x-a.x)*.33f,-1.5f,a.z+(b.z-a.z)*.41f);
        if(!waterSunWalkBegin(start,vec3(.45f,.85f,.27f),origin,spacing,ivec2(n-1),walk)) {++rejected;continue;}
        bool found=false;
        for(int k=0;k<8;++k) {
            const ivec2 before=walk.cell;
            const vec3 lo=gridpos(before.x,before.y),hi=gridpos(before.x+1,before.y+1);
            if(!waterSunWalkNextBounds(walk,vec2(lo.x,lo.z),vec2(hi.x,hi.z),cell,begin,end))break;
            const vec3 a0=gridpos(cell.x,cell.y),b0=gridpos(cell.x+1,cell.y);
            const vec3 d0=gridpos(cell.x+1,cell.y+1),e0=gridpos(cell.x,cell.y+1);
            for(int j=0;j<4;++j)present[j]=false;
            v[0]=a0;v[1]=b0;v[2]=e0;v[3]=b0;v[4]=d0;v[5]=e0;present[0]=present[1]=true;
            int status=waterSunResolveCell(walk.origin,walk.direction,begin,end,v,present,hit);
            if(status==WATER_SUN_REJECT) {
                if(!rejected)std::cerr<<"first rejected cell "<<x<<","<<z<<" walked "<<cell.x<<","<<cell.y<<" interval "<<begin<<","<<end<<'\n';
                break;
            }
            if(status==WATER_SUN_HIT) {found=std::abs(hit-(1.5f/walk.direction.y))<1e-4f;break;}
        }
        if(!found)++rejected;
    }
    require(rejected==0,"cell-centred fully wet flat grid rejected valid paths");
}
'''


class WaterReceiverSunPath(unittest.TestCase):
    def test_extracted_geometry(self):
        compiler = shutil.which("c++")
        if not compiler:
            self.skipTest("C++ compiler unavailable")
        glm = os.environ.get("MGFX_TEST_GLM_INCLUDE")
        if not glm:
            local = ROOT.parent / "build/mgfx-launcher/_deps/glm-src"
            if not (local / "glm/glm.hpp").is_file():
                self.skipTest("GLM include path not provided")
            glm = str(local)
        source = (ROOT / "shaders/lib/water_receiver_sun_path.glsl").read_text()
        source = "\n".join(line for line in source.splitlines() if not line.startswith("#"))
        source = re.sub(r"\b(?:inout|out)\s+(WaterSunWalk|ivec2|float|bool)\s+(\w+)", r"\1& \2", source)
        source = re.sub(r"\b(\w+(?:\.\w+)*)\.xz\b", r"vec2(\1.x,\1.z)", source)
        source = re.sub(r"(?<![\w.])(\d+\.\d+(?:e[+-]?\d+)?)(?![\w.])", r"\1f", source)
        with tempfile.TemporaryDirectory(prefix="water-sun-", dir=ROOT / "tests") as directory:
            scratch=Path(directory)
            (scratch / "test.cpp").write_text(PREAMBLE+source+MAIN)
            binary=scratch / "test"
            subprocess.run([compiler,"-std=c++20","-O2","-Wall","-Wextra","-Werror",
                            "-pedantic","-I",glm,str(scratch / "test.cpp"),"-o",str(binary)],
                           check=True,timeout=30)
            subprocess.run([str(binary)],check=True,timeout=30)

if __name__ == "__main__":
    unittest.main()
