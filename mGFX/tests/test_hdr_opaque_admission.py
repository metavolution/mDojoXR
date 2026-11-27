"""Run actual HDR optional-family admission against controlled native boundaries.

This extracts the production state machine and destruction body; fake image
allocation injects failures at create, memory and view stages. It does not
qualify Vulkan synchronization, descriptors or real driver allocation behavior.
"""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT=Path(__file__).resolve().parents[2]


def function(source, signature):
    start=source.index(signature)
    brace=source.index("{",start)
    depth=1
    for end in range(brace+1,len(source)):
        depth+=(source[end]=="{")-(source[end]=="}")
        if not depth:return source[start:end+1]
    raise AssertionError("unclosed function " + signature)


STUB=r'''
#include <mgfx/OpaqueSceneCapturePolicy.h>
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstdint>
#include <iostream>
#include <limits>
#include <new>
#include <optional>
#include <set>
#include <stdexcept>
#include <vector>
using VkDeviceSize=std::uint64_t;
using VkImageUsageFlags=std::uint32_t;
using VkFormat=std::uint32_t;
using VkImageAspectFlags=std::uint32_t;
struct VkExtent2D { std::uint32_t width=0,height=0; };
constexpr auto VK_NULL_HANDLE=0u;
constexpr auto VK_IMAGE_LAYOUT_UNDEFINED=0u;
constexpr auto VK_IMAGE_USAGE_TRANSFER_SRC_BIT=1u, VK_IMAGE_USAGE_TRANSFER_DST_BIT=2u;
constexpr auto VK_IMAGE_USAGE_STORAGE_BIT=4u, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT=8u;
constexpr auto VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT=16u, VK_IMAGE_USAGE_SAMPLED_BIT=32u;
constexpr auto VK_IMAGE_ASPECT_COLOR_BIT=1u,VK_IMAGE_ASPECT_DEPTH_BIT=2u;
constexpr auto VK_FORMAT_R32G32B32A32_SFLOAT=5u,VK_FORMAT_R16G16_SFLOAT=6u;
constexpr int VK_ERROR_OUT_OF_HOST_MEMORY=-1,VK_ERROR_OUT_OF_DEVICE_MEMORY=-2,VK_ERROR_DEVICE_LOST=-4;
std::set<unsigned> images,views,memories;
unsigned nextHandle=1;
void vkDestroyImageView(int,unsigned h,void*) { if(h && views.erase(h)!=1)throw std::logic_error("bad view destroy"); }
void vkDestroyImage(int,unsigned h,void*) { if(h && images.erase(h)!=1)throw std::logic_error("bad image destroy"); }
namespace mgfx {
namespace vk {
struct DeviceMemoryBudgetExceeded : std::runtime_error {DeviceMemoryBudgetExceeded():std::runtime_error("budget") {}};
struct VulkanError : std::runtime_error {int code; VulkanError(int c):std::runtime_error("vulkan"),code(c){} int result() const {return code;}};
struct Context {
    struct Device {int logical() const {return 1;}} value;
    std::uint64_t live=1000;
    struct Snapshot {std::uint64_t liveBytes;};
    Device& device(){return value;}
    Snapshot deviceMemoryBudgetSnapshot() const noexcept {return {live};}
    void freeMemory(unsigned h) {if(memories.erase(h)!=1)throw std::logic_error("bad memory free");live-=100;}
};
}
struct PresentationResourceKey {static constexpr std::uint32_t kMaxViews=2;};
struct Shape {
    std::uint32_t width=0,height=0,viewCount=1;
    bool valid()const{return width && height && viewCount && viewCount<=2;}
    VkExtent2D storageExtent(std::uint32_t v)const{return v<viewCount ? VkExtent2D{width,height} : VkExtent2D{1,1};}
    bool operator==(const Shape&)const=default;
};
struct HDRPassConfig {
    VkFormat hdrFormat=1,depthFormat=2;
    std::uint32_t framesInFlight=2;
    bool refractionEnabled=true;
    OpaqueSceneCaptureMode opaqueSceneCaptureMode=OpaqueSceneCaptureMode::HalfResolutionPyramid;
    bool normalGBufferRequired=false,velocityBufferRequired=false,temporalWindPilot=false;
};
struct HDRPass {
    struct Target {unsigned image=0,memory=0,view=0,layout=0;VkExtent2D extent{};std::uint32_t mipLevels=1;VkDeviceSize opaqueAllocationBytes=0;};
    vk::Context* m_ctx;
    HDRPassConfig m_cfg;
    std::uint64_t& m_opaqueLiveBytes;
    std::uint64_t& m_opaquePeakBytes;
    Shape m_targetShape{};
    unsigned m_opaqueSceneSampler=1;
    std::vector<Target> m_hdrTargets,m_depthTargets,m_normalTargets,m_velocityTargets,m_opaqueSceneTargets;
    static constexpr std::uint32_t kOpaqueRetryDemandCalls=120;
    std::optional<std::uint64_t> m_opaqueRefusalLiveBytes;
    std::uint32_t m_opaqueRetryCooldown=0;
    int calls=0,failAt=0,failPhase=0,failKind=0;
    HDRPass(vk::Context* c,std::uint64_t& live,std::uint64_t& peak):m_ctx(c),m_opaqueLiveBytes(live),m_opaquePeakBytes(peak) {
      m_hdrTargets.resize(4);m_depthTargets.resize(4);m_normalTargets.resize(4);m_velocityTargets.resize(4);m_opaqueSceneTargets.resize(4);
    }
    ~HDRPass(){for(auto* family:{&m_hdrTargets,&m_depthTargets,&m_normalTargets,&m_velocityTargets,&m_opaqueSceneTargets})for(auto& t:*family)releaseTarget(t);}
    void releaseTarget(Target&) noexcept;
    bool recreateTargetsIfNeeded(const Shape&,const HDRPassConfig&);
    bool opaqueSceneTargetsAllocated()const noexcept;
    bool ensureOpaqueSceneTargets();
    bool refractionRuntimeResourcesAvailable()const;
    void allocImage(Target& t,VkFormat,VkImageUsageFlags,VkExtent2D extent,
                    VkImageAspectFlags=VK_IMAGE_ASPECT_COLOR_BIT,std::uint32_t mips=1,bool opaque=false) {
      if(opaque)++calls;
      auto fail=[&](int phase) {
        if(!opaque || calls!=failAt || phase!=failPhase)return;
        if(failKind==1)throw vk::DeviceMemoryBudgetExceeded();
        if(failKind==2)throw vk::VulkanError(VK_ERROR_OUT_OF_HOST_MEMORY);
        if(failKind==3)throw vk::VulkanError(VK_ERROR_OUT_OF_DEVICE_MEMORY);
        if(failKind==4)throw std::bad_alloc();
        throw vk::VulkanError(VK_ERROR_DEVICE_LOST);
      };
      t.image=nextHandle++;images.insert(t.image);fail(1);
      t.memory=nextHandle++;memories.insert(t.memory);m_ctx->live+=100;
      if(opaque){t.opaqueAllocationBytes=100;m_opaqueLiveBytes+=100;m_opaquePeakBytes=std::max(m_opaquePeakBytes,m_opaqueLiveBytes);}
      fail(2);t.view=nextHandle++;views.insert(t.view);fail(3);t.extent=extent;t.mipLevels=mips;
    }
};
// IMPLEMENTATION
}
'''

