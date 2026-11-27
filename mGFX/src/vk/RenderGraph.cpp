// src/vk/RenderGraph.cpp
#include "RenderGraph.h"
#include "mgfx/vk/Context.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <initializer_list>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>

namespace mgfx::vk {

namespace {

[[nodiscard]] const char* limitName(RenderGraphLimit limit) noexcept {
    switch (limit) {
    case RenderGraphLimit::Resources: return "resource vocabulary";
    case RenderGraphLimit::Passes: return "passes";
    case RenderGraphLimit::ReadsPerPass: return "reads per pass";
    case RenderGraphLimit::WritesPerPass: return "writes per pass";
    case RenderGraphLimit::ImageExitsPerPass: return "image exits per pass";
    case RenderGraphLimit::NameBytes: return "name bytes";
    case RenderGraphLimit::CallbackBytesPerPass: return "callback bytes per pass";
    case RenderGraphLimit::TouchedResourcesPerPass: return "touched resources per pass";
    case RenderGraphLimit::ImageBarriersPerPass: return "image barriers per pass";
    case RenderGraphLimit::BufferBarriersPerPass: return "buffer barriers per pass";
    }
    return "unknown limit";
}

// Vulkan access flags are not a type hierarchy: SHADER_WRITE does not imply
// MEMORY_WRITE as a bit. Keep write detection centralized so every graph
// resource receives the same dependency treatment.
[[nodiscard]] constexpr bool hasWriteAccess(VkAccessFlags2 access) noexcept {
    constexpr VkAccessFlags2 kWriteAccess =
        VK_ACCESS_2_MEMORY_WRITE_BIT |
        VK_ACCESS_2_SHADER_WRITE_BIT |
        VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT |
        VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
        VK_ACCESS_2_TRANSFER_WRITE_BIT |
        VK_ACCESS_2_HOST_WRITE_BIT;
    return (access & kWriteAccess) != 0;
}

[[nodiscard]] std::string resourceKindName(ResourceType type) {
    return type == ResourceType::Image ? "image" : "buffer";
}

[[nodiscard]] constexpr bool sameState(const ResourceState& lhs,
                                       const ResourceState& rhs) noexcept {
    return lhs.layout == rhs.layout &&
           lhs.stageMask == rhs.stageMask &&
           lhs.accessMask == rhs.accessMask &&
           lhs.aspectMask == rhs.aspectMask;
}

[[nodiscard]] constexpr VkDeviceSize rangeEnd(
    VkDeviceSize offset, VkDeviceSize size) noexcept {
    if (size == VK_WHOLE_SIZE) return VK_WHOLE_SIZE;
    const VkDeviceSize max = VK_WHOLE_SIZE;
    return size > max - offset ? max : offset + size;
}

[[nodiscard]] constexpr bool bufferRangesOverlap(
    VkDeviceSize aOffset, VkDeviceSize aSize,
    VkDeviceSize bOffset, VkDeviceSize bSize) noexcept {
    const VkDeviceSize aEnd = rangeEnd(aOffset, aSize);
    const VkDeviceSize bEnd = rangeEnd(bOffset, bSize);
    return aOffset < bEnd && bOffset < aEnd;
}

} // namespace

RenderGraphCapacityError::RenderGraphCapacityError(
        RenderGraphLimit limit, std::size_t requested, std::size_t capacity) noexcept
    : m_limit(limit), m_requested(requested), m_capacity(capacity) {
    std::snprintf(m_message.data(), m_message.size(),
                  "RenderGraph: %s capacity exceeded (requested=%zu, capacity=%zu)",
                  limitName(limit), requested, capacity);
}

RenderGraph::RenderGraph() {
    initWithCapacity(RenderGraphCapacity{}, false);
}

RenderGraph::RenderGraph(RenderGraphCapacity capacity) {
    initWithCapacity(capacity, true);
}

RenderGraph::~RenderGraph() {
    disableGpuTiming();
}

void RenderGraph::initWithCapacity(RenderGraphCapacity capacity, bool strictCapacity) {
    m_capacity = capacity;
    m_strictCapacity = strictCapacity;
    constexpr std::size_t maxCount = std::numeric_limits<std::size_t>::max();
    constexpr std::size_t maxNativeCount = std::numeric_limits<std::uint32_t>::max();
    for (const std::size_t count : {capacity.resources, capacity.passes,
                                  capacity.readsPerPass, capacity.writesPerPass,
                                  capacity.imageExitsPerPass, capacity.nameBytes,
                                  capacity.callbackBytesPerPass}) {
        if (count == maxCount || count > maxNativeCount) {
            throw std::invalid_argument("RenderGraph: capacity exceeds supported count range");
        }
    }
    if (capacity.readsPerPass > maxCount - capacity.writesPerPass) {
        throw std::invalid_argument("RenderGraph: access capacity overflow");
    }
    const std::size_t accesses = capacity.readsPerPass + capacity.writesPerPass;
    if (accesses > maxCount - capacity.imageExitsPerPass ||
        (capacity.passes != 0 && accesses + capacity.imageExitsPerPass >
                                    maxCount / capacity.passes)) {
        throw std::invalid_argument("RenderGraph: aggregate declaration capacity overflow");
    }
    m_maxTouchedResourcesPerPass = std::min(capacity.resources, accesses);
    constexpr std::size_t alignment = alignof(std::max_align_t);
    if (capacity.callbackBytesPerPass > maxCount - (alignment - 1)) {
        throw std::invalid_argument("RenderGraph: callback stride overflow");
    }
    const std::size_t callbackStride =
        ((capacity.callbackBytesPerPass + alignment - 1) / alignment) * alignment;
    if (capacity.passes != 0 && callbackStride > maxCount / capacity.passes) {
        throw std::invalid_argument("RenderGraph: callback arena size overflow");
    }
    const std::size_t callbackArenaBytes = callbackStride * capacity.passes;
    if (callbackArenaBytes != 0) {
        m_callbackStorage.reset(static_cast<std::byte*>(
            ::operator new(callbackArenaBytes, std::align_val_t{alignment})));
    }
    m_resources.reserve(capacity.resources);
    m_resourceMap.reserve(capacity.resources);
    m_passes.resize(capacity.passes);
    m_barriersBeforePass.resize(capacity.passes);
    for (std::size_t i = 0; i < m_passes.size(); ++i) {
        auto& pass = m_passes[i];
        pass.executeCallback.storage = m_callbackStorage
            ? m_callbackStorage.get() + i * callbackStride : nullptr;
        pass.name.reserve(capacity.nameBytes);
        pass.reads.reserve(capacity.readsPerPass);
        pass.writes.reserve(capacity.writesPerPass);
        pass.imageExits.reserve(capacity.imageExitsPerPass);
    }
    for (auto& barriers : m_barriersBeforePass) {
        barriers.imageBarriers.reserve(m_maxTouchedResourcesPerPass);
        barriers.bufferBarriers.reserve(m_maxTouchedResourcesPerPass);
    }
    m_compileDependencies.resize(capacity.resources);
    m_compilePassAccesses.resize(capacity.resources);
    m_compilePassMarks.resize(capacity.resources, 0);
    m_compileActiveResources.reserve(m_maxTouchedResourcesPerPass);
}

bool RenderGraph::enableGpuTiming(Context& ctx, std::uint32_t framesInFlight) noexcept {
    disableGpuTiming();
    if (framesInFlight == 0 ||
        framesInFlight >
            std::numeric_limits<std::uint32_t>::max() / (kMaxGpuTimedPasses * 2U)) {
        return false;
    }

    const auto& device = ctx.device();
    const auto& properties = device.properties();
    if (!properties.limits.timestampComputeAndGraphics ||
        properties.limits.timestampPeriod <= 0.0f) {
        return false;
    }
    // As in FrameLoop, resolve the enabled synchronization2 command from
    // this logical device. Android's min-SDK loader need not export 1.3 names.
    const auto writeTimestamp = reinterpret_cast<PFN_vkCmdWriteTimestamp2>(
        vkGetDeviceProcAddr(device.logical(), "vkCmdWriteTimestamp2"));
    if (!writeTimestamp) return false;

    try {
        std::uint32_t familyCount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(
            device.physical(), &familyCount, nullptr);
        if (familyCount == 0) return false;

        std::vector<VkQueueFamilyProperties> families(familyCount);
        vkGetPhysicalDeviceQueueFamilyProperties(
            device.physical(), &familyCount, families.data());
        const std::uint32_t graphicsFamily = device.queueFamilies().graphics;
        if (graphicsFamily >= familyCount ||
            families[graphicsFamily].timestampValidBits == 0) {
            return false;
        }

        VkQueryPoolCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
        info.queryType = VK_QUERY_TYPE_TIMESTAMP;
        info.queryCount = framesInFlight * kMaxGpuTimedPasses * 2U;

        VkQueryPool pool = VK_NULL_HANDLE;
        if (vkCreateQueryPool(device.logical(), &info, nullptr, &pool) != VK_SUCCESS) {
            return false;
        }

        try {
            m_pendingGpuTimingFrames.assign(framesInFlight, PendingGpuTimingFrame{});
            m_gpuTimingScratch.assign(kMaxGpuTimedPasses * 2U, 0U);
            m_lastGpuTimingSample = {};
            m_lastGpuTimingSample.passes.reserve(kMaxGpuTimedPasses);
            m_gpuTimingSparePassNames.resize(kMaxGpuTimedPasses);
            for (auto& name : m_gpuTimingSparePassNames) name.reserve(m_capacity.nameBytes);
            for (auto& frame : m_pendingGpuTimingFrames)
                for (auto& name : frame.passNames) name.reserve(m_capacity.nameBytes);
        } catch (...) {
            vkDestroyQueryPool(device.logical(), pool, nullptr);
            throw;
        }

        m_gpuTimingContext = &ctx;
        m_gpuQueryPool = pool;
        m_writeGpuTimestamp = writeTimestamp;
        m_gpuTimingFramesInFlight = framesInFlight;
        m_gpuTimestampValidBits = families[graphicsFamily].timestampValidBits;
        m_gpuTimestampPeriodNs = properties.limits.timestampPeriod;
        return true;
    } catch (...) {
        disableGpuTiming();
        return false;
    }
}

void RenderGraph::disableGpuTiming() noexcept {
    if (m_gpuQueryPool != VK_NULL_HANDLE && m_gpuTimingContext) {
        const VkDevice device = m_gpuTimingContext->device().logical();
        if (device != VK_NULL_HANDLE) {
            vkDestroyQueryPool(device, m_gpuQueryPool, nullptr);
        }
    }
    m_gpuTimingContext = nullptr;
    m_gpuQueryPool = VK_NULL_HANDLE;
    m_writeGpuTimestamp = nullptr;
    m_gpuTimingFramesInFlight = 0;
    m_gpuTimestampValidBits = 0;
    m_gpuTimestampPeriodNs = 0.0;
    m_pendingGpuTimingFrames.clear();
    m_gpuTimingScratch.clear();
    m_gpuTimingSparePassNames.clear();
    m_lastGpuTimingSample = {};
}

void RenderGraph::setGpuTimingCpuTiming(
    std::uint32_t frameSlot, const RenderFrameCpuTiming& timing) noexcept {
    if (!gpuTimingEnabled() || frameSlot >= m_pendingGpuTimingFrames.size() ||
        !timing.sampled ||
        !std::isfinite(timing.drawCollectionMilliseconds) ||
        !std::isfinite(timing.renderPlanMilliseconds) ||
        !std::isfinite(timing.graphRecordMilliseconds) ||
        timing.drawCollectionMilliseconds < 0.0 ||
        timing.renderPlanMilliseconds < 0.0 ||
        timing.graphRecordMilliseconds < 0.0) {
        return;
    }
    auto& pending = m_pendingGpuTimingFrames[frameSlot];
    if (pending.recorded && !pending.submitted) pending.cpuTiming = timing;
}

void RenderGraph::markGpuTimingSubmitted(
    std::uint32_t frameSlot, std::uint64_t submissionSerial) noexcept {
    if (!gpuTimingEnabled() || frameSlot >= m_pendingGpuTimingFrames.size() ||
        submissionSerial == 0) {
        return;
    }
    auto& pending = m_pendingGpuTimingFrames[frameSlot];
    if (!pending.recorded || pending.passCount == 0) return;
    pending.submitted = true;
    pending.submissionSerial = submissionSerial;
}

void RenderGraph::collectGpuTiming(std::uint32_t frameSlot) noexcept {
    if (!gpuTimingEnabled() || frameSlot >= m_pendingGpuTimingFrames.size()) return;
    auto& pending = m_pendingGpuTimingFrames[frameSlot];
    if (!pending.recorded || !pending.submitted || pending.passCount == 0) return;

    const std::uint32_t queryCount = pending.passCount * 2U;
    const std::uint32_t firstQuery =
        frameSlot * kMaxGpuTimedPasses * 2U;
    const VkResult result = vkGetQueryPoolResults(
        m_gpuTimingContext->device().logical(),
        m_gpuQueryPool,
        firstQuery,
        queryCount,
        static_cast<std::size_t>(queryCount) * sizeof(std::uint64_t),
        m_gpuTimingScratch.data(),
        sizeof(std::uint64_t),
        VK_QUERY_RESULT_64_BIT);
    if (result != VK_SUCCESS) {
        pending.resetMetadata();
        return;
    }

    m_lastGpuTimingSample.sampled = true;
    m_lastGpuTimingSample.truncated = pending.truncated;
    m_lastGpuTimingSample.submissionSerial = pending.submissionSerial;
    m_lastGpuTimingSample.targetGeneration = pending.targetGeneration;
    m_lastGpuTimingSample.viewCount = pending.viewCount;
    m_lastGpuTimingSample.viewPixelCounts = pending.viewPixelCounts;
    m_lastGpuTimingSample.cpuTiming = pending.cpuTiming;
    m_lastGpuTimingSample.graphMilliseconds = 0.0;
    m_lastGpuTimingSample.totalPassMilliseconds = 0.0;
    auto& passes = m_lastGpuTimingSample.passes;
    const auto previousCount = passes.size();
    for (std::size_t i = pending.passCount; i < previousCount; ++i)
        passes[i].name.swap(m_gpuTimingSparePassNames[i]);
    passes.resize(pending.passCount); // capacity was reserved on enable
    for (std::size_t i = previousCount; i < passes.size(); ++i)
        passes[i].name.swap(m_gpuTimingSparePassNames[i]);

    const std::uint64_t timestampMask =
        m_gpuTimestampValidBits >= 64U
            ? ~std::uint64_t{0}
            : ((std::uint64_t{1} << m_gpuTimestampValidBits) - 1U);
    const std::uint64_t graphBegin = m_gpuTimingScratch[0] & timestampMask;
    const std::uint64_t graphEnd =
        m_gpuTimingScratch[(pending.passCount - 1U) * 2U + 1U] & timestampMask;
    const std::uint64_t graphTicks = (graphEnd - graphBegin) & timestampMask;
    m_lastGpuTimingSample.graphMilliseconds =
        static_cast<double>(graphTicks) * m_gpuTimestampPeriodNs / 1'000'000.0;

    double totalMs = 0.0;
    for (std::uint32_t pass = 0; pass < pending.passCount; ++pass) {
        const std::uint64_t begin = m_gpuTimingScratch[pass * 2U] & timestampMask;
        const std::uint64_t end = m_gpuTimingScratch[pass * 2U + 1U] & timestampMask;
        const std::uint64_t ticks = (end - begin) & timestampMask;
        const double milliseconds =
            static_cast<double>(ticks) * m_gpuTimestampPeriodNs / 1'000'000.0;
        totalMs += milliseconds;
        auto& entry = passes[pass];
        entry.name.assign(pending.passNames[pass]);
        entry.milliseconds = milliseconds;
        entry.imageBarrierCount = pending.imageBarrierCounts[pass];
        entry.bufferBarrierCount = pending.bufferBarrierCounts[pass];
    }
    m_lastGpuTimingSample.totalPassMilliseconds = totalMs;
    pending.resetMetadata();
}

void RenderGraph::requireCapacity(RenderGraphLimit limit, std::size_t requested,
                                  std::size_t capacity) {
    if (requested > capacity) {
        m_phase = Phase::Failed;
        clearCallbacks();
        throw RenderGraphCapacityError(limit, requested, capacity);
    }
}

void RenderGraph::requireDeclaringOrCompiled(const char* operation) const {
    if (m_phase == Phase::Executing || m_phase == Phase::Executed ||
        (m_strictCapacity && m_phase == Phase::Failed)) {
        throw std::runtime_error(std::string("RenderGraph::") + operation +
                                 ": graph is not accepting declarations; call reset() before the next frame");
    }
}

void RenderGraph::requireCompiled(const char* operation) const {
    if (m_phase != Phase::Compiled) {
        throw std::runtime_error(std::string("RenderGraph::") + operation +
                                 ": graph must be compiled after declaration and before execution");
    }
}

void RenderGraph::PassBuilder::requireMutable(const char* operation) const {
    m_graph.requireDeclaringOrCompiled(operation);
    if (m_epoch != m_graph.m_registrationEpoch) {
        throw std::runtime_error(std::string("RenderGraph::PassBuilder::") + operation +
                                 ": builder belongs to a previous graph epoch");
    }
}

ResourceID RenderGraph::validateImageRegistration(std::string_view name, VkImage image,
                                                  VkImageAspectFlags aspectMask,
                                                  ResourceState initialState) const {
    requireDeclaringOrCompiled("validateImageRegistration");
    if (name.empty()) {
        throw std::invalid_argument("RenderGraph: image resource name must not be empty");
    }
    if (image == VK_NULL_HANDLE) {
        throw std::runtime_error("RenderGraph: image resource requires a live Vulkan image");
    }
    if (aspectMask == 0) {
        throw std::invalid_argument("RenderGraph: image resource requires a non-zero aspect mask");
    }
    if (initialState.aspectMask == 0) {
        initialState.aspectMask = aspectMask;
    } else if (initialState.aspectMask != aspectMask) {
        throw std::invalid_argument(
            "RenderGraph: image initial-state aspect mask disagrees with registration aspect");
    }

    const auto it = m_resourceMap.find(name);
    const ResourceID existingId =
        it != m_resourceMap.end() ? it->second : kInvalidResourceID;

    for (ResourceID otherId = 0; otherId < m_resources.size(); ++otherId) {
        const auto& other = m_resources[otherId];
        if (otherId != existingId &&
            other.registrationEpoch == m_registrationEpoch &&
            other.type == ResourceType::Image && other.image == image) {
            throw std::runtime_error(
                "RenderGraph: image '" + std::string(name) +
                "' aliases live logical resource '" + other.name +
                "'; use one ResourceID for one physical image");
        }
    }

    if (it != m_resourceMap.end()) {
        const ResourceID id = it->second;
        const auto& resource = m_resources[id];
        if (resource.type != ResourceType::Image) {
            throw std::runtime_error("RenderGraph: resource '" + resource.name +
                                     "' was registered as " + resourceKindName(resource.type) +
                                     " and cannot be rebound as image");
        }
        if (resource.registrationEpoch == m_registrationEpoch) {
            if (resource.image != image || resource.imageAspectMask != aspectMask) {
                throw std::runtime_error(
                    "RenderGraph: image resource '" + resource.name +
                    "' was rebound to a different physical image in one graph epoch");
            }
            if (m_strictCapacity && !sameState(resource.initialState, initialState)) {
                throw std::runtime_error(
                    "RenderGraph: image resource '" + resource.name +
                    "' has conflicting frame-entry state declarations");
            }
            return id;
        }
        return id;
    }
    return kInvalidResourceID;
}

ResourceID RenderGraph::registerImage(std::string_view name, VkImage image,
                                      VkImageAspectFlags aspectMask,
                                      ResourceState initialState) {
    requireDeclaringOrCompiled("registerImage");
    if (name.empty()) {
        throw std::invalid_argument("RenderGraph: image resource name must not be empty");
    }
    requireCapacity(RenderGraphLimit::NameBytes, name.size(), m_capacity.nameBytes);
    const ResourceID existing = validateImageRegistration(name, image, aspectMask, initialState);
    if (initialState.aspectMask == 0) initialState.aspectMask = aspectMask;
    if (existing != kInvalidResourceID) {
        auto& resource = m_resources[existing];
        if (resource.registrationEpoch != m_registrationEpoch) {
            m_phase = Phase::Declaring;
            resource.image = image;
            resource.buffer = VK_NULL_HANDLE;
            resource.bufferOffset = 0;
            resource.bufferSize = VK_WHOLE_SIZE;
            resource.imageAspectMask = aspectMask;
            resource.initialState = initialState;
            resource.currentState = initialState;
            resource.registrationEpoch = m_registrationEpoch;
        }
        return existing;
    }

    requireCapacity(RenderGraphLimit::Resources, m_resources.size() + 1,
                    m_capacity.resources);
    m_phase = Phase::Declaring;
    const ResourceID id = m_resources.size();
    RenderResource resource;
    resource.name = std::string(name);
    resource.type = ResourceType::Image;
    resource.image = image;
    resource.imageAspectMask = aspectMask;
    resource.initialState = initialState;
    resource.currentState = initialState;
    resource.registrationEpoch = m_registrationEpoch;
    m_resources.push_back(std::move(resource));
    try {
        m_resourceMap.emplace(m_resources.back().name, id);
    } catch (...) {
        m_resources.pop_back();
        throw;
    }
    return id;
}

ResourceID RenderGraph::validateBufferRegistration(std::string_view name, VkBuffer buffer,
                                                 ResourceState initialState,
                                                 VkDeviceSize offset, VkDeviceSize size) const {
    requireDeclaringOrCompiled("validateBufferRegistration");
    if (name.empty()) {
        throw std::invalid_argument("RenderGraph: buffer resource name must not be empty");
    }
    if (buffer == VK_NULL_HANDLE) {
        throw std::runtime_error("RenderGraph: buffer resource requires a live Vulkan buffer");
    }
    if (size == 0) {
        throw std::runtime_error("RenderGraph: buffer resource '" +
                                 std::string(name) + "' has an empty range");
    }
    if (initialState.layout != VK_IMAGE_LAYOUT_UNDEFINED || initialState.aspectMask != 0) {
        throw std::invalid_argument(
            "RenderGraph: buffer initial state must not contain image layout/aspect state");
    }

    const auto it = m_resourceMap.find(name);
    const ResourceID existingId =
        it != m_resourceMap.end() ? it->second : kInvalidResourceID;

    for (ResourceID otherId = 0; otherId < m_resources.size(); ++otherId) {
        const auto& other = m_resources[otherId];
        if (otherId != existingId &&
            other.registrationEpoch == m_registrationEpoch &&
            other.type == ResourceType::Buffer && other.buffer == buffer &&
            bufferRangesOverlap(other.bufferOffset, other.bufferSize, offset, size)) {
            throw std::runtime_error(
                "RenderGraph: buffer '" + std::string(name) +
                "' overlaps live logical resource '" + other.name +
                "'; share one ResourceID or register disjoint ranges");
        }
    }

    if (it != m_resourceMap.end()) {
        const ResourceID id = it->second;
        const auto& resource = m_resources[id];
        if (resource.type != ResourceType::Buffer) {
            throw std::runtime_error("RenderGraph: resource '" + resource.name +
                                     "' was registered as " + resourceKindName(resource.type) +
                                     " and cannot be rebound as buffer");
        }
        if (resource.registrationEpoch == m_registrationEpoch) {
            if (resource.buffer != buffer ||
                resource.bufferOffset != offset ||
                resource.bufferSize != size) {
                throw std::runtime_error(
                    "RenderGraph: buffer resource '" + resource.name +
                    "' was rebound to a different physical buffer in one graph epoch");
            }
            if (m_strictCapacity && !sameState(resource.initialState, initialState)) {
                throw std::runtime_error(
                    "RenderGraph: buffer resource '" + resource.name +
                    "' has conflicting frame-entry state declarations");
            }
            return id;
        }
        return id;
    }
    return kInvalidResourceID;
}

ResourceID RenderGraph::registerBuffer(std::string_view name, VkBuffer buffer,
                                       ResourceState initialState,
                                       VkDeviceSize offset, VkDeviceSize size) {
    requireDeclaringOrCompiled("registerBuffer");
    if (name.empty()) {
        throw std::invalid_argument("RenderGraph: buffer resource name must not be empty");
    }
    requireCapacity(RenderGraphLimit::NameBytes, name.size(), m_capacity.nameBytes);
    const ResourceID existing = validateBufferRegistration(name, buffer, initialState, offset, size);
    if (existing != kInvalidResourceID) {
        auto& resource = m_resources[existing];
        if (resource.registrationEpoch == m_registrationEpoch) return existing;
        m_phase = Phase::Declaring;
        resource.buffer = buffer;
        resource.bufferOffset = offset;
        resource.bufferSize = size;
        resource.image = VK_NULL_HANDLE;
        resource.imageAspectMask = 0;
        resource.initialState = initialState;
        resource.currentState = initialState;
        resource.registrationEpoch = m_registrationEpoch;
        return existing;
    }

    requireCapacity(RenderGraphLimit::Resources, m_resources.size() + 1,
                    m_capacity.resources);
    m_phase = Phase::Declaring;
    const ResourceID id = m_resources.size();
    RenderResource resource;
    resource.name = std::string(name);
    resource.type = ResourceType::Buffer;
    resource.buffer = buffer;
    resource.bufferOffset = offset;
    resource.bufferSize = size;
    resource.initialState = initialState;
    resource.currentState = initialState;
    resource.registrationEpoch = m_registrationEpoch;
    m_resources.push_back(std::move(resource));
    try {
        m_resourceMap.emplace(m_resources.back().name, id);
    } catch (...) {
        m_resources.pop_back();
        throw;
    }
    return id;
}

ResourceID RenderGraph::getResourceId(std::string_view name) const {
    const auto it = m_resourceMap.find(name);
    if (it == m_resourceMap.end()) {
        throw std::runtime_error("RenderGraph: unregistered resource requested: " +
                                 std::string(name));
    }
    const ResourceID id = it->second;
    if (m_resources[id].registrationEpoch != m_registrationEpoch) {
        throw std::runtime_error(
            "RenderGraph: resource '" + m_resources[id].name +
            "' was not rebound for the current graph epoch");
    }
    return id;
}

const RenderResource& RenderGraph::requireResource(ResourceID id,
                                                    ResourceType expected,
                                                    const char* operation) const {
    if (id >= m_resources.size()) {
        throw std::runtime_error(std::string("RenderGraph::") + operation +
                                 ": ResourceID is outside the resource table");
    }
    const auto& resource = m_resources[id];
    if (resource.registrationEpoch != m_registrationEpoch) {
        throw std::runtime_error(std::string("RenderGraph::") + operation +
                                 ": resource '" + resource.name +
                                 "' was not rebound for the current graph epoch");
    }
    if (resource.type != expected) {
        throw std::runtime_error(std::string("RenderGraph::") + operation +
                                 ": resource '" + resource.name + "' is a " +
                                 resourceKindName(resource.type));
    }
    return resource;
}

ResourceID RenderGraph::requireBufferBinding(std::string_view name,
        VkBuffer buffer, VkDeviceSize offset, VkDeviceSize size) const {
    // Preserve the graph's established diagnostics for missing/stale names.
    const ResourceID id = getResourceId(name);
    const RenderResource* resource = nullptr;
    try {
        resource = &requireResource(id, ResourceType::Buffer, "requireBufferBinding");
    } catch (const std::runtime_error& error) {
        // With a current ID, a requireResource failure means the named binding
        // has the wrong resource kind, a mismatch in the consumer's request.
        throw std::invalid_argument(error.what());
    }
    if (buffer == VK_NULL_HANDLE || size == 0 || size == VK_WHOLE_SIZE ||
        offset == VK_WHOLE_SIZE || offset > VK_WHOLE_SIZE - size ||
        resource->buffer != buffer || resource->bufferOffset != offset ||
        resource->bufferSize != size) {
        throw std::invalid_argument("RenderGraph: buffer binding mismatch for '" +
                                    std::string(name) + "'");
    }
    return id;
}

ResourceID RenderGraph::requireImageBinding(std::string_view name,
        VkImage image, VkImageAspectFlags aspect) const {
    const ResourceID id = getResourceId(name);
    const RenderResource* resource = nullptr;
    try {
        resource = &requireResource(id, ResourceType::Image, "requireImageBinding");
    } catch (const std::runtime_error& error) {
        throw std::invalid_argument(error.what());
    }
    if (image == VK_NULL_HANDLE || aspect == 0 || resource->image != image ||
        resource->imageAspectMask != aspect) {
        throw std::invalid_argument("RenderGraph: image binding mismatch for '" +
                                    std::string(name) + "'");
    }
    return id;
}

RenderGraph::PassBuilder& RenderGraph::PassBuilder::read(
    std::string_view resourceName, VkImageLayout layout,
    VkPipelineStageFlags2 stageMask, VkAccessFlags2 accessMask,
    VkImageAspectFlags aspectMask) {
    requireMutable("read");
    return read(m_graph.getResourceId(resourceName), layout, stageMask, accessMask, aspectMask);
}

RenderGraph::PassBuilder& RenderGraph::PassBuilder::write(
    std::string_view resourceName, VkImageLayout layout,
    VkPipelineStageFlags2 stageMask, VkAccessFlags2 accessMask,
    VkImageAspectFlags aspectMask) {
    requireMutable("write");
    return write(m_graph.getResourceId(resourceName), layout, stageMask, accessMask, aspectMask);
}

RenderGraph::PassBuilder& RenderGraph::PassBuilder::readBuffer(
    std::string_view resourceName, VkPipelineStageFlags2 stageMask,
    VkAccessFlags2 accessMask) {
    requireMutable("readBuffer");
    return readBuffer(m_graph.getResourceId(resourceName), stageMask, accessMask);
}

RenderGraph::PassBuilder& RenderGraph::PassBuilder::writeBuffer(
    std::string_view resourceName, VkPipelineStageFlags2 stageMask,
    VkAccessFlags2 accessMask) {
    requireMutable("writeBuffer");
    return writeBuffer(m_graph.getResourceId(resourceName), stageMask, accessMask);
}

RenderGraph::PassBuilder& RenderGraph::PassBuilder::read(
    ResourceID resource, VkImageLayout layout, VkPipelineStageFlags2 stageMask,
    VkAccessFlags2 accessMask, VkImageAspectFlags aspectMask) {
    requireMutable("read");
    const auto& registered = m_graph.requireResource(resource, ResourceType::Image, "read");
    if (aspectMask == 0 || (aspectMask & registered.imageAspectMask) != aspectMask) {
        throw std::invalid_argument("RenderGraph::read: requested image aspect is not registered");
    }
    m_graph.requireCapacity(RenderGraphLimit::ReadsPerPass, m_pass.reads.size() + 1,
                            m_graph.m_capacity.readsPerPass);
    m_graph.m_phase = Phase::Declaring;
    m_pass.reads.push_back({resource, {layout, stageMask, accessMask, aspectMask}});
    return *this;
}

RenderGraph::PassBuilder& RenderGraph::PassBuilder::write(
    ResourceID resource, VkImageLayout layout, VkPipelineStageFlags2 stageMask,
    VkAccessFlags2 accessMask, VkImageAspectFlags aspectMask) {
    requireMutable("write");
    const auto& registered = m_graph.requireResource(resource, ResourceType::Image, "write");
    if (aspectMask == 0 || (aspectMask & registered.imageAspectMask) != aspectMask) {
        throw std::invalid_argument("RenderGraph::write: requested image aspect is not registered");
    }
    m_graph.requireCapacity(RenderGraphLimit::WritesPerPass, m_pass.writes.size() + 1,
                            m_graph.m_capacity.writesPerPass);
    m_graph.m_phase = Phase::Declaring;
    m_pass.writes.push_back({resource, {layout, stageMask, accessMask, aspectMask}});
    return *this;
}

RenderGraph::PassBuilder& RenderGraph::PassBuilder::readBuffer(
    ResourceID resource, VkPipelineStageFlags2 stageMask, VkAccessFlags2 accessMask) {
    requireMutable("readBuffer");
    (void)m_graph.requireResource(resource, ResourceType::Buffer, "readBuffer");
    m_graph.requireCapacity(RenderGraphLimit::ReadsPerPass, m_pass.reads.size() + 1,
                            m_graph.m_capacity.readsPerPass);
    m_graph.m_phase = Phase::Declaring;
    m_pass.reads.push_back(
        {resource, {VK_IMAGE_LAYOUT_UNDEFINED, stageMask, accessMask, 0}});
    return *this;
}

RenderGraph::PassBuilder& RenderGraph::PassBuilder::writeBuffer(
    ResourceID resource, VkPipelineStageFlags2 stageMask, VkAccessFlags2 accessMask) {
    requireMutable("writeBuffer");
    (void)m_graph.requireResource(resource, ResourceType::Buffer, "writeBuffer");
    m_graph.requireCapacity(RenderGraphLimit::WritesPerPass, m_pass.writes.size() + 1,
                            m_graph.m_capacity.writesPerPass);
    m_graph.m_phase = Phase::Declaring;
    m_pass.writes.push_back(
        {resource, {VK_IMAGE_LAYOUT_UNDEFINED, stageMask, accessMask, 0}});
    return *this;
}

RenderGraph::PassBuilder& RenderGraph::PassBuilder::imageExit(
    std::string_view resourceName, VkImageLayout layout,
    VkPipelineStageFlags2 stageMask, VkAccessFlags2 accessMask,
    VkImageAspectFlags aspectMask) {
    requireMutable("imageExit");
    return imageExit(m_graph.getResourceId(resourceName), layout,
                     stageMask, accessMask, aspectMask);
}

RenderGraph::PassBuilder& RenderGraph::PassBuilder::imageExit(
    ResourceID resource, VkImageLayout layout, VkPipelineStageFlags2 stageMask,
    VkAccessFlags2 accessMask, VkImageAspectFlags aspectMask) {
    requireMutable("imageExit");
    const auto& registered = m_graph.requireResource(resource, ResourceType::Image, "imageExit");
    if (layout == VK_IMAGE_LAYOUT_UNDEFINED || layout == VK_IMAGE_LAYOUT_PREINITIALIZED) {
        throw std::invalid_argument("RenderGraph::imageExit: image needs a usable exit layout");
    }
    if (aspectMask == 0 || aspectMask != registered.imageAspectMask) {
        throw std::invalid_argument("RenderGraph::imageExit: exit must cover the registered image aspects");
    }
    if (accessMask != 0 && stageMask == VK_PIPELINE_STAGE_2_NONE) {
        throw std::invalid_argument("RenderGraph::imageExit: access scopes require pipeline stages");
    }
    const ResourceState exit{layout, stageMask, accessMask, aspectMask};
    for (const auto& existing : m_pass.imageExits) {
        if (existing.first == resource) {
            if (!sameState(existing.second, exit)) {
                throw std::runtime_error("RenderGraph::imageExit: conflicting exit states for one image");
            }
            return *this;
        }
    }
    m_graph.requireCapacity(RenderGraphLimit::ImageExitsPerPass,
                            m_pass.imageExits.size() + 1,
                            m_graph.m_capacity.imageExitsPerPass);
    m_graph.m_phase = Phase::Declaring;
    m_pass.imageExits.push_back({resource, exit});
    return *this;
}

RenderGraph::PassBuilder RenderGraph::addPass(std::string_view name) {
    requireDeclaringOrCompiled("addPass");
    if (name.empty()) {
        throw std::invalid_argument("RenderGraph: pass name must not be empty");
    }
    requireCapacity(RenderGraphLimit::Passes, m_passCount + 1, m_capacity.passes);
    requireCapacity(RenderGraphLimit::NameBytes, name.size(), m_capacity.nameBytes);
    m_phase = Phase::Declaring;
    RenderPassDef& pass = m_passes[m_passCount];
    if (pass.name != name) {
        pass.name.assign(name);
    }
    pass.reads.clear();
    pass.writes.clear();
    pass.imageExits.clear();
    pass.executeCallback.reset();
    ++m_passCount;
    return PassBuilder(*this, pass);
}

void RenderGraph::compile() {
    requireDeclaringOrCompiled("compile");
    m_phase = Phase::Failed;
    for (std::size_t i = 0; i < m_passCount; ++i) {
        m_barriersBeforePass[i].imageBarriers.clear();
        m_barriersBeforePass[i].bufferBarriers.clear();
    }

    if (m_compileDependencies.size() < m_resources.size()) {
        m_compileDependencies.resize(m_resources.size());
    }
    if (m_compilePassAccesses.size() < m_resources.size()) {
        m_compilePassAccesses.resize(m_resources.size());
        m_compilePassMarks.resize(m_resources.size(), 0);
    }

    for (ResourceID id = 0; id < m_resources.size(); ++id) {
        auto& history = m_compileDependencies[id];
        history = {};
        history.current = m_resources[id].initialState;
        if (hasWriteAccess(history.current.accessMask)) {
            history.writer = history.current;
        }
        m_resources[id].currentState = m_resources[id].initialState;
    }

    const auto recordAccess = [this](ResourceID id, const ResourceState& state) {
        auto& res = m_resources[id];
        auto& history = m_compileDependencies[id];
        auto& current = history.current;
        const bool transition = res.type == ResourceType::Image &&
            current.layout != state.layout;
        if (hasWriteAccess(state.accessMask)) {
            history.writer = state;
            history.imageTransition = transition;
            current = state;
        } else {
            if (hasWriteAccess(current.accessMask)) {
                current = state;
            } else {
                current.layout = state.layout;
                current.stageMask |= state.stageMask;
                current.accessMask |= state.accessMask;
                current.aspectMask |= state.aspectMask;
            }
            history.imageTransition |= transition;
        }
        res.currentState = current;
    };

    const auto nextPassStamp = [this]() {
        ++m_compilePassStamp;
        if (m_compilePassStamp == 0) {
            std::fill(m_compilePassMarks.begin(), m_compilePassMarks.end(), 0);
            m_compilePassStamp = 1;
        }
        return m_compilePassStamp;
    };

    for (std::size_t passIndex = 0; passIndex < m_passCount; ++passIndex) {
        const auto& pass = m_passes[passIndex];
        const std::uint64_t passStamp = nextPassStamp();
        m_compileActiveResources.clear();

        const auto touch = [&](ResourceID resourceId) -> ResourceState& {
            if (resourceId >= m_resources.size()) {
                throw std::runtime_error(
                    "RenderGraph::compile: invalid ResourceID in pass '" + pass.name + "'");
            }
            if (m_compilePassMarks[resourceId] != passStamp) {
                requireCapacity(RenderGraphLimit::TouchedResourcesPerPass,
                                m_compileActiveResources.size() + 1,
                                m_maxTouchedResourcesPerPass);
                m_compilePassMarks[resourceId] = passStamp;
                m_compilePassAccesses[resourceId] = ResourceState{};
                m_compileActiveResources.push_back(resourceId);
            }
            return m_compilePassAccesses[resourceId];
        };

        const auto mergeAccess = [&](ResourceID resourceId,
                                     const ResourceState& access) {
            auto& merged = touch(resourceId);
            const auto& resource = m_resources[resourceId];
            if (resource.type == ResourceType::Image) {
                if (access.layout == VK_IMAGE_LAYOUT_UNDEFINED) {
                    throw std::runtime_error(
                        "RenderGraph::compile: image access has undefined layout in pass '" +
                        pass.name + "' for resource '" + resource.name + "'");
                }
                if (merged.layout != VK_IMAGE_LAYOUT_UNDEFINED &&
                    merged.layout != access.layout) {
                    throw std::runtime_error(
                        "RenderGraph::compile: one pass requests conflicting layouts for resource '" +
                        resource.name + "' in pass '" + pass.name + "'");
                }
                merged.layout = access.layout;
                merged.aspectMask |= access.aspectMask;
            } else if (access.layout != VK_IMAGE_LAYOUT_UNDEFINED || access.aspectMask != 0) {
                throw std::runtime_error(
                    "RenderGraph::compile: buffer access carries image state in pass '" +
                    pass.name + "'");
            }
            merged.stageMask |= access.stageMask;
            merged.accessMask |= access.accessMask;
        };

        for (const auto& read : pass.reads) {
            mergeAccess(read.first, read.second);
        }
        for (const auto& write : pass.writes) {
            mergeAccess(write.first, write.second);
        }

        for (const auto& exit : pass.imageExits) {
            (void)requireResource(exit.first, ResourceType::Image, "compile imageExit");
            if ((m_strictCapacity && !pass.executeCallback) ||
                m_compilePassMarks[exit.first] != passStamp ||
                m_compilePassAccesses[exit.first].aspectMask != exit.second.aspectMask) {
                throw std::runtime_error(
                    "RenderGraph::compile: image exit needs a callback and matching declared access in pass '" +
                    pass.name + "'");
            }
        }

        for (const ResourceID resourceId : m_compileActiveResources) {
            const auto& requestedState = m_compilePassAccesses[resourceId];
            const auto& resource = m_resources[resourceId];
            const auto& history = m_compileDependencies[resourceId];
            ResourceState sourceState = history.current;
            sourceState.stageMask |= history.writer.stageMask;
            sourceState.accessMask |= history.writer.accessMask;
            bool needsBarrier = false;

            if (resource.type == ResourceType::Image) {
                const bool layoutChanged =
                    history.current.layout != requestedState.layout;
                needsBarrier = layoutChanged ||
                               history.imageTransition ||
                               hasWriteAccess(sourceState.accessMask) ||
                               hasWriteAccess(requestedState.accessMask);

                if (needsBarrier) {
                    VkImageMemoryBarrier2 barrier{};
                    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
                    barrier.srcStageMask = sourceState.stageMask
                        ? sourceState.stageMask
                        : VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT;
                    barrier.srcAccessMask = sourceState.accessMask;
                    barrier.dstStageMask = requestedState.stageMask;
                    barrier.dstAccessMask = requestedState.accessMask;
                    barrier.oldLayout = history.current.layout;
                    barrier.newLayout = requestedState.layout;
                    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                    barrier.image = resource.image;
                    barrier.subresourceRange.aspectMask = requestedState.aspectMask;
                    barrier.subresourceRange.baseMipLevel = 0;
                    barrier.subresourceRange.levelCount = VK_REMAINING_MIP_LEVELS;
                    barrier.subresourceRange.baseArrayLayer = 0;
                    barrier.subresourceRange.layerCount = VK_REMAINING_ARRAY_LAYERS;
                    auto& barriers = m_barriersBeforePass[passIndex].imageBarriers;
                    requireCapacity(RenderGraphLimit::ImageBarriersPerPass,
                                    barriers.size() + 1, m_maxTouchedResourcesPerPass);
                    barriers.push_back(barrier);
                }
            } else {
                const bool hadPriorAccess =
                    history.current.accessMask != VK_ACCESS_2_NONE ||
                    history.current.stageMask != VK_PIPELINE_STAGE_2_NONE;
                needsBarrier = hasWriteAccess(sourceState.accessMask) ||
                               (hadPriorAccess &&
                                hasWriteAccess(requestedState.accessMask));
                if (needsBarrier) {
                    VkBufferMemoryBarrier2 barrier{};
                    barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
                    barrier.srcStageMask = sourceState.stageMask
                        ? sourceState.stageMask
                        : VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT;
                    barrier.srcAccessMask = sourceState.accessMask;
                    barrier.dstStageMask = requestedState.stageMask;
                    barrier.dstAccessMask = requestedState.accessMask;
                    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                    barrier.buffer = resource.buffer;
                    barrier.offset = resource.bufferOffset;
                    barrier.size = resource.bufferSize;
                    auto& barriers = m_barriersBeforePass[passIndex].bufferBarriers;
                    requireCapacity(RenderGraphLimit::BufferBarriersPerPass,
                                    barriers.size() + 1, m_maxTouchedResourcesPerPass);
                    barriers.push_back(barrier);
                }
            }

            recordAccess(resourceId, requestedState);
        }

        for (const auto& exit : pass.imageExits) {
            recordAccess(exit.first, exit.second);
        }
    }

    m_phase = Phase::Compiled;
}

void RenderGraph::execute(VkCommandBuffer cmd) {
    execute(cmd, nullptr, nullptr, nullptr);
}

void RenderGraph::execute(VkCommandBuffer cmd, const GpuTimingContext* timing) {
    execute(cmd, nullptr, nullptr, timing);
}

void RenderGraph::execute(VkCommandBuffer cmd,
                          StageBoundaryCallback stageCallback,
                          void* stageContext,
                          const GpuTimingContext* timing) {
    requireCompiled("execute");
    m_phase = Phase::Executing;

    const bool profile = gpuTimingEnabled() && timing != nullptr &&
        timing->frameSlot < m_gpuTimingFramesInFlight;
    std::uint32_t timedPassCount = 0;
    std::uint32_t firstQuery = 0;
    PendingGpuTimingFrame* pending = nullptr;
    if (profile) {
        timedPassCount = static_cast<std::uint32_t>(
            std::min<std::size_t>(m_passCount, kMaxGpuTimedPasses));
        firstQuery = timing->frameSlot * kMaxGpuTimedPasses * 2U;
        if (timedPassCount != 0) {
            vkCmdResetQueryPool(cmd, m_gpuQueryPool, firstQuery, timedPassCount * 2U);
        }
        pending = &m_pendingGpuTimingFrames[timing->frameSlot];
        pending->resetMetadata();
        pending->recorded = timedPassCount != 0;
        pending->truncated = m_passCount > kMaxGpuTimedPasses;
        pending->passCount = timedPassCount;
        pending->targetGeneration = timing->targetGeneration;
        pending->viewCount = timing->viewCount;
        pending->viewPixelCounts = timing->viewPixelCounts;
    }

    const auto emitStageBoundariesAt = [&](std::size_t completedPasses) noexcept {
        if (!stageCallback || m_stageBoundaryMask == 0) return;
        for (std::uint32_t s = 0; s < kMaxStageBoundaries; ++s) {
            if ((m_stageBoundaryMask & (1u << s)) != 0 &&
                m_stagePassBoundaries[s] == completedPasses) {
                stageCallback(stageContext, cmd, s);
            }
        }
    };
    try {
        emitStageBoundariesAt(0);
        for (std::size_t i = 0; i < m_passCount; ++i) {
            if (pending && i < timedPassCount) {
                pending->passNames[i] = m_passes[i].name;
                pending->imageBarrierCounts[i] = static_cast<std::uint32_t>(
                    m_barriersBeforePass[i].imageBarriers.size());
                pending->bufferBarrierCounts[i] = static_cast<std::uint32_t>(
                    m_barriersBeforePass[i].bufferBarriers.size());
                m_writeGpuTimestamp(
                    cmd, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
                    m_gpuQueryPool, firstQuery + static_cast<std::uint32_t>(i) * 2U);
            }

            const auto& barriers = m_barriersBeforePass[i];
            if (!barriers.imageBarriers.empty() || !barriers.bufferBarriers.empty()) {
                VkDependencyInfo dependency{};
                dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
                dependency.imageMemoryBarrierCount =
                    static_cast<std::uint32_t>(barriers.imageBarriers.size());
                dependency.pImageMemoryBarriers = barriers.imageBarriers.data();
                dependency.bufferMemoryBarrierCount =
                    static_cast<std::uint32_t>(barriers.bufferBarriers.size());
                dependency.pBufferMemoryBarriers = barriers.bufferBarriers.data();
                vkCmdPipelineBarrier2(cmd, &dependency);
            }

            if (m_passes[i].executeCallback) {
                m_passes[i].executeCallback(cmd);
            }

            if (pending && i < timedPassCount) {
                m_writeGpuTimestamp(
                    cmd, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT,
                    m_gpuQueryPool,
                    firstQuery + static_cast<std::uint32_t>(i) * 2U + 1U);
            }
            emitStageBoundariesAt(i + 1);
        }
    } catch (...) {
        clearCallbacks();
        m_phase = Phase::Failed;
        throw;
    }
    if (m_strictCapacity) {
        clearCallbacks();
        m_phase = Phase::Executed;
    } else {
        m_phase = Phase::Compiled;
    }
}

void RenderGraph::clearCallbacks() noexcept {
    for (std::size_t i = 0; i < m_passCount; ++i) {
        m_passes[i].executeCallback.reset();
    }
}

void RenderGraph::reset() {
    if (m_phase == Phase::Executing) {
        throw std::logic_error("RenderGraph: cannot reset during callback execution");
    }
    clearCallbacks();
    m_passCount = 0;
    m_stagePassBoundaries.fill(0);
    m_stageBoundaryMask = 0;
    m_phase = Phase::Declaring;
    ++m_registrationEpoch;
    if (m_registrationEpoch == 0) {
        for (auto& resource : m_resources) {
            resource.registrationEpoch = 0;
        }
        m_registrationEpoch = 1;
    }
}

} // namespace mgfx::vk
