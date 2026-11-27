#pragma once

#include "mgfx/vk/Pipeline.h"
#include "mgfx/vk/Buffer.h"
#include "mgfx/vk/Descriptor.h"
#include "mgfx/math/Types.h"
#include "mgfx/pbr/ClusterDepth.h"
#include "mgfx/pbr/LightCullUniformPacker.h"
#include "mgfx/PresentationResourceKey.h"
#include "mgfx/CommittedShaderArtifacts.h"
#include <span>
#include <vector>
#include <memory>

namespace mgfx {

using LightCullingPushConstants = pbr::LightCullPushConstants;

class LightCullingPass {
public:
    // Context, allocator and its pool must outlive this pass. The pool must
    // not be reset while this pass owns descriptor sets.
    LightCullingPass(vk::Context* ctx, vk::DescriptorAllocator* descAlloc);
    ~LightCullingPass();

    // Generation construction only. Inputs stay frame-owned; derived outputs
    // and producer bindings are private to one frame × view lane when `active`
    // is true, or backed by a shared 64-byte zero-initialized stub buffer when
    // no active pass consumes the light clusters. Inactive generations ignore
    // individual lights handles but still require one input slot per frame.
    void prepare(std::uint32_t framesInFlight,
                 std::span<const std::unique_ptr<vk::Buffer>> lightsBuffers,
                 bool active = true);
    // Compatibility preparation replaces the current generation only after a
    // complete candidate has been built. The caller must retire GPU users
    // first; replacement temporarily needs resources for both generations.
    void prepare(std::uint32_t framesInFlight);
    // The caller must retire GPU users before cleanup or destruction.
    void cleanup();

    [[nodiscard]] bool isActive() const noexcept { return m_generation.active; }
    // Cold snapshot of the published generation; requires external synchronization.
    [[nodiscard]] CommittedShaderArtifacts shaderArtifacts() const {
        return m_generation.shaderArtifacts;
    }

    // beginFrame is called only after FrameLoop retires this slot. Each used
    // lane is prepared once during declaration, then borrowed by recording.
    void beginFrame(std::uint32_t frameSlot);
    void validateDispatch(PresentationResourceKey key, VkExtent2D extent) const;
    void prepareDispatch(PresentationResourceKey key,
                         const math::mat4& view, const math::mat4& proj,
                         VkExtent2D extent,
                         float zNear = 0.1f, float zFar = 1000.0f);
    void execute(VkCommandBuffer cmd, PresentationResourceKey key) const;
    // A generation prepared with lightsBuffers seals binding 0; this overload
    // accepts that same handle but cannot change it. Legacy generations cache
    // and update binding 0 at the caller-retired frame boundary.
    void execute(VkCommandBuffer cmd, std::uint32_t frameIndex,
                 VkBuffer lightsBuffer,
                 const math::mat4& view, const math::mat4& proj,
                 std::uint32_t width, std::uint32_t height,
                 float zNear, float zFar,
                 std::uint32_t viewSlot = 0U);

    VkBuffer clusterGridBuffer(PresentationResourceKey key) const;
    VkBuffer clusterGridBuffer(std::uint32_t frameIndex, std::uint32_t viewSlot = 0U) const {
        return clusterGridBuffer(PresentationResourceKey{frameIndex, viewSlot});
    }
    VkBuffer clusterIndicesBuffer(PresentationResourceKey key) const;
    VkBuffer clusterIndicesBuffer(std::uint32_t frameIndex, std::uint32_t viewSlot = 0U) const {
        return clusterIndicesBuffer(PresentationResourceKey{frameIndex, viewSlot});
    }
    [[nodiscard]] VkDeviceSize clusterGridRange() const noexcept {
        return m_generation.active ? kGridBytes : kStubBytes;
    }
    [[nodiscard]] VkDeviceSize clusterIndicesRange() const noexcept {
        return m_generation.active ? kIndicesBytes : kStubBytes;
    }

