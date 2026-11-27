#!/usr/bin/env python3
"""Host-check the production natural-water transport helper and admission gates."""
from pathlib import Path
import os
import shlex
import subprocess
import sys

sys.dont_write_bytecode = True
from test_island_water_switch_admission import block

root = Path(__file__).resolve().parents[2]
output = root / "build-slice-checks/natural-water-transport"
output.mkdir(parents=True, exist_ok=True)
mesh = (root / "mGFX/shaders/mesh.frag").read_text()
source = (root / "mGFX/shaders/lib/mesh_refraction_volume.glsl").read_text()
material = block(mesh, "layout(set = 1, binding = 0, std140) uniform MaterialScalars")
assert material.index("vec4 attenuationColor;") < material.index("vec4 waterScatter;") < material.index("vec4 waterOptics;")
branch = block(source, "void applyMeshRefractionAndVolume(")
assert branch.index("if (sceneDepthWater && wantRefr") < branch.index("if (mat_.waterOptics.x > 0.5)")
assert "if (mat_.waterOptics.y > 0.5)" in branch
assert "through = behind;" in branch
assert "through = behind * extinction;" in branch
assert "naturalWaterTransport(behind, extinction, ambientIrradiance" in branch
assert "evaluateStage2And3Ambient(s, V, F0, ambientIrradiance)" in mesh
helper = block(source, "vec3 naturalWaterTransport(")
# GLSL decimal literals are floats; C++ template deduction needs the suffix.
helper = helper.replace("clamp(scatterStrength, 0.0, 1.0)",
                        "clamp(scatterStrength, 0.0f, 1.0f)")

program = r'''
#include <glm/glm.hpp>
#include <cmath>
#include <limits>
#include <cassert>
using glm::vec3; using glm::any; using glm::clamp; using glm::min;
using glm::isnan; using glm::isinf; using std::isnan; using std::isinf;
vec3 sanitizeHdr(vec3 c) {
    if (any(isnan(c)) || any(isinf(c))) return vec3(0.0f);
    return clamp(c, vec3(0.0f), vec3(65504.0f));
}
''' + helper + r'''
int main() {
    const vec3 behind(0.8f), extinction(0.5f, 0.25f, 1.0f);
    const vec3 irradiance(2.0f, 4.0f, 100.0f), tint(0.5f, 1.0f, 2.0f);
    const auto actual = naturalWaterTransport(behind, extinction, irradiance, tint, 0.5f);
    assert(std::abs(actual.x - 0.65f) < 1e-5f);
    assert(std::abs(actual.y - 1.7f) < 1e-5f);
    assert(std::abs(actual.z - 0.8f) < 1e-5f);
    assert(naturalWaterTransport(behind, extinction, irradiance, tint, 0.0f) == behind * extinction);
    const auto bounded = naturalWaterTransport(vec3(0.0f), vec3(0.0f), vec3(100.0f), vec3(2.0f), 2.0f);
    assert(bounded == vec3(64.0f));
    const float nan = std::numeric_limits<float>::quiet_NaN();
    assert(naturalWaterTransport(behind, extinction, irradiance, vec3(nan), 1.0f) == behind * extinction);
    assert(naturalWaterTransport(behind, extinction, vec3(nan), tint, 1.0f) == behind * extinction);
}
'''
cpp = output / "transport.cpp"
cpp.write_text(program)
binary = output / "transport"
compiler = shlex.split(os.environ.get("CXX", "c++"))
glm_include = Path(os.environ.get("MGFX_GLM_INCLUDE", root / "build/mgfx-core-system/_deps/glm-src"))
subprocess.run(compiler + ["-std=c++23", "-O0", "-UNDEBUG", "-I" + str(glm_include),
                           str(cpp), "-o", str(binary)], cwd=root, check=True)
subprocess.run([str(binary)], cwd=root, check=True)
print("natural water transport host check passed")
