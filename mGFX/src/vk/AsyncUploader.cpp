#include "mgfx/vk/AsyncUploader.h"
#include "mgfx/vk/Common.h"
#include "mgfx/vk/Image.h"
#include "ImageCopyFootprint.h"
#include <algorithm>
#include <array>
#include <exception>
#include <stdexcept>
#include <cstring>
#include <limits>

namespace mgfx::vk {

AsyncUploader::AsyncUploader(const Context& ctx, const AsyncUploaderConfig& cfg)
    : m_ctx(ctx), m_cfg(cfg) {
    if (cfg.maxStagingBytes == 0 || cfg.maxStagingBlocks == 0 || cfg.maxStagingBlocks > 4096
        || cfg.stagingBlockBytes == 0 || cfg.stagingBlockBytes > cfg.maxStagingBytes)
        throw std::invalid_argument("AsyncUploader: invalid staging budget");
    VkCommandPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    poolInfo.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT | VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    poolInfo.queueFamilyIndex = m_ctx.device().queueFamilies().transfer;

    VK_CHECK(vkCreateCommandPool(m_ctx.device().logical(), &poolInfo, nullptr, &m_cmdPool));

    try {
        m_batches.resize(MAX_BATCHES);
        for (std::size_t i = 0; i < MAX_BATCHES; ++i) {
            m_batches[i].stagingBuffers.reserve(cfg.maxStagingBlocks);
            VkCommandBufferAllocateInfo allocInfo{};
            allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
            allocInfo.commandPool = m_cmdPool;
            allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            allocInfo.commandBufferCount = 1;

            VK_CHECK(vkAllocateCommandBuffers(m_ctx.device().logical(), &allocInfo,
                                              &m_batches[i].cmdBuffer));

            VkFenceCreateInfo fenceInfo{};
            fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
            fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;
            VK_CHECK(vkCreateFence(m_ctx.device().logical(), &fenceInfo, nullptr,
                                   &m_batches[i].fence));
        }
    } catch (...) {
        // A throwing constructor has no destructor. Retire every handle already
        // published into the partially built owner before rethrowing. Destroying
        // the command pool releases any command buffers allocated from it.
        for (auto& batch : m_batches) {
            if (batch.fence != VK_NULL_HANDLE) {
                vkDestroyFence(m_ctx.device().logical(), batch.fence, nullptr);
                batch.fence = VK_NULL_HANDLE;
            }
        }
        if (m_cmdPool != VK_NULL_HANDLE) {
            vkDestroyCommandPool(m_ctx.device().logical(), m_cmdPool, nullptr);
            m_cmdPool = VK_NULL_HANDLE;
        }
        throw;
    }
}

AsyncUploader::~AsyncUploader() {
    try {
        // An earlier fault rejects new work, but does not by itself make
        // accepted work pending forever. Retire it without resubmitting or
        // reporting an already-settled non-loss fault as a cleanup failure.
        std::lock_guard<std::mutex> lock(m_mutex);
        // The pool is about to be destroyed: completed commands need no reset.
        if (m_failure != VK_ERROR_DEVICE_LOST) waitAllLocked(false);
    } catch (...) {
        // The native loss latch precedes diagnostic allocation, so cleanup is
        // still safe if constructing its VulkanError itself ran out of memory.
        if (m_failure != VK_ERROR_DEVICE_LOST) std::terminate();
    }
    for (auto& batch : m_batches) {
        cleanupBatch(batch);
        if (batch.fence != VK_NULL_HANDLE) {
            vkDestroyFence(m_ctx.device().logical(), batch.fence, nullptr);
            batch.fence = VK_NULL_HANDLE;
        }
    }
    if (m_cmdPool != VK_NULL_HANDLE) {
        vkDestroyCommandPool(m_ctx.device().logical(), m_cmdPool, nullptr);
        m_cmdPool = VK_NULL_HANDLE;
    }
}

AsyncUploaderStatus AsyncUploader::status() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return {
        .firstFailure = m_failure,
        .failedOperation = m_failureOperation,
        .retainedStagingBytes = m_retainedStagingBytes,
        .retainedStagingBlocks = m_retainedStagingBlocks,
    };
}

void AsyncUploader::checkResultLocked(VkResult result, const char* operation) {
    if (result == VK_SUCCESS) return;
    // Publish the fault before fallible diagnostic construction. A later loss
    // must reach reconstruction-aware callers even after a different failure.
    if (m_failure == VK_SUCCESS || result == VK_ERROR_DEVICE_LOST) {
        m_failure = result;
        m_failureOperation = operation;
    }
    throwVk(operation, result, __FILE__, __LINE__);
}

void AsyncUploader::requireHealthyLocked() const {
    if (m_failure != VK_SUCCESS)
        throwVk(m_failureOperation, m_failure, __FILE__, __LINE__);
}

