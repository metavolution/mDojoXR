"""Exercise the production presenter without a Vulkan device or GPU fences.

FrameLoop is a host-side callback simulation; actual resource declarations and
presenter implementation are compiled against instrumented link doubles.
"""
from pathlib import Path
import os
import shlex
import subprocess
import resource
import signal
import tempfile

ROOT = Path(__file__).resolve().parents[2]
WORK = ROOT / '.work/native-feedback-presenter-tests'
STUBS = {
'mgfx/vk/Mesh.h': r'''#pragma once
#include <vector>
#include <vulkan/vulkan.h>
namespace mgfx::vk { struct VertexInputDescription { std::vector<VkVertexInputBindingDescription> bindings; std::vector<VkVertexInputAttributeDescription> attributes; }; inline VertexInputDescription vertexInputDescription() { return {}; } }
''',
'epi/mode/visual_mode.hpp': r'''#pragma once
#include <string>
namespace epi { struct VisualMode { float display_post_gamma=1, display_post_mix=1, display_post_hue=0, display_post_spread=0.5; int display_post_levels=8; std::string display_post_mode; unsigned stage_mask=0; }; }
''',
'mgfx/vk/Context.h': r'''#pragma once
#include <vulkan/vulkan.h>
namespace mgfx::vk {
class Device { public:
 VkDevice logical() const { return reinterpret_cast<VkDevice>(1); }
 VkPhysicalDevice physical() const { return reinterpret_cast<VkPhysicalDevice>(1); }
 VkPhysicalDeviceProperties properties() const { VkPhysicalDeviceProperties p{}; p.limits.maxImageDimension2D=16384; return p; }
};
class Context { Device d; public: bool hasXR() const { return false; } Device& device() { return d; } };
}
''',
'mgfx/vk/Swapchain.h': r'''#pragma once
#include <vulkan/vulkan.h>
namespace mgfx::vk { class Swapchain { public: VkFormat colorFormat() const { return VK_FORMAT_B8G8R8A8_SRGB; } }; }
''',
'mgfx/vk/FrameLoop.h': r'''#pragma once
#include <cstdint>
#include <functional>
#include <utility>
#include <vector>
#include <vulkan/vulkan.h>
namespace mgfx::vk {
struct FrameContext { VkCommandBuffer cmd{}; VkImage swapchainImage{}; VkImageView swapchainImageView{}; VkExtent2D extent{}; std::uint32_t frameIndex{}; };
struct FrameSubmissionDemand { unsigned externalWaits=0, externalSignals=0, commitCallbacks=0; };
class FrameLoop { public:
 bool active=true, budget=true, refuseInline=false;
 std::vector<std::function<void(bool)>> callbacks;
 unsigned framesInFlight() const { return 2; }
 bool frameActive() const { return active; }
 bool canEnqueueSubmission(FrameSubmissionDemand) const { return active && budget; }
 template<class F> bool enqueueSubmitCommit(F&& f) {
  if (refuseInline) { f(false); return false; }
  callbacks.emplace_back(std::forward<F>(f)); return true;
 }
 bool enqueueExternalWait(VkSemaphore, VkPipelineStageFlags2) { return true; }
 void settle(bool accepted) { auto c=std::move(callbacks); callbacks.clear(); for(auto& f:c) f(accepted); }
};
}
''',
'epi/presentation/vulkan_feedback_external_transport.hpp': r'''#pragma once
#include "epi/pipeline/feedback_delivery.hpp"
#include "epi/pipeline/feedback_external_slot_ownership.hpp"
#include <optional>
#include <vulkan/vulkan.h>
namespace epi::presentation {
class VulkanFeedbackExternalTransport { public:
 enum class VulkanReadState : std::uint8_t { Rejected, Ready, Resident };
 bool linearFiltering() const { return false; }
 VulkanReadState probeVulkanRead(const FeedbackFieldDelivery&) const { return VulkanReadState::Rejected; }
 VulkanReadState beginVulkanRead(const FeedbackFieldDelivery&) { return VulkanReadState::Rejected; }
 std::optional<VkDescriptorImageInfo> descriptorFor(const FeedbackFieldDelivery&) const { return {}; }
 bool quarantine(const FeedbackFieldDelivery&) { return true; }
 bool quarantine(std::uint32_t, FeedbackExternalSlotTicket) { return true; }
 VkSemaphore openClReadySemaphore(std::uint32_t) const { return VK_NULL_HANDLE; }
};
}
''',
}

