"""Qualify scene-SSCS retirement at real publication and descriptor boundaries."""
from pathlib import Path
import os
import re
import shlex
import subprocess

from test_island_water_switch_admission import block

root = Path(__file__).resolve().parents[2]
scene = (root / 'mGFX/src/ScenePass.cpp').read_text()
header = (root / 'mGFX/src/ScenePass.h').read_text()
view = (root / 'mGFX/src/ViewOrchestrator.cpp').read_text()
for name in ('mGFX/src/SSCSPass.h', 'mGFX/src/SSCSPass.cpp', 'mGFX/shaders/sscs.comp'):
    if (root / name).exists():
        raise AssertionError(f'dormant owner/build input remains: {name}')
for name in ('mGFX/src/ScenePass.cpp', 'mGFX/src/ScenePass.h', 'mGFX/src/ViewOrchestrator.cpp',
             'mGFX/src/FrameOrchestrator.cpp', 'mGFX/include/mgfx/FrameViewContext.h',
             'mGFX/include/mgfx/SceneOptionalPassPolicy.h', 'mGFX/include/mgfx/RenderOwnershipDrift.h',
             'mGFX/src/Engine.cpp', 'mGFX/CMakeLists.txt'):
    source = (root / name).read_text()
    if any(word in source for word in ('SSCSPass', 'sscsMask', 'm_sscsPass', 'nameSSCS',
                                       'scene.contactShadows', 'drift.contactShadows')):
        raise AssertionError(f'retired scene ownership remains in {name}')
post = (root / 'mGFX/shaders/post.frag').read_text()
if '#include "lib/postfx_sscs.glsl"' not in post or not re.search(
        r'float\s+sscs\s*=\s*\(kAnyProceduralPostBitmask\s*&&\s*enable_contactShadows\)\s*'
        r'\?\s*computeSSCS\(sceneUV,\s*centerDepth\)\s*:\s*1\.0\s*;', post):
    raise AssertionError('active post contact-shadow invocation was removed or disconnected')
if not re.search(r'\bhdr\s*\*\s*ao\s*\*\s*sscs\b', post):
    raise AssertionError('active post contact shadows no longer affect composed radiance')
mesh = (root / 'mGFX/shaders/mesh.frag').read_text()
if not re.search(r'layout\(set\s*=\s*0,\s*binding\s*=\s*12\)\s*uniform\s+sampler2D\s+inContactShadowMask', mesh):
    raise AssertionError('mesh contact-mask descriptor ABI changed')

# Compile the production candidate, commit, shape and retirement methods intact.
methods = '\n'.join(block(scene, marker) for marker in (
    'ScenePass::ExtentResourcesCandidate ScenePass::prepareExtentResources(',
    'void ScenePass::commitExtentResources(', 'void ScenePass::collectRetiredExtentResources(',
    'bool ScenePass::canRetireExtentGeneration()', 'bool ScenePass::extentResourcesMatch(',
))
candidate = block(header, '    struct ExtentResourcesCandidate') + ';'
start = view.index('        VkDescriptorImageInfo contactMask{};')
end = view.index('        // Fragment shading rate', start)
mask = view[start:end]
start = view.index('        w[11].dstSet')
end = view.index('        VkDescriptorBufferInfo temporalRigidBI', start)
write = view[start:end]

