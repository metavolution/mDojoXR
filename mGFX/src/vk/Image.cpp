// Image.cpp — VkImage + memory + view + sampler with staged upload.

#include "mgfx/vk/Image.h"
#include "mgfx/vk/Buffer.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/Common.h"
#include "ColdGraphicsCommands.h"
#include "ImageCopyFootprint.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <optional>
#include <stdexcept>

namespace mgfx::vk {

namespace {

// bit_width(n) is floor(log2(n)) + 1 without rounding near powers of two.
// Depth contributes for explicit 3D chains, even though uploadStaged is 2D-only.
std::uint32_t computeMipCount(const Image::CreateInfo& info) {
    if (info.width == 0 || info.height == 0 || info.depth == 0)
        throw std::invalid_argument("Image: extent dimensions must be nonzero");
    const auto maxPossibleMips = static_cast<std::uint32_t>(
        std::bit_width(std::max({info.width, info.height, info.depth})));
    if (info.explicitMipLevels > maxPossibleMips)
        throw std::invalid_argument("Image: mip count exceeds the extent's complete chain");
    if (info.explicitMipLevels > 0) return info.explicitMipLevels;
    return info.generateMips ? maxPossibleMips : 1u;
}

}  // namespace

Image::Image(Context& ctx, const CreateInfo& info)
    : m_ctx(&ctx), m_info(info) {

    if (!info.validMaxLod())
        throw std::invalid_argument("Image: max LOD must be finite and nonnegative");
    if (info.arrayLayers == 0 || (info.arrayLayers > 1 && info.depth > 1) ||
        (info.force2DArrayView && info.depth > 1)) {
        throw std::invalid_argument("Image: invalid arrayLayers or force2DArrayView recipe");
    }
    auto& dev = ctx.device();
    m_mipLevels = computeMipCount(info);
    m_baseArrayLayer = 0;
    m_arrayLayers = info.arrayLayers;

    const VkImageType imageType =
        info.depth > 1 ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
    const bool generatesMipChain = info.generateMips && m_mipLevels > 1;
    const VkImageUsageFlags effectiveUsage = info.usage
        | (generatesMipChain ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0U);
    // Store the same flags passed to vkCreateImage, not just caller intent.
    m_info.usage = effectiveUsage;

    const VkImageUsageFlags attachmentBits = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
        VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    const bool attachmentOnly = (effectiveUsage & attachmentBits) != 0 &&
        (effectiveUsage & ~(attachmentBits | VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT)) == 0;
    const bool transient = (effectiveUsage & VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT) != 0;
    const bool supportedSampleValue = info.samples == VK_SAMPLE_COUNT_1_BIT ||
        info.samples == VK_SAMPLE_COUNT_2_BIT || info.samples == VK_SAMPLE_COUNT_4_BIT ||
        info.samples == VK_SAMPLE_COUNT_8_BIT;
    if (!supportedSampleValue ||
        (info.samples != VK_SAMPLE_COUNT_1_BIT &&
         (!attachmentOnly || info.depth != 1 || m_mipLevels != 1 ||
          info.generateMips || info.createSampler || info.exportFd)) ||
        (transient && (!attachmentOnly || info.depth != 1 || m_mipLevels != 1 ||
                       info.generateMips || info.createSampler || info.exportFd)) ||
        (info.preferLazyMemory && (!transient || !attachmentOnly ||
                                  info.createSampler || info.exportFd)) ||
        (info.subsampledAttachment &&
         (!attachmentOnly || info.depth != 1 || m_mipLevels != 1 ||
          info.generateMips || info.createSampler || info.exportFd ||
          !dev.fragmentDensityDevicePlan().fragmentDensityMap))) {
        throw std::invalid_argument("Image: invalid multisample/transient attachment recipe");
    }

    if (info.exportFd && !dev.supportsExternalImageFd(
            info.format,
            imageType,
            VK_IMAGE_TILING_OPTIMAL,
            effectiveUsage)) {
        throw std::runtime_error(
            "Image created with exportFd=true, but its format/usage cannot "
            "be exported as opaque-FD external memory");
    }

    // Constructor failure must not strand a partially-created Vulkan image or
    // allocation. Members are published as each step succeeds; destroy()
    // therefore provides the same rollback path as normal destruction.
    try {
        VkImageCreateInfo ici{};
        ici.sType         = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        ici.flags         = info.subsampledAttachment ? VK_IMAGE_CREATE_SUBSAMPLED_BIT_EXT : 0;
        ici.imageType     = imageType;
        ici.format        = info.format;
        ici.extent        = { info.width, info.height, info.depth };
        ici.mipLevels     = m_mipLevels;
        ici.arrayLayers   = m_arrayLayers;
        ici.samples       = info.samples;
        ici.tiling        = VK_IMAGE_TILING_OPTIMAL;
        // Only runtime mip generation needs TRANSFER_SRC on the source mip of
        // every blit. Explicit/precomputed mip payloads are transfer destinations
        // only, which matters for native compressed formats that may not admit
        // blit-source usage.
        ici.usage         = effectiveUsage;
        ici.sharingMode   = VK_SHARING_MODE_EXCLUSIVE;
        ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

        VkExternalMemoryImageCreateInfo externalImageInfo{};
        if (info.exportFd) {
            externalImageInfo.sType =
                VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO;
            externalImageInfo.handleTypes =
                VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT_KHR;
            ici.pNext = &externalImageInfo;
        }
        VK_CHECK(vkCreateImage(dev.logical(), &ici, nullptr, &m_image));

        VkMemoryDedicatedRequirements dedicatedRequirements{
            VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS};
        VkMemoryRequirements2 requirements{VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2};
        requirements.pNext = &dedicatedRequirements;
        VkImageMemoryRequirementsInfo2 requirementsInfo{
            VK_STRUCTURE_TYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2};
        requirementsInfo.image = m_image;
        vkGetImageMemoryRequirements2(dev.logical(), &requirementsInfo, &requirements);
        const auto& memReq = requirements.memoryRequirements;

        VkMemoryAllocateInfo mai{};
        mai.sType           = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        mai.allocationSize  = memReq.size;
        const auto& memory = dev.memoryProps();
        const auto attachmentMemoryType = [&](bool lazy) -> std::optional<std::uint32_t> {
            for (std::uint32_t i = 0; i < memory.memoryTypeCount; ++i) {
                const auto flags = memory.memoryTypes[i].propertyFlags;
                if ((memReq.memoryTypeBits & (1u << i)) != 0 &&
                    (flags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) != 0 &&
                    ((flags & VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT) != 0) == lazy)
                    return i;
            }
            return std::nullopt;
        };
        const auto lazyType = info.preferLazyMemory ? attachmentMemoryType(true) : std::nullopt;
        const bool unsampledAttachment = attachmentOnly && !info.createSampler;
        const auto ordinaryType = unsampledAttachment ? attachmentMemoryType(false) : std::nullopt;
        if (lazyType) mai.memoryTypeIndex = *lazyType;
        else if (ordinaryType) mai.memoryTypeIndex = *ordinaryType;
        else if (unsampledAttachment)
            throw VulkanError("Image: no compatible device-local attachment memory",
                              VK_ERROR_FEATURE_NOT_PRESENT);
        else mai.memoryTypeIndex = findMemoryType(
            memory, memReq.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);

        // This wrapper already allocates one block per image. Tell the driver
        // that relationship explicitly for exports (including DEDICATED_ONLY),
        // or whenever it requires/prefers dedicated memory for an ordinary image.
        VkMemoryDedicatedAllocateInfo dedicatedAllocation{
            VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
        if (info.exportFd || dedicatedRequirements.requiresDedicatedAllocation
            || dedicatedRequirements.prefersDedicatedAllocation) {
            dedicatedAllocation.image = m_image;
            mai.pNext = &dedicatedAllocation;
        }
        VkExportMemoryAllocateInfo externalAllocationInfo{};
        if (info.exportFd) {
            externalAllocationInfo.sType =
                VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO;
            externalAllocationInfo.handleTypes =
                VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT_KHR;
            externalAllocationInfo.pNext = mai.pNext;
            mai.pNext = &externalAllocationInfo;
        }
        // Retry only lazy device-memory exhaustion, never device loss or an
        // unrelated driver error. The image remains valid with ordinary backing.
        VkDeviceMemory allocated = VK_NULL_HANDLE;
        VkResult allocationResult = ctx.allocateMemory(&mai, nullptr, &allocated);
        if (allocationResult == VK_ERROR_OUT_OF_DEVICE_MEMORY && lazyType && ordinaryType) {
            allocated = VK_NULL_HANDLE;
            mai.memoryTypeIndex = *ordinaryType;
            allocationResult = ctx.allocateMemory(&mai, nullptr, &allocated);
        }
        VK_CHECK(allocationResult);
        m_memory = allocated;
        m_memoryProperties = memory.memoryTypes[mai.memoryTypeIndex].propertyFlags;
        VK_CHECK(vkBindImageMemory(dev.logical(), m_image, m_memory, 0));
        m_allocationSize = memReq.size;

        // Image view.
        VkImageViewCreateInfo ivi{};
        ivi.sType    = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        ivi.image    = m_image;
        ivi.viewType = info.depth > 1
            ? VK_IMAGE_VIEW_TYPE_3D
            : ((m_arrayLayers > 1 || info.force2DArrayView)
                ? VK_IMAGE_VIEW_TYPE_2D_ARRAY
                : VK_IMAGE_VIEW_TYPE_2D);
        ivi.format   = info.format;
        ivi.subresourceRange.aspectMask     = info.aspect;
        ivi.subresourceRange.baseMipLevel   = 0;
        ivi.subresourceRange.levelCount     = m_mipLevels;
        ivi.subresourceRange.baseArrayLayer = m_baseArrayLayer;
        ivi.subresourceRange.layerCount     = m_arrayLayers;
        VK_CHECK(vkCreateImageView(dev.logical(), &ivi, nullptr, &m_view));

        // Attachment-only images have no sampled-image descriptor or sampler.
        if (info.createSampler) {
            // Sampler.
            VkSamplerCreateInfo sci{};
            sci.sType        = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
            sci.magFilter    = info.magFilter;
            sci.minFilter    = info.minFilter;
            sci.mipmapMode   = info.mipmapMode;
            sci.addressModeU = info.addressU;
            sci.addressModeV = info.addressV;
            sci.addressModeW = info.addressW;
            sci.mipLodBias   = 0.0f;
            // Capability belongs at the Vulkan owner boundary. Higher layers may
            // request a quality-tier value, but no caller can accidentally create
            // an invalid sampler on a device where anisotropy is unavailable or
            // request beyond the physical-device limit. Keep maxAnisotropy=1 when
            // disabled so the create-info remains a conventional identity value.
            const bool anisotropyEnabled =
                info.maxAnisotropy > 1.0f && dev.supportsAnisotropy();
            const float samplerAnisotropy = anisotropyEnabled
                ? std::min(info.maxAnisotropy,
                           dev.properties().limits.maxSamplerAnisotropy)
                : 1.0f;
            sci.anisotropyEnable = anisotropyEnabled ? VK_TRUE : VK_FALSE;
            sci.maxAnisotropy    = samplerAnisotropy;
            sci.compareEnable    = VK_FALSE;
            sci.minLod = 0.0f;
            sci.maxLod = (info.maxLod != VK_LOD_CLAMP_NONE)
                ? info.maxLod
                : ((m_mipLevels > 1) ? static_cast<float>(m_mipLevels) : 0.0f);
            sci.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;
            sci.unnormalizedCoordinates = VK_FALSE;
            VK_CHECK(vkCreateSampler(dev.logical(), &sci, nullptr, &m_sampler));
            if (sci.pNext == nullptr) {
                m_samplerState = SamplerState{
                    .flags = sci.flags,
                    .magFilter = sci.magFilter, .minFilter = sci.minFilter,
                    .mipmapMode = sci.mipmapMode,
                    .addressU = sci.addressModeU, .addressV = sci.addressModeV,
                    .addressW = sci.addressModeW, .mipLodBias = sci.mipLodBias,
                    .anisotropyEnabled = sci.anisotropyEnable == VK_TRUE,
                    .maxAnisotropy = sci.maxAnisotropy,
                    .compareEnabled = sci.compareEnable == VK_TRUE,
                    .compareOp = sci.compareOp, .minLod = sci.minLod, .maxLod = sci.maxLod,
                    .borderColor = sci.borderColor,
                    .unnormalizedCoordinates = sci.unnormalizedCoordinates == VK_TRUE};
            }
        }
    } catch (...) {
        destroy();
        throw;
    }
}

std::shared_ptr<Image> Image::makeLayer2DView(
    std::shared_ptr<Image> arrayOwner,
    std::uint32_t layerIndex) {
    if (!arrayOwner || !arrayOwner->m_ctx || arrayOwner->m_image == VK_NULL_HANDLE ||
        arrayOwner->m_info.depth != 1 || layerIndex >= arrayOwner->m_arrayLayers) {
        throw std::invalid_argument("Image::makeLayer2DView: invalid array owner or layer index");
    }

    std::shared_ptr<Image> slice(new Image());
    slice->m_ctx = arrayOwner->m_ctx;
    slice->m_arrayOwner = std::move(arrayOwner);
    slice->m_info = slice->m_arrayOwner->m_info;
    slice->m_info.arrayLayers = 1;
    slice->m_info.force2DArrayView = false;
    slice->m_info.exportFd = false;
    slice->m_image = slice->m_arrayOwner->m_image;
    slice->m_memory = VK_NULL_HANDLE;
    slice->m_mipLevels = slice->m_arrayOwner->m_mipLevels;
    slice->m_baseArrayLayer = layerIndex;
    slice->m_arrayLayers = 1;
    slice->m_allocationSize = slice->m_arrayOwner->m_arrayLayers > 0
        ? (slice->m_arrayOwner->m_allocationSize / slice->m_arrayOwner->m_arrayLayers)
        : 0U;
    slice->m_memoryProperties = slice->m_arrayOwner->m_memoryProperties;

    auto& dev = slice->m_ctx->device();
    try {
        VkImageViewCreateInfo ivi{};
        ivi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        ivi.image = slice->m_image;
        ivi.viewType = VK_IMAGE_VIEW_TYPE_2D;
        ivi.format = slice->m_info.format;
        ivi.subresourceRange.aspectMask = slice->m_info.aspect;
        ivi.subresourceRange.baseMipLevel = 0;
        ivi.subresourceRange.levelCount = slice->m_mipLevels;
        ivi.subresourceRange.baseArrayLayer = layerIndex;
        ivi.subresourceRange.layerCount = 1;
        VK_CHECK(vkCreateImageView(dev.logical(), &ivi, nullptr, &slice->m_view));

        if (slice->m_info.createSampler) {
            const auto& info = slice->m_info;
            VkSamplerCreateInfo sci{};
            sci.sType        = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
            sci.magFilter    = info.magFilter;
            sci.minFilter    = info.minFilter;
            sci.mipmapMode   = info.mipmapMode;
            sci.addressModeU = info.addressU;
            sci.addressModeV = info.addressV;
            sci.addressModeW = info.addressW;
            sci.mipLodBias   = 0.0f;
            const bool anisotropyEnabled =
                info.maxAnisotropy > 1.0f && dev.supportsAnisotropy();
            const float samplerAnisotropy = anisotropyEnabled
                ? std::min(info.maxAnisotropy,
                           dev.properties().limits.maxSamplerAnisotropy)
                : 1.0f;
            sci.anisotropyEnable = anisotropyEnabled ? VK_TRUE : VK_FALSE;
            sci.maxAnisotropy    = samplerAnisotropy;
            sci.compareEnable    = VK_FALSE;
            sci.minLod = 0.0f;
            sci.maxLod = (info.maxLod != VK_LOD_CLAMP_NONE)
                ? info.maxLod
                : ((slice->m_mipLevels > 1) ? static_cast<float>(slice->m_mipLevels) : 0.0f);
            sci.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;
            sci.unnormalizedCoordinates = VK_FALSE;
            VK_CHECK(vkCreateSampler(dev.logical(), &sci, nullptr, &slice->m_sampler));
            slice->m_samplerState = SamplerState{
                .flags = sci.flags,
                .magFilter = sci.magFilter, .minFilter = sci.minFilter,
                .mipmapMode = sci.mipmapMode,
                .addressU = sci.addressModeU, .addressV = sci.addressModeV,
                .addressW = sci.addressModeW, .mipLodBias = sci.mipLodBias,
                .anisotropyEnabled = sci.anisotropyEnable == VK_TRUE,
                .maxAnisotropy = sci.maxAnisotropy,
                .compareEnabled = sci.compareEnable == VK_TRUE,
                .compareOp = sci.compareOp, .minLod = sci.minLod, .maxLod = sci.maxLod,
                .borderColor = sci.borderColor,
                .unnormalizedCoordinates = sci.unnormalizedCoordinates == VK_TRUE};
        }
    } catch (...) {
        slice->destroy();
        throw;
    }
    return slice;
}

Image::~Image() { destroy(); }

int Image::exportFd() const {
    if (!m_info.exportFd || !m_ctx || m_memory == VK_NULL_HANDLE) return -1;

    const VkDevice device = m_ctx->device().logical();
    const auto getMemoryFd = reinterpret_cast<PFN_vkGetMemoryFdKHR>(
        vkGetDeviceProcAddr(device, "vkGetMemoryFdKHR"));
    if (!getMemoryFd) return -1;

    VkMemoryGetFdInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR;
    info.memory = m_memory;
    info.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT_KHR;

    int fd = -1;
    return getMemoryFd(device, &info, &fd) == VK_SUCCESS ? fd : -1;
}

void Image::destroy() noexcept {
    if (!m_ctx) return;
    auto dev = m_ctx->device().logical();
    if (dev == VK_NULL_HANDLE) return;
    if (m_sampler) { vkDestroySampler(dev, m_sampler, nullptr); m_sampler = VK_NULL_HANDLE; }
    m_samplerState.reset();
    if (m_view)    { vkDestroyImageView(dev, m_view, nullptr);  m_view = VK_NULL_HANDLE; }
    if (!m_arrayOwner) {
        if (m_image)  { vkDestroyImage(dev, m_image, nullptr);  m_image = VK_NULL_HANDLE; }
        if (m_memory) { m_ctx->freeMemory(m_memory);            m_memory = VK_NULL_HANDLE; }
    } else {
        m_image = VK_NULL_HANDLE;
        m_memory = VK_NULL_HANDLE;
        m_arrayOwner.reset();
    }
    m_allocationSize = 0U;
    m_memoryProperties = 0;
}

void Image::uploadStaged(const void* srcData, VkDeviceSize bytes) {
    if (bytes == 0) return;
    if (!srcData)
        throw std::invalid_argument("Image::uploadStaged requires source data");
    if (m_info.aspect != VK_IMAGE_ASPECT_COLOR_BIT &&
        m_info.aspect != VK_IMAGE_ASPECT_DEPTH_BIT &&
        m_info.aspect != VK_IMAGE_ASPECT_STENCIL_BIT)
        throw std::logic_error("Image::uploadStaged requires one color, depth or stencil aspect");
    if (m_info.samples != VK_SAMPLE_COUNT_1_BIT ||
        (m_info.usage & VK_IMAGE_USAGE_TRANSFER_DST_BIT) == 0 ||
        (m_info.usage & VK_IMAGE_USAGE_SAMPLED_BIT) == 0) {
        throw std::logic_error("Image::uploadStaged requires a single-sample sampled transfer destination");
    }
    if (m_info.explicitMipLevels > 1 && !m_info.generateMips) {
        throw std::logic_error(
            "Image::uploadStaged cannot populate an explicit multi-mip image; "
            "use the multi-region upload path with a complete payload");
    }
    const auto block = detail::imageCopyBlock(m_info.format, m_info.aspect);
    if (m_info.depth != 1 && (block.width != 1 || block.height != 1))
        throw std::logic_error("Image::uploadStaged compressed formats support only 2D images");
    const auto expectedBytes = detail::tightlyPackedImageCopyBytes(
        m_info.format, m_info.aspect, {m_info.width, m_info.height, m_info.depth});
    if (bytes != expectedBytes)
        throw std::invalid_argument("Image::uploadStaged requires the exact base-level byte count");
    auto& dev = m_ctx->device();
    if (m_mipLevels > 1) {
        if (m_info.width > static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max()) ||
            m_info.height > static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max()) ||
            m_info.depth > static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max()))
            throw std::logic_error("Image::uploadStaged mip extent exceeds signed blit offsets");
        if (m_info.aspect != VK_IMAGE_ASPECT_COLOR_BIT ||
            (m_info.usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) == 0)
            throw std::logic_error("Image::uploadStaged mip generation requires color transfer source usage");
        VkFormatProperties properties{};
        vkGetPhysicalDeviceFormatProperties(dev.physical(), m_info.format, &properties);
        constexpr VkFormatFeatureFlags required = VK_FORMAT_FEATURE_BLIT_SRC_BIT |
            VK_FORMAT_FEATURE_BLIT_DST_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
        if ((properties.optimalTilingFeatures & required) != required)
            throw VulkanError("Image::uploadStaged format cannot generate linear mipmaps",
                              VK_ERROR_FORMAT_NOT_SUPPORTED);
    }

    Buffer staging(*m_ctx, bytes,
                   VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                   BufferLocation::HostVisible);
    staging.writeUncounted(srcData, bytes, 0);
    m_ctx->recordNativeUploadHostStaging(bytes);

    // Declared after staging: commands retire before staging is destroyed.
    ColdGraphicsCommands commands(dev);
    const VkCommandBuffer cmd = commands.commandBuffer();

    // Helper: emit one image-memory barrier scoped to a mip range.
    auto barrier = [&](std::uint32_t baseMip, std::uint32_t mipCount,
                        VkImageLayout oldL, VkImageLayout newL,
                        VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAcc,
                        VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAcc) {
        VkImageMemoryBarrier2 b{};
        b.sType         = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
        b.srcStageMask  = srcStage;
        b.srcAccessMask = srcAcc;
        b.dstStageMask  = dstStage;
        b.dstAccessMask = dstAcc;
        b.oldLayout     = oldL;
        b.newLayout     = newL;
        b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image         = m_image;
        b.subresourceRange = { m_info.aspect, baseMip, mipCount, m_baseArrayLayer, 1 };
        VkDependencyInfo di{};
        di.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
        di.imageMemoryBarrierCount = 1;
        di.pImageMemoryBarriers    = &b;
        vkCmdPipelineBarrier2(cmd, &di);
    };

    // UNDEFINED → TRANSFER_DST on the entire mip chain. Mip 0 is about to
    // receive the buffer copy; mips 1..N-1 will receive blit destinations
    // below. Putting them all in TRANSFER_DST up-front keeps the per-mip
    // transition pattern uniform inside the blit loop.
    barrier(0, m_mipLevels,
            VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
            VK_PIPELINE_STAGE_2_COPY_BIT |
                (m_mipLevels > 1 ? VK_PIPELINE_STAGE_2_BLIT_BIT : 0),
            VK_ACCESS_2_TRANSFER_WRITE_BIT);

    // Copy buffer → mip 0.
    VkBufferImageCopy region{};
    region.bufferOffset      = 0;
    region.bufferRowLength   = 0;
    region.bufferImageHeight = 0;
    region.imageSubresource.aspectMask     = m_info.aspect;
    region.imageSubresource.mipLevel       = 0;
    region.imageSubresource.baseArrayLayer = m_baseArrayLayer;
    region.imageSubresource.layerCount     = 1;
    region.imageOffset = {0, 0, 0};
    region.imageExtent = {m_info.width, m_info.height, m_info.depth};
    vkCmdCopyBufferToImage(cmd, staging.handle(), m_image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                           1, &region);

    if (m_mipLevels > 1) {
        // Mip-chain blit ladder. After the buffer copy, mip 0 holds the
        // full-resolution texels. We blit mip i-1 → mip i (linear filter,
        // half-res per hop) until mip N-1 = 1×1. The classic generation
        // scheme — Vulkan-Samples / VkGuide / the spec's own example all
        // use this pattern. All O(mips) blits share one cold submission;
        // the same base-level staging allocation supplies the whole chain.
        std::int32_t srcW = static_cast<std::int32_t>(m_info.width);
        std::int32_t srcH = static_cast<std::int32_t>(m_info.height);
        std::int32_t srcD = static_cast<std::int32_t>(m_info.depth);
        for (std::uint32_t i = 1; i < m_mipLevels; ++i) {
            // Source mip just received either the buffer copy (i=1) or a
            // previous blit (i>1). Flip it to TRANSFER_SRC. Synchronization2
            // COPY does not include BLIT: name the actual producer so the next
            // level cannot read before the previous level's write completes.
            const VkPipelineStageFlags2 producer = i == 1
                ? VK_PIPELINE_STAGE_2_COPY_BIT : VK_PIPELINE_STAGE_2_BLIT_BIT;
            barrier(i - 1, 1,
                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                    VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                    producer, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_BLIT_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);

            const std::int32_t dstW = std::max(srcW >> 1, 1);
            const std::int32_t dstH = std::max(srcH >> 1, 1);
            const std::int32_t dstD = std::max(srcD >> 1, 1);
            VkImageBlit blit{};
            blit.srcSubresource.aspectMask = m_info.aspect;
            blit.srcSubresource.mipLevel   = i - 1;
            blit.srcSubresource.baseArrayLayer = m_baseArrayLayer;
            blit.srcSubresource.layerCount = 1;
            blit.srcOffsets[0]             = {0, 0, 0};
            blit.srcOffsets[1]             = {srcW, srcH, srcD};
            blit.dstSubresource.aspectMask = m_info.aspect;
            blit.dstSubresource.mipLevel   = i;
            blit.dstSubresource.baseArrayLayer = m_baseArrayLayer;
            blit.dstSubresource.layerCount = 1;
            blit.dstOffsets[0]             = {0, 0, 0};
            blit.dstOffsets[1]             = {dstW, dstH, dstD};
            vkCmdBlitImage(cmd,
                m_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                m_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                1, &blit, VK_FILTER_LINEAR);

            srcW = dstW;
            srcH = dstH;
            srcD = dstD;
        }

        // Final transitions: mips 0..N-2 are TRANSFER_SRC, mip N-1 is
        // TRANSFER_DST. Two barriers cover the whole chain.
        barrier(0, m_mipLevels - 1,
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_PIPELINE_STAGE_2_BLIT_BIT,            VK_ACCESS_2_TRANSFER_READ_BIT,
                VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        barrier(m_mipLevels - 1, 1,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_PIPELINE_STAGE_2_BLIT_BIT,            VK_ACCESS_2_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    } else {
        // No-mip path — TRANSFER_DST → SHADER_READ_ONLY directly.
        barrier(0, 1,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_PIPELINE_STAGE_2_COPY_BIT,            VK_ACCESS_2_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    }

    commands.submitAndWait();
    m_ctx->recordNativeUploadImageCopy(bytes, true);
}

void Image::uploadMipChainStaged(
    const void* data,
    VkDeviceSize totalBytes,
    std::span<const MipUploadSlice> mips) {
    if (!data)
        throw std::invalid_argument("Image::uploadMipChainStaged requires source data");
    if (totalBytes == 0)
        throw std::invalid_argument("Image::uploadMipChainStaged requires nonzero totalBytes");
    if (mips.empty())
        throw std::invalid_argument("Image::uploadMipChainStaged requires at least one mip slice");
    if (m_info.depth != 1 || m_info.samples != VK_SAMPLE_COUNT_1_BIT ||
        (m_info.usage & VK_IMAGE_USAGE_TRANSFER_DST_BIT) == 0 ||
        (m_info.usage & VK_IMAGE_USAGE_SAMPLED_BIT) == 0) {
        throw std::logic_error("Image::uploadMipChainStaged requires a 2D single-sample sampled transfer destination");
    }
    if (mips.size() != m_mipLevels) {
        throw std::invalid_argument("Image::uploadMipChainStaged requires one slice per image mip level");
    }

    // Graphics copies require format-block alignment as well as our 4-byte
    // staging alignment (e.g. BC7/ASTC and RGBA32F require 16, RGBA16F 8).
    const VkDeviceSize copyOffsetAlignment = std::max<VkDeviceSize>(
        4, detail::imageCopyBlock(m_info.format, m_info.aspect).bytes);

    std::vector<VkBufferImageCopy> regions;
    regions.reserve(mips.size());
    for (std::uint32_t expectedLevel = 0; expectedLevel < m_mipLevels; ++expectedLevel) {
        const auto& slice = mips[expectedLevel];
        if (slice.level != expectedLevel) {
            throw std::invalid_argument("Image::uploadMipChainStaged: slice levels must be contiguous 0..mipLevels-1");
        }
        const std::uint32_t expectedWidth = std::max(1u, m_info.width >> expectedLevel);
        const std::uint32_t expectedHeight = std::max(1u, m_info.height >> expectedLevel);
        if (slice.width != expectedWidth || slice.height != expectedHeight) {
            throw std::invalid_argument("Image::uploadMipChainStaged: slice extent does not match mip level dimensions");
        }
        if (slice.byteOffset % copyOffsetAlignment != 0) {
            throw std::invalid_argument("Image::uploadMipChainStaged: slice byteOffset must align to 4 bytes and the format block size");
        }
        const VkDeviceSize requiredBytes = detail::tightlyPackedImageCopyBytes(
            m_info.format, m_info.aspect, {slice.width, slice.height, 1});
        if (slice.byteSize != requiredBytes) {
            throw std::invalid_argument("Image::uploadMipChainStaged: slice byteSize does not match tightly packed mip footprint");
        }
        if (slice.byteOffset > totalBytes || slice.byteSize > totalBytes - slice.byteOffset) {
            throw std::invalid_argument("Image::uploadMipChainStaged: slice byte range exceeds totalBytes");
        }
        VkBufferImageCopy region{};
        region.bufferOffset = slice.byteOffset;
        region.bufferRowLength = 0;
        region.bufferImageHeight = 0;
        region.imageSubresource.aspectMask = m_info.aspect;
        region.imageSubresource.mipLevel = slice.level;
        region.imageSubresource.baseArrayLayer = m_baseArrayLayer;
        region.imageSubresource.layerCount = 1;
        region.imageOffset = {0, 0, 0};
        region.imageExtent = {slice.width, slice.height, 1};
        regions.push_back(region);
    }

    Buffer staging(*m_ctx, totalBytes,
                   VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                   BufferLocation::HostVisible);
    staging.writeUncounted(data, totalBytes, 0);
    m_ctx->recordNativeUploadHostStaging(totalBytes);

    auto& dev = m_ctx->device();
    ColdGraphicsCommands commands(dev);
    const VkCommandBuffer cmd = commands.commandBuffer();

    auto barrier = [&](std::uint32_t baseMip, std::uint32_t mipCount,
                       VkImageLayout oldL, VkImageLayout newL,
                       VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAcc,
                       VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAcc) {
        VkImageMemoryBarrier2 b{};
        b.sType         = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
        b.srcStageMask  = srcStage;
        b.srcAccessMask = srcAcc;
        b.dstStageMask  = dstStage;
        b.dstAccessMask = dstAcc;
        b.oldLayout     = oldL;
        b.newLayout     = newL;
        b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image         = m_image;
        b.subresourceRange = { m_info.aspect, baseMip, mipCount, m_baseArrayLayer, 1 };
        VkDependencyInfo di{};
        di.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
        di.imageMemoryBarrierCount = 1;
        di.pImageMemoryBarriers    = &b;
        vkCmdPipelineBarrier2(cmd, &di);
    };

    // 1. Transition all m_mipLevels from VK_IMAGE_LAYOUT_UNDEFINED to VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL
    barrier(0, m_mipLevels,
            VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
            VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);

    // 2. Call vkCmdCopyBufferToImage
    vkCmdCopyBufferToImage(cmd, staging.handle(), m_image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                           static_cast<std::uint32_t>(regions.size()), regions.data());

    // 3. Transition all m_mipLevels from VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL to VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
    barrier(0, m_mipLevels,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

    commands.submitAndWait();
    m_ctx->recordNativeUploadImageCopy(totalBytes, true);
}

void Image::primeLayout(VkImageLayout layout) {
    auto& dev = m_ctx->device();

    ColdGraphicsCommands commands(dev);
    const VkCommandBuffer cmd = commands.commandBuffer();

    // UNDEFINED → target layout across the entire mip chain. srcStage
    // TOP_OF_PIPE / no access: nothing has touched the image yet. dstStage
    // ALL_COMMANDS: the first consumer may be compute (Hi-Z occlusion
    // sampling) or a fragment shader — this is a one-shot, not hot-path
    // synchronization, so the broadest scope is the correct trade.
    VkImageMemoryBarrier2 b{};
    b.sType         = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    b.srcStageMask  = VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT;
    b.srcAccessMask = 0;
    b.dstStageMask  = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    b.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    b.oldLayout     = VK_IMAGE_LAYOUT_UNDEFINED;
    b.newLayout     = layout;
    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image         = m_image;
    b.subresourceRange = { m_info.aspect, 0, m_mipLevels, m_baseArrayLayer, m_arrayLayers };
    VkDependencyInfo di{};
    di.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    di.imageMemoryBarrierCount = 1;
    di.pImageMemoryBarriers    = &b;
    vkCmdPipelineBarrier2(cmd, &di);

    commands.submitAndWait();
}

}  // namespace mgfx::vk