HARNESS=r'''
using namespace mgfx;
void require(bool value,const char* msg){if(!value)throw std::runtime_error(msg);}
int main(){try {
  for(int kind=1;kind<=5;++kind)for(int phase=1;phase<=3;++phase) {
    vk::Context ctx;std::uint64_t bytes=0,peak=0;
    {
      HDRPass pass(&ctx,bytes,peak);Shape shape{17,11,1};
      require(pass.recreateTargetsIfNeeded(shape,pass.m_cfg),"initial targets not created");
      const auto base=ctx.live;const auto baselineImages=images.size(),baselineViews=views.size(),baselineMemory=memories.size();
      require(pass.calls==0 && bytes==0 && !pass.refractionRuntimeResourcesAvailable(),"no-reader startup allocated capture");
      require(!pass.recreateTargetsIfNeeded(shape,pass.m_cfg),"empty optional family invalidated stable shape");
      pass.failAt=2;pass.failPhase=phase;pass.failKind=kind;
      bool fatal=false,result=false;
      try {result=pass.ensureOpaqueSceneTargets();} catch(const vk::VulkanError& e){fatal=e.result()==VK_ERROR_DEVICE_LOST;}
      require(!result && fatal==(kind==5) && !pass.opaqueSceneTargetsAllocated(),"failure classification or atomicity");
      require(bytes==0 && ctx.live==base && images.size()==baselineImages && views.size()==baselineViews && memories.size()==baselineMemory,
              "partial native owners or ledger leaked");
      if(kind!=5) {
        const auto calls=pass.calls;
        require(!pass.ensureOpaqueSceneTargets() && pass.calls==calls,"failure retried without pressure relief");
        ctx.live-=1;
      }
      pass.failAt=0;
      require(pass.ensureOpaqueSceneTargets() && pass.opaqueSceneTargetsAllocated() && pass.refractionRuntimeResourcesAvailable(),"complete family not published");
      require(bytes==400 && pass.calls==6,"family count or byte accounting wrong");
      const auto calls=pass.calls;const auto handle=pass.m_opaqueSceneTargets[0].image;
      require(pass.ensureOpaqueSceneTargets() && pass.calls==calls && handle==pass.m_opaqueSceneTargets[0].image,"published family was replaced");
      require(!pass.recreateTargetsIfNeeded(shape,pass.m_cfg),"published family invalidated stable shape");
      bool rejected=false;try{pass.recreateTargetsIfNeeded(Shape{18,11,1},pass.m_cfg);}catch(const std::logic_error&){rejected=true;}
      require(rejected && handle==pass.m_opaqueSceneTargets[0].image,"resize replaced a live family");
    }
    require(bytes==0 && images.empty() && views.empty() && memories.empty(),"generation destruction leaked native owners");
  }
  vk::Context ctx;std::uint64_t live=0,peak=0;
  {HDRPass disabled(&ctx,live,peak);disabled.m_cfg.refractionEnabled=false;
   require(disabled.recreateTargetsIfNeeded(Shape{8,6,1},disabled.m_cfg) && disabled.refractionRuntimeResourcesAvailable() &&
           !disabled.ensureOpaqueSceneTargets() && disabled.calls==0,"disabled capability allocated capture");}
  require(images.empty() && views.empty() && memories.empty(),"disabled generation leaked");
  // Shared aggregate or external driver pressure can clear without changing
  // this context's live bytes. Retry after bounded demanded observations.
  {
    HDRPass pass(&ctx,live,peak);pass.recreateTargetsIfNeeded(Shape{8,6,1},pass.m_cfg);
    pass.failAt=1;pass.failPhase=2;pass.failKind=1;
    require(!pass.ensureOpaqueSceneTargets(),"injected shared-budget failure accepted");
    pass.failAt=0;const auto calls=pass.calls;const auto baseline=ctx.live;
    for(unsigned i=0;i<pass.kOpaqueRetryDemandCalls;++i)
      require(!pass.ensureOpaqueSceneTargets() && pass.calls==calls,"cooldown retried too early");
    require(ctx.live==baseline && pass.ensureOpaqueSceneTargets() && pass.calls==calls+4,
            "external pressure recovery could not retry after cooldown");
  }
  require(live==0 && images.empty() && views.empty() && memories.empty(),"cooldown generation leaked");
  std::cout<<"HDR opaque family admission passed\n";
 }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
'''


