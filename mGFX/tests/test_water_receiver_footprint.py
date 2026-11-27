"""Execute the real GLSL footprint helper against an independent blit oracle.

The GLSL subset is valid C++ with GLM vector types; only texture fetch and
world reconstruction are substituted. This does not qualify GPU filtering,
driver behavior, the projection itself, or native image synchronization.
"""

import os
from pathlib import Path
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
    raise AssertionError(f"unclosed shader function: {signature}")


SHIM = r'''
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <vector>
using glm::ivec2; using glm::vec2; using glm::vec3; using glm::vec4; using glm::mat4;
using glm::any; using glm::isnan; using glm::isinf; using glm::lessThan;
using glm::lessThanEqual; using glm::greaterThan; using glm::notEqual;
using glm::clamp; using glm::min; using glm::max; using glm::dot;
using std::isnan; using std::isinf;
struct sampler2D { int width; const std::vector<float>* depth; };
vec4 texelFetch(sampler2D image, ivec2 pixel, int) {
    return vec4((*image.depth)[pixel.y * image.width + pixel.x]);
}
bool reconstructMediaWorldPoint(mat4, vec2, float depth, vec3& result) {
    // Valid = below and behind the surface. Alternative in-range depths put
    // the receiver above the plane or in front of the viewer.
    result = vec3(0.0f, depth == 0.25f ? 1.0f : -1.0f,
                  depth == 0.75f ? -1.0f : 1.0f);
    return true;
}
'''

HARNESS = r'''
// Integer rational source coordinate: ((2p+1)*source-target)/(2*target).
// Linear filtering contributes floor(x) and, only for nonzero fractional
// weight, floor(x)+1. This is independent of the shader's parity formula.
std::vector<int> contributors(int p, int source, int target) {
    const std::int64_t numerator = (2LL*p + 1)*source - target;
    const std::int64_t denominator = 2LL*target;
    const int lower = static_cast<int>(numerator / denominator);
    std::vector<int> result{std::clamp(lower, 0, source-1)};
    if (numerator % denominator != 0)
        result.push_back(std::clamp(lower+1, 0, source-1));
    return result;
}
bool fail(const char* message, int w, int h, int x, int y) {
    std::cerr << message << " extent=" << w << "x" << h
              << " color=" << x << "," << y << '\n';
    return false;
}
bool test() {
    // Exercise the actual GLSL integer formula across practical dimensions.
    for (int source = 2; source <= 2048; ++source) {
        int target = source / 2;
        for (int p = 0; p < target; ++p) {
            const auto exact = contributors(p, source, target);
            const int lower = waterBlitLowerTexel(p, source, target);
            // At an exact center the shader also checks a neighbor to either side.
            const bool center = source % 2 && target % 2 && p == target/2;
            const int checkedLower = center ? max(lower-1, 0) : lower;
            for (int value : exact)
                if (value < checkedLower || value > min(lower+1, source-1))
                    return fail("blit contributor omitted", source, 1, p, 0);
        }
    }
    for (int w = 2; w <= 18; ++w) for (int h = 2; h <= 15; ++h) {
        const ivec2 depthExtent(w,h), colorExtent(w/2,h/2);
        std::vector<float> depth(w*h, 0.5f);
        sampler2D image{w, &depth};
        const vec3 surface(0.0f), ray(0.0f,0.0f,1.0f), normal(0.0f,1.0f,0.0f);
        ivec2 selected;
        auto run = [&](vec2 uv, ivec2 size) {
            return waterColorFootprintValid(mat4(1.0f), image, depthExtent, size,
                                            uv, surface, ray, normal, selected);
        };
        for (int y = 0; y < colorExtent.y; ++y) for (int x = 0; x < colorExtent.x; ++x) {
            const vec2 uv((x+0.5f)/colorExtent.x, (y+0.5f)/colorExtent.y);
            if (!run(uv,colorExtent) || selected != ivec2(x,y))
                return fail("valid footprint rejected or wrong pixel", w,h,x,y);
            const auto xs = contributors(x,w,colorExtent.x);
            const auto ys = contributors(y,h,colorExtent.y);
            for (int sy : ys) for (int sx : xs) for (float bad : {
                    0.25f, 0.75f, 1.0f, std::numeric_limits<float>::infinity(),
                    std::numeric_limits<float>::quiet_NaN()}) {
                depth[sy*w+sx] = bad;
                const bool accepted = run(uv,colorExtent);
                depth[sy*w+sx] = 0.5f;
                if (accepted) return fail("invalid contributing receiver accepted", w,h,x,y);
            }
            // An odd-to-odd centered blit has exactly one contributor on
            // that axis. Invalid zero-weight neighbors must not hide a valid
            // shallow receiver (including at a two-axis center).
            for (int sy = 0; sy < h; ++sy) for (int sx = 0; sx < w; ++sx) {
                const bool contributes = std::find(xs.begin(), xs.end(), sx) != xs.end() &&
                                         std::find(ys.begin(), ys.end(), sy) != ys.end();
                if (contributes) continue;
                depth[sy*w+sx] = 0.25f;
                const bool accepted = run(uv,colorExtent);
                depth[sy*w+sx] = 0.5f;
                if (!accepted) return fail("zero-weight neighbor rejected receiver", w,h,x,y);
            }
        }
        if (!run(vec2(0.0f), colorExtent) || selected != ivec2(0))
            return fail("lower edge rejected",w,h,0,0);
        if (!run(vec2(1.0f), colorExtent) || selected != colorExtent-ivec2(1))
            return fail("upper edge rejected",w,h,0,0);
        // The full-size reference copies and fetches exactly one source pixel.
        // Invalid adjacent depth must not contaminate that one-pixel footprint.
        for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
            const vec2 uv((x+0.5f)/w, (y+0.5f)/h);
            if (!run(uv,depthExtent) || selected != ivec2(x,y))
                return fail("full reference rejected or wrong pixel",w,h,x,y);
            for (float bad : {0.25f, 0.75f, 1.0f,
                              std::numeric_limits<float>::infinity(),
                              std::numeric_limits<float>::quiet_NaN()}) {
                depth[y*w+x] = bad;
                const bool accepted = run(uv,depthExtent);
                depth[y*w+x] = 0.5f;
                if (accepted) return fail("invalid reference pixel accepted",w,h,x,y);
            }
            const int adjacentX = (x + 1) % w;
            depth[y*w+adjacentX] = 0.25f;
            const bool accepted = run(uv,depthExtent);
            depth[y*w+adjacentX] = 0.5f;
            if (!accepted) return fail("adjacent pixel contaminated reference",w,h,x,y);
        }
        if (!run(vec2(0.0f), depthExtent) || selected != ivec2(0) ||
            !run(vec2(1.0f), depthExtent) || selected != depthExtent-ivec2(1))
            return fail("reference edge rejected",w,h,0,0);
        const float inf = std::numeric_limits<float>::infinity();
        const float nan = std::numeric_limits<float>::quiet_NaN();
        for (vec2 uv : {vec2(-0.001f,0.5f), vec2(1.001f,0.5f),
                        vec2(0.5f,-0.001f), vec2(0.5f,1.001f),
                        vec2(nan,0.5f), vec2(0.5f,nan), vec2(inf,0.5f), vec2(0.5f,-inf)})
            if (run(uv,colorExtent)) return fail("invalid UV accepted",w,h,0,0);
        if (run(vec2(0.5f),colorExtent+ivec2(1,0)) ||
            run(vec2(0.5f),colorExtent+ivec2(0,1)))
            return fail("mismatched copy extent accepted",w,h,0,0);
        if (waterColorFootprintValid(mat4(1.0f), image, ivec2(1,h), ivec2(1,h/2),
                                    vec2(0.5f), surface, ray, normal, selected) ||
            waterColorFootprintValid(mat4(1.0f), image, ivec2(w,1), ivec2(w/2,1),
                                    vec2(0.5f), surface, ray, normal, selected))
            return fail("degenerate depth extent accepted",w,h,0,0);
    }
    return true;
}
int main() { return test() ? 0 : 1; }
'''


