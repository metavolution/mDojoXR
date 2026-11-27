// Production upload body and command owner; only resource construction/native sinks are doubled.
#include "mgfx/vk/Image.h"
#include "mgfx/vk/Buffer.h"
#include "ColdGraphicsCommands.h"
#include "ImageCopyFootprint.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
unsigned staging = 0, pools = 0, submissions = 0, waits = 0;
std::vector<VkBufferImageCopy> copied;
std::vector<VkImageMemoryBarrier2> barriers;
void check(bool condition, const char* message) { if (!condition) throw std::runtime_error(message); }
template<class H> H handle() { return reinterpret_cast<H>(1); }
}

namespace mgfx::vk {
Image::Image(Context& ctx, const CreateInfo& info) : m_ctx(&ctx), m_info(info) {
    m_mipLevels = info.explicitMipLevels ? info.explicitMipLevels : 1;
    m_image = ::handle<VkImage>();
}
Image::~Image() = default;
Buffer::Buffer(Context& ctx, VkDeviceSize bytes, VkBufferUsageFlags, BufferLocation, bool)
    : m_ctx(&ctx), m_buffer(::handle<VkBuffer>()), m_size(bytes) { ++staging; }
Buffer::~Buffer() = default;
void Buffer::writeUncounted(const void*, VkDeviceSize bytes, VkDeviceSize offset) {
    check(offset <= m_size && bytes <= m_size - offset, "staging write bounds");
}
#include "mip-upload-body.inc"
}

extern "C" {
VKAPI_ATTR VkResult VKAPI_CALL vkCreateCommandPool(VkDevice, const VkCommandPoolCreateInfo*,
    const VkAllocationCallbacks*, VkCommandPool* out) { ++pools; *out = handle<VkCommandPool>(); return VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL vkAllocateCommandBuffers(VkDevice, const VkCommandBufferAllocateInfo*,
    VkCommandBuffer* out) { *out = handle<VkCommandBuffer>(); return VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL vkBeginCommandBuffer(VkCommandBuffer, const VkCommandBufferBeginInfo*) { return VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL vkEndCommandBuffer(VkCommandBuffer) { return VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL vkQueueSubmit2(VkQueue, std::uint32_t, const VkSubmitInfo2*, VkFence) {
    ++submissions; return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL vkQueueWaitIdle(VkQueue) { ++waits; return VK_SUCCESS; }
VKAPI_ATTR void VKAPI_CALL vkDestroyCommandPool(VkDevice, VkCommandPool, const VkAllocationCallbacks*) {}
VKAPI_ATTR void VKAPI_CALL vkCmdPipelineBarrier2(VkCommandBuffer, const VkDependencyInfo* info) {
    check(info->imageMemoryBarrierCount == 1, "image barrier count");
    barriers.push_back(*info->pImageMemoryBarriers);
}
VKAPI_ATTR void VKAPI_CALL vkCmdCopyBufferToImage(VkCommandBuffer, VkBuffer, VkImage,
    VkImageLayout layout, std::uint32_t count, const VkBufferImageCopy* regions) {
    check(layout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, "copy layout");
    copied.assign(regions, regions + count);
}
}

int main() try {
    using namespace mgfx::vk;
    Context ctx;
    std::array<unsigned char, 256> bytes{};
    const auto reject = [&](Image& image, VkDeviceSize count, std::span<const Image::MipUploadSlice> slices,
                            const char* why) {
        const auto before = std::array{staging, pools, submissions, waits};
        bool refused = false;
        try { image.uploadMipChainStaged(bytes.data(), count, slices); }
        catch (const std::invalid_argument&) { refused = true; }
        catch (const std::logic_error&) { refused = true; }
        check(refused, why);
        check(before == std::array{staging, pools, submissions, waits}, "refusal had native side effects");
    };
    for (auto format : {VK_FORMAT_BC7_UNORM_BLOCK, VK_FORMAT_ASTC_6x6_SRGB_BLOCK,
                        VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_R32G32B32A32_SFLOAT}) {
        Image::CreateInfo info{}; info.format = format;
        Image image(ctx, info);
        const auto size = detail::tightlyPackedImageCopyBytes(format, info.aspect, {1, 1, 1});
        const Image::MipUploadSlice bad{0, 1, 1, 4, size};
        reject(image, 64, {&bad, 1}, "misaligned format offset admitted");
        const Image::MipUploadSlice good{0, 1, 1, 16, size};
        image.uploadMipChainStaged(bytes.data(), 64, {&good, 1});
        check(copied.size() == 1 && copied[0].bufferOffset == 16, "aligned format copy");
    }
    Image::CreateInfo info{}; info.width = 7; info.height = 3; info.explicitMipLevels = 3;
    Image image(ctx, info);
    std::array<Image::MipUploadSlice, 3> slices{{{0, 7, 3, 0, 84}, {1, 3, 1, 84, 12}, {2, 1, 1, 96, 4}}};
    barriers.clear();
    const auto before = std::array{staging, pools, submissions, waits};
    image.uploadMipChainStaged(bytes.data(), 100, slices);
    check(std::array{staging, pools, submissions, waits} ==
          std::array{before[0]+1, before[1]+1, before[2]+1, before[3]+1}, "batch did not submit once");
    check(copied.size() == 3 && copied[1].imageExtent.width == 3 && copied[2].bufferOffset == 96,
          "non-power-of-two chain regions");
    check(barriers.size() == 2 && barriers[0].oldLayout == VK_IMAGE_LAYOUT_UNDEFINED &&
          barriers[1].newLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL &&
          barriers[1].subresourceRange.levelCount == 3, "whole-chain transitions");
    reject(image, 99, slices, "truncated payload admitted");
    slices[1].level = 2;
    reject(image, 100, slices, "noncontiguous levels admitted");
    slices[1].level = 1; slices[1].width = 4;
    reject(image, 100, slices, "wrong extent admitted");
    slices[1].width = 3; slices[1].byteSize = 8;
    reject(image, 100, slices, "wrong footprint admitted");
    std::cout << "mip copy alignment, prevalidation, regions, barriers and single submit passed\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n'; return 1;
}