void AsyncUploader::destroyStagingBuffer(StagingBuffer& staging) noexcept {
    const VkDevice device = m_ctx.device().logical();
    if (staging.mapped != nullptr && staging.memory != VK_NULL_HANDLE) {
        vkUnmapMemory(device, staging.memory);
        staging.mapped = nullptr;
    }
    if (staging.buffer != VK_NULL_HANDLE) {
        vkDestroyBuffer(device, staging.buffer, nullptr);
        staging.buffer = VK_NULL_HANDLE;
    }
    if (staging.memory != VK_NULL_HANDLE) {
        m_ctx.freeMemory(staging.memory);
        staging.memory = VK_NULL_HANDLE;
    }
    staging.size = 0;
    staging.offset = 0;
    staging.allocationBytes = 0;
}

void AsyncUploader::cleanupBatch(TransferBatch& batch) {
    auto release = [this](StagingBuffer& staging) {
        if (staging.buffer != VK_NULL_HANDLE) {
            m_retainedStagingBytes -= staging.allocationBytes;
            --m_retainedStagingBlocks;
        }
        destroyStagingBuffer(staging);
    };
    for (auto& staging : batch.stagingBuffers) {
        release(staging);
    }
    batch.stagingBuffers.clear();
    release(batch.currentStaging);
    batch.bufferCopyBytes = batch.imageCopyBytes = 0;
}

void AsyncUploader::recycleBatchLocked(TransferBatch& batch) {
    // Caller established completion and changed the state before this fallible
    // reset. Reset failure must not leave a retired batch looking pending.
    cleanupBatch(batch);
    checkResultLocked(vkResetCommandBuffer(batch.cmdBuffer, 0),
                      "vkResetCommandBuffer(AsyncUploader)");
    batch.state = BatchState::Initial;
}

void AsyncUploader::beginCommand(TransferBatch& batch) {
    requireHealthyLocked();
    if (batch.state == BatchState::Pending) {
        checkResultLocked(vkWaitForFences(m_ctx.device().logical(), 1, &batch.fence,
                                          VK_TRUE, UINT64_MAX),
                          "vkWaitForFences(AsyncUploader reuse)");
        batch.state = BatchState::Invalid; // completed one-time submission
        recycleBatchLocked(batch);
    }

    if (batch.state == BatchState::Initial) {
        VkCommandBufferBeginInfo beginInfo{};
        beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        const VkResult begun = vkBeginCommandBuffer(batch.cmdBuffer, &beginInfo);
        batch.state = begun == VK_SUCCESS ? BatchState::Recording : BatchState::Invalid;
        checkResultLocked(begun, "vkBeginCommandBuffer(AsyncUploader)");
    }
    if (batch.state != BatchState::Recording)
        throw std::logic_error("AsyncUploader batch is not recordable");
}

void AsyncUploader::ensureStagingCapacity(TransferBatch& batch, std::size_t size) {
    if (batch.currentStaging.buffer != VK_NULL_HANDLE &&
        batch.currentStaging.offset <= batch.currentStaging.size &&
        batch.currentStaging.size - batch.currentStaging.offset >= size) {
        return;
    }

    // Reclaim completed batches without adding a budget-driven blocking wait.
    for (auto& other : m_batches) {
        if (&other == &batch || other.state != BatchState::Pending) continue;
        const auto result = vkGetFenceStatus(m_ctx.device().logical(), other.fence);
        if (result == VK_SUCCESS) {
            other.state = BatchState::Invalid;
            recycleBatchLocked(other);
        } else if (result != VK_NOT_READY) {
            checkResultLocked(result, "vkGetFenceStatus(AsyncUploader)");
        }
    }

    const std::size_t bytes = std::max<std::size_t>(m_cfg.stagingBlockBytes, size);
    if (m_retainedStagingBlocks >= m_cfg.maxStagingBlocks ||
        bytes > m_cfg.maxStagingBytes - m_retainedStagingBytes) {
        throw UploadCapacityError("AsyncUploader: staging budget exhausted");
    }

    // Build a complete candidate before retiring the current staging buffer.
    // Vulkan allocation/bind/map are fallible; publishing raw handles early
    // would leave duplicated ownership or leaked partial objects on exception.
    StagingBuffer candidate;
    candidate.size = bytes;

    try {
        VkBufferCreateInfo bufferInfo{};
        bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bufferInfo.size = candidate.size;
        bufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

        checkResultLocked(vkCreateBuffer(m_ctx.device().logical(), &bufferInfo, nullptr,
                                         &candidate.buffer),
                          "vkCreateBuffer(AsyncUploader staging)");

        VkMemoryRequirements memRequirements{};
        vkGetBufferMemoryRequirements(m_ctx.device().logical(), candidate.buffer,
                                      &memRequirements);
        if (memRequirements.size > m_cfg.maxStagingBytes - m_retainedStagingBytes) {
            throw UploadCapacityError("AsyncUploader: staging allocation exceeds byte budget");
        }

        VkMemoryAllocateInfo allocInfo{};
        allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        allocInfo.allocationSize = memRequirements.size;
        allocInfo.memoryTypeIndex = findMemoryType(
            m_ctx.device().memoryProps(), memRequirements.memoryTypeBits,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);

        checkResultLocked(m_ctx.allocateMemory(&allocInfo, nullptr, &candidate.memory),
                          "allocateMemory(AsyncUploader staging)");
        checkResultLocked(vkBindBufferMemory(m_ctx.device().logical(), candidate.buffer,
                                             candidate.memory, 0),
                          "vkBindBufferMemory(AsyncUploader staging)");
        checkResultLocked(vkMapMemory(m_ctx.device().logical(), candidate.memory, 0,
                                      candidate.size, 0, &candidate.mapped),
                          "vkMapMemory(AsyncUploader staging)");

        candidate.offset = 0;
        candidate.allocationBytes = memRequirements.size;

        // Only now is the candidate publishable. push_back is also fallible; if
        // it throws, the catch below destroys the candidate and the old current
        // staging buffer remains the sole owner.
        if (batch.currentStaging.buffer != VK_NULL_HANDLE) {
            batch.stagingBuffers.push_back(batch.currentStaging);
        }
        batch.currentStaging = candidate;
        candidate = StagingBuffer{};
        m_retainedStagingBytes += memRequirements.size;
        ++m_retainedStagingBlocks;
    } catch (...) {
        destroyStagingBuffer(candidate);
        throw;
    }
}

