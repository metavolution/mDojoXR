"""Host exercise of the production HZB owner with bounded native doubles.

Runs without a GPU or shaders. The real declaration, methods, key and mip
planner are compiled together; only Vulkan, Image, and Pipeline are doubled.
"""
from pathlib import Path
import os
import resource
import subprocess

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / "build-slice-checks/hzb-view-capacity"

STUB = r'''
#include <vulkan/vulkan.h>
#include "mgfx/PresentationResourceKey.h"
#include "mgfx/CommittedShaderArtifacts.h"
#include <algorithm>
#include <bit>
#include <array>
#include <cassert>
#include <cstdio>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
// PLANNER
namespace sink {
std::uintptr_t next=1;
template<class T> T handle() { return reinterpret_cast<T>(next++); }
template<class T> std::uintptr_t id(T v) { return reinterpret_cast<std::uintptr_t>(v); }
struct Info { unsigned w,h,mips; bool primed=false; };
std::map<VkImage, Info> images;
std::map<VkImageView, std::pair<VkImage,unsigned>> views;
std::set<VkDescriptorPool> pools;
std::map<std::pair<VkDescriptorSet,unsigned>,VkImageView> descriptors;
std::vector<VkImageMemoryBarrier2> barriers;
std::vector<std::pair<unsigned,unsigned>> groups;
std::vector<std::string> pipelinePaths;
int failKind=0, failAfter=0, allocations=0, writes=0, commands=0;
bool fail(int kind) { return failKind==kind && --failAfter==0; }
}
#define VK_CHECK(x) do { if ((x)!=VK_SUCCESS) throw std::runtime_error("injected Vulkan failure"); } while(false)
extern "C" {
VKAPI_ATTR VkResult VKAPI_CALL vkCreateImageView(VkDevice, const VkImageViewCreateInfo* i, const VkAllocationCallbacks*, VkImageView* out) {
    ++sink::allocations; if (sink::fail(2)) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    assert(sink::images.contains(i->image)); assert(i->subresourceRange.baseMipLevel < sink::images.at(i->image).mips);
    assert(i->subresourceRange.levelCount==1); *out=sink::handle<VkImageView>(); sink::views[*out]={i->image,i->subresourceRange.baseMipLevel}; return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL vkDestroyImageView(VkDevice, VkImageView v, const VkAllocationCallbacks*) { if (v) assert(sink::views.erase(v)==1); }
VKAPI_ATTR VkResult VKAPI_CALL vkCreateSampler(VkDevice, const VkSamplerCreateInfo*, const VkAllocationCallbacks*, VkSampler* out) { *out=sink::handle<VkSampler>(); return VK_SUCCESS; }
VKAPI_ATTR void VKAPI_CALL vkDestroySampler(VkDevice, VkSampler, const VkAllocationCallbacks*) {}
VKAPI_ATTR void VKAPI_CALL vkDestroyDescriptorSetLayout(VkDevice, VkDescriptorSetLayout, const VkAllocationCallbacks*) {}
VKAPI_ATTR VkResult VKAPI_CALL vkCreateDescriptorPool(VkDevice, const VkDescriptorPoolCreateInfo*, const VkAllocationCallbacks*, VkDescriptorPool* out) { ++sink::allocations; if(sink::fail(3)) return VK_ERROR_OUT_OF_DEVICE_MEMORY; *out=sink::handle<VkDescriptorPool>(); sink::pools.insert(*out); return VK_SUCCESS; }
VKAPI_ATTR void VKAPI_CALL vkDestroyDescriptorPool(VkDevice, VkDescriptorPool p, const VkAllocationCallbacks*) { assert(sink::pools.erase(p)==1); }
VKAPI_ATTR VkResult VKAPI_CALL vkAllocateDescriptorSets(VkDevice, const VkDescriptorSetAllocateInfo* i, VkDescriptorSet* out) { if(sink::fail(5)) return VK_ERROR_OUT_OF_DEVICE_MEMORY; for(unsigned n=0;n<i->descriptorSetCount;++n) out[n]=sink::handle<VkDescriptorSet>(); return VK_SUCCESS; }
VKAPI_ATTR void VKAPI_CALL vkUpdateDescriptorSets(VkDevice, uint32_t n, const VkWriteDescriptorSet* w, uint32_t, const VkCopyDescriptorSet*) { for(unsigned i=0;i<n;++i) { ++sink::writes; auto v=w[i].pImageInfo->imageView; assert(v); sink::descriptors[{w[i].dstSet,w[i].dstBinding}]=v; } }
VKAPI_ATTR void VKAPI_CALL vkCmdBindPipeline(VkCommandBuffer, VkPipelineBindPoint, VkPipeline) { ++sink::commands; }
VKAPI_ATTR void VKAPI_CALL vkCmdPipelineBarrier2(VkCommandBuffer, const VkDependencyInfo* d) { ++sink::commands; assert(d->imageMemoryBarrierCount==1); sink::barriers.push_back(*d->pImageMemoryBarriers); }
VKAPI_ATTR void VKAPI_CALL vkCmdBindDescriptorSets(VkCommandBuffer, VkPipelineBindPoint, VkPipelineLayout, uint32_t, uint32_t, const VkDescriptorSet*, uint32_t, const uint32_t*) { ++sink::commands; }
VKAPI_ATTR void VKAPI_CALL vkCmdPushConstants(VkCommandBuffer, VkPipelineLayout, VkShaderStageFlags, uint32_t, uint32_t, const void*) { ++sink::commands; }
VKAPI_ATTR void VKAPI_CALL vkCmdDispatch(VkCommandBuffer, uint32_t x,uint32_t y,uint32_t z) { ++sink::commands; assert(z==1); sink::groups.emplace_back(x,y); }
}
namespace mgfx {
namespace vk {
struct FrameContext {};
struct Device {
    VkPhysicalDeviceProperties props{};
    Device() { auto& l=props.limits; l.maxImageDimension2D=16384; l.maxComputeWorkGroupSize[0]=l.maxComputeWorkGroupSize[1]=1024; l.maxComputeWorkGroupInvocations=1024; l.maxComputeWorkGroupCount[0]=l.maxComputeWorkGroupCount[1]=65535; }
    VkDevice logical() const { return reinterpret_cast<VkDevice>(1); }
    const VkPhysicalDeviceProperties& properties() const { return props; }
};
struct Context { Device d; Device& device() { return d; } };
struct Image {
    struct CreateInfo { uint32_t width=0,height=0; VkFormat format{}; VkImageUsageFlags usage{}; uint32_t explicitMipLevels=0; };
    VkImage image{}; VkImageView full{};
    Image(Context&, const CreateInfo& i) { ++sink::allocations; if(sink::fail(1)) throw std::runtime_error("injected image failure"); image=sink::handle<VkImage>(); full=sink::handle<VkImageView>(); sink::images[image]={i.width,i.height,i.explicitMipLevels,false}; sink::views[full]={image,0}; }
    ~Image() { assert(sink::views.erase(full)==1); assert(sink::images.erase(image)==1); }
    void primeLayout(VkImageLayout layout) { assert(layout==VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL); sink::images.at(image).primed=true; }
    VkImage handle() const { return image; } VkImageView view() const { return full; }
};
struct DescriptorSetLayoutBuilder { DescriptorSetLayoutBuilder& addBinding(uint32_t,VkDescriptorType,VkShaderStageFlags) { return *this; } VkDescriptorSetLayout build(VkDevice) { return sink::handle<VkDescriptorSetLayout>(); } };
struct Pipeline {
    struct ComputeCreateInfo { std::string computeShaderPath; std::size_t pushConstantSize{}; VkShaderStageFlags pushConstantStages{}; std::vector<VkDescriptorSetLayout> setLayouts; const VkSpecializationInfo* computeSpecializationInfo{}; };
    Pipeline(Context&, const ComputeCreateInfo& info) { sink::pipelinePaths.push_back(info.computeShaderPath); if(sink::fail(4)) throw std::runtime_error("injected pipeline failure"); } VkPipeline handle() const { return reinterpret_cast<VkPipeline>(1); } VkPipelineLayout layout() const { return reinterpret_cast<VkPipelineLayout>(1); }
};
}
struct IRenderPass { virtual ~IRenderPass()=default; virtual void prepare()=0; virtual void execute(const vk::FrameContext&)=0; virtual void cleanup()=0; virtual void validate(std::vector<std::string>&) const=0; };
}
'''

