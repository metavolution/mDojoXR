"""Host-check water vertex ABI, real recipe selection, and admission gates."""
from pathlib import Path
import os
import subprocess
import sys

sys.dont_write_bytecode = True
from test_island_water_switch_admission import block

root = Path(__file__).resolve().parents[2]
work = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else root / "build-slice-checks/water-vertex-lane"
if not work.is_relative_to(root):
    raise ValueError("fixture output must remain in the project")
work.mkdir(parents=True, exist_ok=True)
mesh = (root / "mGFX/src/MeshPass.cpp").read_text()
queue = (root / "mGFX/src/DrawQueue.cpp").read_text()
vkmesh = (root / "mGFX/src/vk/Mesh.cpp").read_text()
admit = block(queue, "void DrawQueue::drawExternalVertexStream(")
trans = block(mesh, "void MeshPass::playbackTranslucentMainPass(")
select = block(mesh, "const vk::Pipeline* MeshPass::meshPipelineFor(")
reflection = block(mesh, "void MeshPass::playbackPlanarReflection(")
bind = block(mesh, "bool MeshPass::bindItemDrawState(")
engine = (root / "mGFX/src/Engine.cpp").read_text()
scene = (root / "mGFX/src/ScenePass.cpp").read_text()
prepare_reflection = block(engine, "void Engine::preparePlanarReflectionView(")
preflight_scene = block(scene, "ScenePass::PassPreflight ScenePass::preflightPasses(")
register_scene = block(scene, "FrameFogVolumeObservation ScenePass::registerPasses(")
record_scene = block(scene, "void ScenePass::recordScenePassImpl(")
assert 'm_presentationPathPlan.directForward()' in prepare_reflection
reflection_samples = 'const bool reflectionSceneSupported =' + prepare_reflection.split(
    'const bool reflectionSceneSupported =', 1)[1].split(';', 1)[0] + ';'
mixed_planar = 'const bool mixedPlanarReceiver =' + preflight_scene.split(
    'const bool mixedPlanarReceiver =', 1)[1].split(';', 1)[0] + ';'
assert '((plan.hasPlanarReflectionConsumers || plan.hasSurfaceOnlyPlanarConsumers) && !mixedPlanarReceiver)' in preflight_scene
assert 'view.viewSet == VK_NULL_HANDLE || view.translucentViewSet == VK_NULL_HANDLE' in prepare_reflection
assert 'plan.hasSurfaceOnlyPlanarConsumers' in prepare_reflection
assert '(plan.refractionEnabled && plan.hasPlanarReflectionConsumers)' in prepare_reflection
assert 'view.resources.planarReflection = reflection;' in prepare_reflection
assert 'imageView(frame.frameIndex, view.resourceViewSlot)' in prepare_reflection
assert 'fuseTranslucentIntoEarlyOpaque &&' in register_scene
assert 'earlyPass.read(view.resources.planarReflection,' in register_scene
assert 'translucentPass.read(view.resources.planarReflection,' in register_scene
assert record_scene.count('view.resources.planarReflection != vk::kInvalidResourceID') == 2

