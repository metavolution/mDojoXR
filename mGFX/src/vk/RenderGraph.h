// src/vk/RenderGraph.h
#pragma once

#include "mgfx/vk/Common.h"
#include "mgfx/vk/FrameGpuTiming.h"
#include "mgfx/RenderTelemetry.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <limits>
#include <memory>
#include <new>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

namespace mgfx::vk {

class Context;

enum class ResourceType {
    Image,
    Buffer
};

struct ResourceState {
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkPipelineStageFlags2 stageMask = VK_PIPELINE_STAGE_2_NONE;
    VkAccessFlags2 accessMask = VK_ACCESS_2_NONE;
    VkImageAspectFlags aspectMask = 0;
};

struct RenderResource {
    std::string name;
    ResourceType type = ResourceType::Image;
    VkImage image = VK_NULL_HANDLE;
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceSize bufferOffset = 0;
    VkDeviceSize bufferSize = VK_WHOLE_SIZE;
    VkImageAspectFlags imageAspectMask = 0;
    // Declaration input, not evidence of GPU execution. Compilation derives its
    // own access history without consuming this registered starting state.
    ResourceState initialState;
    ResourceState currentState;
    // Stable IDs survive reset(), but bindings are valid only in the graph
    // declaration epoch in which their owner explicitly registered them.
    std::uint64_t registrationEpoch = 0;
};

// The graph owns aligned payload storage. Closures own only trivial frame facts;
// resetting the invoker expires a borrow without touching the borrowed GPU owner.
struct RenderPassCallback {
    std::byte* storage = nullptr;
    void (*record)(std::byte*, VkCommandBuffer) = nullptr;
    std::function<void(VkCommandBuffer)> fallback{};

    explicit operator bool() const noexcept {
        return record != nullptr || static_cast<bool>(fallback);
    }
    void operator()(VkCommandBuffer cmd) const {
        if (record != nullptr) {
            record(storage, cmd);
        } else if (fallback) {
            fallback(cmd);
        }
    }
    void reset() noexcept {
        record = nullptr;
        fallback = nullptr;
    }
};

struct RenderPassDef {
    std::string name;
    std::vector<std::pair<ResourceID, ResourceState>> reads;
    std::vector<std::pair<ResourceID, ResourceState>> writes;
    // Compound callbacks may transition an image internally. Exit/published
    // scopes add to declared accesses; they cannot erase the writes a consumer
    // must see.
    std::vector<std::pair<ResourceID, ResourceState>> imageExits;
    RenderPassCallback executeCallback;
};

// Logical admission is independent of an allocator's actual reserved capacity.
// The composing owner supplies its legal branch envelope once per generation.
struct RenderGraphCapacity {
    std::size_t resources = 64;
    std::size_t passes = 128;
    std::size_t readsPerPass = 16;
    std::size_t writesPerPass = 16;
    std::size_t imageExitsPerPass = 4;
    std::size_t nameBytes = 128;
    std::size_t callbackBytesPerPass = 16 * sizeof(void*);
};

enum class RenderGraphLimit : std::uint8_t {
    Resources,
    Passes,
    ReadsPerPass,
    WritesPerPass,
    ImageExitsPerPass,
    NameBytes,
    CallbackBytesPerPass,
    TouchedResourcesPerPass,
    ImageBarriersPerPass,
    BufferBarriersPerPass,
};

// A capacity violation is a local declaration failure, never a device-loss
// signal. Keep bounded diagnostic facts even while unwinding a native frame.
class RenderGraphCapacityError final : public std::exception {
public:
    RenderGraphCapacityError(RenderGraphLimit limit, std::size_t requested,
                             std::size_t capacity) noexcept;
    [[nodiscard]] RenderGraphLimit limit() const noexcept { return m_limit; }
    [[nodiscard]] std::size_t requested() const noexcept { return m_requested; }
    [[nodiscard]] std::size_t capacity() const noexcept { return m_capacity; }
    [[nodiscard]] const char* what() const noexcept override { return m_message.data(); }

private:
    RenderGraphLimit m_limit;
    std::size_t m_requested;
    std::size_t m_capacity;
    std::array<char, 160> m_message{};
};

// RenderGraph is a synchronization graph: owners allocate Vulkan objects, while
// the graph names those objects, records their per-pass access requirements,
// and emits the required VkImageMemoryBarrier2 / VkBufferMemoryBarrier2 barriers.
class RenderGraph {
public:
    RenderGraph();
    explicit RenderGraph(RenderGraphCapacity capacity);
    ~RenderGraph();

    RenderGraph(const RenderGraph&) = delete;
    RenderGraph& operator=(const RenderGraph&) = delete;

