#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vulkan/vulkan.h>
#include "mgfx/RenderBufferView.h"
#include "mgfx/NativeBufferReadView.h"

namespace mgfx {
class Engine;
namespace vk { class Buffer; }

// Renderer-local storage for immutable presentation derivatives: instances,
// vertices, indirect commands, or other typed bytes defined by the caller.
//
// [EDUCATIONAL NOTE: Publication is not storage]
// A derivative identity says WHICH bytes to observe. A renderer frame slot
// says WHERE those bytes can be safely written after its fence completes.
// Reusing either never advances mathematical state. GPU writers supply their
// own kernels, descriptors and graph declarations; this cache owns storage.
class FrameSlotBufferCache final {
public:
    // GPU-authored streams may propagate entirely on the device. Disabling
    // host staging avoids reserving an unused full-ring staging allowance.
    enum class StagingPolicy : std::uint8_t { Allowed, Disabled };

    // A rejection callback must identify the old allocation even if the cache
    // object is cleared, replaced or destroyed before submission settles.
    class RejectionToken final {
    public:
        void reject() const noexcept {
            if (owner_ && generation_ && bytes_ && *generation_ == expected_) {
                *generation_ = 0U;
                *bytes_ = 0U;
            }
        }
    private:
        friend class FrameSlotBufferCache;
        std::shared_ptr<const void> owner_;
        std::uint64_t* generation_ = nullptr;
        VkDeviceSize* bytes_ = nullptr;
        std::uint64_t expected_ = 0U;
    };
    FrameSlotBufferCache();
    ~FrameSlotBufferCache();
    FrameSlotBufferCache(const FrameSlotBufferCache&) = delete;
    FrameSlotBufferCache& operator=(const FrameSlotBufferCache&) = delete;

    // Candidate-first replacement. False preserves the previous allocation.
    // Replacing an allocation already selected by this recording is deferred.
    // During recording, new candidates preflight the Engine's additional-owner
    // budget before allocation. Success does not reserve a lease; still retain
    // before GPU use. Exact-match reuse and out-of-recording preparation remain.
    // The prefix is borrowed only for this call. Replacement candidates copy it
    // into owned state; exact reuse needs no owning-name construction or copy.
    [[nodiscard]] bool ensure(Engine& engine, VkDeviceSize capacityBytes,
                              VkBufferUsageFlags usage, std::string_view namePrefix,
                              StagingPolicy staging = StagingPolicy::Allowed);
    void clear() noexcept;

    [[nodiscard]] std::uint32_t slotCount() const noexcept;
    [[nodiscard]] VkDeviceSize capacityBytes() const noexcept;
    [[nodiscard]] vk::Buffer* buffer(std::uint32_t slot) noexcept;
    [[nodiscard]] const vk::Buffer* buffer(std::uint32_t slot) const noexcept;
    [[nodiscard]] const std::string& resourceName(std::uint32_t slot) const;
    [[nodiscard]] const std::string& readyPassName(std::uint32_t slot) const;
    [[nodiscard]] std::uint64_t generation(std::uint32_t slot) const noexcept;
    // Resident output or retained staging that can rebuild a rejected copy.
    [[nodiscard]] bool containsGeneration(std::uint64_t generation) const noexcept;

    // GPU authors call retainCurrent BEFORE declaring writes or binding this
    // storage. It protects allocation lifetime, not shader/descriptor lifetime.
    // Raw buffer access alone does not acquire a frame lease.
    // Copy-capable caches with allowed host staging charge a fixed full-ring
    // staging allowance even before lazy staging allocation.
    [[nodiscard]] bool retainCurrent(Engine& engine);
    // Acquire both current allocations through one Engine lease transaction.
    // Failed admission marks neither cache used; previous leases remain owned.
    // Repeating the same cache is legal and charges its owner only once.
    [[nodiscard]] bool retainCurrentPair(Engine& engine, FrameSlotBufferCache& companion);
    // GPU authors reserve BEFORE descriptor writes or deferred dispatch. A
    // conflicting selection in this recording is rejected without mutation.
    [[nodiscard]] bool reserveCurrentGeneration(Engine& engine,
        std::uint64_t generation, VkDeviceSize bytes);
    [[nodiscard]] RejectionToken rejectionToken(Engine& engine,
        std::uint64_t reservedGeneration) const noexcept;
    void markGeneration(std::uint32_t slot, std::uint64_t generation,
                        VkDeviceSize bytes = VK_WHOLE_SIZE) noexcept;
    void invalidateGeneration(std::uint32_t slot, std::uint64_t generation) noexcept;