assert 'waterVertex && (!translucent || !m_meshPass ||' in admit
assert 'waterVertexPipelineAvailable(' in admit and 'item.waterVertex = waterVertex;' in admit
assert 'firstExecClass, first.waterVertex' in trans
assert 'candidate.waterVertex != first.waterVertex' in trans
assert 'return m_waterVertexPipelines[slot].get();' in select
assert select.index('if (waterVertex)') < select.index('if (pass == MeshSurfacePass::OpaqueImplicitGBuffer)')
assert 'm_reflectionFallbackPipelines[compact ? 1u : 0u]' in reflection
assert 'it.waterVertex' in reflection and 'MaterialExecutionClass::DigitalPanel' in reflection
assert 'kFeatureFlagPlanarReflection |' in reflection and 'pbr::kFeatureFlagRefraction' in reflection
assert 'admittedSceneReadFlags(it.translucent, extraFeatureFlags)' in bind
assert 'requiresOpaqueSceneSample(' in trans and 'kFeatureFlagWaterSurfaceOnly' in trans
assert 'candidate.usesRefraction != first.usesRefraction' in trans
create = block(mesh, 'vk::Pipeline::CreateInfo makeMeshPipelineCreateInfo(')
scene_read_flags = block(mesh, '[[nodiscard]] constexpr std::uint32_t admittedSceneReadFlags(')
available = block(mesh, 'bool MeshPass::waterVertexPipelineAvailable(')
vertex = block(vkmesh, 'VertexInputDescription vertexInputDescription()')
water = block(vkmesh, 'VertexInputDescription waterVertexInputDescription()')
program = r'''
#include "mgfx/Engine.h"
#include "mgfx/MeshShaderRecipe.h"
#include "mgfx/vk/Mesh.h"
#include "mgfx/vk/Pipeline.h"
#include "mgfx/vk/ShaderVariant.h"
#include "../src/TemporalDepthFormats.h"
#include <algorithm>
#include <array>
#include <cassert>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>
namespace mgfx::vk {
''' + vertex + "\n" + water + r'''
VertexInputDescription compactVertexInputDescription() { return {}; }
}
using namespace mgfx;
enum class MeshPipelineVariant : std::uint8_t {
    OpaqueSingleSided, OpaqueDoubleSided, TranslucentSingleSided, TranslucentDoubleSided,
};
''' + scene_read_flags + "\n" + create + r'''
namespace mgfx {
struct MeshPass {
    struct Config { bool waterVerticesEnabled = false, directOutput = false;
        std::optional<bool> writeNormalGBufferConstraint; } m_cfg;
    std::array<std::unique_ptr<int>, 8> m_waterVertexPipelines{};
    bool waterVertexPipelineAvailable(bool, bool) const noexcept;
};
}
''' + available + r'''
int main() {
    struct Targets { VkSampleCountFlagBits samples, translucentSamples; };
    struct View { Targets sceneTargets; };
    struct Path { CompositeRenderMode compositeRenderMode; };
    auto reflectionAdmitted = [](VkSampleCountFlagBits samples, VkSampleCountFlagBits translucent,
                                 CompositeRenderMode mode) {
        const View view{{samples, translucent}};
        const Path m_presentationPathPlan{mode};
''' + reflection_samples + r'''
        return reflectionSceneSupported;
    };
    auto mixedAdmitted = [](bool m_singleSampleTranslucency, VkSampleCountFlagBits translucent) {
        const Targets targets{VK_SAMPLE_COUNT_4_BIT, translucent};
''' + mixed_planar + r'''
        return mixedPlanarReceiver;
    };
    assert(reflectionAdmitted(VK_SAMPLE_COUNT_1_BIT, VK_SAMPLE_COUNT_1_BIT, CompositeRenderMode::Uniform));
    assert(reflectionAdmitted(VK_SAMPLE_COUNT_4_BIT, VK_SAMPLE_COUNT_1_BIT, CompositeRenderMode::OpaqueMsaa));
    assert(!reflectionAdmitted(VK_SAMPLE_COUNT_4_BIT, VK_SAMPLE_COUNT_4_BIT, CompositeRenderMode::Uniform));
    assert(!reflectionAdmitted(VK_SAMPLE_COUNT_4_BIT, VK_SAMPLE_COUNT_1_BIT, CompositeRenderMode::Uniform));
    assert(!reflectionAdmitted(VK_SAMPLE_COUNT_1_BIT, VK_SAMPLE_COUNT_4_BIT, CompositeRenderMode::Uniform));
    assert(mixedAdmitted(true, VK_SAMPLE_COUNT_1_BIT));
    assert(!mixedAdmitted(false, VK_SAMPLE_COUNT_1_BIT));
    assert(!mixedAdmitted(true, VK_SAMPLE_COUNT_4_BIT));
    const auto refract = pbr::kFeatureFlagRefraction;
    const auto planar = pbr::kFeatureFlagPlanarReflection;
    assert(admittedSceneReadFlags(false, refract | planar) == 0u);
    assert(admittedSceneReadFlags(true, 0u) == 0u);
    assert(admittedSceneReadFlags(true, 0u) == 0u);
    assert(admittedSceneReadFlags(true, refract) == refract);
    assert(admittedSceneReadFlags(true, planar) == planar);
    assert(admittedSceneReadFlags(true, planar | refract) == (planar | refract));
    VkSpecializationInfo spec{};
    auto water = makeMeshPipelineCreateInfo(VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_D32_SFLOAT,
        VK_NULL_HANDLE, VK_NULL_HANDLE, MeshPipelineVariant::TranslucentDoubleSided,
        true, false, Engine::MeshAmbientProbe::Stable, spec, false, true,
        VK_NULL_HANDLE, VK_SAMPLE_COUNT_1_BIT, false, false, true, false, true, true);
    assert(water.vertexInput.bindings[0].stride == 48);
    assert(water.vertexInput.bindings[1].stride == sizeof(vk::InstanceData));
    bool coverage = false, color = false;
    for (const auto& a : water.vertexInput.attributes) {
        if (a.location == 2) coverage = a.format == VK_FORMAT_R32G32_SFLOAT && a.offset == 36;
        if (a.location == 3) color = a.format == VK_FORMAT_R32_UINT && a.offset == 44;
        assert(a.location != 4 && a.location != 11 && a.location != 12);
    }
    assert(coverage && color && water.alphaBlend && water.depthTest && !water.depthWrite);
    assert(water.cullMode == VK_CULL_MODE_NONE);
    assert(water.vertexShaderPath == "shaders/mesh.vert.MGFX_MESH_STABLE_BASE_1.MGFX_WATER_COMPACT_1.spv");
    assert(water.fragmentShaderPath.find("MGFX_MESH_ALPHA_MASK_1") != std::string::npos);
    auto direct = makeMeshPipelineCreateInfo(VK_FORMAT_B8G8R8A8_SRGB, VK_FORMAT_D32_SFLOAT,
        VK_NULL_HANDLE, VK_NULL_HANDLE, MeshPipelineVariant::TranslucentSingleSided,
        false, false, Engine::MeshAmbientProbe::Stable, spec, true, false,
        VK_NULL_HANDLE, VK_SAMPLE_COUNT_1_BIT, true, false, false, false, false, true);
    assert(direct.vertexShaderPath == "shaders/mesh.vert.MGFX_MESH_STABLE_BASE_1.MGFX_MESH_WRITE_VELOCITY_0.MGFX_WATER_COMPACT_1.spv");
    assert(direct.fragmentShaderPath.find("MGFX_MESH_DIRECT_OUTPUT_1") != std::string::npos);
    assert(direct.additionalColorFormats.empty());
    auto reflectionFallback = makeMeshPipelineCreateInfo(VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_D32_SFLOAT,
        VK_NULL_HANDLE, VK_NULL_HANDLE, MeshPipelineVariant::OpaqueDoubleSided,
        false, false, Engine::MeshAmbientProbe::Stable, spec, false, false,
        VK_NULL_HANDLE, VK_SAMPLE_COUNT_1_BIT, false, false, false, false, false, false, false, true);
    assert(reflectionFallback.cullMode == VK_CULL_MODE_NONE);
    assert(reflectionFallback.fragmentShaderPath.find("MGFX_MESH_REFLECTION_FRAGMENT_CLIP_1") != std::string::npos);
    assert(reflectionFallback.vertexShaderPath.find("MGFX_MESH_REFLECTION_CLIP_1") == std::string::npos);
    auto reflectionFast = makeMeshPipelineCreateInfo(VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_D32_SFLOAT,
        VK_NULL_HANDLE, VK_NULL_HANDLE, MeshPipelineVariant::OpaqueSingleSided,
        false, true, Engine::MeshAmbientProbe::Stable, spec, false, false,
        VK_NULL_HANDLE, VK_SAMPLE_COUNT_1_BIT, false, false, false, false, false, false, true, false);
    assert(reflectionFast.cullMode == VK_CULL_MODE_FRONT_BIT);
    assert(reflectionFast.vertexShaderPath.find("mesh_compact.vert") != std::string::npos);
    assert(reflectionFast.vertexShaderPath.find("MGFX_MESH_REFLECTION_CLIP_1") != std::string::npos);
    MeshPass pass;
    assert(!pass.waterVertexPipelineAvailable(false, false));
    pass.m_cfg.waterVerticesEnabled = true;
    pass.m_cfg.writeNormalGBufferConstraint = true;
    assert(!pass.waterVertexPipelineAvailable(true, true));
    pass.m_waterVertexPipelines[7] = std::make_unique<int>(1);
    assert(pass.waterVertexPipelineAvailable(true, true));
    assert(!pass.waterVertexPipelineAvailable(false, true));
    pass.m_cfg.writeNormalGBufferConstraint = std::nullopt;
    assert(!pass.waterVertexPipelineAvailable(true, true));
    pass.m_waterVertexPipelines[3] = std::make_unique<int>(1);
    assert(pass.waterVertexPipelineAvailable(true, true));
    std::puts("Water vertex lane: checks passed");
}
'''
cpp = work / "water_vertex_lane.cpp"
cpp.write_text(program)
binary = work / "water_vertex_lane"
glm = os.environ.get("MGFX_TEST_GLM_INCLUDE", str(root / "build/mgfx-core-system/_deps/glm-src"))
glm_args = [part for path in glm.split(";") if path for part in ("-isystem", path)]
subprocess.run(["c++", "-std=c++23", "-O0", "-UNDEBUG", "-Wall", "-Wextra", "-Werror",
                "-I", str(root / "mGFX/include"), *glm_args, str(cpp), "-o", str(binary)],
               cwd=root, env=dict(os.environ, TMPDIR=str(work)), check=True, timeout=30)
subprocess.run([str(binary)], cwd=root, check=True, timeout=5)
