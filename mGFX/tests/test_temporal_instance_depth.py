"""Execute the production temporal configuration branches on host-only types.

This checks admission before native resources, not rendered pixels or GPU reuse.
"""
from pathlib import Path
import os
import re
import subprocess
import sys

root = Path(__file__).resolve().parents[2]
work = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else root / '.work/instance-depth-r05c'
work.relative_to(root)
work.mkdir(parents=True, exist_ok=True)
engine = (root / 'mGFX/src/Engine.cpp').read_text()
header = (root / 'mGFX/include/mgfx/Engine.h').read_text()
begin = engine.index('void requireValidEngineConfig(const Engine::Config& cfg) {')
end = engine.index('    if (cfg.meshRecipes.terrainLayers', begin)
branches = engine[begin:end] + '}\n'

# Keep default initializers sourced from the actual Config declaration while
# replacing unrelated native types with a small test boundary.
fields = ('temporalDepthHistoryMode', 'temporalWindPilot', 'temporalInstancesEnabled',
          'digitalPanels', 'compactInstancePipelines', 'opaqueAlphaMaskPipelines')
declarations = []
for field in fields:
    match = re.search(r'^\s*(?:bool|TemporalDepthHistoryMode)\s+' + field + r'\s*=\s*[^;]+;', header, re.M)
    if not match:
        raise AssertionError('missing Config field ' + field)
    declarations.append(match.group())

program = r'''
#include "mgfx/RenderQuality.h"
#include "mgfx/TemporalDepthHistory.h"
#include <cassert>
#include <stdexcept>
using namespace mgfx;
struct Engine { struct Config { RenderQuality quality; 
''' + '\n'.join(declarations) + r'''
}; };
''' + branches + r'''
static bool admitted(const Engine::Config& c) {
    try { requireValidEngineConfig(c); return true; }
    catch (const std::invalid_argument&) { return false; }
}
int main() {
    Engine::Config defaults;
    assert(!defaults.temporalInstancesEnabled && !defaults.temporalWindPilot);
    assert(defaults.temporalDepthHistoryMode == TemporalDepthHistoryMode::Disabled);
    assert(!defaults.quality.antialiasingTAA && defaults.quality.translucentEnabled);
    assert(defaults.compactInstancePipelines && defaults.opaqueAlphaMaskPipelines && !defaults.digitalPanels);
    assert(admitted(defaults));
    auto c = defaults;
    c.quality.antialiasingTAA = true;
    c.quality.translucentEnabled = false;
    c.compactInstancePipelines = false;
    c.opaqueAlphaMaskPipelines = false;
    c.temporalInstancesEnabled = true;
    assert(!admitted(c)); // legacy TAA
    c.quality.antialiasingTAA = false;
    assert(!admitted(c));
    c.quality.antialiasingTAA = true;
    c.temporalDepthHistoryMode = static_cast<TemporalDepthHistoryMode>(255);
    assert(!admitted(c));
    for (auto mode : {TemporalDepthHistoryMode::PackedMotion, TemporalDepthHistoryMode::SeparateExpectedDepth}) {
        c.temporalDepthHistoryMode = mode;
#if MGFX_ENABLE_DEPTH_TAA && !MGFX_ENABLE_IMPLICIT_GBUFFER
        assert(admitted(c));
        auto bad = c; bad.quality.antialiasingTAA = false; assert(!admitted(bad));
        bad = c; bad.quality.presentationPath = PresentationPath::DirectForward; assert(!admitted(bad));
        bad = c; bad.quality.compositeSamples = 4; assert(!admitted(bad));
        bad = c; bad.quality.translucentEnabled = true; assert(!admitted(bad));
        bad = c; bad.compactInstancePipelines = true; assert(!admitted(bad));
        bad = c; bad.opaqueAlphaMaskPipelines = true; assert(!admitted(bad));
        bad = c; bad.digitalPanels = true; assert(!admitted(bad));
        bad = c; bad.temporalWindPilot = true; assert(!admitted(bad));
        bad.temporalInstancesEnabled = false; assert(admitted(bad));
#else
        assert(!admitted(c));
#endif
    }
}
'''
source = work / 'instance_depth.cpp'
binary = work / 'instance_depth'
source.write_text(program)
env = dict(os.environ, TMPDIR=str(work))
for depth, implicit in ((0, 0), (1, 0), (1, 1)):
    subprocess.run(['c++', '-std=c++20', '-Wall', '-Wextra', '-Werror', '-pedantic',
                    f'-DMGFX_ENABLE_DEPTH_TAA={depth}', f'-DMGFX_ENABLE_IMPLICIT_GBUFFER={implicit}',
                    '-I', str(root / 'mGFX/include'), str(source), '-o', str(binary)],
                   env=env, check=True)
    subprocess.run([str(binary)], env=env, check=True)