    static constexpr std::size_t kExpectedResourceCount = 32;
    static constexpr std::size_t kExpectedPassCount = 64;
    static constexpr std::size_t kExpectedAccessesPerPass = 4;
    static constexpr std::uint32_t kMaxGpuTimedPasses = 96;

    struct GpuTimingContext {
        std::uint32_t frameSlot = 0;
        std::uint64_t targetGeneration = 0;
        std::uint32_t viewCount = 0;
        std::array<std::uint64_t, 2> viewPixelCounts{};
    };

    [[nodiscard]] const RenderGraphCapacity& capacity() const noexcept { return m_capacity; }

    // Optional diagnostic observer. It owns one bounded timestamp query pool
    // but has no scheduling authority.
    [[nodiscard]] bool enableGpuTiming(Context& ctx, std::uint32_t framesInFlight) noexcept;
    void disableGpuTiming() noexcept;
    void setGpuTimingCpuTiming(std::uint32_t frameSlot,
                               const RenderFrameCpuTiming& timing) noexcept;
    void markGpuTimingSubmitted(std::uint32_t frameSlot,
                                std::uint64_t submissionSerial) noexcept;
    // Caller proves this slot's submitted work complete before collection or
    // re-recording. Query reads never wait; failures retain the last good sample.
    void collectGpuTiming(std::uint32_t frameSlot) noexcept;
    [[nodiscard]] bool gpuTimingEnabled() const noexcept {
        return m_gpuQueryPool != VK_NULL_HANDLE && m_writeGpuTimestamp != nullptr;
    }
    [[nodiscard]] const RenderFrameGpuTelemetry& lastGpuTimingSample() const noexcept {
        return m_lastGpuTimingSample;
    }

    // Register or rebind a graph-visible image.
    ResourceID registerImage(std::string_view name, VkImage image,
                             VkImageAspectFlags aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                             ResourceState initialState = {});

    // Check image identity and frame-entry compatibility without changing the
    // graph. Returns an existing vocabulary ID, or kInvalidResourceID for a
    // new name.
    [[nodiscard]] ResourceID validateImageRegistration(
        std::string_view name, VkImage image,
        VkImageAspectFlags aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
        ResourceState initialState = {}) const;

    // Register or rebind a graph-visible buffer (optionally a sub-range slice).
    ResourceID registerBuffer(std::string_view name, VkBuffer buffer,
                              ResourceState initialState = {},
                              VkDeviceSize offset = 0,
                              VkDeviceSize size = VK_WHOLE_SIZE);

    // Check buffer identity, range and frame-entry compatibility without
    // publishing a binding or reserving capacity.
    [[nodiscard]] ResourceID validateBufferRegistration(
        std::string_view name, VkBuffer buffer, ResourceState initialState = {},
        VkDeviceSize offset = 0, VkDeviceSize size = VK_WHOLE_SIZE) const;

    [[nodiscard]] ResourceID getResourceId(std::string_view name) const;

    // Verify an already-published, finite buffer slice for the current epoch.
    // This is a read-only consumer check; it never registers or rebinds state.
    [[nodiscard]] ResourceID requireBufferBinding(std::string_view name,
        VkBuffer buffer, VkDeviceSize offset, VkDeviceSize size) const;

    // Verify a producer's current image/aspect without replacing its state.
    [[nodiscard]] ResourceID requireImageBinding(std::string_view name,
        VkImage image, VkImageAspectFlags aspect) const;

    class PassBuilder {
    public:
        PassBuilder(RenderGraph& graph, RenderPassDef& pass)
            : m_graph(graph), m_pass(pass), m_epoch(graph.m_registrationEpoch) {}

        PassBuilder& read(std::string_view resourceName, VkImageLayout layout,
                          VkPipelineStageFlags2 stageMask, VkAccessFlags2 accessMask,
                          VkImageAspectFlags aspectMask = VK_IMAGE_ASPECT_COLOR_BIT);
        PassBuilder& write(std::string_view resourceName, VkImageLayout layout,
                           VkPipelineStageFlags2 stageMask, VkAccessFlags2 accessMask,
                           VkImageAspectFlags aspectMask = VK_IMAGE_ASPECT_COLOR_BIT);
        PassBuilder& readBuffer(std::string_view resourceName,
                                VkPipelineStageFlags2 stageMask, VkAccessFlags2 accessMask);
        PassBuilder& writeBuffer(std::string_view resourceName,
                                 VkPipelineStageFlags2 stageMask, VkAccessFlags2 accessMask);