def main():
    WORK.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='run-', dir=WORK) as tmp:
        tmp = Path(tmp)
        for name, contents in STUBS.items():
            path = tmp / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(contents)
        binary = tmp / 'presenter-test'
        cmd = shlex.split(os.environ.get('CXX', 'c++')) + [
            '-std=c++23', '-O0', '-g', '-UNDEBUG', '-Wall', '-Wextra', '-Werror',
            '-Wno-missing-field-initializers', '-Wno-unused-parameter', '-Wno-unknown-pragmas',
            '-fsanitize=undefined,bounds', '-fno-sanitize-recover=all',
            '-I', str(tmp), '-I', str(ROOT / 'epiC/src'), '-I', str(ROOT / 'mGFX/include'),
            str(ROOT / 'mGFX/tests/test_native_feedback_presenter.cpp'),
            str(ROOT / 'epiC/src/presentation/vulkan_feedback_presenter.cpp'), '-o', str(binary)]
        subprocess.run(cmd, cwd=ROOT, check=True, timeout=60)
        subprocess.run([str(binary)], cwd=ROOT, check=True, timeout=15)
        # Mutation controls must compile, run, and fail at the targeted
        # assertion. A compiler failure is not evidence of detection.
        source = ROOT / 'epiC/src/presentation/vulkan_feedback_presenter.cpp'
        original = source.read_text()
        controls = [
            ('foreign context', '!image.belongsTo(context) || ', '',
             'r.status==FeedbackRecordStatus::InvalidDelivery'),
            ('unsupported native linear filter',
             'return !needsLinear || (features & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT) != 0;',
             '(void)needsLinear; return true;',
             'linearMinResult.status==FeedbackRecordStatus::InvalidDelivery'),
            ('cached host descriptor',
             'if (cached && slot.descriptorSource != DescriptorSource::Host)\n'
             '                bindDescriptor(slot, slot.image->descriptorInfo(), DescriptorSource::Host);',
             '', 'lastView==hostView'),
            ('native owner reset before pending guard',
             'if (slot.pending || slot.externalPending || slot.nativePending)\n'
             '            throw std::logic_error("feedback delivery already recorded for this frame slot");\n'
             '        // A rejected entry does not authorize retirement. Once admitted, the\n'
             '        // FrameLoop has already waited for this slot\'s fence.\n'
             '        slot.nativeOwner.reset();',
             'slot.nativeOwner.reset();\n'
             '        if (slot.pending || slot.externalPending || slot.nativePending)\n'
             '            throw std::logic_error("feedback delivery already recorded for this frame slot");',
             'rejected admission retained native owner'),
            ('missing active frame guard', '!loop.frameActive() || ', '',
             'invalid frame rejected'),
        ]
        altered = tmp / 'presenter-mutated.cpp'
        source_index = cmd.index(str(source))
        for name, before, after, diagnostic in controls:
            if original.count(before) != 1:
                raise AssertionError(f'{name}: expected exactly one mutation site')
            altered.write_text(original.replace(before, after, 1))
            mutant_cmd = cmd.copy()
            mutant_cmd[source_index] = str(altered)
            subprocess.run(mutant_cmd, cwd=ROOT, check=True, timeout=60)
            result = subprocess.run([str(binary)], cwd=ROOT, timeout=15,
                capture_output=True, text=True,
                preexec_fn=lambda: resource.setrlimit(resource.RLIMIT_CORE, (0, 0)))
            if result.returncode != -signal.SIGABRT or diagnostic not in result.stderr:
                raise AssertionError(f'{name}: unexpected exit {result.returncode}: {result.stderr}')
            print(f'PASS detected mutation: {name}', flush=True)
    print('PASS native presenter (real source and resource headers; host callback simulation; UBSan/bounds)')

if __name__ == '__main__':
    main()
