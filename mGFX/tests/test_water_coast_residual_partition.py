"""Check the actual residual shader weight against the shared-edge partition.

This source-driven CPU test checks constant-band energy weights; it does not
qualify the GPU pipeline, numerical solver or visual continuity in a scene.
"""

from pathlib import Path
import os
import re
import shutil
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]


def shader_function(source, signature):
    start = source.index(signature)
    opening = source.index("{", start)
    depth = 1
    for index in range(opening + 1, len(source)):
        depth += (source[index] == "{") - (source[index] == "}")
        if depth == 0:
            return source[start:index + 1]
    raise AssertionError("unclosed shader function")


PREAMBLE = r'''
#include <algorithm>
#include <cmath>
#include <iostream>
using uint = unsigned int;
float smoothstep(float low,float high,float x) {
    const float t=std::clamp((x-low)/(high-low),0.0f,1.0f);
    return t*t*(3.0f-2.0f*t);
}
'''

MAIN = r'''
int main() {
    for (uint sub : {1u,2u,3u,4u,7u,8u,9u,16u,64u,1024u}) {
        const uint end=std::max(8u,sub);
        for (uint edge=0;edge<=end+1u;++edge) {
            // Independent analytic weight of the existing base seam blend.
            const double t=std::min(double(edge)/double(sub),1.0);
            const double base=1.0-t*t*(3.0-2.0*t);
            const float residual=coastResidualEdgeWeight(edge,sub);
            if (!std::isfinite(residual) || residual<0.0f || residual>1.0f ||
                base+residual>1.000001 || (edge==0 && residual!=0.0f) ||
                (edge>=end && residual!=1.0f)) {
                std::cerr << "bad constant-band partition: subdivisions=" << sub
                          << " edge=" << edge << " base=" << base
                          << " residual=" << residual << '\n';
                return 1;
            }
        }
    }
}
'''

GEOMETRY_SHIM = r'''
#include <glm/glm.hpp>
#include <bit>
#include <cmath>
#include <iostream>
#include <vector>
using uint=unsigned int;
using glm::vec2; using glm::vec3; using glm::uvec2;
using glm::cross; using glm::dot; using glm::normalize; using glm::smoothstep;
using std::isnan; using std::isinf; using std::min; using std::max;
struct Push { uint nx,nz,spectrumAxis,rippleAxis,spectrumOffset,rippleOffset;
              float cascade0,cascade1,rippleStrength; uint seamSubdivisions; } pc;
uvec2 gl_GlobalInvocationID;
std::vector<uint> base, result;
std::vector<float> bed;
float uintBitsToFloat(uint v) { return std::bit_cast<float>(v); }
uint floatBitsToUint(float v) { return std::bit_cast<uint>(v); }
float sampleSpectrum(uint plane,vec2,float) { return plane==0u ? 0.125f : 0.0f; }
float sampleRipple(vec2) { return 0.0f; }
'''

