"""Compare production GLSL tangent arithmetic with the original eager fallback."""
from pathlib import Path
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[1]
PROJECT = ROOT.parent


def function(source, name):
    start = source.index(f"vec3 {name}(")
    opening = source.index("{", start)
    depth = 1
    for index in range(opening + 1, len(source)):
        depth += (source[index] == "{") - (source[index] == "}")
        if depth == 0:
            return source[start:index + 1]
    raise AssertionError(f"unterminated GLSL function {name}")


def main():
    source = (ROOT / "shaders/mesh.frag").read_text()
    material = (ROOT / "shaders/lib/mesh_material_eval.glsl").read_text()
    assert material.count("safeNormalizeOrOrthogonal(") == 6
    assert "safeNormalizeOr(vTangent.xyz, orthogonalTangent(" not in material
    assert "safeNormalizeOr(cross(pomNg, s.T), orthogonalTangent(" not in material
    assert "safeNormalizeOr(cross(s.Ng, s.T), orthogonalTangent(" not in material
    helpers = "\n".join(function(source, name) for name in
                        ("safeNormalizeOr", "orthogonalTangent", "safeNormalizeOrOrthogonal"))
    cpp = r'''
#include "shader_frame_fixture.hpp"
#include <bit>
#include <cstdint>
#include <iostream>
#include <limits>
#include <random>

namespace shader {
using std::abs;
constexpr float EPS = 1e-4f;
float inversesqrt(float v) { return 1.0f / std::sqrt(v); }
vec3 operator-(vec3 a, vec3 b) { return {a.x-b.x,a.y-b.y,a.z-b.z}; }
''' + helpers + r'''
}

using namespace shader;
bool equal(float a, float b) {
    return (std::isnan(a) && std::isnan(b)) ||
        std::bit_cast<std::uint32_t>(a) == std::bit_cast<std::uint32_t>(b);
}
bool equal(vec3 a, vec3 b) { return equal(a.x,b.x) && equal(a.y,b.y) && equal(a.z,b.z); }
vec3 eager(vec3 v, vec3 n) { return safeNormalizeOr(v, orthogonalTangent(n)); }

bool frame(vec3 inputNormal, vec3 inputTangent, float handedness, bool front) {
    vec3 n = safeNormalizeOr(inputNormal, vec3(0,1,0));
    if (!front) n = -1.0f * n;
    vec3 oldT = eager(inputTangent, n);
    vec3 newT = safeNormalizeOrOrthogonal(inputTangent, n);
    if (!equal(oldT, newT)) return false;
    oldT = oldT - n * dot(n, oldT);
    newT = newT - n * dot(n, newT);
    oldT = eager(oldT, n);
    newT = safeNormalizeOrOrthogonal(newT, n);
    if (!equal(oldT, newT)) return false;
    float sign = std::abs(handedness) > EPS ? (handedness < 0 ? -1.0f : 1.0f) : 1.0f;
    vec3 oldB = eager(cross(n, oldT), oldT) * sign;
    vec3 newB = safeNormalizeOrOrthogonal(cross(n, newT), newT) * sign;
    return equal(oldB, newB);
}

int main() {
    std::mt19937 rng(0x37a9);
    std::uniform_real_distribution<float> unit(-1.0f, 1.0f);
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const float huge = std::numeric_limits<float>::max();
    const vec3 unusual[] = {{0,0,0},{1,0,0},{0,1,0},{0,0,1},
                            {nan,0,0},{0,inf,0},{-inf,0,0},{huge,huge,huge},
                            {1e-8f,0,0},{1e-4f,0,0},{1e-3f,0,0}};
    unsigned cases = 0;
    for (vec3 n : unusual) for (vec3 t : unusual)
        for (float h : {-1.0f, 0.0f, 1.0f}) for (bool front : {false,true}) {
            ++cases;
            if (!frame(n,t,h,front)) { std::cerr << "special frame mismatch\n"; return 1; }
        }
    for (unsigned i=0; i<100000; ++i) {
        vec3 n = normalize(vec3(unit(rng),unit(rng),unit(rng)));
        vec3 t = (i % 7 == 0) ? n : vec3(unit(rng),unit(rng),unit(rng));
        ++cases;
        if (!frame(n,t,(i & 1) ? -1.0f : 1.0f,(i & 2) != 0)) {
            std::cerr << "random frame mismatch " << i << '\n'; return 1;
        }
    }
    // A finite vector can overflow dot(v,v). Both helpers must return v*0,
    // rather than selecting the orthogonal fallback for its infinite length.
    if (!equal(safeNormalizeOrOrthogonal(vec3(huge,0,0),vec3(0,1,0)),vec3(0,0,0))) {
        std::cerr << "finite overflow semantics changed\n"; return 1;
    }
    std::cout << cases << " eager/lazy frames matched bit-for-bit (NaNs classified)\n";
}
'''
    workroot = PROJECT / "docu/work-tmp"
    workroot.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="tangent-fixture-", dir=workroot) as tmp:
        src = Path(tmp) / "tangent.cpp"
        binary = Path(tmp) / "tangent"
        src.write_text(cpp)
        subprocess.run(["c++", "-std=c++20", "-O2", "-ffp-contract=off",
                        "-I", str(ROOT / "tests"), str(src), "-o", str(binary)], check=True)
        subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    main()
