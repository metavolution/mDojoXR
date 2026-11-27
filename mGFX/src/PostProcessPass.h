// src/PostProcessPass.h
#pragma once

#include "mgfx/vk/Context.h"
#include "mgfx/vk/Descriptor.h"
#include "mgfx/vk/Pipeline.h"
#include "mgfx/vk/Image.h"
#include "mgfx/pbr/RenderSchema.h"
#include "mgfx/IRenderPass.h"
#include "mgfx/RenderQuality.h"
#include "mgfx/PostEffectCatalog.h"
#include "mgfx/PresentationResourceKey.h"
#include "mgfx/FrameRenderTypes.h"
#include "mgfx/RenderTelemetry.h"
#include "mgfx/CommittedShaderArtifacts.h"
#include "mgfx/vk/FrameGpuTiming.h"

#include <array>
#include <stdexcept>
#include <vector>

#include <memory>
#include <vulkan/vulkan.h>

namespace mgfx {

class TextPass;
namespace vk { struct FrameContext; }

class PostProcessPass : public IRenderPass {
public:
    PostProcessPass(vk::Context* ctx, vk::DescriptorAllocator* descAlloc, std::uint32_t framesInFlight, VkFormat colorFormat, const RenderQuality& quality);

    ~PostProcessPass() override;
    PostProcessPass(const PostProcessPass&) = delete;
    PostProcessPass& operator=(const PostProcessPass&) = delete;

    void prepare() override;
    void cleanup() override;

    // Dynamic rendering bakes the presentation color format into the output
    // pipeline. Candidate construction stays unpublished until Engine has
    // prepared every color-sensitive owner for the same presentation state.
    void prepareColorFormat(VkFormat colorFormat);
    void commitPreparedColorFormat() noexcept;
    void discardPreparedColorFormat() noexcept;

    // Committed post slots only; query at an externally synchronized boundary.
    [[nodiscard]] CommittedShaderArtifacts shaderArtifacts() const;

    void initDescriptors(const std::vector<vk::Buffer*>& viewBuffers,
                         const std::vector<vk::Buffer*>& atmosphereBuffers);
    void updateExposureDescriptor(std::uint32_t frameIndex, std::uint32_t viewSlot, vk::Buffer* exposureBuffer);

    void updateHdrDescriptor(std::uint32_t frameIndex, std::uint32_t viewSlot, VkImageView hdrView, VkSampler hdrSampler) noexcept;
    [[nodiscard]] bool hasHdrDescriptor(PresentationResourceKey key, VkImageView hdrView,
                                        VkSampler hdrSampler) const noexcept;
    [[nodiscard]] bool hasNormalsDescriptor(PresentationResourceKey key, VkImageView normalsView,
                                            VkSampler normalsSampler) const noexcept;
    void updateDepthAndNormalsDescriptor(std::uint32_t frameIndex, std::uint32_t viewSlot, VkImageView depthView, VkSampler depthSampler, VkImageView normalsView, VkSampler normalsSampler) noexcept;
    // The caller must have retired this frame slot before changing its binding.
    void updateDepthDescriptor(std::uint32_t frameIndex, std::uint32_t viewSlot,
                               VkImageView depthView, VkSampler depthSampler) noexcept;
    void updateFroxelFogDescriptor(std::uint32_t frameIndex, std::uint32_t viewSlot, VkImageView fogView, VkSampler fogSampler);

    // Borrowed collection: this pass owns the handles; callers must not replace
    // or free them. Handles remain valid only until cleanup, destruction, or a
    // failed descriptor initialization, and GPU use must retire before release.
    const std::vector<VkDescriptorSet>& descriptorSets() const noexcept { return m_postSets; }
    VkDescriptorSet descriptorSet(std::uint32_t frameIndex, std::uint32_t viewSlot) const {
        const auto index = PresentationResourceKey{frameIndex, viewSlot}.index(m_framesInFlight);
        if (index >= m_postSets.size() || m_postSets[index] == VK_NULL_HANDLE) {
            throw std::logic_error("PostProcessPass: descriptor slot is not initialized");
        }
        return m_postSets[index];
    }
    VkDescriptorSetLayout setLayout() const noexcept {
        return m_descriptorLayout ? m_descriptorLayout->handle : VK_NULL_HANDLE;
    }
    [[nodiscard]] VkPipelineLayout pipelineLayout() const noexcept { return m_pipelineLayout; }

