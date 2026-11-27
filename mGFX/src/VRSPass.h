#pragma once

#include "mgfx/vk/Context.h"
#include "mgfx/vk/Pipeline.h"
#include "mgfx/PresentationResourceKey.h"
#include <vulkan/vulkan.h>
#include <memory>
#include <vector>

namespace mgfx {

class VRSPass {
public:
    explicit VRSPass(vk::Context* ctx);
    ~VRSPass();

    void initialize(VkExtent2D extent, std::uint32_t framesInFlight);

    // Slot retirement permits rebinding; declaration seals the used lane and
    // updates the descriptor set only when input HDR/velocity views change.
    // Recording consumes the sealed descriptor set without host writes.
    void beginFrame(std::uint32_t frameSlot);
    void invalidateBindings() noexcept;
    void prepareDispatch(PresentationResourceKey key, VkImageView prevHdrView, VkImageView velocityView);
    void execute(VkCommandBuffer cmd, PresentationResourceKey key) const;
    void execute(VkCommandBuffer cmd, std::uint32_t frameIndex, std::uint32_t viewSlot, VkImageView prevHdrView, VkImageView velocityView);

    struct Target {
        VkImage image = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
    };

    VkImageView getRateImageView(std::uint32_t frameIndex, std::uint32_t viewSlot) const {
        return m_targets[PresentationResourceKey{frameIndex, viewSlot}.index(m_framesInFlight)].view;
    }
    [[nodiscard]] bool matchesExtent(VkExtent2D sourceExtent) const noexcept {
        return m_sourceExtent.width == sourceExtent.width &&
               m_sourceExtent.height == sourceExtent.height;
    }

private:
    void allocImage(Target& t, VkFormat fmt, VkImageUsageFlags usage, VkExtent2D extent);
    void cleanTarget(Target& t);

    struct SetContents {
        VkImageView hdrView = VK_NULL_HANDLE;
        VkImageView velocityView = VK_NULL_HANDLE;
        bool operator==(const SetContents&) const = default;
    };

    struct DescriptorState {
        SetContents contents{};
        bool prepared = false;
    };

    vk::Context* m_ctx = nullptr;
    VkExtent2D m_sourceExtent{0, 0};
    // Note: VRS rate images are typically downscaled by the max fragment size (e.g., / 16 or / 8)
    VkExtent2D m_extent{0, 0}; 
    std::uint32_t m_framesInFlight = 0;
    
    VkSampler m_sampler = VK_NULL_HANDLE;
    VkDescriptorPool m_descPool = VK_NULL_HANDLE;
    VkDescriptorSetLayout m_setLayout = VK_NULL_HANDLE;
    std::vector<VkDescriptorSet> m_descriptorSets;
    std::vector<DescriptorState> m_descriptorStates;

    std::unique_ptr<vk::Pipeline> m_pipeline;
    std::vector<Target> m_targets;
};

} // namespace mgfx