program = r'''
#include "mgfx/SceneTargetShape.h"
#include "mgfx/SubmissionRetirementQueue.h"
#include "mgfx/RenderOwnershipDrift.h"
#include "mgfx/pbr/RenderSchema.h"
#include <iostream>
#include <memory>
#include <stdexcept>
using namespace mgfx;
static_assert(pbr::kContactShadowsBinding == 12);
void check(bool okay,const char* why) { if(!okay)throw std::runtime_error(why); }
struct HZBPass {
    inline static bool fail=false;
    inline static int alive=0;
    SceneTargetShape shape{};
    explicit HZBPass(void*) { ++alive; }
    ~HZBPass(){--alive;}
    void prepare(const SceneTargetShape& next,std::uint32_t frames) {
        check(frames==2,"wrong frame capacity"); shape=next;
        if(fail)throw std::runtime_error("controlled preparation refusal");
    }
    const SceneTargetShape& targetShape()const{return shape;}
    unsigned width(unsigned v)const{return shape.storageExtent(v).width;}
    unsigned height(unsigned v)const{return shape.storageExtent(v).height;}
};
struct Stub { VkImageView view()const{return reinterpret_cast<VkImageView>(2);} };
struct Shadow {
    Stub stub;
    VkSampler sampler()const{return reinterpret_cast<VkSampler>(1);}
    Stub* atlasStub(){return &stub;}
};
struct Engine {
    struct Config { unsigned framesInFlight=2; } cfg;
    const Config& config()const{return cfg;}
    Shadow shadow; Shadow* m_shadowPass=&shadow;
};
namespace mgfx {
struct ScenePass {
''' + candidate + r'''
    Engine* m_engine=nullptr; void* m_ctx=nullptr;
    std::unique_ptr<HZBPass> m_hzbPass;
    SceneTargetShape m_targetShape{}; std::uint64_t m_targetGeneration=0;
    SubmissionRetirementQueue<ExtentResourcesCandidate> m_retiredExtentGenerations;
    ExtentResourcesCandidate prepareExtentResources(const SceneTargetShape&)const;
    void commitExtentResources(ExtentResourcesCandidate&&,std::uint64_t,std::uint64_t=0)noexcept;
    void collectRetiredExtentResources(std::uint64_t)noexcept;
    bool canRetireExtentGeneration()const noexcept;
    bool extentResourcesMatch(const SceneTargetShape&)const noexcept;
};
''' + methods + r'''
}
struct ViewFixture {
    Engine* m_engine; VkWriteDescriptorSet w[12]{};
    VkDescriptorSet viewSet(unsigned f,unsigned v)const {
        return reinterpret_cast<VkDescriptorSet>(std::uintptr_t(10+f*2+v));
    }
    void verify(unsigned frameIdx,unsigned viewSlot) {
''' + mask + write + r'''
        check(w[11].dstSet==viewSet(frameIdx,viewSlot),"foreign descriptor slot");
        check(w[11].dstBinding==12 && w[11].descriptorCount==1 &&
              w[11].descriptorType==VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,"descriptor ABI changed");
        check(w[11].pImageInfo==&contactMask && contactMask.sampler==m_engine->m_shadowPass->sampler() &&
              contactMask.imageView==m_engine->m_shadowPass->atlasStub()->view() &&
              contactMask.imageLayout==VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,"mask is not the identity resource");
    }
};
int main()try {
    Engine engine;
    {
        ScenePass pass;pass.m_engine=&engine;
        pass.m_retiredExtentGenerations.configureCapacity(1);
        SceneTargetShape a{};a.viewCount=2;a.viewExtents[0]={1280,720};a.viewExtents[1]={800,600};
        check(pass.canRetireExtentGeneration(),"initial publication rejected");
        pass.commitExtentResources(pass.prepareExtentResources(a),1);
        check(HZBPass::alive==1 && pass.extentResourcesMatch(a),"initial shape not published");
        auto* accepted=pass.m_hzbPass.get();
        auto b=a;b.viewExtents[1]={1000,700};
        HZBPass::fail=true;bool refused=false;
        try{auto candidate=pass.prepareExtentResources(b);}catch(const std::runtime_error&){refused=true;}
        HZBPass::fail=false;
        check(refused && HZBPass::alive==1 && pass.m_hzbPass.get()==accepted &&
              pass.m_targetGeneration==1 && pass.extentResourcesMatch(a),"failed candidate damaged live generation");
        refused=false;try{auto candidate=pass.prepareExtentResources({});}catch(const std::invalid_argument&){refused=true;}
        check(refused && HZBPass::alive==1,"invalid shape allocated a candidate");
        auto candidate=pass.prepareExtentResources(b);
        check(pass.m_hzbPass.get()==accepted && pass.extentResourcesMatch(a),"preparation published early");
        pass.commitExtentResources(std::move(candidate),2,10);
        check(HZBPass::alive==2 && pass.extentResourcesMatch(b) && !pass.extentResourcesMatch(a) &&
              pass.m_targetGeneration==2 && !pass.canRetireExtentGeneration(),"replacement or bounded overlap incorrect");
        pass.collectRetiredExtentResources(9);
        check(HZBPass::alive==2 && !pass.canRetireExtentGeneration(),"retired resource destroyed before last reader");
        pass.collectRetiredExtentResources(10);
        check(HZBPass::alive==1 && pass.canRetireExtentGeneration() && pass.extentResourcesMatch(b),"completed resource not retired");
    }
    check(HZBPass::alive==0,"HZB owner leaked");
    ViewFixture view{&engine};for(unsigned f=0;f<3;++f)for(unsigned v=0;v<2;++v)view.verify(f,v);
    for(bool fog:{false,true})for(bool shadows:{false,true}) {
        RenderQuality q{};q.clusteredVolumetricFogEnabled=fog;q.shadowsEnabled=shadows;
        const RenderOwnershipSnapshot owned{resolvePostProcessOwnership(q),resolveSceneOptionalPassPlan(q),
            resolveEnvironmentIblPlan(q),true,resolvePresentationAttachmentPlan(q),resolveShadowOwnershipPlan(q)};
        q.contactShadowsEnabled=!q.contactShadowsEnabled;
        check(!resolveRenderOwnershipDrift(q,owned).any(),"post-only contact control acquired scene ownership");
        check(resolveSceneOptionalPassPlan(q).clusteredVolumetricFog==fog,"fog capacity changed");
    }
    std::cout<<"Scene SSCS retirement: actual HZB publication/retirement, neutral descriptor and post-only ownership passed\n";
    return 0;
}catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
'''
output = root / '.work/scene-sscs-retirement'
output.mkdir(parents=True, exist_ok=True)
compiler = shlex.split(os.environ.get('CXX', 'c++'))
glm = os.environ.get('MGFX_TEST_GLM_INCLUDE', str(root / 'build/mgfx-launcher/_deps/glm-src'))
flags = ['-std=c++23', '-O0', '-DGLM_ENABLE_EXPERIMENTAL', '-DGLM_FORCE_DEPTH_ZERO_TO_ONE',
         '-I', str(root / 'mGFX/include'), '-I', glm]
if native := os.environ.get('MGFX_TEST_VULKAN_INCLUDE'):
    flags += ['-I', native]
binary = output / 'scene-contract'
subprocess.run(compiler + flags + ['-x', 'c++', '-', '-o', str(binary)],
               input=program, text=True, cwd=root, check=True)
subprocess.run([str(binary)], cwd=root, check=True)
print('Retired-owner/build checks and actual post invocation/descriptor ABI wiring passed')
