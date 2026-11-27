"""Exercise the actual GLSL contact helpers with a controlled depth observation.

Only texture fetch and world reconstruction are substituted. Native depth,
translucent blending and image synchronization still need GPU qualification.
"""
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest

from test_water_receiver_footprint import function_source

ROOT = Path(__file__).resolve().parents[1]
SHIM = r'''
#include <glm/glm.hpp>
#include <glm/gtc/epsilon.hpp>
#include <cmath>
#include <iostream>
#include <limits>
using glm::ivec2; using glm::vec2; using glm::vec3; using glm::vec4; using glm::mat4;
using glm::any; using glm::isnan; using glm::isinf; using glm::lessThan;
using glm::lessThanEqual; using glm::greaterThan; using glm::greaterThanEqual;
using glm::min; using glm::max; using glm::dot; using glm::smoothstep;
using std::isnan; using std::isinf;
struct sampler2D { float depth; };
vec4 texelFetch(sampler2D s, ivec2, int) { return vec4(s.depth); }
vec3 observed;
bool reconstructed=true;
bool reconstructMediaWorldPoint(mat4,vec2,float,vec3& result) { result=observed;return reconstructed; }
'''
HARNESS = r'''
int main() {
    const vec3 surface(0), ray(0,-1,0), normal(0,1,0);
    sampler2D image{.5f}; float distance,weight;
    auto contact=[&](vec2 uv,vec3 direction,vec3 n) {
        return waterNearContactObservation(mat4(1),image,ivec2(8),uv,surface,direction,n,distance,weight);
    };
    auto status=[&](vec2 uv,vec3 direction,vec3 n) {
        return waterNearContactObservationStatus(mat4(1),image,ivec2(8),uv,surface,direction,n,distance,weight);
    };
    auto checkStatus=[&](int expected,vec2 uv,vec3 direction,vec3 n) {
        const int actual=status(uv,direction,n);
        const float statusDistance=distance,statusWeight=weight;
        const bool admitted=contact(uv,direction,n);
        return actual==expected && admitted==(expected==3) && distance==statusDistance && weight==statusWeight &&
               (expected==3 || (distance==0.f && weight==0.f));
    };
    observed=vec3(0,-.01f,0);
    if(!checkStatus(3,vec2(.5f),ray,normal))return 11;
    observed=vec3(0,0,0);
    if(!checkStatus(1,vec2(.5f),ray,normal))return 12;
    observed=vec3(-.1f,-.01f,0);
    if(!checkStatus(1,vec2(.5f),vec3(.6f,-.8f,0),normal))return 13; // behind-plane but foreground
    observed=vec3(.03f,.001f,0);
    if(!checkStatus(1,vec2(.5f),vec3(1,0,0),normal))return 14; // behind eye ray but above plane
    observed=vec3(.03f,0,0);
    if(!checkStatus(1,vec2(.5f),vec3(1,0,0),normal))return 23; // on-plane is not below
    for(float d:{.1f,.1001f,.5f}) {
        observed=vec3(0,-d,0);
        if(!checkStatus(2,vec2(.5f),ray,normal))return 15;
    }
    observed=vec3(0,-std::nextafter(.1f,0.f),0);
    if(!checkStatus(3,vec2(.5f),ray,normal))return 16;
    if(!checkStatus(0,vec2(1.f,.5f),ray,normal) ||
       !checkStatus(0,vec2(.5f),vec3(0),normal))return 17;
    if(waterNearContactObservationStatus(mat4(1),image,ivec2(1),vec2(.5f),surface,ray,normal,distance,weight)!=0 ||
       distance!=0.f || weight!=0.f)return 24;
    image.depth=std::numeric_limits<float>::quiet_NaN();
    if(!checkStatus(0,vec2(.5f),ray,normal))return 18;
    image.depth=.5f;reconstructed=false;
    if(!checkStatus(0,vec2(.5f),ray,normal))return 19;
    reconstructed=true;observed=vec3(std::numeric_limits<float>::infinity(),0,0);
    if(!checkStatus(0,vec2(.5f),ray,normal))return 20;
    for(float d:{.000001f,.001f,.02f,.04f,.08f,.099f}) {
        observed=vec3(0,-d,0);
        if(!contact(vec2(.5f),ray,normal) || std::abs(distance-d)>1e-7f || weight<=0 || weight>1) return 1;
    }
    observed=vec3(0,-.02f,0); if(!contact(vec2(.5f),ray,normal) || weight!=1) return 2;
    observed=vec3(0,-.06f,0); if(!contact(vec2(.5f),ray,normal) || weight<=0 || weight>=1) return 25;
    for(float d:{0.f,-.01f,.1f,.5f}) {
        observed=vec3(0,-d,0); if(contact(vec2(.5f),ray,normal) || distance!=0 || weight!=0) return 3;
    }
    observed=vec3(0,-.03f,0);
    if(contact(vec2(-.01f,.5f),ray,normal) || contact(vec2(1.f,.5f),ray,normal) ||
       contact(vec2(.5f),-ray,normal) || contact(vec2(.5f),ray,-normal) ||
       contact(vec2(.5f),vec3(0),normal)) return 4;
    for(float depth:{1.f,-.1f,std::numeric_limits<float>::infinity(),std::numeric_limits<float>::quiet_NaN()}) {
        image.depth=depth;if(contact(vec2(.5f),ray,normal))return 5;
    }
    image.depth=.5f;reconstructed=false;if(contact(vec2(.5f),ray,normal))return 6;
    float scalar,fidelity;
    if(!waterNearContactTransmission(vec3(.99f,.98f,.97f),scalar,fidelity) ||
       std::abs(scalar-.98f)>1e-6f || fidelity!=1) return 7;
    if(waterNearContactTransmission(vec3(1,.9f,.8f),scalar,fidelity) || fidelity!=0) return 8;
    if(!waterNearContactTransmission(vec3(1,.965f,.965f),scalar,fidelity) || fidelity<=0 || fidelity>=1) return 21;
    if(waterNearContactTransmission(vec3(1,.955f,.955f),scalar,fidelity) || fidelity!=0) return 22;
    for(int lo=0;lo<=100;++lo)for(int hi=lo;hi<=100;++hi) {
        const vec3 rgb(lo/100.f,(lo+hi)/200.f,hi/100.f);
        if(waterNearContactTransmission(rgb,scalar,fidelity) &&
           (std::abs(rgb.r-scalar)>=.020001f || std::abs(rgb.g-scalar)>=.020001f ||
            std::abs(rgb.b-scalar)>=.020001f || fidelity<=0 || fidelity>1))return 9;
    }
    if(waterNearContactTransmission(vec3(-.1f,1,1),scalar,fidelity) ||
       waterNearContactTransmission(vec3(std::numeric_limits<float>::quiet_NaN()),scalar,fidelity))return 10;
    return 0;
}
'''