    static std::uint32_t descriptorSetCountForFrames(std::uint32_t framesInFlight);
    static constexpr std::uint32_t kProducerStorageBindings = 3;
    static constexpr std::uint32_t kOutputBuffers = 2;

    static constexpr std::uint32_t kGridX = pbr::kLightCullGridX;
    static constexpr std::uint32_t kGridY = pbr::kLightCullGridY;
    static constexpr std::uint32_t kGridZ = pbr::kClusterDepthSlices;
    static constexpr std::uint32_t kMaxLights = pbr::kLightCullMaxLights;
    // Grid entries contain the exact intersecting count. Counts greater than
    // this capacity (or UINT32_MAX on allocation failure) select direct span
    // iteration; only counts <= capacity may index the retained list.
    static constexpr std::uint32_t kMaxLightsPerCluster = pbr::kLightCullMaxLightsPerCluster;
    static constexpr std::uint32_t kMaxIndices =
        kGridX * kGridY * kGridZ * kMaxLightsPerCluster;
    static constexpr VkDeviceSize kGridBytes =
        VkDeviceSize{kGridX} * kGridY * kGridZ * 2 * sizeof(std::uint32_t);
    // std430: counter, depth scale, depth bias, then the uint index array.
    static constexpr VkDeviceSize kIndicesHeaderBytes = 3 * sizeof(std::uint32_t);
    static constexpr VkDeviceSize kIndicesBytes =
        kIndicesHeaderBytes + VkDeviceSize{kMaxIndices} * sizeof(std::uint32_t);
    static constexpr VkDeviceSize kStubBytes = 16 * sizeof(std::uint32_t);

private:
    [[nodiscard]] std::size_t key(std::uint32_t frameIndex, std::uint32_t viewSlot) const noexcept {
        return PresentationResourceKey{frameIndex, viewSlot}.index(m_generation.framesInFlight);
    }

    // Exact existing light_cull.comp push-constant field order. Derived camera
    // mathematics belongs to preparation (pbr::packLightCullPushConstants),
    // not command emission.
    using DispatchConstants = pbr::LightCullPushConstants;
    vk::Context* m_ctx;
    vk::DescriptorAllocator* m_descAlloc;

    struct OutputLane {
        std::unique_ptr<vk::Buffer> grid;
        std::unique_ptr<vk::Buffer> indices;
        // Declared after buffers so the set is released before its bindings.
        vk::OwnedDescriptorSet producerSet;
        VkBuffer lastLightsBuffer = VK_NULL_HANDLE;
        DispatchConstants dispatch{};
        bool prepared = false;
    };

    struct Generation {
        vk::Context* ctx = nullptr;
        VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
        std::unique_ptr<vk::Pipeline> pipeline;
        std::unique_ptr<vk::Buffer> stubBuffer;
        std::uint32_t framesInFlight = 0;
        bool active = false;
        bool mutableLightsBinding = false;
        CommittedShaderArtifacts shaderArtifacts;
        std::vector<OutputLane> outputs;

        Generation() = default;
        explicit Generation(vk::Context* context) noexcept : ctx(context) {}
        ~Generation();
        Generation(const Generation&) = delete;
        Generation& operator=(const Generation&) = delete;
        Generation(Generation&& other) noexcept { swap(other); }
        Generation& operator=(Generation&&) = delete;
        void swap(Generation& other) noexcept;
        void reset() noexcept;
    };

    enum class BuildMode { Inactive, BoundLights, Legacy };
    [[nodiscard]] Generation buildGeneration(
        std::uint32_t framesInFlight,
        std::span<const std::unique_ptr<vk::Buffer>> lightsBuffers,
        BuildMode mode);
    void recordDispatch(VkCommandBuffer cmd, const OutputLane& lane,
                        const DispatchConstants& constants) const;

    Generation m_generation;

};

} // namespace mgfx
