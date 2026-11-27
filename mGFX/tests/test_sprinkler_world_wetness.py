"""Execute the actual world-wetness GLSL block with a CPU texture oracle.

This validates mapping/channel/outside-domain contracts, not GPU derivatives,
filtering hardware, native synchronization or visual quality.
"""
import argparse
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
from test_island_water_switch_admission import block

ROOT = Path(__file__).resolve().parents[2]
SHADER = ROOT / "mGFX/shaders/lib/mesh_material_eval.glsl"
GLM = ROOT / "mGFX/build/_deps/glm-src"

SHIM = r'''
#include <glm/glm.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
using glm::vec2; using glm::vec3; using glm::vec4;
using glm::all; using glm::greaterThan; using glm::greaterThanEqual;
using glm::lessThanEqual; using glm::clamp; using glm::max;
using std::isnan; using std::isinf;
struct Image {
    std::array<float, 8> red{0.1f,0.2f,0.3f,0.4f,0.5f,0.6f,0.7f,0.8f};
    unsigned calls = 0;
};
vec2 dFdx(vec2) { return vec2(0.01f,0.02f); }
vec2 dFdy(vec2) { return vec2(0.03f,0.04f); }
vec4 textureGrad(Image* image, vec2 uv, vec2 dx, vec2 dy) {
    if (dx != vec2(0.01f,0.02f) || dy != vec2(0.03f,0.04f)) {
        std::fputs("FAIL: wetness gradients not forwarded\n", stderr);
        std::exit(1);
    }
    ++image->calls;
    // Match normalized, clamp-to-edge bilinear sampling at the base level.
    const float x = std::clamp(uv.x * 4.0f - 0.5f, 0.0f, 3.0f);
    const float z = std::clamp(uv.y * 2.0f - 0.5f, 0.0f, 1.0f);
    const int x0 = static_cast<int>(std::floor(x)), z0 = static_cast<int>(std::floor(z));
    const int x1 = std::min(x0 + 1, 3), z1 = std::min(z0 + 1, 1);
    const float a = std::lerp(image->red[z0*4+x0], image->red[z0*4+x1], x-x0);
    const float b = std::lerp(image->red[z1*4+x0], image->red[z1*4+x1], x-x0);
    return vec4(std::lerp(a,b,z-z0), 0.0f, 0.0f, 0.95f);
}
bool hasMaterialTexture(unsigned flags, unsigned bit) { return (flags & bit) != 0; }
constexpr unsigned MAT_TEX_WORLD_WETNESS = 1;
float evaluate(vec3 vWorldPos, vec4 mapping, Image& image, unsigned materialTextureFlags = 1) {
    const struct { vec4 extraData; } pc{mapping};
    Image* heightSampler = &image;
    float wetness = 0.0f;
'''

CHECKS = r'''
    return wetness;
}
void require(bool value, const char* message) {
    if (!value) { std::fprintf(stderr, "FAIL: %s\n", message); std::exit(1); }
}
bool close(float actual, double expected) { return std::abs(actual-expected) < 1e-6; }
int main() {
    Image image;
    const vec4 mapping(-11.0f, 2.0f, 1.0f/16.0f, 1.0f/8.0f);
    for (int z = 0; z < 2; ++z) {
        for (int x = 0; x < 4; ++x) {
            // Physical cell centers from declared bounds, independent of shader UVs.
            const double worldX = -11.0 + (x+0.5)*16.0/4.0;
            const double worldZ = 2.0 + (z+0.5)*8.0/2.0;
            const auto before = image.calls;
            require(close(evaluate(vec3(worldX,0.0,worldZ),mapping,image),image.red[z*4+x]),
                    "cell center mapped to wrong wetness");
            require(image.calls == before+1, "inside field did not sample once");
        }
    }
    // Boundaries retain the existing shader's inclusive convention; strictly
    // outside points must not clamp to these nonzero border texels.
    const std::array<vec3,4> corners{vec3(-11,0,2),vec3(5,0,2),vec3(-11,0,10),vec3(5,0,10)};
    const std::array<double,4> values{0.1,0.4,0.5,0.8};
    for (unsigned i=0;i<corners.size();++i)
        require(close(evaluate(corners[i],mapping,image),values[i]), "boundary wetness incorrect");
    for (const vec3 p : {vec3(-11.25f,0,6),vec3(5.25f,0,6),vec3(-3,0,1.75f),vec3(-3,0,10.25f)}) {
        const auto before=image.calls;
        require(evaluate(p,mapping,image)==0.0f && image.calls==before,
                "outside wetness sampled clamp edge");
    }
    const vec4 square(-8,-8,1.0f/16.0f,1.0f/16.0f);
    require(close(evaluate(vec3(-4,0,4),square,image),0.55), "square domain stretched to terrain");
    require(close(evaluate(vec3(4,0,-4),square,image),0.35), "square domain axes flipped");
    for (const vec3 p : {vec3(-9,0,0),vec3(9,0,0),vec3(0,0,-9),vec3(0,0,9),
                         vec3(-18,0,-18),vec3(18,0,18)}) {
        const auto before=image.calls;
        require(evaluate(p,square,image)==0.0f && image.calls==before,
                "outside wetness sampled clamp edge");
    }
    const auto before=image.calls;
    require(evaluate(vec3(-9,0,4),mapping,image,0)==0.0f && image.calls==before,
            "disabled field sampled");
    require(evaluate(vec3(-9,0,4),vec4(0.0f),image)==0.0f && image.calls==before,
            "empty mapping sampled");
    image.red.fill(std::numeric_limits<float>::quiet_NaN());
    require(evaluate(vec3(-9,0,4),mapping,image)==0.0f, "nonfinite sample escaped");
    image.red.fill(std::numeric_limits<float>::infinity());
    require(evaluate(vec3(-9,0,4),mapping,image)==0.0f, "nonfinite sample escaped");
    image.red.fill(2.0f);
    require(evaluate(vec3(-9,0,4),mapping,image)==1.0f, "wetness upper clamp failed");
    image.red.fill(-1.0f);
    require(evaluate(vec3(-9,0,4),mapping,image)==0.0f, "wetness lower clamp failed");
    std::puts("actual world-wetness shader mapping contract passed (CPU shim)");
}
'''