HARNESS = r'''
using namespace mgfx;
template<class F> void rejected(F f) { bool threw=false; try { f(); } catch(const std::exception&) { threw=true; } assert(threw); }
void emptyArtifacts(const HZBPass& p) { const auto a=p.shaderArtifacts(); assert(a.pipelineCount==0 && a.paths.empty()); }
void committedArtifacts(const HZBPass& p) {
    const auto a=p.shaderArtifacts();
    assert(a.pipelineCount==1 && a.paths.size()==1 && a.paths.front()=="shaders/hzb_reduce.comp.spv");
    assert(!sink::pipelinePaths.empty() && a.paths.front()==sink::pipelinePaths.back());
}
void check(HZBPass& p, unsigned w, unsigned h, unsigned capacity) {
    committedArtifacts(p);
    const auto mips=pbr::computeHZBMipCount(w,h);
    assert(p.viewCapacity()==capacity && p.m_hzbImages.size()==4 && p.m_mipViews.size()==4 && p.m_descriptorSets.size()==4);
    std::set<VkImage> unique;
    for(unsigned f=0; f<2; ++f) for(unsigned v=0; v<2; ++v) {
        unsigned i=f*2+v; auto image=p.hzbImage(f,v); auto full=p.hzbView(f,v);
        assert(image && full && unique.insert(image).second && sink::views.at(full).first==image);
        const auto info=sink::images.at(image); assert(info.primed);
        assert(info.w==(v<capacity?w:1) && info.h==(v<capacity?h:1));
        assert(info.mips==(v<capacity?mips:1));
        assert(p.m_mipViews[i].size()==(v<capacity?mips:1));
        assert(p.m_descriptorSets[i].size()==mips);
        for(unsigned m=0;m<p.m_mipViews[i].size();++m) assert((sink::views.at(p.m_mipViews[i][m])==std::pair<VkImage,unsigned>{image,m}));
        for(unsigned m=(v<capacity?1u:0u);m<mips;++m) for(unsigned b=0;b<2;++b) {
            auto view=sink::descriptors.at({p.m_descriptorSets[i][m],b});
            assert(sink::views.contains(view) && sink::views.at(view).first==image);
            assert(sink::views.at(view).second==(v<capacity ? (b==0?m-1:m) : 0));
        }
    }
}
int main() {
    vk::Context ctx; const auto depth=sink::handle<VkImageView>(); const auto cmd=sink::handle<VkCommandBuffer>();
    for(unsigned bad: {0u,3u}) { HZBPass p(&ctx); emptyArtifacts(p); int allocations=sink::allocations; rejected([&]{p.prepare(127,65,2,bad);}); emptyArtifacts(p); assert(sink::allocations==allocations && sink::images.empty()); }
    for(int kind=1;kind<=5;++kind) {
        HZBPass p(&ctx); emptyArtifacts(p);
        sink::failKind=kind; sink::failAfter=kind<=2?2:1;
        rejected([&]{p.prepare(127,65,2,1);});
        emptyArtifacts(p); assert(sink::images.empty() && sink::views.empty() && sink::pools.empty());
        sink::failKind=0;
        p.prepare(127,65,2,1); check(p,127,65,1);
        p.cleanup(); emptyArtifacts(p);
        assert(sink::images.empty() && sink::views.empty() && sink::pools.empty());
    }
    {
        HZBPass p(&ctx); p.prepare(127,65,2,1); check(p,127,65,1);
        rejected([&]{p.prepare(127,65,2,1);});
        rejected([&]{p.prepare(0,65,2,1);});
        check(p,127,65,1);
        auto writes=sink::writes, commands=sink::commands;
        rejected([&]{p.validateDispatch({0,1},depth);}); rejected([&]{p.prepareDispatch({0,1},depth);});
        rejected([&]{p.execute(cmd,0,1,depth);}); rejected([&]{p.record(cmd,0,1,depth);}); rejected([&]{p.buildFromDepth(cmd,0,1,depth);}); rejected([&]{p.buildPhase1(cmd,0,1,depth);}); rejected([&]{p.buildPhase2(cmd,0,1,depth);});
        p.m_depthBindings[1].prepared=true; rejected([&]{p.execute(cmd,PresentationResourceKey{0,1});});
        assert(sink::writes==writes && sink::commands==commands);
        p.beginFrame(0); p.prepareDispatch({0,0},depth); assert(sink::writes==writes+2);
        rejected([&]{p.prepareDispatch({0,0},depth);});
        sink::groups.clear(); sink::barriers.clear(); p.execute(cmd,PresentationResourceKey{0,0});
        const unsigned n=pbr::computeHZBMipCount(127,65); assert(sink::groups.size()==n && sink::barriers.size()==n+1);
        assert(sink::barriers[0].image==p.hzbImage(0,0) && sink::barriers[0].subresourceRange.levelCount==n && sink::barriers[0].oldLayout==VK_IMAGE_LAYOUT_UNDEFINED && sink::barriers[0].newLayout==VK_IMAGE_LAYOUT_GENERAL && sink::barriers[0].dstStageMask==VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT && sink::barriers[0].dstAccessMask==VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        for(unsigned m=0;m<n;++m) { const auto plan=pbr::computeHZBMipDispatch(127,65,m); assert((sink::groups[m]==std::pair<unsigned,unsigned>{plan.groupsX,plan.groupsY})); const auto& b=sink::barriers[m+1]; assert(b.image==p.hzbImage(0,0) && b.subresourceRange.baseMipLevel==m && b.subresourceRange.levelCount==1 && b.oldLayout==VK_IMAGE_LAYOUT_GENERAL && b.newLayout==VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL && b.srcStageMask==VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT && b.dstStageMask==VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT && b.srcAccessMask==VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT && b.dstAccessMask==VK_ACCESS_2_SHADER_SAMPLED_READ_BIT); }
        writes=sink::writes; p.beginFrame(0); p.prepareDispatch({0,0},depth); assert(sink::writes==writes); p.beginFrame(0); p.prepareDispatch({0,0},sink::handle<VkImageView>()); assert(sink::writes==writes+2);
        p.beginFrame(1); p.prepareDispatch({1,0},depth); sink::groups.clear(); p.execute(cmd,PresentationResourceKey{1,0}); assert(sink::groups.size()==n);
        p.resize(31,9); check(p,31,9,1);
    }
    assert(sink::images.empty() && sink::views.empty() && sink::pools.empty());
    { HZBPass p(&ctx); p.prepare(127,65,2); check(p,127,65,2); p.prepareDispatch({1,1},depth); sink::groups.clear(); p.execute(cmd,PresentationResourceKey{1,1}); assert(sink::groups.size()==pbr::computeHZBMipCount(127,65)); p.resize(31,9); check(p,31,9,2); }
    assert(sink::images.empty() && sink::views.empty() && sink::pools.empty());
    { HZBPass p(&ctx); p.prepare(1,1,2,1); check(p,1,1,1); p.cleanup(); emptyArtifacts(p); p.cleanup(); emptyArtifacts(p); }
    assert(sink::images.empty() && sink::views.empty() && sink::pools.empty());
}
'''


