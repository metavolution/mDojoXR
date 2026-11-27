#pragma once

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <span>
#include <stdexcept>
#include <vector>

#include <vulkan/vulkan.h>

#include "mgfx/vk/Buffer.h"
#include "mgfx/vk/Context.h"

namespace mgfx::vk {

class Image;

struct AsyncUploaderConfig {
    VkDeviceSize maxStagingBytes = 256ULL * 1024ULL * 1024ULL;
    std::size_t maxStagingBlocks = 64;
    std::size_t stagingBlockBytes = 16ULL * 1024ULL * 1024ULL;
};

// Pressure rejects this payload without poisoning the uploader. Callers may
// flush existing work and retry; the uploader adds no implicit budget wait.
class UploadCapacityError : public std::runtime_error {
public:
    explicit UploadCapacityError(const char* message) : std::runtime_error(message) {}
};

struct AsyncUploaderStatus {
    VkResult firstFailure = VK_SUCCESS;
    const char* failedOperation = nullptr;
    VkDeviceSize retainedStagingBytes = 0;
    std::size_t retainedStagingBlocks = 0;
};

// One tightly packed RGBA8/BGRA8 level in a single borrowed payload. Levels
// halve each axis to at least one; offsets are contiguous from zero. The extent
// is for THIS mip, not the original image's base extent.
struct ImageMipUpload {
    VkExtent3D extent{};
    std::size_t offset = 0;
};

// One immutable source range copied into one image subresource region.
// `dataOffset` / `dataSize` describe bytes inside the payload passed to
// uploadImageRegions; the remaining fields map directly to VkBufferImageCopy.
// The owner-bound path validates exact full-mip footprints and relative offsets
// against the actual Image format. Payload gaps/padding are allowed; each copy
// itself is tightly packed. A 16-byte staging base covers the bounded format set.
struct ImageUploadRegion {
    std::size_t dataOffset = 0;
    std::size_t dataSize = 0;
    VkExtent3D extent{1, 1, 1};
    std::uint32_t mipLevel = 0;
    std::uint32_t baseArrayLayer = 0;
    std::uint32_t layerCount = 1;
};

// Batches upload copies on the transfer queue. Callers declare the first
// consumer stage/access so the uploader can emit the narrow same-queue memory
// dependency or the release half of a transfer->graphics ownership handoff.
// Publication to higher-level objects remains an explicit caller transaction.
// A native fault seals this uploader against further recording/submission.
// The first native result is retained; observed device loss takes precedence.
// Reconstruct the owner to resume uploads. Retirement remains available so
// accepted work can finish before callers release borrowed destinations.
// Context must outlive this owner; destinations must survive recorded work's
// retirement or discard. Quiesce producers before destruction or owner replacement.
class AsyncUploader {
public:
    explicit AsyncUploader(const Context& ctx, const AsyncUploaderConfig& cfg = {});
    ~AsyncUploader();

    AsyncUploader(const AsyncUploader&) = delete;
    AsyncUploader& operator=(const AsyncUploader&) = delete;

    // Enqueue a non-empty copy into the actual Buffer's byte range. Requires
    // TRANSFER_DST usage; rejects null-handle/moved-from owners and invalid ranges
    // before staging or command recording. Source bytes are copied immediately;
    // the staging base is 16-byte aligned without rounding the copy length or
    // destination offset. Consumer stage/access are part of the sync contract.
    // Caller supplies readable source storage, keeps the same-device Buffer
    // alive through retirement and ensures transfer access/queue ownership is
    // available. This is not synchronization for overwriting an in-use buffer.
    void uploadBuffer(const Buffer& dst, std::size_t offset, std::size_t size, const void* data,
                      VkPipelineStageFlags2 dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                      VkAccessFlags2 dstAccessMask =
                          VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);

    // Raw compatibility path: checks a non-null source, nonzero length, consumer
    // scope and destination arithmetic, but cannot inspect allocation or usage.
    // Actual range, TRANSFER_DST, same-device identity, access/queue ownership
    // and retirement lifetime remain caller assertions. Prefer the owner API.
    void uploadBuffer(VkBuffer dst, std::size_t offset, std::size_t size, const void* data,
                      VkPipelineStageFlags2 dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                      VkAccessFlags2 dstAccessMask =
                          VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);

    // Compatibility helper for exactly one tightly-packed color mip region.
    // `extent` is the copied mip's extent (not the base image extent). `size`
    // must equal its format/block footprint times layerCount, with no padding.
    // Uses the backend's bounded texture/float/BC7/ASTC6x6 format set; unknown
    // formats reject before staging. Volume depth cannot combine with arrays.
    // This cannot populate multiple mips; those use the Image-bound API below.
    // Raw destination allocation/usage/samples/range, same-device identity and
    // first-use layout remain caller assertions; this helper cannot inspect them.
    void uploadImage(VkImage dst, VkExtent3D extent, VkFormat format,
                     std::uint32_t baseMipLevel, std::uint32_t mipLevels,
                     std::uint32_t baseArrayLayer, std::uint32_t layerCount,
                     const void* data, std::size_t size);

