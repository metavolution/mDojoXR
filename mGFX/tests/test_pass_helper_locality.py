"""Small native-call contracts for Bloom/IBL helpers and their dependency boundary."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile
import unittest

from test_island_water_switch_admission import block

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / 'mGFX/src'


class PassHelperLocality(unittest.TestCase):
    def test_actual_barrier_and_submission_failure_cleanup(self):
        bloom = (SOURCE / 'BloomPass.cpp').read_text()
        ibl = (SOURCE / 'IBLPass.cpp').read_text()
        # The fallback permits a before-fix reproducer; the separate dependency
        # contract requires the old umbrella to be absent in the landed result.
        if (SOURCE / 'EnginePrivate.h').exists():
            old = (SOURCE / 'EnginePrivate.h').read_text()
            barrier = block(old, 'inline void recordImageTransitionMip(')
            submit = block(old, 'template <typename Fn>\ninline void oneShotSubmit(')
        else:
            barrier = block(bloom, 'void recordImageTransitionMip(')
            submit = block(ibl, 'template <typename Fn>\nvoid oneShotSubmit(')
        program = r'''
#include "mgfx/vk/Context.h"
#include "mgfx/vk/Common.h"
#include <array>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
using namespace mgfx;
namespace mgfx::vk {
[[noreturn]] void throwVk(const char* call,VkResult result,const char*,int){
    throw VulkanError(call,result);
}
}
unsigned checks=0, pools=0, destroyed=0, submits=0, waits=0, barriers=0;
std::string failure;
VkImageMemoryBarrier2 captured{};
std::vector<std::string> events;
void check(bool okay,const char* why){++checks;if(!okay)throw std::runtime_error(why);}
VkResult status(const char* phase){events.push_back(phase);return failure==phase?VK_ERROR_OUT_OF_HOST_MEMORY:VK_SUCCESS;}
extern "C" {
VKAPI_ATTR void VKAPI_CALL vkCmdPipelineBarrier2(VkCommandBuffer,const VkDependencyInfo* info){
    check(info->sType==VK_STRUCTURE_TYPE_DEPENDENCY_INFO && !info->pNext && !info->dependencyFlags,
          "dependency header changed");
    check(info->imageMemoryBarrierCount==1 && !info->memoryBarrierCount && !info->bufferMemoryBarrierCount,
          "barrier scope changed");
    captured=info->pImageMemoryBarriers[0];++barriers;
}
VKAPI_ATTR VkResult VKAPI_CALL vkCreateCommandPool(VkDevice,const VkCommandPoolCreateInfo* info,
    const VkAllocationCallbacks*,VkCommandPool* pool){
    check(info->flags==VK_COMMAND_POOL_CREATE_TRANSIENT_BIT && info->queueFamilyIndex==0,"pool policy changed");
    auto result=status("create");if(result==VK_SUCCESS){*pool=reinterpret_cast<VkCommandPool>(2);++pools;}return result;
}
VKAPI_ATTR VkResult VKAPI_CALL vkAllocateCommandBuffers(VkDevice,const VkCommandBufferAllocateInfo* info,VkCommandBuffer* cmd){
    check(info->commandPool==reinterpret_cast<VkCommandPool>(2) && info->commandBufferCount==1 &&
          info->level==VK_COMMAND_BUFFER_LEVEL_PRIMARY,"command allocation changed");
    auto result=status("allocate");if(result==VK_SUCCESS)*cmd=reinterpret_cast<VkCommandBuffer>(3);return result;
}
VKAPI_ATTR VkResult VKAPI_CALL vkBeginCommandBuffer(VkCommandBuffer,const VkCommandBufferBeginInfo* info){
    check(info->flags==VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,"begin policy changed");return status("begin");
}
VKAPI_ATTR VkResult VKAPI_CALL vkEndCommandBuffer(VkCommandBuffer){return status("end");}
VKAPI_ATTR VkResult VKAPI_CALL vkQueueSubmit2(VkQueue,std::uint32_t count,const VkSubmitInfo2* info,VkFence fence){
    ++submits;check(count==1 && !fence && info->commandBufferInfoCount==1 &&
        info->pCommandBufferInfos[0].commandBuffer==reinterpret_cast<VkCommandBuffer>(3) &&
        !info->waitSemaphoreInfoCount && !info->signalSemaphoreInfoCount,"submission identity changed");
    return status("submit");
}
VKAPI_ATTR VkResult VKAPI_CALL vkQueueWaitIdle(VkQueue){++waits;return status("wait");}
VKAPI_ATTR void VKAPI_CALL vkFreeCommandBuffers(VkDevice,VkCommandPool,std::uint32_t,const VkCommandBuffer*){}
VKAPI_ATTR void VKAPI_CALL vkDestroyCommandPool(VkDevice,VkCommandPool,const VkAllocationCallbacks*){
    ++destroyed;events.push_back("destroy");
}
}
''' + barrier + '\n' + submit + r'''
int main()try{
    for(std::uint32_t mip:{0U,1U,7U,31U}){
        const auto image=reinterpret_cast<VkImage>(4);
        constexpr VkPipelineStageFlags2 stage=VkPipelineStageFlags2{1}<<44;
        constexpr VkAccessFlags2 access=VkAccessFlags2{1}<<45;
        recordImageTransitionMip(VK_NULL_HANDLE,image,mip,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,stage,access,
            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        check(captured.sType==VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2 && !captured.pNext &&
            captured.image==image && captured.srcStageMask==stage && captured.srcAccessMask==access &&
            captured.dstStageMask==VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT &&
            captured.dstAccessMask==VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,"barrier synchronization changed");
        check(captured.oldLayout==VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL &&
            captured.newLayout==VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL &&
            captured.srcQueueFamilyIndex==VK_QUEUE_FAMILY_IGNORED &&
            captured.dstQueueFamilyIndex==VK_QUEUE_FAMILY_IGNORED,"layout/queue ownership changed");
        check(captured.subresourceRange.aspectMask==VK_IMAGE_ASPECT_COLOR_BIT &&
            captured.subresourceRange.baseMipLevel==mip && captured.subresourceRange.levelCount==1 &&
            captured.subresourceRange.baseArrayLayer==0 && captured.subresourceRange.layerCount==1,
            "mip-local transition broadened");
    }
    check(barriers==4,"barrier dispatch count changed");
    vk::Context context;
    for(const std::string phase:{"","create","allocate","begin","record","end","submit","wait"}){
        pools=destroyed=submits=waits=0;events.clear();failure=phase;
        bool threw=false,recorded=false;
        try{oneShotSubmit(context,[&](VkCommandBuffer cmd){
            recorded=true;events.push_back("record");
            check(cmd==reinterpret_cast<VkCommandBuffer>(3),"callback command changed");
            if(phase=="record")throw std::runtime_error("record failed");
        });}catch(const std::runtime_error&){threw=true;}
        check(threw==!phase.empty(),"failure was swallowed or invented");
        if(phase.empty()){
            check(pools==1 && destroyed==1 && submits==1 && waits==1,"successful ownership did not settle once");
            check(events==std::vector<std::string>{"create","allocate","begin","record","end","submit","wait","destroy"},
                  "successful submission order changed");
        }else if(phase=="submit" || phase=="wait"){
            check(pools==1 && destroyed==0 && submits==1 && recorded,"unknown submission ownership was destroyed");
            check(waits==(phase=="wait"?1U:0U),"failed submit continued into wait");
        }else{
            check(!submits && !waits && destroyed==pools,"pre-submit failure leaked a command pool");
            if(phase=="create" || phase=="allocate" || phase=="begin")
                check(!recorded,"callback ran after preparation failure");
        }
    }
    std::cout<<checks<<" actual pass-local helper checks passed\n";return 0;
}catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
'''
        output = ROOT / 'build-slice-checks/pass-helper-locality'
        output.mkdir(parents=True, exist_ok=True)
        compiler = shlex.split(os.environ.get('CXX', 'c++'))
        with tempfile.TemporaryDirectory(dir=output) as tmp:
            binary = Path(tmp) / 'helpers'
            result = subprocess.run(compiler + ['-std=c++20', '-O0', '-Wall', '-Wextra', '-Werror',
                '-fsanitize=undefined', '-fno-sanitize-recover=undefined',
                '-I' + str(ROOT / 'mGFX/tests/buffer_fixture'), '-I' + str(ROOT / 'mGFX/include'),
                '-x', 'c++', '-', '-o', str(binary)], input=program,
                capture_output=True, text=True, cwd=ROOT, timeout=30,
                env=dict(os.environ, TMPDIR=tmp))
            self.assertEqual(result.returncode, 0, result.stderr)
            run = subprocess.run([str(binary)], capture_output=True, text=True, cwd=ROOT, timeout=10)
            self.assertEqual(run.returncode, 0, run.stderr)
            print(run.stdout, end='')

    def test_pass_dependencies_and_affected_source_syntax(self):
        self.assertFalse((SOURCE / 'EnginePrivate.h').exists(), 'obsolete shared private umbrella remains')
        compiler = shlex.split(os.environ.get('CXX', 'c++'))
        glm = os.environ.get('MGFX_TEST_GLM_INCLUDE', str(ROOT / 'build/mgfx-launcher/_deps/glm-src'))
        flags = ['-std=c++23', '-DGLM_ENABLE_EXPERIMENTAL', '-DGLM_FORCE_DEPTH_ZERO_TO_ONE',
                 '-DGLM_FORCE_RADIANS', '-I' + str(ROOT / 'mGFX/include'), '-I' + str(SOURCE), '-I' + glm]
        if native := os.environ.get('MGFX_TEST_VULKAN_INCLUDE'):
            flags += ['-I' + native]
        for name in ('Engine.cpp', 'ScenePass.cpp', 'ShadowPass.cpp', 'BloomPass.cpp', 'IBLPass.cpp'):
            source = (SOURCE / name).read_text()
            self.assertNotIn('EnginePrivate.h', source)
            result = subprocess.run(compiler + flags + ['-MM', '-MT', 'boundary', str(SOURCE / name)],
                                    cwd=ROOT, capture_output=True, text=True, timeout=30)
            self.assertEqual(result.returncode, 0, result.stderr)
            paths = {Path(p).resolve() for p in shlex.split(result.stdout.replace('\\\n', ' '))[1:]}
            if name == 'IBLPass.cpp':
                self.assertNotIn(ROOT / 'mGFX/include/mgfx/Engine.h', paths)
            print(name + ': direct dependency boundary passed', flush=True)
        result = subprocess.run(compiler + flags + ['-fsyntax-only', str(SOURCE / 'BloomPass.cpp'),
                                str(SOURCE / 'IBLPass.cpp')], cwd=ROOT,
                                capture_output=True, text=True, timeout=60)
        self.assertEqual(result.returncode, 0, result.stderr)


if __name__ == '__main__':
    unittest.main()