        PassBuilder& read(ResourceID resource, VkImageLayout layout,
                          VkPipelineStageFlags2 stageMask, VkAccessFlags2 accessMask,
                          VkImageAspectFlags aspectMask = VK_IMAGE_ASPECT_COLOR_BIT);
        PassBuilder& write(ResourceID resource, VkImageLayout layout,
                           VkPipelineStageFlags2 stageMask, VkAccessFlags2 accessMask,
                           VkImageAspectFlags aspectMask = VK_IMAGE_ASPECT_COLOR_BIT);
        PassBuilder& readBuffer(ResourceID resource,
                                VkPipelineStageFlags2 stageMask, VkAccessFlags2 accessMask);
        PassBuilder& writeBuffer(ResourceID resource,
                                 VkPipelineStageFlags2 stageMask, VkAccessFlags2 accessMask);

        // Declare the final image state established inside the callback.
        PassBuilder& imageExit(std::string_view resourceName, VkImageLayout layout,
                               VkPipelineStageFlags2 stageMask, VkAccessFlags2 accessMask,
                               VkImageAspectFlags aspectMask = VK_IMAGE_ASPECT_COLOR_BIT);
        PassBuilder& imageExit(ResourceID resource, VkImageLayout layout,
                               VkPipelineStageFlags2 stageMask, VkAccessFlags2 accessMask,
                               VkImageAspectFlags aspectMask = VK_IMAGE_ASPECT_COLOR_BIT);
        PassBuilder& publishImage(ResourceID resource, VkImageLayout layout,
                                  VkPipelineStageFlags2 stageMask,
                                  VkAccessFlags2 accessMask,
                                  VkImageAspectFlags aspectMask = VK_IMAGE_ASPECT_COLOR_BIT) {
            return imageExit(resource, layout, stageMask, accessMask, aspectMask);
        }

        template<class Callback>
        PassBuilder& execute(Callback&& callback) {
            using Closure = std::decay_t<Callback>;
            static_assert(std::is_invocable_r_v<void, Closure&, VkCommandBuffer>,
                          "Graph callback must accept VkCommandBuffer");
            requireMutable("execute");
            m_graph.m_phase = Phase::Declaring;
            m_pass.executeCallback.reset();
            if constexpr (std::is_pointer_v<Closure>) {
                if (callback == nullptr) {
                    throw std::invalid_argument("RenderGraph: null recording callback");
                }
            }
            if constexpr (std::is_trivially_copy_constructible_v<Closure> &&
                          std::is_trivially_destructible_v<Closure> &&
                          alignof(Closure) <= alignof(std::max_align_t)) {
                m_graph.requireCapacity(RenderGraphLimit::CallbackBytesPerPass,
                                        sizeof(Closure), m_graph.m_capacity.callbackBytesPerPass);
                if (m_pass.executeCallback.storage != nullptr) {
                    ::new (static_cast<void*>(m_pass.executeCallback.storage)) Closure(callback);
                    m_pass.executeCallback.record = [](std::byte* storage, VkCommandBuffer cmd) {
                        (*std::launder(reinterpret_cast<Closure*>(storage)))(cmd);
                    };
                    return *this;
                }
            } else if (m_graph.m_strictCapacity) {
                m_graph.requireCapacity(RenderGraphLimit::CallbackBytesPerPass,
                                        sizeof(Closure), m_graph.m_capacity.callbackBytesPerPass);
            }
            m_pass.executeCallback.fallback = std::forward<Callback>(callback);
            return *this;
        }

        void build() {}

    private:
        void requireMutable(const char* operation) const;

        RenderGraph& m_graph;
        RenderPassDef& m_pass;
        std::uint64_t m_epoch = 0;
    };

    PassBuilder addPass(std::string_view name);

    // Record the current declared pass count as the end of a logical GPU stage
    // (0..kMaxStageBoundaries-1) without adding extra dummy passes.
    static constexpr std::size_t kMaxStageBoundaries = kGpuBoundaryCount;
    using StageBoundaryCallback =
        void (*)(void* context, VkCommandBuffer cmd, std::uint32_t stageIndex) noexcept;
    void markStageBoundary(std::uint32_t stageIndex) noexcept {
        if ((m_phase == Phase::Declaring || m_phase == Phase::Compiled) &&
            stageIndex < kMaxStageBoundaries) {
            m_stagePassBoundaries[stageIndex] = m_passCount;
            m_stageBoundaryMask |= (1u << stageIndex);
        }
    }

    // Compile infers synchronization from the declared ordered accesses.
    void compile();