class WaterNearContact(unittest.TestCase):
    def test_actual_glsl_with_controlled_opaque_depth(self):
        compiler = shutil.which("c++")
        if not compiler:
            self.skipTest("C++ compiler unavailable")
        glm = os.environ.get("MGFX_TEST_GLM_INCLUDE")
        if not glm:
            candidate = ROOT.parent / "build/mgfx-launcher/_deps/glm-src"
            if not (candidate / "glm/glm.hpp").is_file():
                self.skipTest("GLM include path not provided")
            glm = str(candidate)
        shader = (ROOT / "shaders/lib/water_optics.glsl").read_text()
        functions = "\n".join(function_source(shader, s) for s in (
            "int waterNearContactObservationStatus(", "bool waterNearContactObservation(",
            "bool waterNearContactTransmission("))
        functions = re.sub(r"\bout float (\w+)", r"float& \1", functions)
        functions = re.sub(r"(?<![\w.])([0-9]+\.[0-9]+)(?![\w.])", r"\1f", functions)
        with tempfile.TemporaryDirectory(prefix="water-contact-", dir=ROOT / "tests") as directory:
            scratch = Path(directory)
            (scratch / "test.cpp").write_text(SHIM + functions + HARNESS)
            binary = scratch / "test"
            subprocess.run([compiler, "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror", "-pedantic",
                            "-I", glm, str(scratch / "test.cpp"), "-o", str(binary)], check=True, timeout=30)
            subprocess.run([str(binary)], check=True, timeout=30)


if __name__ == "__main__":
    unittest.main()