# Execute the actual producer body with GLM replacing GLSL vector operations.
# Only swizzle syntax and floating literals are adapted for C++; the validity
# decisions and output writes come from the shader source in both layouts.
shader = (root / 'mGFX/shaders/mesh.frag').read_text()
start = shader.index('void writeNormalGBuffer(')
opening = shader.index('{', start)
level = 1
for end in range(opening + 1, len(shader)):
    level += (shader[end] == '{') - (shader[end] == '}')
    if not level:
        break
else:
    raise AssertionError('unclosed shader producer')
producer = shader[start:end + 1]
# Longer swizzles must be replaced before their prefixes.
for old, new in sorted((('vClipPos.xy', 'vec2(vClipPos)'),
                        ('vPrevClipPos.xy', 'vec2(vPrevClipPos)'),
                        ('vPrevClipPos.xyz', 'vec3(vPrevClipPos)'),
                        ('previousNdc.xy', 'vec2(previousNdc)')),
                       key=lambda pair: -len(pair[0])):
    producer = producer.replace(old, new)
producer = re.sub(r'(?<![\w.])(0\.0|0\.5|1\.0)(?![\w.])', r'\1f', producer)
program = r'''
#include "mgfx/TemporalMotionContract.h"
#include <glm/glm.hpp>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <limits>
using glm::vec2; using glm::vec3; using glm::vec4;
using glm::any; using glm::isnan; using glm::isinf;
using std::isnan; using std::isinf;
constexpr float EPS=1e-6f;
struct Push { std::uint32_t featureFlags=0, shadowCascadeIdx=0; } pc;
vec4 vClipPos, vPrevClipPos;
#define MGFX_MESH_WRITE_NORMAL_GBUFFER 0
#define MGFX_MESH_WRITE_VELOCITY 1
#if MGFX_TEMPORAL_DEPTH_MODE == 1
vec4 outVelocity;
#else
vec2 outVelocity; float outExpectedPreviousDepth;
#endif
''' + producer + r'''
static bool near(float a,float b) { return std::abs(a-b)<1e-5f; }
static void run(bool expected) {
    writeNormalGBuffer(vec3(0.f),0.f);
#if MGFX_TEMPORAL_DEPTH_MODE == 1
    if (expected) assert(near(outVelocity.x,0.1f) && near(outVelocity.z,0.3f) && outVelocity.w==1.f);
    else assert(outVelocity==vec4(0.f));
#else
    if (expected) assert(near(outVelocity.x,0.1f) && near(outExpectedPreviousDepth,0.3f));
    else assert(outVelocity==vec2(0.f) && outExpectedPreviousDepth==MGFX_TEMPORAL_INVALID_EXPECTED_DEPTH);
#endif
}
int main() {
    pc.featureFlags=2048u; pc.shadowCascadeIdx=MGFX_TEMPORAL_INSTANCE_INDEX_BIT | 4u;
    vClipPos=vec4(0.4f,0.2f,0.5f,1.f); vPrevClipPos=vec4(0.2f,0.2f,0.3f,1.f);
    run(true);
    pc.featureFlags=0; run(false); pc.featureFlags=2048u;
    vPrevClipPos.w=-1.f; run(false); vPrevClipPos.w=1.f;
    vPrevClipPos.z=1.f; run(false); vPrevClipPos.z=-0.1f; run(false);
    vPrevClipPos.z=std::numeric_limits<float>::quiet_NaN(); run(false);
    vPrevClipPos.z=0.3f; vClipPos.x=std::numeric_limits<float>::infinity(); run(false);
}
'''
source.write_text(program)
glm_include = os.environ.get('MGFX_TEST_GLM_INCLUDE', str(root / 'build/mgfx-launcher/_deps/glm-src'))
glm_args = [part for path in glm_include.split(';') if path for part in ('-isystem', path)]
for mode in (1, 2):
    subprocess.run(['c++', '-std=c++20', '-Wall', '-Wextra', '-Werror', '-pedantic',
                    '-Wno-unused-parameter', f'-DMGFX_TEMPORAL_DEPTH_MODE={mode}',
                    '-I', str(root / 'mGFX/include'), *glm_args, str(source), '-o', str(binary)],
                   env=env, check=True)
    subprocess.run([str(binary)], env=env, check=True)