    // Initialize an RGBA8/BGRA8 image mip chain from contiguous host levels.
    void uploadImageMipChain(VkImage dst, VkFormat format,
                             std::uint32_t baseMipLevel,
                             std::uint32_t baseArrayLayer, std::uint32_t layerCount,
                             std::span<const ImageMipUpload> levels,
                             const void* data, std::size_t size);

    // Initialize a whole single-sample sampled color Image with TRANSFER_DST
    // usage. Exactly one full, tightly packed region per mip, in any order;
    // layer zero/count one matches Image's single-layer allocation. Supports
    // the backend's bounded color format/block set, including 3D mip extents.
    // Missing/duplicate mips, incorrect extents/bytes and misaligned/out-of-range
    // source spans reject before staging or command recording. No partial writes.
    // Copies one payload into staging and publishes the whole chain coherently.
    // Caller keeps the same-device Image alive through retirement, supplies
    // readable payload bytes during this call, and guarantees first use: this
    // initializes from UNDEFINED, not a tracked repeat-update layout.
    void uploadImageRegions(const Image& dst,
                            const void* data,
                            std::size_t size,
                            std::span<const ImageUploadRegion> regions,
                            VkPipelineStageFlags2 dstStageMask =
                                VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                            VkAccessFlags2 dstAccessMask =
                                VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

    // Submits the batched transfers to the Vulkan transfer queue.
    // Returns a fence that is signaled when the transfer completes.
    // CAUTION: the returned fence stays owned by an internal batch; once
    // enough further submits wrap the batch ring, it gets reset and reused.
    // Waiting on it from another thread races that reset — prefer
    // flushAndWait() unless you can guarantee no concurrent submits.
    VkFence submit();

    // Submit any batched commands and block until every in-flight transfer
    // completes, entirely under the internal lock. No fence handle escapes,
    // so concurrent uploader threads cannot reset a fence this thread is
    // still waiting on (the submit()-then-wait pattern could).
    void flushAndWait();

    // Retire submitted work without submitting recorded work, then report any
    // retained native failure. Ambiguous submit acceptance is drained by queue
    // idle, not an untrusted fence. Destruction uses retirement-only cleanup;
    // an old non-loss fault alone does not prove that work is still pending.
    void waitAll();

    [[nodiscard]] VkResult retireChecked() noexcept;
    [[nodiscard]] AsyncUploaderStatus status() const;

private:
    // Shared recording after public admission. The raw compatibility helper
    // supplies one caller-declared mip; the owner-bound path supplies all mips.
    void recordImageRegions(VkImage dst,
                            VkImageAspectFlags aspect,
                            std::uint32_t baseMipLevel,
                            std::uint32_t mipLevels,
                            std::uint32_t baseArrayLayer,
                            std::uint32_t layerCount,
                            const void* data,
                            std::size_t size,
                            std::span<const ImageUploadRegion> regions,
                            VkPipelineStageFlags2 dstStageMask,
                            VkAccessFlags2 dstAccessMask);

    const Context& m_ctx;
    AsyncUploaderConfig m_cfg;
    VkCommandPool m_cmdPool = VK_NULL_HANDLE;

    struct StagingBuffer {
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        std::size_t size = 0;
        std::size_t offset = 0;
        VkDeviceSize allocationBytes = 0;
        void* mapped = nullptr;
    };

    enum class BatchState {
        Initial, Recording, Executable, Pending, SubmissionUnknown, Invalid
    };

    struct TransferBatch {
        VkCommandBuffer cmdBuffer = VK_NULL_HANDLE;
        VkFence fence = VK_NULL_HANDLE;
        std::vector<StagingBuffer> stagingBuffers;
        StagingBuffer currentStaging;
        VkDeviceSize bufferCopyBytes = 0, imageCopyBytes = 0;
        BatchState state = BatchState::Initial;
    };

    static constexpr std::size_t MAX_BATCHES = 3;
    std::vector<TransferBatch> m_batches;
    std::size_t m_currentBatchIndex = 0;

    mutable std::mutex m_mutex;
    VkResult m_failure = VK_SUCCESS;
    const char* m_failureOperation = nullptr; // static diagnostic text, no allocation
    VkDeviceSize m_retainedStagingBytes = 0;
    std::size_t m_retainedStagingBlocks = 0;

    void checkResultLocked(VkResult result, const char* operation);
    void requireHealthyLocked() const;
    void ensureStagingCapacity(TransferBatch& batch, std::size_t size);
    void beginCommand(TransferBatch& batch);
    void destroyStagingBuffer(StagingBuffer& staging) noexcept;
    void cleanupBatch(TransferBatch& batch);
    void recycleBatchLocked(TransferBatch& batch);
    VkFence submitLocked();   // caller holds m_mutex
    void waitAllLocked(bool recycleCompleted = true); // caller holds m_mutex
};

} // namespace mgfx::vk
