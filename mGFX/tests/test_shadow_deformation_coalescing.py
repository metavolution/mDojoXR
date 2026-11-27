"""Exercise live indexed shadow playback with host-only native command sinks."""
from pathlib import Path
import os
import shlex
import subprocess

from test_island_water_switch_admission import block

root = Path(__file__).resolve().parents[2]
mesh = (root / 'mGFX/src/MeshPass.cpp').read_text()
shadow = (root / 'mGFX/src/ShadowPass.cpp').read_text()
helpers = '\n'.join(block(mesh, marker) for marker in (
    'bool sameVec4Exact(', 'bool sameMat4Exact(',
    'bool canShareDirectInstanceRun(', 'bool shouldSkipOuterCascadeSmallCaster('))
recorder = block(mesh, 'void MeshPass::recordIndexedDraws(')
playback = block(shadow, 'void ShadowPass::playbackShadowPass(')
program = r'''
#include "mgfx/FrameDrawIndex.h"
#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <span>
#include <stdexcept>
#include <vector>
using namespace mgfx;
using Item = Drawable::Item;
namespace mgfx::vk {
class Pipeline {
public:
    void bind(VkCommandBuffer) const {}
    VkPipelineLayout layout() const { return VK_NULL_HANDLE; }
};
}
extern "C" VKAPI_ATTR void VKAPI_CALL vkCmdBindDescriptorSets(
    VkCommandBuffer, VkPipelineBindPoint, VkPipelineLayout, uint32_t, uint32_t,
    const VkDescriptorSet*, uint32_t, const uint32_t*) {}
''' + helpers + r'''
namespace mgfx {
struct Run {
    uint32_t first, count, flags, matrixIdx, matrixSpace;
    float extra;
    MaterialHandle material;
    bool indirect, bindMaterial;
};
class MeshPass {
public:
    struct DrawBindingState { VkDescriptorSet viewSet = VK_NULL_HANDLE; };
    enum class MaterialBinding { None, Descriptor };
    std::vector<Run> runs;
    Item bound{};
    uint32_t boundMatrixIdx = 0, boundMatrixSpace = 0;
    bool boundMaterial = false;
    bool bindItemDrawState(VkCommandBuffer, const Item& it, VkPipelineLayout,
            MaterialBinding material, uint32_t matrixIdx, uint32_t matrixSpace,
            uint32_t, MaterialLibrary*, DrawBindingState&, bool) {
        bound = it; boundMatrixIdx = matrixIdx; boundMatrixSpace = matrixSpace;
        boundMaterial = material == MaterialBinding::Descriptor; return true;
    }
    void recordDrawIndexed(VkCommandBuffer, uint32_t, uint32_t count,
            uint32_t, int32_t, uint32_t first) {
        runs.push_back({first, count, bound.featureFlags, boundMatrixIdx,
            boundMatrixSpace, bound.extraData.x, bound.material, false, boundMaterial});
    }
    void recordItemDrawWithState(VkCommandBuffer cmd, const Item& it, VkPipelineLayout layout,
            MaterialBinding material, uint32_t matrixIdx, uint32_t matrixSpace,
            uint32_t extra, MaterialLibrary* lib, DrawBindingState& state,
            bool temporal, VkBuffer, VkDeviceSize) {
        bindItemDrawState(cmd, it, layout, material, matrixIdx, matrixSpace,
                          extra, lib, state, temporal);
        if (it.isIndirect) {
            runs.push_back({it.firstInstance, it.instanceCount, it.featureFlags,
                matrixIdx, matrixSpace, it.extraData.x, it.material, true, boundMaterial});
        } else {
            recordDrawIndexed(cmd, it.indexCount, it.instanceCount, it.firstIndex, 0, it.firstInstance);
        }
    }
    void recordIndexedDraws(VkCommandBuffer, std::span<const Item>,
        std::span<const FrameDrawIndex::ItemIndex>, VkPipelineLayout, bool,
        uint32_t, uint32_t, uint32_t, MaterialLibrary*, VkBuffer, VkDeviceSize,
        const math::vec4*, const vk::Pipeline*, VkDescriptorSet, DrawBindingState*);
};
''' + recorder + r'''
class ShadowPass {
public:
    struct DrawBucketSource { MeshPass* meshPass; std::span<const Item> items; MaterialLibrary* materials; };
    struct ShadowPipelineChoice { const vk::Pipeline* pipeline; bool bindMaterial; };
    vk::Pipeline pipeline;
    bool m_cascadeLightMatricesValid = true;
    std::array<std::array<math::vec4, 6>, pbr::kNumShadowCascades> m_cascadeFrustumPlanes{};
    std::array<std::array<math::vec4, 6>, pbr::kMaxShadowedLights> m_shadowedLightFrustumPlanes{};
    uint32_t m_shadowedLightCount = 1;
    ShadowPipelineChoice shadowPipelineFor(bool, bool alpha, bool) const { return {&pipeline, alpha}; }
    void playbackShadowPass(VkCommandBuffer, VkDescriptorSet, const FrameDrawIndex&,
        uint32_t, uint32_t, const DrawBucketSource&, void*);
};
''' + playback + r'''
} // namespace mgfx
void check(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
Item makeItem(uint32_t first, float x = 1.0f) {
    Item it{};
    it.mesh = reinterpret_cast<const vk::Mesh*>(uintptr_t{1});
    it.instanceBuf = reinterpret_cast<VkBuffer>(uintptr_t{2});
    it.firstInstance = first; it.instanceCount = 1; it.indexCount = 3;
    it.bounds.center = math::vec3(x, 0, 0); it.bounds.radius = 0.5f;
    return it;
}
std::vector<Run> playbackItems(std::vector<Item> items, uint32_t matrixIdx = 0,
                               uint32_t matrixSpace = pbr::kShadowMatrixSpaceCascade) {
    FrameDrawIndex index(16, 16);
    index.rebuild(items, 16);
    ShadowPass shadow;
    auto planes = std::array<math::vec4, 6>{};
    planes[0] = math::vec4(1, 0, 0, 0);
    for (unsigned i = 1; i != 6; ++i) planes[i] = math::vec4(0, 0, 0, 1);
    shadow.m_cascadeFrustumPlanes[matrixIdx] = planes;
    shadow.m_shadowedLightFrustumPlanes[0] = planes;
    MeshPass mesh;
    ShadowPass::DrawBucketSource source{&mesh, items, nullptr};
    shadow.playbackShadowPass(VK_NULL_HANDLE, VK_NULL_HANDLE, index, matrixIdx,
                              matrixSpace, source, nullptr);
    return mesh.runs;
}
int main() {
    auto a = makeItem(4), b = makeItem(6);
    a.instanceCount=2; b.instanceCount=3;
    auto runs = playbackItems({a,b});
    check(runs.size()==1 && runs[0].first==4 && runs[0].count==5,
          "adjacent visible instance ranges must merge exactly");
    a=makeItem(4); b=makeItem(5); b.extraData.x = 3.0f;
    runs = playbackItems({a,b});
    check(runs.size()==2 && runs[0].extra==0 && runs[1].extra==3,
          "different deformation push constants must split the run");
    b = makeItem(5); b.featureFlags = pbr::kFeatureFlagWindSway;
    runs = playbackItems({a,b});
    check(runs.size()==2 && runs[1].flags==pbr::kFeatureFlagWindSway,
          "different wind flags must retain their own draw state");
    b = makeItem(5, -3); auto c = makeItem(6);
    runs = playbackItems({a,b,c});
    check(runs.size()==2 && runs[0].first==4 && runs[0].count==1 &&
          runs[1].first==6 && runs[1].count==1,
          "an invisible middle caster must not enter a merged range");
    b = makeItem(5); b.alphaTestedShadow=true; a.alphaTestedShadow=true;
    a.material=1; b.material=2;
    runs=playbackItems({a,b});
    check(runs.size()==2 && runs[0].bindMaterial && runs[1].bindMaterial &&
          runs[0].material!=runs[1].material,
          "alpha-tested shadow casters must retain material bindings");
    a=makeItem(4); b=makeItem(5); b.isIndirect=true;
    runs=playbackItems({a,b});
    check(runs.size()==2 && !runs[0].indirect && runs[1].indirect,
          "external indirect commands must remain separate");
    b=makeItem(5); b.viewMask=kDrawViewMain;
    a.viewMask=kDrawViewShadow;
    runs=playbackItems({a,b});
    check(runs.size()==1 && runs[0].first==4, "shadow mask must be independent of main mask");
    a=makeItem(4); b=makeItem(5); b.temporalRigidPredecessorValid=true;
    runs=playbackItems({a,b});
    check(runs.size()==2, "unproven predecessor spans must not merge");
    a=makeItem(4); b=makeItem(5); b.groupModel[3].x=0.25f;
    runs=playbackItems({a,b});
    check(runs.size()==2, "distinct model push constants must split the run");
    a=makeItem(4); b=makeItem(5);
    a.featureFlags=pbr::kFeatureFlagWindSway; b.featureFlags=a.featureFlags;
    a.bounds.radius=1.0f; b.bounds.radius=0.5f;
    runs=playbackItems({a,b}, 1);
    check(runs.size()==1 && runs[0].first==4 && runs[0].count==1 &&
          runs[0].matrixIdx==1 && runs[0].matrixSpace==pbr::kShadowMatrixSpaceCascade,
          "outer-cascade small-caster culling must apply to each candidate");
    a=makeItem(4); b=makeItem(5);
    runs=playbackItems({a,b}, 0, pbr::kShadowMatrixSpaceAtlas);
    check(runs.size()==1 && runs[0].count==2 &&
          runs[0].matrixSpace==pbr::kShadowMatrixSpaceAtlas,
          "atlas matrix selection must reach merged shadow draws");
    a=makeItem(std::numeric_limits<uint32_t>::max()); b=makeItem(0);
    check(!canShareDirectInstanceRun(a,b,false,1), "instance range must not wrap");
    std::cout << "indexed shadow playback contract passed\n";
}
'''

output = root / '.work/shadow-deformation-coalescing'
output.mkdir(parents=True, exist_ok=True)
generated = output / 'contract.cpp'
binary = output / 'contract'
generated.write_text(program)
compiler = shlex.split(os.environ.get('CXX', 'c++'))
glm_candidates = (root / 'build/mgfx-core-system/_deps/glm-src',
                  root / 'mGFX/build/_deps/glm-src')
glm = os.environ.get('MGFX_TEST_GLM_INCLUDE') or str(
    next((path for path in glm_candidates if (path / 'glm/glm.hpp').exists()), glm_candidates[0]))
args = ['-std=c++23', '-O0', '-UNDEBUG', '-DGLM_ENABLE_EXPERIMENTAL',
        '-Wall', '-Wextra', '-Werror', '-I', str(root / 'mGFX/include'), '-I', glm]
if native := os.environ.get('MGFX_TEST_VULKAN_INCLUDE'):
    args += ['-I', native]
subprocess.run(compiler + args + [str(generated), '-o', str(binary)], cwd=root, check=True, timeout=45)
subprocess.run([str(binary)], cwd=root, check=True, timeout=15)