void AsyncUploader::uploadBuffer(const Buffer& dst, std::size_t offset, std::size_t size,
                                 const void* data,
                                 VkPipelineStageFlags2 dstStageMask,
                                 VkAccessFlags2 dstAccessMask) {
    if (dst.handle() == VK_NULL_HANDLE ||
        (dst.usage() & VK_BUFFER_USAGE_TRANSFER_DST_BIT) == 0) {
        throw std::invalid_argument(
            "AsyncUploader::uploadBuffer: Buffer must be a live transfer destination");
    }
    // Check the offset first: offset + size could wrap before comparison.
    if (offset > dst.size() || size > dst.size() - offset) {
        throw std::invalid_argument("AsyncUploader::uploadBuffer: destination range out of bounds");
    }
    uploadBuffer(dst.handle(), offset, size, data, dstStageMask, dstAccessMask);
}

void AsyncUploader::uploadBuffer(VkBuffer dst, std::size_t offset, std::size_t size,
                                 const void* data,
                                 VkPipelineStageFlags2 dstStageMask,
                                 VkAccessFlags2 dstAccessMask) {
    if (dst == VK_NULL_HANDLE) {
        throw std::invalid_argument("AsyncUploader::uploadBuffer: null destination buffer");
    }
    if (!data || size == 0) {
        throw std::invalid_argument("AsyncUploader::uploadBuffer: empty source payload");
    }
    if (dstStageMask == VK_PIPELINE_STAGE_2_NONE || dstAccessMask == VK_ACCESS_2_NONE) {
        throw std::invalid_argument(
            "AsyncUploader::uploadBuffer: destination consumer scope must be explicit");
    }
    if (size > std::numeric_limits<VkDeviceSize>::max() - offset) {
        throw std::invalid_argument("AsyncUploader::uploadBuffer: destination range overflow");
    }
    // A fixed staging policy shared with image payloads. Only the source base
    // is aligned; arbitrary destination offsets and exact byte lengths remain.
    constexpr std::size_t kBufferCopyPadding = 15;
    if (size > std::numeric_limits<std::size_t>::max() - kBufferCopyPadding) {
        throw std::invalid_argument("AsyncUploader::uploadBuffer: staging reservation overflow");
    }

    if (size > m_cfg.maxStagingBytes) {
        throw UploadCapacityError("AsyncUploader: payload exceeds staging byte budget");
    }

    std::lock_guard<std::mutex> lock(m_mutex);
    TransferBatch& batch = m_batches[m_currentBatchIndex];
    beginCommand(batch);
    ensureStagingCapacity(batch, size + kBufferCopyPadding);
    const std::size_t stagingOffset =
        (batch.currentStaging.offset + kBufferCopyPadding) & ~kBufferCopyPadding;
    if (stagingOffset > batch.currentStaging.size ||
        size > batch.currentStaging.size - stagingOffset) {
        throw std::runtime_error("AsyncUploader::uploadBuffer: staging capacity invariant failed");
    }

    std::memcpy(static_cast<char*>(batch.currentStaging.mapped) + stagingOffset,
                data, size);
    m_ctx.recordNativeUploadHostStaging(size);

    VkBufferCopy copyRegion{};
    copyRegion.srcOffset = stagingOffset;
    copyRegion.dstOffset = offset;
    copyRegion.size = size;

    vkCmdCopyBuffer(batch.cmdBuffer, batch.currentStaging.buffer, dst, 1, &copyRegion);
    batch.bufferCopyBytes += size;

    const uint32_t transferFamily = m_ctx.device().queueFamilies().transfer;
    const uint32_t graphicsFamily = m_ctx.device().queueFamilies().graphics;

    VkBufferMemoryBarrier2 barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
    barrier.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    barrier.buffer = dst;
    barrier.offset = offset;
    barrier.size = size;

    if (transferFamily != graphicsFamily) {
        // Release ownership only. The matching graphics-queue acquire carries
        // the real first-consumer destination scope at frame ingress.
        barrier.dstStageMask = VK_PIPELINE_STAGE_2_NONE;
        barrier.dstAccessMask = VK_ACCESS_2_NONE;
        barrier.srcQueueFamilyIndex = transferFamily;
        barrier.dstQueueFamilyIndex = graphicsFamily;
    } else {
        // Same-family uploads still need a memory dependency: queue order alone
        // is an execution dependency, not a declaration that transfer writes are
        // visible to the first consumer.
        barrier.dstStageMask = dstStageMask;
        barrier.dstAccessMask = dstAccessMask;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    }

    VkDependencyInfo dependency{};
    dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dependency.bufferMemoryBarrierCount = 1;
    dependency.pBufferMemoryBarriers = &barrier;
    vkCmdPipelineBarrier2(batch.cmdBuffer, &dependency);

    batch.currentStaging.offset = stagingOffset + size;
}

