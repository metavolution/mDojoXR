#!/usr/bin/env python3
"""Check the production surface-water coverage math and scene-read isolation."""
from pathlib import Path
import os
import re
import shlex
import subprocess
import sys

sys.dont_write_bytecode = True
from test_island_water_switch_admission import block

root = Path(__file__).resolve().parents[2]
source = (root / 'mGFX/shaders/lib/mesh_refraction_volume.glsl').read_text()
mesh = (root / 'mGFX/shaders/mesh.frag').read_text()
branch = block(source, 'if (surfaceOnlyWater)')
assert all(name not in branch for name in ('opaqueSceneMap', 'opaqueDepthMap', 'waterReceiverPath'))
assert 'planarReflectionRadiance(' in branch and 'waterEnvironmentRadiance(' in branch
environment = block(source, 'vec3 waterEnvironmentRadiance(')
assert 'textureLod(envRadianceMap' in environment and 'sampleAnalyticalSky(reflectedRay)' in environment
assert source.index('if (surfaceOnlyWater)') < source.index('if (sceneDepthWater && wantRefr')
assert 'surfaceWaterOpticsEnabled(pc.featureFlags, surfaceIor, transmission)' in source
assert 'surfaceWaterOpticsEnabled(' in mesh
assert '(pc.featureFlags & 1048576u) == 0u' in mesh
eligibility = block(source, 'bool surfaceWaterOpticsEnabled(')
eligibility = re.sub(r'(?<![\w.])(\d+\.\d+)(?![\w.])', r'\1f', eligibility)
helper = block(source, 'vec3 surfaceWaterCoverage(')
helper = re.sub(r'(?<![\w.])(\d+\.\d+)(?![\w.])', r'\1f', helper)
solid_helper = block(source, 'vec3 solidTopWaterCoverage(')
solid_helper = re.sub(r'(?<![\w.])(\d+\.\d+)(?![\w.])', r'\1f', solid_helper)
lagoon_helpers = ''.join(block(source, signature) for signature in (
    'float lagoonWaterCoverage(', 'vec3 lagoonWaterExtinction(', 'float lagoonWaterFresnel('))
lagoon_helpers = re.sub(r'(?<![\w.])(\d+(?:\.\d+)?[eE][+-]?\d+|\d+\.\d+)(?![\w.])', r'\1f', lagoon_helpers)
program = r'''
#include <glm/glm.hpp>
#include <cassert>
#include <cmath>
using glm::vec3; using glm::clamp; using glm::mix; using glm::max; using glm::pow; using uint = unsigned int;
''' + eligibility + helper + solid_helper + lagoon_helpers + r'''
bool near(float a, float b) { return std::abs(a-b) < 1e-6f; }
int main() {
    constexpr uint surfaceOnly = 262144u;
    // The explicit surface look includes closed particle water without a
    // scene-depth receiver opt-in; ordinary glass and physical water do not.
    assert(surfaceWaterOpticsEnabled(surfaceOnly, 1.333f, 0.88f));
    assert(!surfaceWaterOpticsEnabled(0u, 1.333f, 0.88f));
    assert(!surfaceWaterOpticsEnabled(surfaceOnly, 1.0f, 0.88f));
    assert(!surfaceWaterOpticsEnabled(surfaceOnly, 1.333f, 0.0f));
    auto top = surfaceWaterCoverage(1.0f, 0.0f, 0.6f, 1.0f);
    assert(near(top.x, 1.0f) && near(top.y, 0.6f));
    auto side = surfaceWaterCoverage(1.0f, 0.0f, 0.6f, 0.0f);
    assert(near(side.x, 1.0f) && near(side.y, 0.144f));
    auto foam = surfaceWaterCoverage(1.0f, 1.0f, 0.6f, 0.0f);
    assert(near(foam.x, 0.0f) && near(foam.y, 0.6f));
    auto partial = surfaceWaterCoverage(0.5f, 0.5f, 0.8f, 0.0f);
    assert(near(partial.x, 0.25f) && near(partial.y, 0.648f));
    assert(near(partial.z, 0.06f / 0.81f));
    // RGB * alpha recovers each portion's covered contribution.
    assert(near(partial.y * partial.z, 0.8f * 0.25f * 0.24f));
    assert(near(partial.y * (1.0f - partial.z), 0.8f * 0.75f));
    auto invisible = surfaceWaterCoverage(1.0f, 0.0f, 0.0f, 1.0f);
    assert(near(invisible.y, 0.0f));
    auto clamped = surfaceWaterCoverage(3.0f, -1.0f, 2.0f, -1.0f);
    assert(near(clamped.x, 1.0f) && near(clamped.y, 0.24f));
    auto solidTop = solidTopWaterCoverage(1.0f, 0.0f, 0.6f, 1.0f);
    assert(near(solidTop.x, 0.6f) && near(solidTop.y, 1.0f) && near(solidTop.z, 0.6f));
    auto solidSide = solidTopWaterCoverage(0.5f, 0.5f, 0.8f, 0.0f);
    assert(near(solidSide.x, 0.2f) && near(solidSide.y, 0.848f) && near(solidSide.z, 0.2f));
    auto solidZero = solidTopWaterCoverage(1.0f, 1.0f, 0.6f, 1.0f);
    assert(near(solidZero.x, 0.0f) && near(solidZero.y, 0.6f) && near(solidZero.z, 0.0f));
    auto solidMasked = solidTopWaterCoverage(0.0f, 0.0f, 0.6f, 1.0f);
    assert(near(solidMasked.x, 0.0f) && near(solidMasked.y, 0.6f) && near(solidMasked.z, 0.0f));
    assert(near(lagoonWaterCoverage(0.8f, 0.5f, 0.25f), 0.3f));
    assert(near(lagoonWaterCoverage(0.8f, 0.0f, 0.0f), 0.0f));
    assert(near(lagoonWaterCoverage(0.8f, 1.0f, 1.0f), 0.0f));
    auto lagoonExtinction = lagoonWaterExtinction(vec3(0.5f), 1.0f);
    assert(near(lagoonExtinction.x, std::pow(0.5f, 2.35f)));
    assert(near(lagoonExtinction.y, std::pow(0.5f, 0.86f)));
    assert(near(lagoonExtinction.z, std::pow(0.5f, 0.64f)));
    assert(near(lagoonWaterFresnel(0.03f, 1.0f, 1.0f), 0.4f));
    assert(near(lagoonWaterFresnel(0.03f, 0.0f, 1.0f), 0.94f));
    assert(near(lagoonWaterFresnel(0.03f, 0.5f, 0.0f), 0.03f));
}
'''
output = root / 'build-slice-checks/surface-water'
output.mkdir(parents=True, exist_ok=True)
cpp = output / 'coverage.cpp'
cpp.write_text(program)
glm_include = Path(os.environ.get('MGFX_GLM_INCLUDE', root / 'build/mgfx-core-system/_deps/glm-src'))
subprocess.run(shlex.split(os.environ.get('CXX', 'c++')) + ['-std=c++23', '-UNDEBUG', '-I' + str(glm_include), str(cpp), '-o', str(output / 'coverage')], check=True)
subprocess.run([str(output / 'coverage')], check=True)
print('surface-water coverage and isolation check passed')