class HDRAdmission(unittest.TestCase):
    def test_actual_admission_and_cleanup(self):
        compiler=shutil.which("c++")
        if not compiler:self.skipTest("C++ compiler unavailable")
        source=(ROOT/"mGFX/src/HDRPass.cpp").read_text()
        bodies="\n".join(function(source,marker) for marker in (
            "void HDRPass::releaseTarget(", "bool HDRPass::recreateTargetsIfNeeded(",
            "bool HDRPass::opaqueSceneTargetsAllocated(", "bool HDRPass::ensureOpaqueSceneTargets(",
            "bool HDRPass::refractionRuntimeResourcesAvailable("))
        # The fixture uses the same shape operations with a small native-free type.
        bodies=bodies.replace("SceneTargetShape", "Shape")
        with tempfile.TemporaryDirectory(prefix="hdr-opaque-",dir=ROOT/"mGFX/tests") as tmp:
            path=Path(tmp)
            (path/"test.cpp").write_text(STUB.replace("// IMPLEMENTATION",bodies)+HARNESS)
            subprocess.run([compiler,"-std=c++20","-Wall","-Wextra","-Werror","-I",str(ROOT/"mGFX/include"),
                            str(path/"test.cpp"),"-o",str(path/"test")],check=True)
            subprocess.run([str(path/"test")],check=True)


if __name__=="__main__":unittest.main()
