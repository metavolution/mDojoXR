"""Exercise the real GLSL planar helper with a controlled image and projection.

This checks source-level projection, coverage and filtering semantics via GLM;
it does not establish native rendering, motion quality or GPU cost.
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
#include <glm/gtc/matrix_transform.hpp>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
using glm::vec2;using glm::vec3;using glm::vec4;using glm::ivec2;using glm::mat4;
using glm::any;using glm::all;using glm::lessThan;using glm::lessThanEqual;
using glm::greaterThan;using glm::greaterThanEqual;using glm::isnan;using glm::isinf;
using std::isnan;using std::isinf;using glm::length;using glm::reflect;
using glm::clamp;using glm::min;using glm::max;using glm::mix;
using glm::dot;
struct Image {ivec2 extent;vec4 color;int calls=0;};
using sampler2D=Image*;
ivec2 textureSize(sampler2D image,int) {return image->extent;}
vec4 textureLod(sampler2D image,vec2,float lod) {
    if(lod!=0.0f)std::abort();
    ++image->calls;return image->color;
}
'''

MAIN=r'''
void require(bool ok,const char* reason) {if(!ok){std::cerr<<reason<<'\n';std::exit(1);}}
bool near(float a,float b) {return std::abs(a-b)<1e-5f;}
int main() {
    const mat4 identity(1);
    const vec3 eye(0,5,0),point(0,0,0),flat(0,1,0),sky(.1f,.2f,.3f);
    const vec2 scale(1);const ivec2 extent(64);vec2 uv;vec3 ray;
    require(planarReflectionCoordinates(identity,eye,point,flat,0,scale,extent,true,uv,ray),"flat coordinate rejected");
    require(near(uv.x,.5f) && near(uv.y,.5f) && glm::length(ray-flat)<1e-6f,"flat normal changed legacy projection");
    const vec3 tilted(.001f,1,0);
    require(planarReflectionCoordinates(identity,eye,point,tilted,0,scale,extent,true,uv,ray),"tilted coordinate rejected");
    const float analyticOffset=5.0f*.001f/(1.0f+.001f*.001f);
    require(near(uv.x,.5f+analyticOffset) && ray.x>0,"tilted projection sign or metric wrong");
    require(planarReflectionCoordinates(identity,eye,point,vec3(.1f,1,0),0,scale,extent,true,uv,ray) &&
            near(glm::length(uv-vec2(.5f)),.035f) && uv.x>.5f,"wave perturbation exceeded screen bound");
    require(planarReflectionCoordinates(identity,eye,point,tilted,0,scale,extent,false,uv,ray) &&
            near(uv.x,.5f) && glm::length(ray-flat)<1e-6f,"disabled perturbation not identity");
    require(!planarReflectionCoordinates(identity,eye,vec3(.99f,0,0),flat,0,scale,extent,true,uv,ray),"edge lookup clamped rather than rejected");
    mat4 behind(1);behind[3][3]=0;
    require(!planarReflectionCoordinates(behind,eye,point,flat,0,scale,extent,true,uv,ray),"invalid projection denominator accepted");
    require(!planarReflectionCoordinates(identity,eye,point,vec3(1,0,0),0,scale,extent,true,uv,ray),"downward reflection accepted");
    require(!planarReflectionCoordinates(identity,eye,point,vec3(.5f,1,0),0,scale,extent,true,uv,ray),"unbounded angular perturbation accepted");
    require(!planarReflectionCoordinates(identity,eye,point,vec3(std::numeric_limits<float>::quiet_NaN(),1,0),0,scale,extent,true,uv,ray),"nonfinite normal accepted");
    const vec3 camera(0,5,5);
    const mat4 perspective=glm::perspective(glm::radians(60.0f),1.0f,.1f,200.0f)*
                           glm::lookAt(camera,point,vec3(0,1,0));
    require(planarReflectionCoordinates(perspective,camera,point,flat,0,scale,extent,true,uv,ray) &&
            near(uv.x,.5f) && near(uv.y,.5f),"flat perspective projection rejected");
    require(planarReflectionCoordinates(perspective,camera,point,vec3(.01f,1,0),0,scale,extent,true,uv,ray) &&
            uv.x>.5f,"perspective wave projection rejected or reversed");

    Image image{extent,vec4(.4f,.2f,.1f,.5f)};
    const vec3 expected(.45f,.3f,.25f);
    vec3 value=planarFilteredRadiance(&image,vec2(.5f),scale,0,sky);
    require(image.calls==1 && glm::length(value-expected)<1e-6f,"zero roughness changed single-tap coverage");
    image.calls=0;value=planarFilteredRadiance(&image,vec2(.5f),scale,.1f,sky);
    require(image.calls==1 && glm::length(value-expected)<1e-6f,"small radius wasted taps or changed sample");
    image.calls=0;value=planarFilteredRadiance(&image,vec2(.5f),scale,1,sky);
    require(image.calls==4 && glm::length(value-expected)<1e-6f,"roughness filter changed uniform premultiplied coverage");
    image.calls=0;value=planarFilteredRadiance(&image,vec2(.5f/64.0f,.5f),scale,1,sky);
    require(image.calls==3 && value.x<expected.x && value.x>sky.x,"off-image tap did not use sky fallback");
    image.calls=0;image.color=vec4(0);
    require(planarFilteredRadiance(&image,vec2(.5f),scale,0,sky)==sky && image.calls==1,"uncovered sample did not use sky");
    image.calls=0;image.color=vec4(.002f,.001f,.0005f,1e-6f);
    value=planarReflectionTap(&image,vec2(.5f),scale,sky);
    require(image.calls==1 && glm::length(value-(vec3(.002f,.001f,.0005f)+sky*(1.0f-1e-6f)))<1e-7f,
            "tiny covered HDR radiance was attenuated by unpremultiplication");
    image.color=vec4(0);
    image.calls=0;value=planarReflectionTap(&image,vec2(-.1f,.5f),scale,sky);
    require(value==sky && image.calls==0,"out-of-image lookup sampled a clamped edge");
}
'''


class PlanarReflectionHelper(unittest.TestCase):
    def run_shader(self,mutation=None):
        compiler=shutil.which("c++")
        if not compiler:self.skipTest("C++ compiler unavailable")
        glm=os.environ.get("MGFX_TEST_GLM_INCLUDE") or str(ROOT.parent/"build/mgfx-launcher/_deps/glm-src")
        if not (Path(glm)/"glm/glm.hpp").is_file():self.skipTest("GLM include path not provided")
        source=(ROOT/"shaders/lib/planar_reflection.glsl").read_text()
        controls={
            "flat-only":("center+=offset;","center+=vec2(0.0);","tilted projection sign or metric wrong"),
            "clamped-edge":("imageUV=center*imageScale;","imageUV=clamp(center*imageScale,0.5/vec2(imageExtent),imageScale-0.5/vec2(imageExtent));","edge lookup clamped rather than rejected"),
            "single-tap":("if (radius<=0.25)","if (radius<=100.0)","roughness filter changed uniform premultiplied coverage"),
        }
        if mutation:
            old,new,_=controls[mutation]
            self.assertEqual(source.count(old),1)
            source=source.replace(old,new,1)
        source="\n".join(line for line in source.splitlines() if not line.startswith("#"))
        source=re.sub(r"\bout\s+(vec2|vec3)\s+(\w+)",r"\1& \2",source)
        source=source.replace("clip.xy","vec2(clip.x,clip.y)").replace("sampleColor.rgb","vec3(sampleColor.r,sampleColor.g,sampleColor.b)")
        source=re.sub(r"(?<![\w.])(\d+(?:\.\d*)?e[+-]?\d+)(?![\w.])",r"\1f",source)
        source=re.sub(r"(?<![\w.])(\d+\.\d+)(?![\w.])",r"\1f",source)
        with tempfile.TemporaryDirectory(prefix="planar-helper-",dir=ROOT/"tests") as directory:
            scratch=Path(directory);(scratch/"test.cpp").write_text(SHIM+source+MAIN)
            binary=scratch/"test"
            subprocess.run([compiler,"-std=c++20","-O2","-Wall","-Wextra","-Werror","-pedantic",
                            "-I",glm,str(scratch/"test.cpp"),"-o",str(binary)],check=True,timeout=30)
            result=subprocess.run([str(binary)],capture_output=True,text=True,timeout=30)
            if mutation:
                self.assertEqual(result.returncode,1,result.stderr)
                self.assertIn(controls[mutation][2],result.stderr)
            else:self.assertEqual(result.returncode,0,result.stderr)

    def test_actual_glsl_projection_and_sampling(self):self.run_shader()
    def test_flat_only_negative_control(self):self.run_shader("flat-only")
    def test_clamped_edge_negative_control(self):self.run_shader("clamped-edge")
    def test_single_tap_negative_control(self):self.run_shader("single-tap")

if __name__=="__main__":unittest.main()