GEOMETRY_MAIN = r'''
int main() {
    constexpr uint nx=33u,nz=65u,sub=16u,z=32u;
    pc={nx,nz,2u,2u,0u,0u,1.0f,1.0f,0.0f,sub};
    base.assign(nx*nz*12u,0u); result.resize(base.size()); bed.assign(nx*nz,-100.0f);
    for(uint y=0;y<nz;++y) for(uint x=0;x<nx;++x) {
        const uint o=(y*nx+x)*12u;
        const double t=std::min(double(std::min(x,nx-1u-x))/sub,1.0);
        const float seam=float(0.125*(1.0-t*t*(3.0-2.0*t)));
        base[o]=floatBitsToUint(float(x)); base[o+1]=floatBitsToUint(seam);
        base[o+2]=floatBitsToUint(float(y)); base[o+4]=floatBitsToUint(1.0f);
        base[o+9]=floatBitsToUint(1.0f); base[o+11]=0x01000000u;
    }
    const uint dry=(2u*nx+2u)*12u, obstacle=(3u*nx+3u)*12u;
    base[dry+11u]=0u;
    base[obstacle+11u]=0x03000000u;
    for(uint y=0;y<nz;++y) for(uint x=0;x<nx;++x) {
        gl_GlobalInvocationID=uvec2(x,y); shaderMain();
    }
    for(uint o : {dry,obstacle}) for(uint k=0;k<12u;++k) if(result[o+k]!=base[o+k]) {
        std::cerr << "ineligible dry or obstacle vertex modified\n"; return 1;
    }
    for(uint x=0;x<nx;++x) {
        const uint o=(z*nx+x)*12u;
        const float h=uintBitsToFloat(result[o+1]);
        if (!std::isfinite(h) || h<0.0f || h>0.125001f) {
            std::cerr << "short-band overshoot at " << x << '\n'; return 1;
        }
        if (x==0u || x+1u==nx) {
            for(uint k=0;k<12u;++k) if(result[o+k]!=base[o+k]) {
                std::cerr << "shared edge modified\n"; return 1;
            }
        } else {
            const float left=uintBitsToFloat(result[o-12u+1u]);
            const float right=uintBitsToFloat(result[o+12u+1u]);
            const vec3 expected=normalize(vec3(-(right-left)*0.5f,1.0f,0.0f));
            const vec3 actual(uintBitsToFloat(result[o+3]),uintBitsToFloat(result[o+4]),
                              uintBitsToFloat(result[o+5]));
            if(glm::length(actual-expected)>1.0e-5f) {
                std::cerr << "normal does not follow composed geometry at " << x << '\n'; return 1;
            }
        }
    }
}
'''


class WaterCoastResidualPartition(unittest.TestCase):
    def test_shader_weight_does_not_amplify_shared_constant_band(self):
        compiler = shutil.which("c++")
        if not compiler:
            self.skipTest("C++ compiler unavailable")
        shader = (ROOT / "shaders/island_water_coast_residual.comp").read_text()
        function = shader_function(shader, "float coastResidualEdgeWeight(")
        with tempfile.TemporaryDirectory(prefix="water-partition-", dir=ROOT / "tests") as directory:
            scratch = Path(directory)
            (scratch / "test.cpp").write_text(PREAMBLE + function + MAIN)
            binary = scratch / "test"
            subprocess.run([compiler, "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror",
                            "-pedantic", str(scratch / "test.cpp"), "-o", str(binary)],
                           check=True, timeout=30)
            subprocess.run([str(binary)], check=True, timeout=30)

    def test_actual_composed_geometry_and_normals(self):
        compiler = shutil.which("c++")
        if not compiler:
            self.skipTest("C++ compiler unavailable")
        glm = os.environ.get("MGFX_TEST_GLM_INCLUDE")
        if not glm:
            local_glm = ROOT.parent / "build/mgfx-launcher/_deps/glm-src"
            if not (local_glm / "glm/glm.hpp").is_file():
                self.skipTest("GLM include path not provided")
            glm = str(local_glm)
        shader = (ROOT / "shaders/island_water_coast_residual.comp").read_text()
        functions = "\n".join(shader_function(shader, signature) for signature in (
            "float finiteOrZero(", "float value(", "bool eligible(",
            "float coastResidualEdgeWeight(", "vec3 composed(", "void main()"))
        # GLSL's unsuffixed floats are float; C++ requires the suffix for GLM.
        functions = re.sub(r"(?<![\w.])(\d+\.\d+(?:e[+-]?\d+)?)(?![\w.])", r"\1f", functions)
        functions = functions.replace("p.xz", "vec2(p.x,p.z)")
        functions = functions.replace("gl_GlobalInvocationID.xy", "gl_GlobalInvocationID")
        functions = functions.replace("void main()", "void shaderMain()")
        with tempfile.TemporaryDirectory(prefix="water-geometry-", dir=ROOT / "tests") as directory:
            scratch = Path(directory)
            (scratch / "test.cpp").write_text(GEOMETRY_SHIM + functions + GEOMETRY_MAIN)
            binary = scratch / "test"
            subprocess.run([compiler, "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror",
                            "-pedantic", "-I", glm, str(scratch / "test.cpp"), "-o", str(binary)],
                           check=True, timeout=30)
            subprocess.run([str(binary)], check=True, timeout=30)


if __name__ == "__main__":
    unittest.main()
