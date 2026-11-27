#include "mgfx/FrameSlotBufferCache.h"

#include "mgfx/Engine.h"
#include "mgfx/vk/Buffer.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/Common.h"
#include "vk/RenderGraph.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <limits>
#include <utility>
#include <vector>

namespace mgfx {
namespace {
std::atomic<std::uint64_t> nextCacheIdentity{1U};


std::uint64_t allocateIdentity() noexcept {
    auto value = nextCacheIdentity.load();
    while (value != 0U && value != std::numeric_limits<std::uint64_t>::max()) {
        if (nextCacheIdentity.compare_exchange_weak(value, value + 1U)) return value;
    }
    return 0U;
}

const std::string emptyName;
} // namespace

struct FrameSlotBufferCache::State {
    struct Slot {
        std::unique_ptr<vk::Buffer> output;
        std::shared_ptr<vk::Buffer> staging;
        std::uint64_t stagedGeneration = 0U;
        VkDeviceSize stagedBytes = 0U;
        std::uint64_t generation = 0U;
        VkDeviceSize validBytes = 0U;
        std::uint64_t selectionAttempt = 0U;
        std::uint64_t selectedGeneration = 0U;
        VkDeviceSize selectedBytes = 0U;
        std::uint64_t readAttempt = 0U;
        VkPipelineStageFlags2 readStage = 0U;
        VkAccessFlags2 readAccess = 0U;
        std::string resourceName, stagingName, readyName, propagateName, uploadName;
    };
    Engine* engine = nullptr;
    VkDevice device = VK_NULL_HANDLE;
    VkDeviceSize capacity = 0U;
    std::uint64_t retainedBytes = 0U;
    VkBufferUsageFlags usage = 0U;
    StagingPolicy stagingPolicy = StagingPolicy::Allowed;
    std::string prefix;
    std::vector<Slot> slots;
};

FrameSlotBufferCache::FrameSlotBufferCache() : identity_(allocateIdentity()) {}
FrameSlotBufferCache::~FrameSlotBufferCache() = default;

bool FrameSlotBufferCache::matches(Engine& engine) const noexcept {
    return state_ && state_->engine == &engine
        && state_->device == state_->engine->context().device().logical()
        && state_->slots.size() == state_->engine->frameLoop().framesInFlight();
}

bool FrameSlotBufferCache::ensure(Engine& engine, VkDeviceSize capacity,
                                 VkBufferUsageFlags usage, std::string_view prefix,
                                 StagingPolicy staging) {
    const auto count = engine.frameLoop().framesInFlight();
    // Charge a fixed staging allowance before any frame lease is admitted.
    // Lazy staging allocation cannot change the accounting of an active owner.
    const std::uint64_t byteMultiplier =
        (usage & VK_BUFFER_USAGE_TRANSFER_DST_BIT)
            && staging == StagingPolicy::Allowed ? 2U : 1U;
    if (identity_ == 0U || count == 0U || capacity == 0U || prefix.empty()
        || capacity > std::numeric_limits<std::uint64_t>::max() / count / byteMultiplier) return false;
    if (matches(engine) && state_->capacity == capacity
        && state_->usage == usage && state_->prefix == prefix
        && state_->stagingPolicy == staging) return true;
    if (state_ && state_->engine != &engine) return false;
    if (lastUseEngine_ == &engine && engine.frameLoop().frameActive()
        && lastUseAttempt_ == engine.activeFrameAttempt()) return false;

    const std::uint64_t retainedBytes = capacity * count * byteMultiplier;
    // Reject doomed recording-time candidates before allocating a full ring.
    // This is advisory: actual retention still rechecks and acquires the owner.
    // Outside recording, callers may continue preparing storage for later use.
    if (engine.frameLoop().frameActive()
        && !engine.canRetainAdditionalFramePayloadResources(retainedBytes)) return false;

    try {
        auto candidate = std::make_shared<State>();
        candidate->engine = &engine;
        candidate->device = engine.context().device().logical();
        candidate->capacity = capacity;
        candidate->retainedBytes = retainedBytes;
        candidate->usage = usage;
        candidate->stagingPolicy = staging;
        candidate->prefix.assign(prefix);
        candidate->slots.resize(count);
        const auto qualifiedPrefix = candidate->prefix + ".Cache."
            + std::to_string(identity_);
        for (std::uint32_t index = 0U; index < count; ++index) {
            auto& slot = candidate->slots[index];
            slot.output = std::make_unique<vk::Buffer>(engine.context(), capacity,
                usage, vk::BufferLocation::DeviceLocal);
            const auto suffix = "." + std::to_string(index);
            slot.resourceName = qualifiedPrefix + ".Buffer" + suffix;
            slot.stagingName = qualifiedPrefix + ".Staging" + suffix;
            slot.readyName = qualifiedPrefix + ".Ready" + suffix;
            slot.propagateName = qualifiedPrefix + ".Propagate" + suffix;
            slot.uploadName = qualifiedPrefix + ".Upload" + suffix;
        }
        state_ = std::move(candidate);
        return true;
    } catch (const vk::VulkanError& error) {
        if (error.result()==VK_ERROR_DEVICE_LOST || error.result()==VK_ERROR_SURFACE_LOST_KHR) throw;
        return false;
    } catch (...) { return false; }
}

void FrameSlotBufferCache::clear() noexcept { state_.reset(); }
std::uint32_t FrameSlotBufferCache::slotCount() const noexcept {
    return state_ ? static_cast<std::uint32_t>(state_->slots.size()) : 0U;
}
VkDeviceSize FrameSlotBufferCache::capacityBytes() const noexcept {
    return state_ ? state_->capacity : 0U;
}
vk::Buffer* FrameSlotBufferCache::buffer(std::uint32_t slot) noexcept {
    return state_ && slot < state_->slots.size() ? state_->slots[slot].output.get() : nullptr;
}
const vk::Buffer* FrameSlotBufferCache::buffer(std::uint32_t slot) const noexcept {
    return state_ && slot < state_->slots.size() ? state_->slots[slot].output.get() : nullptr;
}
const std::string& FrameSlotBufferCache::resourceName(std::uint32_t slot) const {
    return state_ && slot < state_->slots.size() ? state_->slots[slot].resourceName : emptyName;
}
const std::string& FrameSlotBufferCache::readyPassName(std::uint32_t slot) const {
    return state_ && slot < state_->slots.size() ? state_->slots[slot].readyName : emptyName;
}
std::uint64_t FrameSlotBufferCache::generation(std::uint32_t slot) const noexcept {
    return state_ && slot < state_->slots.size() ? state_->slots[slot].generation : 0U;
}
bool FrameSlotBufferCache::containsGeneration(std::uint64_t generation) const noexcept {
    if (state_ && generation)
        for (const auto& slot : state_->slots)
            if (slot.generation == generation || slot.stagedGeneration == generation) return true;
    return false;
}
void FrameSlotBufferCache::markGeneration(std::uint32_t index, std::uint64_t generation,
                                          VkDeviceSize bytes) noexcept {
    if (!state_ || index >= state_->slots.size()) return;
    if (bytes == VK_WHOLE_SIZE) bytes = state_->capacity;
    if (bytes > state_->capacity) return;
    auto& slot = state_->slots[index];
    slot.generation = generation;
    // The caller attests the initialized extent (or a bounded indirect-output
    // extent whose unused tail cannot be read by its published draw count).
    slot.validBytes = generation ? bytes : 0U;
}
void FrameSlotBufferCache::invalidateGeneration(std::uint32_t index,
                                                std::uint64_t generation) noexcept {
    if (state_ && index < state_->slots.size()
        && state_->slots[index].generation == generation) {
        state_->slots[index].generation = 0U;
        state_->slots[index].validBytes = 0U;
    }
}

bool FrameSlotBufferCache::retainCurrent(Engine& engine) {
    if (!matches(engine) || !engine.frameLoop().frameActive()
        || engine.activeFrameAttempt() == 0U
        || engine.activeFrameIndex() >= state_->slots.size()) return false;
    if (!engine.retainFramePayloadResources(state_, state_->retainedBytes)) return false;
    lastUseEngine_ = &engine;
    lastUseAttempt_ = engine.activeFrameAttempt();
    return true;
}

bool FrameSlotBufferCache::retainCurrentPair(Engine& engine, FrameSlotBufferCache& companion) {
    if (!matches(engine) || !companion.matches(engine) || !engine.frameLoop().frameActive()) return false;
    const auto attempt = engine.activeFrameAttempt();
    const auto index = engine.activeFrameIndex();
    if (attempt == 0U || index >= state_->slots.size() || index >= companion.state_->slots.size()) return false;
    const std::array<Engine::FramePayloadResourceRequest, 2> requests{{
        {state_, state_->retainedBytes},
        {companion.state_, companion.state_->retainedBytes},
    }};
    if (!engine.retainFramePayloadResourceBatch(requests)) return false;
    lastUseEngine_ = &engine;
    lastUseAttempt_ = attempt;
    companion.lastUseEngine_ = &engine;
    companion.lastUseAttempt_ = attempt;
    return true;
}

bool FrameSlotBufferCache::selectCurrent(Engine& engine, std::uint64_t generation,
                                        VkDeviceSize bytes) {
    if (generation == 0U || bytes == 0U || !matches(engine)
        || bytes > state_->capacity || !engine.frameLoop().frameActive()) return false;
    const auto index = engine.activeFrameIndex();
    if (index >= state_->slots.size()) return false;
    auto& slot = state_->slots[index];
    const auto attempt = engine.activeFrameAttempt();
    if (slot.selectionAttempt == attempt
        && (slot.selectedGeneration != generation || slot.selectedBytes != bytes)) return false;
    if (!retainCurrent(engine)) return false;
    slot.selectionAttempt = attempt;
    slot.selectedGeneration = generation;
    slot.selectedBytes = bytes;
    return true;
}

bool FrameSlotBufferCache::reserveCurrentGeneration(Engine& engine,
    std::uint64_t generation, VkDeviceSize bytes) {
    return selectCurrent(engine, generation, bytes);
}

FrameSlotBufferCache::RejectionToken FrameSlotBufferCache::rejectionToken(
    Engine& engine, std::uint64_t reservedGeneration) const noexcept {
    if (!matches(engine) || !engine.frameLoop().frameActive()) return {};
    const auto index = engine.activeFrameIndex();
    if (index >= state_->slots.size()) return {};
    auto& slot = state_->slots[index];
    if (!reservedGeneration || slot.selectionAttempt != engine.activeFrameAttempt()
        || slot.selectedGeneration != reservedGeneration) return {};
    RejectionToken token;
    token.owner_ = state_;
    token.generation_ = &slot.generation;
    token.bytes_ = &slot.validBytes;
    token.expected_ = reservedGeneration;
    return token;
}

RenderBufferView FrameSlotBufferCache::currentView(Engine& engine,
    std::uint64_t generation, RenderBufferRole role, VkDeviceSize bytes) {
    const auto stride = RenderBufferView::elementSize(role);
    const auto requiredUsage = role == RenderBufferRole::IndexBuffer ? VK_BUFFER_USAGE_INDEX_BUFFER_BIT :
        (role == RenderBufferRole::DrawIndirect || role == RenderBufferRole::DrawIndexedIndirect
        ? VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT : VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    if (!stride || !bytes || bytes % stride != 0U || !matches(engine)
        || !(state_->usage & requiredUsage) || !engine.frameLoop().frameActive()) return {};
    const auto index = engine.activeFrameIndex();
    if (index >= state_->slots.size()) return {};
    auto& slot = state_->slots[index];
    if (slot.generation != generation || slot.validBytes < bytes
        || !selectCurrent(engine, generation, bytes)) return {};
    RenderBufferView view;
    view.role_ = role;
    view.engine_ = &engine;
    view.device_ = state_->device;
    view.frameSlot_ = index;
    view.attempt_ = engine.activeFrameAttempt();
    view.generation_ = generation;
    view.liveGeneration_ = &slot.generation;
    view.liveBytes_ = &slot.validBytes;
    view.buffer_ = slot.output->handle();
    view.bytes_ = bytes;
    view.resourceName_ = slot.resourceName;
    view.owner_ = state_;
    view.retainedBytes_ = state_->retainedBytes;
    view.readAttempt_ = &slot.readAttempt;
    view.readStage_ = &slot.readStage;
    view.readAccess_ = &slot.readAccess;
    return view;
}

std::shared_ptr<vk::Buffer> FrameSlotBufferCache::currentBufferOwner(
    Engine& engine, std::uint64_t generation, VkDeviceSize bytes) {
    if (!matches(engine) || !engine.frameLoop().frameActive() || !bytes) return {};
    const auto index=engine.activeFrameIndex();
    if (index>=state_->slots.size()) return {};
    auto& slot=state_->slots[index];
    if (slot.generation!=generation || slot.validBytes<bytes || !selectCurrent(engine,generation,bytes)) return {};
    return std::shared_ptr<vk::Buffer>(state_,slot.output.get());
}

NativeBufferReadView FrameSlotBufferCache::currentNativeReadView(
    Engine& engine, std::uint64_t generation, VkDeviceSize bytes,
    VkPipelineStageFlags2 stage, VkAccessFlags2 access) {
    if (!matches(engine) || !(state_->usage & VK_BUFFER_USAGE_STORAGE_BUFFER_BIT) ||
        !engine.frameLoop().frameActive() || !bytes || !stage || !access) return {};
    const auto index=engine.activeFrameIndex();
    if (index>=state_->slots.size()) return {};
    auto& slot=state_->slots[index];
    if (slot.generation!=generation || slot.validBytes<bytes || !selectCurrent(engine,generation,bytes)) return {};
    class CacheReadLease final : public NativeBufferReadLease {
    public:
        CacheReadLease(Engine& engine, const vk::Buffer& buffer,
            std::shared_ptr<const void> owner, std::uint64_t charge,
            NativeBufferReadIdentity id, const std::uint64_t* liveGeneration,
            const VkDeviceSize* liveBytes, std::uint64_t generation, VkDeviceSize bytes)
          : NativeBufferReadLease(engine,buffer,std::move(owner),charge,id),
            liveGeneration_(liveGeneration),liveBytes_(liveBytes),generation_(generation),bytes_(bytes) {}
    private:
        bool authorized() const noexcept override {
            return *liveGeneration_==generation_ && *liveBytes_>=bytes_;
        }
        const std::uint64_t* liveGeneration_;
        const VkDeviceSize* liveBytes_;
        std::uint64_t generation_;
        VkDeviceSize bytes_;
    };
    declareCurrentRead(engine,bytes,stage,access);
    const NativeBufferReadIdentity id{identity_,engine.activeFrameAttempt(),generation,index};
    auto lease=std::make_shared<CacheReadLease>(engine,*slot.output,state_,state_->retainedBytes,
        id,&slot.generation,&slot.validBytes,generation,bytes);
    return lease->view(engine).subview(0U,bytes);
}

void FrameSlotBufferCache::declareCurrentRead(
    Engine& engine, VkDeviceSize bytes, VkPipelineStageFlags2 stage, VkAccessFlags2 access) {
    auto owner = state_;
    const auto index = engine.activeFrameIndex();
    auto& slot = owner->slots[index];
    const auto attempt = engine.activeFrameAttempt();
    if (slot.readAttempt == attempt && slot.readStage == stage && slot.readAccess == access) return;
    engine.deferGraphPass([owner, index, bytes, stage, access](vk::RenderGraph& graph) {
        const auto& active = owner->slots[index];
        // Match the cache's upload/propagation entry state even when this read
        // is declared in the same epoch as a write. The pass access below
        // still describes the actual consumer.
        const auto resource = graph.registerBuffer(active.resourceName, active.output->handle(),
            {VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
             VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT, 0U}, 0U, bytes);
        graph.addPass(active.readyName).readBuffer(resource, stage, access)
            .execute([](VkCommandBuffer) {}).build();
    });
    slot.readAttempt = attempt;
    slot.readStage = stage;
    slot.readAccess = access;
}

bool FrameSlotBufferCache::ensureCurrentGeneration(
    Engine& engine, std::uint64_t generation, VkDeviceSize bytes,
    VkPipelineStageFlags2 finalStage, VkAccessFlags2 finalAccess) {
    if (!finalStage || !finalAccess || !selectCurrent(engine, generation, bytes)) return false;
    auto owner = state_;
    const auto index = engine.activeFrameIndex();
    auto& destination = owner->slots[index];
    if (destination.generation == generation) {
        if (bytes > destination.validBytes) return false;
        declareCurrentRead(engine, bytes, finalStage, finalAccess);
        return true;
    }
    const bool canCopy = (owner->usage & VK_BUFFER_USAGE_TRANSFER_SRC_BIT)
        && (owner->usage & VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    std::uint32_t sourceIndex = static_cast<std::uint32_t>(owner->slots.size());
    for (std::uint32_t i = 0U; i < owner->slots.size(); ++i) {
        const auto& source = owner->slots[i];
        if (canCopy && source.generation == generation && source.validBytes >= bytes) {
            sourceIndex = i;
            break;
        }
    }
    if (sourceIndex == owner->slots.size()) {
        // A rejected host upload still owns its authored staging bytes. Retry
        // that presentation derivative without another scientific publication.
        for (const auto& source : owner->slots) {
            if (source.stagedGeneration == generation && source.stagedBytes >= bytes && source.staging) {
                const auto* data = static_cast<const std::byte*>(source.staging->mapped());
                return data && bytes <= std::numeric_limits<std::size_t>::max()
                    && stageCurrentGeneration(engine, generation,
                        {data, static_cast<std::size_t>(bytes)}, finalStage, finalAccess, false);
            }
        }
        return false;
    }
    auto& loop = engine.frameLoop();
    if (!loop.canEnqueueSubmission({.commitCallbacks = 1U})) return false;
    auto counters=engine.cacheUploadCounters();
    auto declared=std::make_shared<bool>(false);
    if (!loop.enqueueSubmitCommit([owner, index, generation, counters, declared, bytes](bool success) noexcept {
            if (success && *declared) counters->deviceCopyBytes.fetch_add(bytes,std::memory_order_relaxed);
            auto& slot = owner->slots[index];
            if (!success && slot.generation == generation) {
                slot.generation = 0U;
                slot.validBytes = 0U;
            }
        })) return false;

    engine.deferGraphPass([owner, index, sourceIndex, bytes](vk::RenderGraph& graph) {
        const auto& source = owner->slots[sourceIndex];
        const auto& target = owner->slots[index];
        const vk::ResourceState previousAccess{VK_IMAGE_LAYOUT_UNDEFINED,
            VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
            VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT, 0U};
        const auto src = graph.registerBuffer(source.resourceName, source.output->handle(), previousAccess, 0U, bytes);
        const auto dst = graph.registerBuffer(target.resourceName, target.output->handle(), previousAccess, 0U, bytes);
        graph.addPass(target.propagateName)
            .readBuffer(src, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT)
            .writeBuffer(dst, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT)
            .execute([owner, index, sourceIndex, bytes](VkCommandBuffer command) {
                VkBufferCopy copy{};
                copy.size = bytes;
                vkCmdCopyBuffer(command, owner->slots[sourceIndex].output->handle(),
                    owner->slots[index].output->handle(), 1U, &copy);
            }).build();
    });
    *declared=true;
    destination.generation = generation; // provisional; rejected submission invalidates
    destination.validBytes = bytes;
    declareCurrentRead(engine, bytes, finalStage, finalAccess);
    return true;
}

bool FrameSlotBufferCache::uploadCurrentGeneration(
    Engine& engine, std::uint64_t generation, std::span<const std::byte> bytes,
    VkPipelineStageFlags2 finalStage, VkAccessFlags2 finalAccess) {
    return stageCurrentGeneration(engine, generation, bytes, finalStage, finalAccess, true);
}

bool FrameSlotBufferCache::stageCurrentGeneration(
    Engine& engine, std::uint64_t generation, std::span<const std::byte> bytes,
    VkPipelineStageFlags2 finalStage, VkAccessFlags2 finalAccess, bool tryGpuReuse,
    std::uint64_t baseGeneration, std::span<const UploadRange> updates) {
    const std::array<UploadSegment, 1> segments{{{bytes}}};
    return stageCurrentGenerationSegments(engine, generation, segments, finalStage,
        finalAccess, tryGpuReuse, baseGeneration, updates);
}

bool FrameSlotBufferCache::stageCurrentGenerationSegments(
    Engine& engine, std::uint64_t generation, std::span<const UploadSegment> segments,
    VkPipelineStageFlags2 finalStage, VkAccessFlags2 finalAccess, bool tryGpuReuse,
    std::uint64_t baseGeneration, std::span<const UploadRange> updates) {
    if (segments.empty() || segments.size() > kMaxUploadSegments) return false;
    VkDeviceSize byteCount = 0U;
    for (const auto& segment : segments) {
        if (segment.bytes.empty() || segment.bytes.data() == nullptr
            || segment.bytes.size_bytes() > std::numeric_limits<VkDeviceSize>::max() - byteCount)
            return false;
        byteCount += segment.bytes.size_bytes();
    }
    if (byteCount > std::numeric_limits<std::size_t>::max()) return false;
    if (!updates.empty()) {
        if (baseGeneration == 0U || generation == 0U || baseGeneration == generation
            || updates.size() > kMaxUploadRanges) return false;
        VkDeviceSize previousEnd = 0U;
        for (const auto& range : updates) {
            if (range.size == 0U || range.offset % 4U || range.size % 4U
                || range.offset < previousEnd || range.offset > byteCount
                || range.size > byteCount - range.offset) return false;
            previousEnd = range.offset + range.size;
        }
    }
    if (!matches(engine) || state_->stagingPolicy == StagingPolicy::Disabled) return false;
    if (!finalStage || !finalAccess || !selectCurrent(engine, generation, byteCount)) return false;
    // A paused selection can reach another settled slot entirely on the GPU.
    if (tryGpuReuse && ensureCurrentGeneration(engine, generation, byteCount, finalStage, finalAccess)) return true;
    auto owner = state_;
    const auto index = engine.activeFrameIndex();
    auto& slot = owner->slots[index];
    if (slot.generation == generation) {
        if (byteCount > slot.validBytes) return false;
        declareCurrentRead(engine, byteCount, finalStage, finalAccess);
        return true;
    }
    // Native Buffer adds TRANSFER_DST for device-local allocations. Requiring
    // explicit intent here also keeps all cache copy paths auditable.
    if (!(owner->usage & VK_BUFFER_USAGE_TRANSFER_DST_BIT)) return false;
    const bool patch = !updates.empty() && slot.generation == baseGeneration
        && slot.validBytes == byteCount;
    auto& loop = engine.frameLoop();
    if (!loop.canEnqueueSubmission({.commitCallbacks = 1U})) return false;
    try {
        if (!slot.staging) slot.staging = std::make_shared<vk::Buffer>(engine.context(),
            owner->capacity, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, vk::BufferLocation::HostVisible);
        // Admission and same-recording selection checks precede mapped writes.
        slot.stagedGeneration = 0U;
        slot.stagedBytes = 0U;
        // A cross-slot retry copies host bytes into THIS settled slot. Reading
        // another slot's staging directly on the GPU would extend its read
        // lifetime beyond the fence that protects its next CPU write.
        std::size_t segmentIndex = 0U;
        VkDeviceSize segmentBase = 0U;
        const auto* mapped = static_cast<const std::byte*>(slot.staging->mapped());
        const auto writeRange = [&](VkDeviceSize offset, VkDeviceSize remaining) {
            // Both full and patch ranges are ascending. Walk source segments
            // once, including a patch that straddles two retained CPU payloads.
            while (remaining != 0U) {
                while (segmentIndex < segments.size()
                    && offset >= segmentBase + segments[segmentIndex].bytes.size_bytes()) {
                    segmentBase += segments[segmentIndex].bytes.size_bytes();
                    ++segmentIndex;
                }
                if (segmentIndex == segments.size()) return false;
                const auto source = segments[segmentIndex].bytes;
                const auto local = static_cast<std::size_t>(offset - segmentBase);
                const VkDeviceSize count = std::min(remaining,
                    static_cast<VkDeviceSize>(source.size_bytes() - local));
                const auto* data = source.data() + local;
                if (data != mapped + static_cast<std::size_t>(offset)) {
                    slot.staging->writeUncounted(data, count, offset);
                    engine.cacheUploadCounters()->hostWrittenBytes.fetch_add(count,std::memory_order_relaxed);
                }
                offset += count;
                remaining -= count;
            }
            return true;
        };
        if (patch) {
            for (const auto& range : updates)
                if (!writeRange(range.offset, range.size)) return false;
            // Unwritten staging is not a complete snapshot. The caller retains
            // every CPU segment for a full retry after rejected partial uploads.
        } else {
            if (!writeRange(0U, byteCount)) return false;
            slot.stagedGeneration = generation;
            slot.stagedBytes = byteCount;
        }
    } catch (const vk::VulkanError& error) {
        if (error.result()==VK_ERROR_DEVICE_LOST || error.result()==VK_ERROR_SURFACE_LOST_KHR) throw;
        return false;
    } catch (...) { return false; }
    VkDeviceSize transferBytes=byteCount;
    if (patch) { transferBytes=0; for (const auto& range:updates) transferBytes+=range.size; }
    auto counters=engine.cacheUploadCounters();
    auto declared=std::make_shared<bool>(false);
    if (!loop.enqueueSubmitCommit([owner, index, generation, counters, declared, transferBytes](bool success) noexcept {
            if (success && *declared) counters->stagingCopyBytes.fetch_add(transferBytes,std::memory_order_relaxed);
            auto& submitted = owner->slots[index];
            if (!success && submitted.generation == generation) {
                submitted.generation = 0U;
                submitted.validBytes = 0U;
            }
        })) return false;

    const VkDeviceSize copyBytes = byteCount;
    // Keep ordinary full-copy captures small. Bounded region storage is owned
    // by deferred/recording callbacks only for an actual patch.
    const auto deferCopy = [&engine, owner, index, copyBytes, patch](auto recordCopy) {
        engine.deferGraphPass([owner, index, copyBytes, patch, recordCopy = std::move(recordCopy)](vk::RenderGraph& graph) {
            const auto& active = owner->slots[index];
            const auto staging = graph.registerBuffer(active.stagingName, active.staging->handle(),
                {VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_WRITE_BIT, 0U},
                0U, copyBytes);
            const auto output = graph.registerBuffer(active.resourceName, active.output->handle(),
                {VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                 VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT, 0U}, 0U, copyBytes);
            // A patch leaves base bytes untouched. The next whole-buffer read
            // must synchronize those earlier writers as well as this copy;
            // COPY/TRANSFER_WRITE alone would describe only the patched bytes.
            graph.addPass(active.uploadName)
                .readBuffer(staging, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT)
                .writeBuffer(output, patch ? VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT : VK_PIPELINE_STAGE_2_COPY_BIT,
                    patch ? VK_ACCESS_2_MEMORY_WRITE_BIT : VK_ACCESS_2_TRANSFER_WRITE_BIT)
                .execute(recordCopy).build();
        });
    };
    if (patch) {
        std::array<VkBufferCopy, kMaxUploadRanges> regions{};
        for (std::size_t i = 0U; i < updates.size(); ++i)
            regions[i] = {updates[i].offset, updates[i].offset, updates[i].size};
        deferCopy([owner, index, regions, count = static_cast<std::uint32_t>(updates.size())](VkCommandBuffer command) {
            vkCmdCopyBuffer(command, owner->slots[index].staging->handle(),
                owner->slots[index].output->handle(), count, regions.data());
        });
    } else {
        deferCopy([owner, index, copyBytes](VkCommandBuffer command) {
            VkBufferCopy copy{};
            copy.size = copyBytes;
            vkCmdCopyBuffer(command, owner->slots[index].staging->handle(),
                owner->slots[index].output->handle(), 1U, &copy);
        });
    }
    *declared=true;
    slot.generation = generation;
    slot.validBytes = copyBytes;
    declareCurrentRead(engine, copyBytes, finalStage, finalAccess);
    return true;
}

bool FrameSlotBufferCache::uploadCurrentGenerationDelta(
    Engine& engine, std::uint64_t generation, std::uint64_t baseGeneration,
    std::span<const std::byte> bytes, std::span<const UploadRange> updates,
    VkPipelineStageFlags2 finalStage, VkAccessFlags2 finalAccess) {
    return stageCurrentGeneration(engine, generation, bytes, finalStage, finalAccess,
        true, baseGeneration, updates);
}

bool FrameSlotBufferCache::uploadCurrentGenerationSegments(
    Engine& engine, std::uint64_t generation, std::uint64_t baseGeneration,
    std::span<const UploadSegment> segments, std::span<const UploadRange> updates,
    VkPipelineStageFlags2 finalStage, VkAccessFlags2 finalAccess) {
    return stageCurrentGenerationSegments(engine, generation, segments, finalStage,
        finalAccess, true, baseGeneration, updates);
}

} // namespace mgfx
