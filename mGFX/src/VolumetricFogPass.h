#pragma once

#include "mgfx/vk/Context.h"
#include "mgfx/vk/Pipeline.h"
#include "mgfx/CommittedShaderArtifacts.h"
#include "mgfx/PresentationResourceKey.h"
#include "mgfx/FogObservation.h"

#include <vulkan/vulkan.h>
#include <cstddef>
#include <memory>
#include <vector>

namespace mgfx {

class VolumetricFogPass {
public:
    explicit VolumetricFogPass(vk::Context* ctx);
    ~VolumetricFogPass();

    // Froxel dimensions are shader-owned constants, independent of presentation
    // extent. Build one private generation and publish its storage bindings once.
    void initialize(VkDescriptorSetLayout viewLayout, std::uint32_t framesInFlight);

    // Complete initialization only; query at an externally synchronized boundary.
    [[nodiscard]] bool hasCommittedShaderArtifacts() const noexcept {
        return m_shaderArtifacts.pipelineCount != 0;
    }
    [[nodiscard]] CommittedShaderArtifacts shaderArtifacts() const;
    
    // Legacy/self-contained execution path (transitions both inject and accum
    // targets internally and uses default FogClusterDomain{0.1f, 1000.0f}).
    void execute(VkCommandBuffer cmd, PresentationResourceKey key,
                 VkDescriptorSet viewSet) const;

    // RenderGraph-integrated execution path (RenderGraph owns accum target
    // layout transitions; pushes per-view FogClusterDomain).
    void execute(VkCommandBuffer cmd, PresentationResourceKey key,
                 VkDescriptorSet viewSet, FogClusterDomain clusterDomain) const;
    void execute(VkCommandBuffer cmd, std::uint32_t frameIndex, std::uint32_t viewSlot,
                 VkDescriptorSet viewSet, FogClusterDomain clusterDomain) const;

    [[nodiscard]] bool ready(PresentationResourceKey key = {}) const noexcept {
        if (!m_initialized || key.frameSlot >= m_framesInFlight ||
            key.viewSlot >= PresentationResourceKey::kMaxViews) {
            return false;
        }
        const auto index = key.index(m_framesInFlight);
        return m_injectPipeline && m_accumPipeline && m_sampler &&
               index < m_accumTargets.size() && m_accumTargets[index].image &&
               m_accumTargets[index].view;
    }

    [[nodiscard]] bool ready( std::uint32_t frameIndex, std::uint32_t viewSlot = 0U) const noexcept {
        return ready(PresentationResourceKey{frameIndex, viewSlot});
    }

    struct Target {
        VkImage image = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
    };

    [[nodiscard]] VkImageView getFogTargetView(PresentationResourceKey key = {}) const {
        return m_accumTargets.at(resourceIndex(key)).view;
    }
    [[nodiscard]] VkImageView getFogTargetView(std::uint32_t frameIndex, std::uint32_t viewSlot = 0U) const {
        return getFogTargetView(PresentationResourceKey{frameIndex, viewSlot});
    }

    [[nodiscard]] VkImage getFogTargetImage(PresentationResourceKey key = {}) const {
        return m_accumTargets.at(resourceIndex(key)).image;
    }
    [[nodiscard]] VkImage getFogTargetImage(std::uint32_t frameIndex, std::uint32_t viewSlot = 0U) const {
        return getFogTargetImage(PresentationResourceKey{frameIndex, viewSlot});
    }

    [[nodiscard]] VkSampler sampler() const noexcept { return m_sampler; }

private:
    void allocImage3D(Target& t, VkFormat fmt, VkImageUsageFlags usage, VkExtent3D extent);
    void cleanTarget(Target& t);
    std::size_t resourceIndex(PresentationResourceKey key) const;

    vk::Context* m_ctx = nullptr;

    const VkExtent3D m_gridExtent{160, 90, 64};
    std::uint32_t m_framesInFlight = 0;
    bool m_initialized = false;

    VkSampler m_sampler = VK_NULL_HANDLE;
    
    // One descriptor pool, layout, etc.
    VkDescriptorPool m_descPool = VK_NULL_HANDLE;
    VkDescriptorSetLayout m_setLayout = VK_NULL_HANDLE;
    std::vector<VkDescriptorSet> m_descriptorSets;

    std::unique_ptr<vk::Pipeline> m_injectPipeline;
    std::unique_ptr<vk::Pipeline> m_accumPipeline;
    CommittedShaderArtifacts m_shaderArtifacts;

    // 3D Textures for injection and accumulation
    std::vector<Target> m_injectTargets;
    std::vector<Target> m_accumTargets;
};

} // namespace mgfx