def replace_once(source, old, new):
    if source.count(old) != 1:
        raise AssertionError("world-wetness extraction boundary changed: " + old)
    return source.replace(old, new, 1)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--control", action="store_true")
    args = parser.parse_args()
    source = block(SHADER.read_text(), "if (hasMaterialTexture(materialTextureFlags, MAT_TEX_WORLD_WETNESS)")
    bounds_guard = "if (all(greaterThanEqual(wetUV, vec2(0.0)))"
    if not (source.index("dFdx(wetUV)") < source.index(bounds_guard) and
            source.index("dFdy(wetUV)") < source.index(bounds_guard)):
        raise AssertionError("wetness gradients must precede bounds divergence")
    variants = [("production", source, None)]
    if args.control:
        variants += [
            ("outside-guard", replace_once(source,
                "if (all(greaterThanEqual(wetUV, vec2(0.0))) && all(lessThanEqual(wetUV, vec2(1.0))))",
                "if (true)"), "outside wetness sampled clamp edge"),
            ("channel", replace_once(source, "textureGrad(heightSampler, wetUV, wetDx, wetDy).r",
                                      "textureGrad(heightSampler, wetUV, wetDx, wetDy).a"), "cell center mapped to wrong wetness"),
        ]
    output = ROOT / ".work/sprinkler-world-wetness"
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="shader-", dir=output) as directory:
        work = Path(directory)
        for name, shader, expected in variants:
            shader = shader.replace("vWorldPos.xz", "vec2(vWorldPos.x,vWorldPos.z)")
            shader = shader.replace("pc.extraData.xy", "vec2(pc.extraData.x,pc.extraData.y)")
            shader = shader.replace("pc.extraData.zw", "vec2(pc.extraData.z,pc.extraData.w)")
            shader = re.sub(r"\b(\d+\.\d+)\b", r"\1f", shader)
            path = work / "contract.cpp"
            path.write_text(SHIM + shader + CHECKS)
            binary = work / "contract"
            command = shlex.split(os.environ.get("CXX", "c++")) + [
                "-std=c++23", "-O0", "-UNDEBUG", "-Wall", "-Wextra", "-Werror",
                "-fsanitize=undefined", "-fno-sanitize-recover=undefined",
                "-isystem", str(GLM), str(path), "-o", str(binary)]
            environment = {**os.environ, "TMPDIR": str(work)}
            result = subprocess.run(command, cwd=ROOT, env=environment,
                                    capture_output=True, text=True, timeout=30)
            if result.returncode:
                raise AssertionError(name + " compile failed:\n" + result.stdout + result.stderr)
            result = subprocess.run([str(binary)], cwd=ROOT, env=environment,
                                    capture_output=True, text=True, timeout=5)
            if expected:
                if result.returncode != 1 or result.stderr.strip() != "FAIL: " + expected:
                    raise AssertionError(name + " missed intended assertion:\n" + result.stdout + result.stderr)
                print(name + ": intended defect rejected", flush=True)
            else:
                if result.returncode:
                    raise AssertionError(result.stdout + result.stderr)
                print(result.stdout.strip(), flush=True)


if __name__ == "__main__":
    main()