def limit():
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    header = (ROOT / "mGFX/src/HZBPass.h").read_text()
    header = "\n".join(line for line in header.splitlines() if not line.startswith("#"))
    header = header.replace("private:", "public:")
    cpp = (ROOT / "mGFX/src/HZBPass.cpp").read_text()
    cpp = "\n".join(line for line in cpp.splitlines() if not line.startswith("#include"))
    planner = (ROOT / "mGFX/include/mgfx/pbr/HZBUniformPacker.h").read_text()
    planner = "\n".join(line for line in planner.splitlines() if not line.startswith("#"))
    math_stub = "namespace mgfx::math { struct vec2 { float x, y; constexpr vec2(float a, float b): x(a), y(b) {} }; }\n"
    source = STUB.replace("// PLANNER", math_stub + planner) + header + cpp + HARNESS
    env = os.environ.copy()
    env["TMPDIR"] = str(OUT)
    def run(code, expect_success, name):
        src, binary = OUT / (name + ".cpp"), OUT / name
        src.write_text(code)
        subprocess.run([os.environ.get("CXX", "c++"), "-std=c++23", "-Wall", "-Wextra", "-Werror", "-fsanitize=undefined", "-fno-sanitize-recover=all", "-I", str(ROOT / "mGFX/include"), str(src), "-o", str(binary)], cwd=ROOT, env=env, timeout=30, check=True)
        result = subprocess.run([str(binary)], cwd=ROOT, env=env, timeout=5, preexec_fn=limit, capture_output=True, text=True)
        if (result.returncode == 0) != expect_success:
            raise AssertionError(f"unexpected fixture result {result.returncode}: {result.stderr}")
        return result.stderr
    run(source, True, "baseline")
    if os.environ.get("MGFX_HZB_BASELINE_ONLY") != "1":
        dormant_width = "ici.width = active ? width : 1u;"
        assert source.count(dormant_width) == 1
        error = run(source.replace(dormant_width, "ici.width = width;"), False, "mutant")
        assert "info.w==" in error, error
        # A malicious cached seal must not bypass execute's dormant-lane guard.
        guard = 'if (key.viewSlot >= m_viewCapacity) {'
        assert source.count(guard) == 2
        head, tail = source.rsplit(guard, 1)
        error = run(head + 'if (false) {' + tail, False, "mutant")
        assert "Assertion `threw' failed" in error, error
    # Scene owns a candidate until publication and forwards the engine policy
    # directly to it, including the direct-forward engine construction path.
    scene = (ROOT / "mGFX/src/ScenePass.cpp").read_text()
    scene_header = (ROOT / "mGFX/src/ScenePass.h").read_text()
    engine = (ROOT / "mGFX/src/Engine.cpp").read_text()
    assert "m_viewCapacity(dependencies.viewCapacity)" in scene
    assert "std::uint32_t viewCapacity = PresentationResourceKey::kMaxViews;" in scene_header
    assert "m_hzbPass->viewCapacity() == m_viewCapacity" in scene
    candidate = scene.index("auto pending = std::make_unique<TargetGeneration>();")
    prepare = scene.index("pending->hzbPass->prepare(extent.width, extent.height, framesInFlight, m_viewCapacity);", candidate)
    publication = scene.index("m_preparedTargets = std::move(pending);", prepare)
    assert candidate < prepare < publication
    assert "m_hzbPass.swap(m_preparedTargets->hzbPass);" in scene
    policy = engine.index("const std::uint32_t viewCapacity =")
    direct = engine.index("if (m_presentationPathPlan.directForward())", policy)
    construct = engine.index("m_scenePass = std::make_unique<ScenePass>", direct)
    assert ".viewCapacity = viewCapacity," in engine[construct:engine.index("m_scenePass->prepare(", construct)]


if __name__ == "__main__":
    main()