void AsyncUploader::uploadImage(VkImage dst, VkExtent3D extent, VkFormat format,
                                std::uint32_t baseMipLevel, std::uint32_t mipLevels,
                                std::uint32_t baseArrayLayer, std::uint32_t layerCount,
                                const void* data, std::size_t size) {
    if (mipLevels != 1)
        throw std::invalid_argument("AsyncUploader::uploadImage requires exactly one mip region");
    if (extent.depth > 1 && layerCount != 1)
        throw std::invalid_argument("AsyncUploader::uploadImage cannot combine volume depth and array layers");
    const auto expectedBytes = detail::tightlyPackedImageCopyBytes(
        format, VK_IMAGE_ASPECT_COLOR_BIT, extent, layerCount);
    if (size != expectedBytes)
        throw std::invalid_argument("AsyncUploader::uploadImage requires the exact region byte count");
    const ImageUploadRegion region{
        .dataOffset = 0,
        .dataSize = size,
        .extent = extent,
        .mipLevel = baseMipLevel,
        .baseArrayLayer = baseArrayLayer,
        .layerCount = layerCount,
    };
    recordImageRegions(dst,
                       VK_IMAGE_ASPECT_COLOR_BIT,
                       baseMipLevel,
                       mipLevels,
                       baseArrayLayer,
                       layerCount,
                       data,
                       size,
                       std::span<const ImageUploadRegion>(&region, 1),
                       VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                       VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}

void AsyncUploader::uploadImageMipChain(VkImage dst, VkFormat format,
                                        std::uint32_t baseMipLevel,
                                        std::uint32_t baseArrayLayer, std::uint32_t layerCount,
                                        std::span<const ImageMipUpload> levels,
                                        const void* data, std::size_t size) {
    if (!dst || !data || levels.empty() || levels.size() > 32 || layerCount == 0
        || baseMipLevel > std::numeric_limits<std::uint32_t>::max() - levels.size()
        || baseArrayLayer > std::numeric_limits<std::uint32_t>::max() - layerCount)
        throw std::invalid_argument("AsyncUploader: invalid image copy shape");
    if (format != VK_FORMAT_R8G8B8A8_UNORM && format != VK_FORMAT_R8G8B8A8_SRGB
        && format != VK_FORMAT_B8G8R8A8_UNORM && format != VK_FORMAT_B8G8R8A8_SRGB)
        throw std::invalid_argument("AsyncUploader: only RGBA8/BGRA8 initialization is supported");
    std::array<ImageUploadRegion, 32> regions{};
    std::size_t required = 0;
    for (std::size_t i = 0; i < levels.size(); ++i) {
        const auto& level = levels[i];
        const auto extent = level.extent;
        if (extent.width == 0 || extent.height == 0 || extent.depth == 0 || level.offset != required)
            throw std::invalid_argument("AsyncUploader: invalid packed mip level");
        if (i > 0) {
            const auto previous = levels[i - 1].extent;
            if ((previous.width == 1 && previous.height == 1 && previous.depth == 1)
                || extent.width != std::max(1U, previous.width / 2U)
                || extent.height != std::max(1U, previous.height / 2U)
                || extent.depth != std::max(1U, previous.depth / 2U))
                throw std::invalid_argument("AsyncUploader: mip dimensions do not form a halving chain");
        }
        std::size_t bytes = 4;
        for (auto dimension : {extent.width, extent.height, extent.depth, layerCount}) {
            if (dimension > (std::numeric_limits<std::size_t>::max() - required) / bytes)
                throw std::invalid_argument("AsyncUploader: image payload overflow");
            bytes *= dimension;
        }
        required += bytes;
        regions[i] = ImageUploadRegion{
            .dataOffset = level.offset,
            .dataSize = bytes,
            .extent = extent,
            .mipLevel = baseMipLevel + static_cast<std::uint32_t>(i),
            .baseArrayLayer = baseArrayLayer,
            .layerCount = layerCount,
        };
    }
    if (size != required)
        throw std::invalid_argument("AsyncUploader: image byte size does not match shape");
    recordImageRegions(dst,
                       VK_IMAGE_ASPECT_COLOR_BIT,
                       baseMipLevel,
                       static_cast<std::uint32_t>(levels.size()),
                       baseArrayLayer,
                       layerCount,
                       data,
                       size,
                       std::span<const ImageUploadRegion>(regions.data(), levels.size()),
                       VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                       VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}

void AsyncUploader::uploadImageRegions(
    const Image& dst,
    const void* data,
    std::size_t size,
    std::span<const ImageUploadRegion> regions,
    VkPipelineStageFlags2 dstStageMask,
    VkAccessFlags2 dstAccessMask) {
    constexpr auto requiredUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    if (dst.handle() == VK_NULL_HANDLE ||
        dst.aspect() != VK_IMAGE_ASPECT_COLOR_BIT ||
        dst.samples() != VK_SAMPLE_COUNT_1_BIT ||
        (dst.usage() & requiredUsage) != requiredUsage) {
        throw std::invalid_argument(
            "AsyncUploader::uploadImageRegions: requires a sampled single-sample transfer-destination color Image");
    }
    // The complete uint32 extent chain has at most 32 levels. Fixed coverage
    // storage avoids allocation and rejects duplicates independently of order.
    constexpr auto maxMips = std::numeric_limits<std::uint32_t>::digits;
    const auto mipLevels = dst.mipLevels();
    if (!data || size == 0 || dst.width() == 0 || dst.height() == 0 || dst.depth() == 0 ||
        mipLevels == 0 || mipLevels > maxMips || regions.size() != mipLevels) {
        throw std::invalid_argument(
            "AsyncUploader::uploadImageRegions: requires source bytes and one region per Image mip");
    }
    const auto block = detail::imageCopyBlock(dst.format(), dst.aspect());
    std::array<bool, maxMips> covered{};
    for (const auto& region : regions) {
        if (region.mipLevel >= mipLevels || covered[region.mipLevel] ||
            region.baseArrayLayer != 0 || region.layerCount != 1) {
            throw std::invalid_argument(
                "AsyncUploader::uploadImageRegions: duplicate/out-of-range mip or non-single-layer region");
        }
        const VkExtent3D extent{
            std::max(1u, dst.width() >> region.mipLevel),
            std::max(1u, dst.height() >> region.mipLevel),
            std::max(1u, dst.depth() >> region.mipLevel)};
        if (region.extent.width != extent.width || region.extent.height != extent.height ||
            region.extent.depth != extent.depth ||
            region.dataSize != detail::tightlyPackedImageCopyBytes(
                dst.format(), dst.aspect(), extent)) {
            throw std::invalid_argument(
                "AsyncUploader::uploadImageRegions: requires exact full-mip extent and byte footprint");
        }
        if (region.dataOffset > size || region.dataSize > size - region.dataOffset ||
            region.dataOffset % 4u != 0 || region.dataOffset % block.bytes != 0) {
            throw std::invalid_argument(
                "AsyncUploader::uploadImageRegions: source span exceeds payload or format alignment");
        }
        covered[region.mipLevel] = true;
    }
    // Count + unique in-range indices prove every mip is populated. No image
    // transition, staging allocation or batch mutation preceded this admission.
    const std::uint32_t targetLayer = dst.baseArrayLayer();
    if (targetLayer == 0) {
        recordImageRegions(dst.handle(), dst.aspect(), 0, mipLevels, 0, 1,
                           data, size, regions, dstStageMask, dstAccessMask);
    } else {
        std::array<ImageUploadRegion, maxMips> layeredRegions{};
        for (std::size_t i = 0; i < regions.size(); ++i) {
            layeredRegions[i] = regions[i];
            layeredRegions[i].baseArrayLayer = targetLayer;
        }
        recordImageRegions(dst.handle(), dst.aspect(), 0, mipLevels, targetLayer, 1,
                           data, size,
                           std::span<const ImageUploadRegion>(layeredRegions.data(), regions.size()),
                           dstStageMask, dstAccessMask);
    }
}

void AsyncUploader::recordImageRegions(
    VkImage dst,
    VkImageAspectFlags aspect,
    std::uint32_t baseMipLevel,
    std::uint32_t mipLevels,
    std::uint32_t baseArrayLayer,
    std::uint32_t layerCount,
    const void* data,
    std::size_t size,
    std::span<const ImageUploadRegion> regions,
    VkPipelineStageFlags2 dstStageMask,
    VkAccessFlags2 dstAccessMask) {
    if (dst == VK_NULL_HANDLE) {
        throw std::invalid_argument("AsyncUploader::uploadImageRegions: null destination image");
    }
    if (!data || size == 0) {
        throw std::invalid_argument("AsyncUploader::uploadImageRegions: empty source payload");
    }
    if (aspect == 0 || mipLevels == 0 || layerCount == 0 || regions.empty()) {
        throw std::invalid_argument("AsyncUploader::uploadImageRegions: empty subresource declaration");
    }
    if (dstStageMask == VK_PIPELINE_STAGE_2_NONE || dstAccessMask == VK_ACCESS_2_NONE) {
        throw std::invalid_argument(
            "AsyncUploader::uploadImageRegions: destination consumer scope must be explicit");
    }

    if (baseMipLevel > std::numeric_limits<std::uint32_t>::max() - mipLevels ||
        baseArrayLayer > std::numeric_limits<std::uint32_t>::max() - layerCount) {
        throw std::invalid_argument("AsyncUploader::uploadImageRegions: subresource range overflows");
    }
    const std::uint32_t mipEnd = baseMipLevel + mipLevels;
    const std::uint32_t layerEnd = baseArrayLayer + layerCount;
    if (regions.size() > std::numeric_limits<std::uint32_t>::max())
        throw std::invalid_argument("AsyncUploader image region count exceeds uint32_t");

    for (const auto& region : regions) {
        if (region.extent.width == 0 || region.extent.height == 0 || region.extent.depth == 0 ||
            region.layerCount == 0 || region.dataSize == 0) {
            throw std::invalid_argument("AsyncUploader::uploadImageRegions: invalid region shape");
        }
        if (region.baseArrayLayer > std::numeric_limits<std::uint32_t>::max() - region.layerCount ||
            region.mipLevel < baseMipLevel ||
            region.mipLevel >= mipEnd ||
            region.baseArrayLayer < baseArrayLayer ||
            region.baseArrayLayer + region.layerCount > layerEnd) {
            throw std::invalid_argument("AsyncUploader::uploadImageRegions: region outside declared subresource range");
        }
        if (region.dataOffset > size || region.dataSize > size - region.dataOffset) {
            throw std::invalid_argument("AsyncUploader::uploadImageRegions: region outside source payload");
        }
        // Both public paths require four-byte relative alignment. The typed
        // path also checks the format block; compatibility always uses zero.
        if ((region.dataOffset & 3u) != 0u) {
            throw std::invalid_argument("AsyncUploader::uploadImageRegions: region offset is not 4-byte aligned");
        }
    }

    // The staging base itself must satisfy VkBufferImageCopy alignment. Use
    // 16 bytes rather than Vulkan's universal four-byte minimum so every
    // admitted format/block size (up to 16 bytes, including BC7 / ASTC) also
    // receives a valid absolute bufferOffset. Relative block alignment was
    // checked by public admission, independently of the scene producer.
    constexpr std::size_t kImageCopyBaseAlignment = 16u;
    constexpr std::size_t kImageCopyPadding = kImageCopyBaseAlignment - 1u;
    if (size > std::numeric_limits<std::size_t>::max() - kImageCopyPadding) {
        throw std::overflow_error("AsyncUploader::uploadImageRegions: staging size overflow");
    }

    if (size > m_cfg.maxStagingBytes) {
        throw UploadCapacityError("AsyncUploader: payload exceeds staging byte budget");
    }

    // Finish all fallible copy-list preparation before recording any image
    // transition. A host allocation failure leaves earlier batch work intact.
    std::vector<VkBufferImageCopy> copies;
    copies.reserve(regions.size());
    VkDeviceSize copiedImageBytes = 0;
    for (const auto& region : regions) {
        VkBufferImageCopy copy{};
        copy.bufferOffset = static_cast<VkDeviceSize>(region.dataOffset);
        copy.bufferRowLength = 0;
        copy.bufferImageHeight = 0;
        copy.imageSubresource.aspectMask = aspect;
        copy.imageSubresource.mipLevel = region.mipLevel;
        copy.imageSubresource.baseArrayLayer = region.baseArrayLayer;
        copy.imageSubresource.layerCount = region.layerCount;
        copy.imageOffset = {0, 0, 0};
        copy.imageExtent = region.extent;
        copies.push_back(copy);
        copiedImageBytes += static_cast<VkDeviceSize>(region.dataSize);
    }

    std::lock_guard<std::mutex> lock(m_mutex);
    TransferBatch& batch = m_batches[m_currentBatchIndex];
    beginCommand(batch);

    ensureStagingCapacity(batch, size + kImageCopyPadding);
    const std::size_t stagingOffset =
        (batch.currentStaging.offset + kImageCopyPadding) & ~kImageCopyPadding;
    if (stagingOffset > batch.currentStaging.size ||
        size > batch.currentStaging.size - stagingOffset) {
        throw std::runtime_error("AsyncUploader::uploadImageRegions: staging capacity invariant failed");
    }
    std::memcpy(static_cast<char*>(batch.currentStaging.mapped) + stagingOffset, data, size);
    m_ctx.recordNativeUploadHostStaging(size);
    for (auto& copy : copies)
        copy.bufferOffset += static_cast<VkDeviceSize>(stagingOffset);
    batch.imageCopyBytes += copiedImageBytes;

    VkImageMemoryBarrier2 barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    barrier.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
    barrier.srcAccessMask = VK_ACCESS_2_NONE;
    barrier.dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    barrier.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = dst;
    barrier.subresourceRange.aspectMask = aspect;
    barrier.subresourceRange.baseMipLevel = baseMipLevel;
    barrier.subresourceRange.levelCount = mipLevels;
    barrier.subresourceRange.baseArrayLayer = baseArrayLayer;
    barrier.subresourceRange.layerCount = layerCount;

    VkDependencyInfo toTransfer{};
    toTransfer.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    toTransfer.imageMemoryBarrierCount = 1;
    toTransfer.pImageMemoryBarriers = &barrier;
    vkCmdPipelineBarrier2(batch.cmdBuffer, &toTransfer);

    vkCmdCopyBufferToImage(batch.cmdBuffer,
                           batch.currentStaging.buffer,
                           dst,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                           static_cast<std::uint32_t>(copies.size()),
                           copies.data());

    const std::uint32_t transferFamily = m_ctx.device().queueFamilies().transfer;
    const std::uint32_t graphicsFamily = m_ctx.device().queueFamilies().graphics;

    VkImageMemoryBarrier2 publicationBarrier{};
    publicationBarrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    publicationBarrier.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    publicationBarrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    publicationBarrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    publicationBarrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    publicationBarrier.image = dst;
    publicationBarrier.subresourceRange = barrier.subresourceRange;

    if (transferFamily != graphicsFamily) {
        publicationBarrier.dstStageMask = VK_PIPELINE_STAGE_2_NONE;
        publicationBarrier.dstAccessMask = VK_ACCESS_2_NONE;
        publicationBarrier.srcQueueFamilyIndex = transferFamily;
        publicationBarrier.dstQueueFamilyIndex = graphicsFamily;
    } else {
        publicationBarrier.dstStageMask = dstStageMask;
        publicationBarrier.dstAccessMask = dstAccessMask;
        publicationBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        publicationBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    }

    VkDependencyInfo publication{};
    publication.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    publication.imageMemoryBarrierCount = 1;
    publication.pImageMemoryBarriers = &publicationBarrier;
    vkCmdPipelineBarrier2(batch.cmdBuffer, &publication);

    batch.currentStaging.offset = stagingOffset + size;
}

VkFence AsyncUploader::submit() {
    std::lock_guard<std::mutex> lock(m_mutex);
    return submitLocked();
}

VkFence AsyncUploader::submitLocked() {
    requireHealthyLocked();
    TransferBatch& batch = m_batches[m_currentBatchIndex];
    // After the ring wraps, the current slot may still be pending without any
    // newly recorded work. waitAll/flushAndWait must still be able to drain it.
    if (batch.state == BatchState::Initial || batch.state == BatchState::Pending)
        return VK_NULL_HANDLE;

    if (batch.state == BatchState::Recording) {
        const VkResult ended = vkEndCommandBuffer(batch.cmdBuffer);
        batch.state = ended == VK_SUCCESS ? BatchState::Executable : BatchState::Invalid;
        checkResultLocked(ended, "vkEndCommandBuffer(AsyncUploader)");
    }
    if (batch.state != BatchState::Executable)
        throw std::logic_error("AsyncUploader batch is not executable");

    VkSubmitInfo submitInfo{};
    submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &batch.cmdBuffer;

    checkResultLocked(vkResetFences(m_ctx.device().logical(), 1, &batch.fence),
                      "vkResetFences(AsyncUploader)");
    VkResult submitted;
    {
        const auto queueAccess = m_ctx.device().lockTransferQueue();
        submitted = vkQueueSubmit(m_ctx.device().transferQueue(), 1, &submitInfo, batch.fence);
    }
    if (submitted == VK_SUCCESS) {
        m_ctx.recordNativeUploadBufferCopy(batch.bufferCopyBytes);
        m_ctx.recordNativeUploadImageCopy(batch.imageCopyBytes);
        batch.bufferCopyBytes = batch.imageCopyBytes = 0;
        batch.state = BatchState::Pending;
        m_currentBatchIndex = (m_currentBatchIndex + 1) % MAX_BATCHES;
        return batch.fence;
    }

    // OOM leaves submitted resources unaffected. Loss settles in-use work.
    // Any other unexpected result has unknown acceptance: retain its resources
    // and retire via queue idle, since its fence may never have been enqueued.
    if (submitted == VK_ERROR_DEVICE_LOST) {
        batch.state = BatchState::Invalid;
    } else if (submitted != VK_ERROR_OUT_OF_HOST_MEMORY &&
               submitted != VK_ERROR_OUT_OF_DEVICE_MEMORY) {
        batch.state = BatchState::SubmissionUnknown;
    }
    checkResultLocked(submitted, "vkQueueSubmit(AsyncUploader)");
    return VK_NULL_HANDLE; // checkResultLocked throws for every non-success result
}

void AsyncUploader::flushAndWait() {
    std::lock_guard<std::mutex> lock(m_mutex);
    submitLocked();
    waitAllLocked();
}

void AsyncUploader::waitAll() {
    std::lock_guard<std::mutex> lock(m_mutex);
    waitAllLocked();
    requireHealthyLocked();
}

void AsyncUploader::waitAllLocked(bool recycleCompleted) {
    if (m_failure == VK_ERROR_DEVICE_LOST) requireHealthyLocked();

    // The ring has a fixed maximum. Retirement must not allocate host storage
    // while trying to settle a previous allocation/submission failure.
    std::array<TransferBatch*, MAX_BATCHES> pending{};
    std::array<VkFence, MAX_BATCHES> fences{};
    std::uint32_t count = 0;
    bool unknownSubmission = false;
    for (auto& batch : m_batches) {
        if (batch.state == BatchState::Pending ||
            batch.state == BatchState::SubmissionUnknown) {
            pending[count] = &batch;
            fences[count] = batch.fence;
            ++count;
            unknownSubmission |= batch.state == BatchState::SubmissionUnknown;
        }
    }
    if (count == 0) return;

    if (unknownSubmission) {
        VkResult waited;
        {
            const auto queueAccess = m_ctx.device().lockTransferQueue();
            waited = vkQueueWaitIdle(m_ctx.device().transferQueue());
        }
        checkResultLocked(waited, "vkQueueWaitIdle(AsyncUploader uncertain submit)");
    } else {
        checkResultLocked(vkWaitForFences(m_ctx.device().logical(), count,
                                          fences.data(), VK_TRUE, UINT64_MAX),
                          "vkWaitForFences(AsyncUploader retirement)");
    }

    // Completion is a fact for every waited batch, even if a later reset fails.
    // Publish it for all batches before the first fallible recycling operation.
    for (std::uint32_t i = 0; i < count; ++i)
        pending[i]->state = BatchState::Invalid;
    if (!recycleCompleted) return;
    for (std::uint32_t i = 0; i < count; ++i)
        recycleBatchLocked(*pending[i]);
}

VkResult AsyncUploader::retireChecked() noexcept {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto& batch : m_batches) {
        if (batch.state == BatchState::Pending) {
            const auto result = vkWaitForFences(m_ctx.device().logical(), 1, &batch.fence, VK_TRUE, UINT64_MAX);
            if (result != VK_SUCCESS) {
                if (m_failure == VK_SUCCESS || result == VK_ERROR_DEVICE_LOST) {
                    m_failure = result;
                    m_failureOperation = "retire accepted transfer";
                }
                return result;
            }
            batch.state = BatchState::Executable;
        } else if (batch.state == BatchState::SubmissionUnknown) {
            VkResult waited;
            {
                const auto queueAccess = m_ctx.device().lockTransferQueue();
                waited = vkQueueWaitIdle(m_ctx.device().transferQueue());
            }
            if (waited != VK_SUCCESS) {
                if (m_failure == VK_SUCCESS || waited == VK_ERROR_DEVICE_LOST) {
                    m_failure = waited;
                    m_failureOperation = "retire uncertain transfer";
                }
                return waited;
            }
            batch.state = BatchState::Executable;
        }
        if (batch.state != BatchState::Initial || batch.currentStaging.buffer != VK_NULL_HANDLE) {
            const auto result = vkResetCommandBuffer(batch.cmdBuffer, 0);
            if (result != VK_SUCCESS) {
                if (m_failure == VK_SUCCESS || result == VK_ERROR_DEVICE_LOST) {
                    m_failure = result;
                    m_failureOperation = "retire transfer commands";
                }
                return result;
            }
        }
        cleanupBatch(batch);
        batch.state = BatchState::Initial;
    }
    m_currentBatchIndex = 0;
    return VK_SUCCESS;
}

} // namespace mgfx::vk