class WaterReceiverFootprint(unittest.TestCase):
    def test_actual_shader_helper_against_rational_linear_blit(self):
        compiler = shutil.which("c++")
        if not compiler:
            self.skipTest("C++ compiler unavailable")
        glm = os.environ.get("MGFX_TEST_GLM_INCLUDE")
        if not glm:
            local_glm = ROOT.parent / "build/mgfx-launcher/_deps/glm-src"
            if not (local_glm / "glm/glm.hpp").is_file():
                self.skipTest("GLM include path not provided")
            glm = str(local_glm)
        source = (ROOT / "shaders/lib/water_optics.glsl").read_text()
        functions = "\n".join(function_source(source, signature) for signature in (
            "bool waterReceiverWithExtent(", "int waterBlitLowerTexel(",
            "bool waterColorFootprintValid("))
        functions = functions.replace("out vec3 receiver", "vec3& receiver")
        functions = functions.replace("out ivec2 colorPixel", "ivec2& colorPixel")
        # GLSL unqualified floating constants are floats; C++ defaults to double.
        functions = functions.replace("+ 0.5)", "+ 0.5f)")
        with tempfile.TemporaryDirectory(prefix="water-footprint-", dir=ROOT / "tests") as directory:
            scratch = Path(directory)
            (scratch / "test.cpp").write_text(SHIM + functions + HARNESS)
            binary = scratch / "test"
            subprocess.run([compiler, "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror",
                            "-pedantic", "-I", glm, str(scratch / "test.cpp"), "-o", str(binary)],
                           check=True, timeout=30)
            subprocess.run([str(binary)], check=True, timeout=30)


if __name__ == "__main__":
    unittest.main()