    // Slot retirement permits new input publication. Each used view prepares
    // once; recording consumes its snapshot without policy or mapped writes.
    // This admission does not inspect the previous frame's prepared flag.
    void validateViewInputs(PresentationResourceKey key, const FrameViewContext& view) const;
    void beginFrame(std::uint32_t frameSlot);
    void prepareView(PresentationResourceKey key, const FrameViewContext& view,
                     const pbr::PostProcessPushConstantBlock& push,
                     const pbr::PostProcessSettingsUBO& settings);
    void recordExposureInputs(PresentationResourceKey key, bool autoExposureEnabled,
                              float minLogLum, float maxLogLum, bool exposureValueKnown);
    void validatePreparedView(PresentationResourceKey key, const FrameViewContext& view) const;
    [[nodiscard]] vk::GpuImageFormation recordedImageFormation(
        PresentationResourceKey key, bool autoExposureEnabled) const;
    [[nodiscard]] RenderPostDisplayObservation recordedDisplayCore(
        PresentationResourceKey key, std::uint64_t targetGeneration) const;
    [[nodiscard]] RenderOutputEncodingObservation recordedOutputEncoding(
        PresentationResourceKey key, std::uint64_t targetGeneration) const;
    void execute(const vk::FrameContext& fc) override; // consumes prepared mono inputs
    void executeView(VkCommandBuffer cmd, PresentationResourceKey key,
                     const TextPass* textOverlay = nullptr) const;
    // Present only for a prepared opt-in composed-AA view. Storage belongs to
    // this retired frame/view slot; the graph supplies attachment transitions.
    [[nodiscard]] const vk::Image* composedTarget(PresentationResourceKey key) const;
    void executeCompositionView(VkCommandBuffer cmd, PresentationResourceKey key) const;

private:
    struct DescriptorLayoutOwner {
        DescriptorLayoutOwner() = default;
        ~DescriptorLayoutOwner();
        DescriptorLayoutOwner(const DescriptorLayoutOwner&) = delete;
        DescriptorLayoutOwner& operator=(const DescriptorLayoutOwner&) = delete;
        VkDevice device = VK_NULL_HANDLE;
        VkDescriptorSetLayout handle = VK_NULL_HANDLE;
    };
    struct PipelineSlot {
        std::unique_ptr<vk::Pipeline> pipeline;
        RenderPostFragmentSpecializationObservation specialization{};
        std::array<std::string, 2> shaderPaths{};
    };
    [[nodiscard]] PipelineSlot buildPostPipeline(
        VkFormat colorFormat, PostStage stage = PostStage::Direct) const;
    void recordView(VkCommandBuffer cmd, PresentationResourceKey key,
                    const vk::Pipeline& pipeline, VkDescriptorSet set,
                    VkImageView target, VkOffset2D offset,
                    const TextPass* textOverlay) const;
    void prepareComposedTarget(PresentationResourceKey key, VkExtent2D extent);
    void releaseDescriptorSets() noexcept;

    vk::Context* m_ctx = nullptr;
    vk::DescriptorAllocator* m_descAlloc = nullptr;
    std::uint32_t m_framesInFlight = 0;
    VkFormat m_colorFormat = VK_FORMAT_UNDEFINED;
    const RenderQuality m_quality;
    const bool m_usesLeanShader;

    std::unique_ptr<DescriptorLayoutOwner> m_descriptorLayout;
    VkPipelineLayout m_pipelineLayout = VK_NULL_HANDLE;
    PipelineSlot m_post, m_pendingPost;
    PipelineSlot m_composition, m_resolve, m_pendingResolve;
    VkFormat m_pendingColorFormat = VK_FORMAT_UNDEFINED;
    std::vector<VkDescriptorSet> m_postSets;
    // Each retired frame/view slot owns the image sampled by its resolve set.
    struct ComposedSlot {
        std::unique_ptr<vk::Image> target;
        VkDescriptorSet resolveSet = VK_NULL_HANDLE;
    };
    std::vector<ComposedSlot> m_composedSlots;

    struct PreparedView {
        pbr::PostProcessPushConstantBlock push{};
        VkImageView targetImageView = VK_NULL_HANDLE; // borrowed until native retirement
        VkExtent2D extent{0, 0};
        VkOffset2D offset{0, 0};
        std::uint64_t targetGeneration = 0;
        std::uint32_t eyeIndex = 0;
        bool useXR = false;
        bool composedAA = false;
        bool autoExposureEnabled = false, exposureValueKnown = false;
        float autoExposureMinLogLum = 0.0f, autoExposureMaxLogLum = 0.0f;
        bool prepared = false;
    };
    struct BoundDescriptorHandles {
        VkImageView hdrView = VK_NULL_HANDLE;
        VkSampler hdrSampler = VK_NULL_HANDLE;
        VkImageView depthView = VK_NULL_HANDLE;
        VkSampler depthSampler = VK_NULL_HANDLE;
        VkImageView normalsView = VK_NULL_HANDLE;
        VkSampler normalsSampler = VK_NULL_HANDLE;
        VkBuffer exposureBuffer = VK_NULL_HANDLE;
    };
    // Each retired frame/view slot owns its buffer and the cache describing
    // that buffer's last successful write.
    struct SettingsSlot {
        std::unique_ptr<vk::Buffer> buffer;
        pbr::PostProcessSettingsUBO cached{};
        bool valid = false;
    };

    const PreparedView& preparedView(PresentationResourceKey key) const;
    std::vector<PreparedView> m_preparedViews;
    std::vector<SettingsSlot> m_settingsSlots;
    std::vector<BoundDescriptorHandles> m_boundHandles;

    std::vector<VkImageView> m_froxelViews;
    std::vector<VkSampler> m_froxelSamplers;
    std::unique_ptr<vk::Image> m_froxelStub3D;

};

} // namespace mgfx