    // Execute recorded passes and barriers.
    void execute(VkCommandBuffer cmd);
    void execute(VkCommandBuffer cmd,
                 StageBoundaryCallback stageCallback,
                 void* stageContext = nullptr,
                 const GpuTimingContext* timing = nullptr);
    void execute(VkCommandBuffer cmd, const GpuTimingContext* timing);

    // Start a new graph declaration while retaining stable resource IDs and
    // vector capacities.
    void reset();

private:
    friend struct RenderGraphDependencyTestAccess;

    enum class Phase : std::uint8_t {
        Declaring,
        Compiled,
        Executing,
        Executed,
        Failed,
    };

    void initWithCapacity(RenderGraphCapacity capacity, bool strictCapacity);
    void requireDeclaringOrCompiled(const char* operation) const;
    void requireCompiled(const char* operation) const;
    void requireCapacity(RenderGraphLimit limit, std::size_t requested,
                         std::size_t capacity);
    void clearCallbacks() noexcept;

    struct CallbackStorageDeleter {
        void operator()(std::byte* storage) const noexcept {
            ::operator delete(storage, std::align_val_t{alignof(std::max_align_t)});
        }
    };

    [[nodiscard]] const RenderResource& requireResource(ResourceID id,
                                                        ResourceType expected,
                                                        const char* operation) const;

    RenderGraphCapacity m_capacity{};
    bool m_strictCapacity = false;
    std::size_t m_maxTouchedResourcesPerPass = 0;
    std::unique_ptr<std::byte, CallbackStorageDeleter> m_callbackStorage;

    std::vector<RenderResource> m_resources;

    struct StringHash {
        using is_transparent = void;
        std::size_t operator()(std::string_view text) const noexcept {
            return std::hash<std::string_view>{}(text);
        }
    };
    std::unordered_map<std::string, ResourceID, StringHash, std::equal_to<>> m_resourceMap;

    std::vector<RenderPassDef> m_passes;
    std::size_t m_passCount = 0;
    std::array<std::size_t, kMaxStageBoundaries> m_stagePassBoundaries{};
    std::uint32_t m_stageBoundaryMask = 0;

    struct BarrierInjection {
        std::vector<VkImageMemoryBarrier2> imageBarriers;
        std::vector<VkBufferMemoryBarrier2> bufferBarriers;
    };
    std::vector<BarrierInjection> m_barriersBeforePass;

    struct CompileDependencyHistory {
        ResourceState current;
        ResourceState writer;
        bool imageTransition = false;
    };
    std::vector<CompileDependencyHistory> m_compileDependencies;
    std::vector<ResourceState> m_compilePassAccesses;
    std::vector<std::uint64_t> m_compilePassMarks;
    std::vector<ResourceID> m_compileActiveResources;
    std::uint64_t m_compilePassStamp = 0;
    std::uint64_t m_registrationEpoch = 1;
    Phase m_phase = Phase::Declaring;

    struct PendingGpuTimingFrame {
        bool recorded = false;
        bool submitted = false;
        bool truncated = false;
        std::uint32_t passCount = 0;
        std::uint64_t submissionSerial = 0;
        std::uint64_t targetGeneration = 0;
        std::uint32_t viewCount = 0;
        std::array<std::uint64_t, 2> viewPixelCounts{};
        RenderFrameCpuTiming cpuTiming{};
        std::array<std::string, kMaxGpuTimedPasses> passNames{};
        std::array<std::uint32_t, kMaxGpuTimedPasses> imageBarrierCounts{};
        std::array<std::uint32_t, kMaxGpuTimedPasses> bufferBarrierCounts{};
        void resetMetadata() noexcept {
            recorded = submitted = truncated = false;
            passCount = viewCount = 0;
            submissionSerial = targetGeneration = 0;
            viewPixelCounts = {};
            cpuTiming = {};
        }
    };
    Context* m_gpuTimingContext = nullptr;
    VkQueryPool m_gpuQueryPool = VK_NULL_HANDLE;
    PFN_vkCmdWriteTimestamp2 m_writeGpuTimestamp = nullptr;
    std::uint32_t m_gpuTimingFramesInFlight = 0;
    std::uint32_t m_gpuTimestampValidBits = 0;
    double m_gpuTimestampPeriodNs = 0.0;
    std::vector<PendingGpuTimingFrame> m_pendingGpuTimingFrames;
    std::vector<std::uint64_t> m_gpuTimingScratch;
    // Park names of inactive public pass entries so shrinking the result
    // vector does not discard their cold-reserved string storage.
    std::vector<std::string> m_gpuTimingSparePassNames;
    RenderFrameGpuTelemetry m_lastGpuTimingSample{};
};

} // namespace mgfx::vk
