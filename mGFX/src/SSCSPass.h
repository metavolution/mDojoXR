#pragma once

#include "mgfx/vk/Context.h"
#include "mgfx/vk/Pipeline.h"
#include "mgfx/CommittedShaderArtifacts.h"
#include "mgfx/PresentationResourceKey.h"
#include "mgfx/pbr/ScreenSpaceRaymarchPacker.h"
#include <vulkan/vulkan.h>
#include <memory>
#include <vector>

namespace mgfx {

class SSCSPass {
public:
    explicit SSCSPass(vk::Context* ctx);
    ~SSCSPass();

    [[nodiscard]] static constexpr VkExtent2D computeMaskExtent(
        VkExtent2D sceneExtent, std::uint32_t resolutionDivisor = 1u) noexcept {
        const auto ext = pbr::computeRaymarchTargetExtent(
            sceneExtent.width, sceneExtent.height, resolutionDivisor);
        return VkExtent2D{ext.width, ext.height};
    }

    // One initialization attempt per owner; use a fresh owner after failure.
    // ScenePass already builds replacements privately before publishing them.
    void initialize(VkExtent2D extent,
                    VkDescriptorSetLayout viewLayout,
                    std::uint32_t framesInFlight,
                    std::uint32_t resolutionDivisor = 1u);

    // Complete initialization only; query at an externally synchronized boundary.
    [[nodiscard]] bool hasCommittedShaderArtifacts() const noexcept {
        return m_shaderArtifacts.pipelineCount != 0;
    }
    [[nodiscard]] CommittedShaderArtifacts shaderArtifacts() const;

    // Slot retirement permits rebinding; declaration seals the used lane and
    // updates the descriptor set only when the scene depth view changes.
    // Recording consumes the sealed descriptor set without host writes.
    void beginFrame(std::uint32_t frameSlot);
    void invalidateBindings() noexcept;
    void prepareDispatch(PresentationResourceKey key, VkImageView depthImageView);
    void execute(VkCommandBuffer cmd, PresentationResourceKey key, VkDescriptorSet viewSet) const;

    struct Target {
        VkImage image = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
    };

    VkImageView getMaskView(std::uint32_t frameIndex, std::uint32_t viewSlot = 0U) const {
        return m_targets[PresentationResourceKey{frameIndex, viewSlot}.index(m_framesInFlight)].view;
    }
    VkSampler sampler() const { return m_sampler; }
    [[nodiscard]] VkExtent2D extent() const noexcept { return m_sceneExtent; }
    [[nodiscard]] VkExtent2D maskExtent() const noexcept { return m_maskExtent; }
    [[nodiscard]] std::uint32_t resolutionDivisor() const noexcept { return m_resolutionDivisor; }
    [[nodiscard]] bool matchesExtent(VkExtent2D extent,
                                     std::uint32_t resolutionDivisor = 1u) const noexcept {
        const std::uint32_t div = pbr::sanitizeRaymarchResolutionDivisor(resolutionDivisor);
        return m_sceneExtent.width == extent.width &&
               m_sceneExtent.height == extent.height &&
               m_resolutionDivisor == div;
    }

private:
    void allocImage(Target& t, VkFormat fmt, VkImageUsageFlags usage, VkExtent2D extent);
    void cleanTarget(Target& t);

    struct DepthBinding {
        VkImageView depthView = VK_NULL_HANDLE;
        bool prepared = false;
    };

    vk::Context* m_ctx = nullptr;
    VkExtent2D m_sceneExtent{0, 0};
    VkExtent2D m_maskExtent{0, 0};
    std::uint32_t m_resolutionDivisor = 1u;
    std::uint32_t m_framesInFlight = 0;
    bool m_initializationAttempted = false;
    
    VkSampler m_sampler = VK_NULL_HANDLE;
    VkDescriptorPool m_descPool = VK_NULL_HANDLE;
    VkDescriptorSetLayout m_setLayout = VK_NULL_HANDLE;
    std::vector<VkDescriptorSet> m_descriptorSets;
    std::vector<DepthBinding> m_depthBindings;

    std::unique_ptr<vk::Pipeline> m_pipeline;
    CommittedShaderArtifacts m_shaderArtifacts;
    std::vector<Target> m_targets;
};

} // namespace mgfx