    // Only already-authored current-slot bytes can become a view. The returned
    // value is valid for this recording only; Drawable admits its read/owners.
    [[nodiscard]] RenderBufferView currentView(Engine& engine,
        std::uint64_t generation, RenderBufferRole role, VkDeviceSize bytes);
    // Alias-owns the current slot's complete cache allocation after generation
    // admission. This retains storage lifetime, not authority to use it in a
    // different frame; callers must also declare the appropriate read edge.
    [[nodiscard]] std::shared_ptr<vk::Buffer> currentBufferOwner(Engine& engine,
        std::uint64_t generation, VkDeviceSize bytes);

    // Frame-scoped native storage read of an already-authored generation.
    // The cache's canonical resourceName(slot) must be used in graph passes.
    // Authority expires at the end of this recording or upon invalidation.
    [[nodiscard]] NativeBufferReadView currentNativeReadView(Engine& engine,
        std::uint64_t generation, VkDeviceSize bytes,
        VkPipelineStageFlags2 stage, VkAccessFlags2 access);

    // Reuse this settled slot or propagate from another slot with a GPU copy.
    // The identity must cover every byte/setting consumed by the derivative.
    [[nodiscard]] bool ensureCurrentGeneration(
        Engine& engine, std::uint64_t generation, VkDeviceSize bytes,
        VkPipelineStageFlags2 finalStage, VkAccessFlags2 finalAccess);

    // Persistent staging fallback. Unchanged identities skip host writes;
    // different selections in one recording are rejected before touching bytes.
    // Disabled staging rejects this API; device-only reuse uses ensureCurrentGeneration.
    [[nodiscard]] bool uploadCurrentGeneration(
        Engine& engine, std::uint64_t generation, std::span<const std::byte> bytes,
        VkPipelineStageFlags2 finalStage, VkAccessFlags2 finalAccess);

    struct UploadRange {
        VkDeviceSize offset = 0U;
        VkDeviceSize size = 0U;
    };
    static constexpr std::size_t kMaxUploadRanges = 32U;
    // Complete current snapshot plus all differences from baseGeneration.
    // Nonempty hints require distinct nonzero generations, sorted nonoverlapping
    // four-byte-aligned ranges within bytes, and at most kMaxUploadRanges regions.
    // Existing new-generation reuse wins. Only an exact current-slot base with
    // equal valid length patches; other slots/replacements use the full snapshot.
    // Empty hints use full upload. Partial staging is NOT a complete retry image:
    // retain/provide the full snapshot again after rejection. Invalid hints fail
    // before selection or writes. The identity must cover every consumed byte.
    [[nodiscard]] bool uploadCurrentGenerationDelta(
        Engine& engine, std::uint64_t generation, std::uint64_t baseGeneration,
        std::span<const std::byte> bytes, std::span<const UploadRange> updates,
        VkPipelineStageFlags2 finalStage, VkAccessFlags2 finalAccess);

    struct UploadSegment { std::span<const std::byte> bytes; };
    static constexpr std::size_t kMaxUploadSegments = 4096U;
    // Complete snapshot formed by concatenating nonempty, immutable host spans.
    // No caller-side flattening is required. Segments are consumed synchronously;
    // no source span escapes into deferred recording or submission callbacks.
    // Sorted exact-base updates may cross segment boundaries. Cold/rejected slots
    // still receive a complete source; partial staging never certifies a snapshot.
    // Sources must not partially alias the selected staging allocation. Exact
    // same-offset aliases (used by retained-staging retries) are safe.
    [[nodiscard]] bool uploadCurrentGenerationSegments(
        Engine& engine, std::uint64_t generation, std::uint64_t baseGeneration,
        std::span<const UploadSegment> segments, std::span<const UploadRange> updates,
        VkPipelineStageFlags2 finalStage, VkAccessFlags2 finalAccess);

private:
    struct State;
    [[nodiscard]] bool matches(Engine& engine) const noexcept;
    [[nodiscard]] bool selectCurrent(Engine& engine, std::uint64_t generation,
                                      VkDeviceSize bytes);
    void declareCurrentRead(Engine& engine, VkDeviceSize bytes,
                            VkPipelineStageFlags2 stage, VkAccessFlags2 access);
    [[nodiscard]] bool stageCurrentGeneration(Engine& engine,
        std::uint64_t generation, std::span<const std::byte> bytes,
        VkPipelineStageFlags2 stage, VkAccessFlags2 access, bool tryGpuReuse,
        std::uint64_t baseGeneration = 0U, std::span<const UploadRange> updates = {});
    [[nodiscard]] bool stageCurrentGenerationSegments(Engine& engine,
        std::uint64_t generation, std::span<const UploadSegment> segments,
        VkPipelineStageFlags2 stage, VkAccessFlags2 access, bool tryGpuReuse,
        std::uint64_t baseGeneration, std::span<const UploadRange> updates);
    std::shared_ptr<State> state_;
    std::uint64_t identity_ = 0U;
    Engine* lastUseEngine_ = nullptr;
    std::uint64_t lastUseAttempt_ = 0U;
};
} // namespace mgfx
