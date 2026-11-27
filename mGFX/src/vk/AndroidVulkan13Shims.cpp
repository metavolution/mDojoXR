// Android-only link shims for Vulkan 1.3 core entry points.
//
// The NDK's libvulkan.so at the project's minSdk (29) exports only up to
// Vulkan 1.1 symbols, while mGFX calls the 1.3 core functions directly
// (synchronization2 + dynamic rendering). The Vulkan loader still returns
// working trampolines for these names via vkGetInstanceProcAddr when the
// driver (Quest) supports them, so we define the symbols here and forward.
//
// Instance::Instance registers the live VkInstance through
// mgfx::vk::setAndroidShimInstance() immediately after vkCreateInstance.
#ifdef ANDROID

#include <vulkan/vulkan.h>

#include <atomic>

namespace mgfx::vk {

static std::atomic<VkInstance> g_shimInstance{VK_NULL_HANDLE};

void setAndroidShimInstance(VkInstance instance) noexcept {
    g_shimInstance.store(instance, std::memory_order_release);
}

}  // namespace mgfx::vk

namespace {

template <class Fn>
Fn resolve(const char* name) noexcept {
    return reinterpret_cast<Fn>(
        vkGetInstanceProcAddr(mgfx::vk::g_shimInstance.load(std::memory_order_acquire), name));
}

}  // namespace

extern "C" {

VKAPI_ATTR void VKAPI_CALL vkCmdPipelineBarrier2(VkCommandBuffer cmd,
                                                 const VkDependencyInfo* info) {
    static const auto fn = resolve<PFN_vkCmdPipelineBarrier2>("vkCmdPipelineBarrier2");
    fn(cmd, info);
}

VKAPI_ATTR VkResult VKAPI_CALL vkQueueSubmit2(VkQueue queue, uint32_t count,
                                              const VkSubmitInfo2* submits, VkFence fence) {
    static const auto fn = resolve<PFN_vkQueueSubmit2>("vkQueueSubmit2");
    return fn(queue, count, submits, fence);
}

VKAPI_ATTR void VKAPI_CALL vkCmdBeginRendering(VkCommandBuffer cmd,
                                               const VkRenderingInfo* info) {
    static const auto fn = resolve<PFN_vkCmdBeginRendering>("vkCmdBeginRendering");
    fn(cmd, info);
}

VKAPI_ATTR void VKAPI_CALL vkCmdEndRendering(VkCommandBuffer cmd) {
    static const auto fn = resolve<PFN_vkCmdEndRendering>("vkCmdEndRendering");
    fn(cmd);
}

}  // extern "C"

#endif  // ANDROID
