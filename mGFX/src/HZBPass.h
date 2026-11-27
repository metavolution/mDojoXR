#pragma once

#include "mgfx/vk/Pipeline.h"
#include "mgfx/vk/Descriptor.h"
#include "mgfx/vk/Image.h"
#include "mgfx/PresentationResourceKey.h"
#include "mgfx/CommittedShaderArtifacts.h"
#include "mgfx/math/Types.h"
#include "mgfx/pbr/HZBUniformPacker.h"
#include "mgfx/IRenderPass.h"
#include <array>
#include <vector>
#include <memory>
#include <string>

namespace mgfx {

// Hi-Z depth pyramid: mip 0 copies scene depth, and each further mip takes
// the maximum over its normalized footprint (up to 3×3 for odd extents).
// Built as a chain of hzb_reduce.comp dispatches — one per mip — instead of
// AMD SPD: the pyramid feeds occlusion culling, so correctness beats the
// single-dispatch elegance here.
class HZBPass : public IRenderPass {
public:
    explicit HZBPass(vk::Context* ctx);
    ~HZBPass() override;

    // IRenderPass interface
    void prepare() override;
    void execute(const vk::FrameContext& fc) override;
    void cleanup() override;
    void validate(std::vector<std::string>& failures) const override;

    // Capacity selects full-size active lanes. Fixed frame-by-two-view keys
    // retain independent 1x1, one-mip dormant images; dormant dispatch is forbidden.
    void prepare(std::uint32_t width, std::uint32_t height, std::uint32_t framesInFlight,
                 std::uint32_t viewCapacity = PresentationResourceKey::kMaxViews);
    void initialize(std::uint32_t width, std::uint32_t height, std::uint32_t framesInFlight = 2);
    void resize(std::uint32_t width, std::uint32_t height);

    // Slot retirement permits rebinding; declaration seals the used lane.
    // Recording consumes it without descriptor mutation or mip arithmetic.
    void beginFrame(std::uint32_t frameSlot);
    // Inspect admission without changing a descriptor or sealing the lane.
    void validateDispatch(PresentationResourceKey key, VkImageView inputDepth) const;
    void prepareDispatch(PresentationResourceKey key, VkImageView inputDepth);
    void execute(VkCommandBuffer cmd, PresentationResourceKey key) const;
    void execute(VkCommandBuffer cmd, std::uint32_t frameIndex, std::uint32_t viewSlot, VkImageView inputDepth);

    void record(VkCommandBuffer cmd, PresentationResourceKey key, VkImageView inputDepth);
    void record(VkCommandBuffer cmd, std::uint32_t frameIndex, std::uint32_t viewSlot, VkImageView inputDepth);

    // S5 compatibility build hooks
    void buildFromDepth(VkCommandBuffer cmd, PresentationResourceKey key, VkImageView inputDepth);
    void buildFromDepth(VkCommandBuffer cmd, std::uint32_t frameIndex, std::uint32_t viewSlot, VkImageView inputDepth);
    void buildPhase1(VkCommandBuffer cmd, PresentationResourceKey key, VkImageView inputDepth);
    void buildPhase1(VkCommandBuffer cmd, std::uint32_t frameIndex, std::uint32_t viewSlot, VkImageView inputDepth);
    void buildPhase2(VkCommandBuffer cmd, PresentationResourceKey key, VkImageView inputDepth);
    void buildPhase2(VkCommandBuffer cmd, std::uint32_t frameIndex, std::uint32_t viewSlot, VkImageView inputDepth);

    VkImageView hzbView(std::uint32_t frameIndex, std::uint32_t viewSlot) const {
        if (m_framesInFlight == 0) return VK_NULL_HANDLE;
        const auto i = PresentationResourceKey{frameIndex, viewSlot}.index(m_framesInFlight);
        return (i < m_hzbImages.size() && m_hzbImages[i]) ? m_hzbImages[i]->view() : VK_NULL_HANDLE;
    }
    VkImageView hzbView(std::uint32_t frameIndex = 0) const {
        return hzbView(frameIndex, 0);
    }
    VkImage hzbImage(std::uint32_t frameIndex, std::uint32_t viewSlot) const {
        if (m_framesInFlight == 0) return VK_NULL_HANDLE;
        const auto i = PresentationResourceKey{frameIndex, viewSlot}.index(m_framesInFlight);
        return (i < m_hzbImages.size() && m_hzbImages[i]) ? m_hzbImages[i]->handle() : VK_NULL_HANDLE;
    }

    VkSampler sampler() const noexcept { return m_sampler; }
    VkSampler hzbSampler() const noexcept { return m_sampler; }
    std::uint32_t width() const { return m_width; }
    std::uint32_t height() const { return m_height; }
    std::uint32_t viewCapacity() const { return m_viewCapacity; }
    // Cold snapshot of the completely prepared generation, if any.
    [[nodiscard]] CommittedShaderArtifacts shaderArtifacts() const;

private:
    vk::Context* m_ctx;

    std::uint32_t m_width = 0;
    std::uint32_t m_height = 0;
    std::uint32_t m_mips = 0;
    std::uint32_t m_framesInFlight = 0;
    std::uint32_t m_viewCapacity = 0;

    std::vector<std::unique_ptr<vk::Image>> m_hzbImages;
    std::vector<std::vector<VkImageView>> m_mipViews; // per frame × view, per mip
    VkSampler m_sampler = VK_NULL_HANDLE;

    VkDescriptorSetLayout m_setLayout = VK_NULL_HANDLE;
    VkDescriptorPool m_descriptorPool = VK_NULL_HANDLE;
    std::unique_ptr<vk::Pipeline> m_pipeline;
    CommittedShaderArtifacts m_shaderArtifacts;

    using ReduceConstants = pbr::HZBReducePushConstants;
    using MipDispatch = pbr::HZBMipDispatchPlan;
    struct DepthBinding {
        VkImageView input = VK_NULL_HANDLE;
        bool prepared = false;
    };
    std::vector<std::vector<VkDescriptorSet>> m_descriptorSets; // per frame × view, per mip
    std::vector<MipDispatch> m_mipDispatches; // immutable extent-generation values
    std::vector<DepthBinding> m_depthBindings; // cache survives slot retirement
};

} // namespace mgfx
