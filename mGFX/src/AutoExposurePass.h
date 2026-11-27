#pragma once

#include "mgfx/CommittedShaderArtifacts.h"
#include "mgfx/IRenderPass.h"
#include "mgfx/PresentationResourceKey.h"
#include "mgfx/pbr/AutoExposureUniformPacker.h"
#include "mgfx/vk/Buffer.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/Descriptor.h"
#include "mgfx/vk/Pipeline.h"

#include <memory>
#include <optional>
#include <vector>
#include <vulkan/vulkan.h>

namespace mgfx {

class AutoExposurePass : public IRenderPass {
public:
    AutoExposurePass(vk::Context* ctx, vk::DescriptorAllocator* descAlloc, std::uint32_t framesInFlight);
    ~AutoExposurePass() override;

    void prepare() override;
    void cleanup() override;
    void execute(const vk::FrameContext& fc) override;
    void validate(std::vector<std::string>& failures) const override;

    void initialize(VkImageView defaultHdrView = VK_NULL_HANDLE);
    void updateSceneColor(VkImageView hdrView);
    void rebindHdrInput(std::uint32_t frameIndex, std::uint32_t viewSlot, VkImageView hdrView, VkSampler hdrSampler);
    void rebindHdrInput(VkImageView hdrView);
    [[nodiscard]] bool readbackAvailable() const noexcept;
    void refreshPresentationResources() noexcept;
    void recordCompute(VkCommandBuffer cmd, std::uint32_t frameIndex, float timeDelta, VkExtent2D hdrExtent,
                       bool enabled = true, float minLogLum = -8.0f, float maxLogLum = 3.0f,
                       float adaptationSpeed = pbr::kDefaultAutoExposureSpeed,
                       std::optional<float> brightenSpeed = std::nullopt,
                       std::optional<float> darkenSpeed = std::nullopt,
                       pbr::AutoExposureGainRange gainRange = {});

    // Buffers can exist before later slot/descriptor setup completes. Only a
    // fully prepared owner may be admitted for rendering.
    [[nodiscard]] bool prepared() const noexcept { return m_prepared; }
    // Two pipeline requirements after full preparation; empty before or after
    // cleanup, and after a failed initial preparation.
    [[nodiscard]] CommittedShaderArtifacts shaderArtifacts() const;

    // Invalid keys/resources or an unavailable owner leave bindings untouched.
    // This is not a substitute for family admission before graph recording.
    void updateDescriptors(std::uint32_t frameIndex, std::uint32_t viewSlot, VkImageView hdrView, VkSampler hdrSampler) noexcept;
    void updateDescriptors(std::uint32_t frameIndex, VkImageView hdrView, VkSampler hdrSampler) noexcept;
    // Admission checks the binding against the current accepted HDR target;
    // an ignored update must not make a stale image appear ready to sample.
    [[nodiscard]] bool hasHdrDescriptor(std::uint32_t frameIndex, std::uint32_t viewSlot,
                                        VkImageView hdrView, VkSampler hdrSampler) const noexcept;

    // Record-only graph operations; callers provide the buffer dependencies.
    void seedExposure(VkCommandBuffer cmd, std::uint32_t frameIndex);
    void publishExposure(VkCommandBuffer cmd, std::uint32_t frameIndex);
    void resetHistogram(VkCommandBuffer cmd, std::uint32_t frameIndex);
    // Accumulate every eye after one reset, then reduce once for the family.
    // Packed inputs must come from pbr::packAutoExposurePushConstants.
    void recordHistogram(VkCommandBuffer cmd, std::uint32_t frameIndex, std::uint32_t viewSlot,
                         VkExtent2D hdrExtent, const pbr::AutoExposurePushConstants& pc);
    void recordAverage(VkCommandBuffer cmd, std::uint32_t frameIndex,
                       const pbr::AutoExposurePushConstants& pc);
    // Scalar compatibility adapters pack inputs before recording.
    void executeHistogram(VkCommandBuffer cmd, std::uint32_t frameIndex, std::uint32_t viewSlot, VkExtent2D hdrExtent, float minLogLum, float maxLogLum);
    void executeAverage(VkCommandBuffer cmd, std::uint32_t frameIndex, float timeDelta, float minLogLum, float maxLogLum,
                        float adaptationSpeed = pbr::kDefaultAutoExposureSpeed,
                        std::optional<float> brightenSpeed = std::nullopt,
                        std::optional<float> darkenSpeed = std::nullopt,
                        pbr::AutoExposureGainRange gainRange = {});
    // Legacy direct-call policy: write identity to the slot without changing
    // shared adaptation history. The family graph retains history when off.
    void executeNeutral(VkCommandBuffer cmd, std::uint32_t frameIndex);
    // Compatibility adapter: submit in order on the same graphics queue as
    // the graph path; retain this owner and slot resources until GPU retirement.
    void execute(VkCommandBuffer cmd, std::uint32_t frameIndex, float timeDelta, VkExtent2D hdrExtent, bool enabled, float minLogLum, float maxLogLum,
                 float adaptationSpeed = pbr::kDefaultAutoExposureSpeed,
                 std::optional<float> brightenSpeed = std::nullopt,
                 std::optional<float> darkenSpeed = std::nullopt,
                 pbr::AutoExposureGainRange gainRange = {});

    // True proves a tracked neutral slot value; false means unknown or adapted.
    // Seed/reduction recording conservatively drops this knowledge even if
    // abandoned. Settle each neutral fill before reusing its frame slot.
    [[nodiscard]] bool isExposureNeutral(std::uint32_t frameIndex) const noexcept {
        return frameIndex < m_exposureSlotNeutral.size() && m_exposureSlotNeutral[frameIndex] != 0U;
    }
    void settleFrame(std::uint32_t frameIndex, bool accepted) noexcept;

    // Missing slots are possible before preparation, after cleanup, or after a
    // failed partial preparation. Callers must admit them before graph writes.
    [[nodiscard]] vk::Buffer* getExposureBuffer(std::uint32_t frameIndex) const noexcept {
        return frameIndex < m_exposureBuffers.size() ? m_exposureBuffers[frameIndex].get() : nullptr;
    }
    [[nodiscard]] vk::Buffer* getHistogramBuffer(std::uint32_t frameIndex) const noexcept {
        return frameIndex < m_histogramBuffers.size() ? m_histogramBuffers[frameIndex].get() : nullptr;
    }
    [[nodiscard]] vk::Buffer* getExposureHistoryBuffer() const noexcept {
        return m_exposureHistory.get();
    }

private:
    struct DescriptorBindingState {
        VkImageView hdrView = VK_NULL_HANDLE;
        VkSampler hdrSampler = VK_NULL_HANDLE;

        [[nodiscard]] bool operator==(const DescriptorBindingState&) const noexcept = default;
    };

    [[nodiscard]] std::size_t key(std::uint32_t frameIndex, std::uint32_t viewSlot) const {
        return PresentationResourceKey{frameIndex, viewSlot}.index(m_framesInFlight);
    }

    vk::Context* m_ctx = nullptr;
    vk::DescriptorAllocator* m_descAlloc = nullptr;
    std::uint32_t m_framesInFlight = 0;
    bool m_preparationAttempted = false;
    bool m_prepared = false;
    CommittedShaderArtifacts m_shaderArtifacts;

    std::unique_ptr<vk::Pipeline> m_histogramPipeline;
    std::unique_ptr<vk::Pipeline> m_averagePipeline;

    VkDescriptorSetLayout m_setLayout = VK_NULL_HANDLE;
    VkSampler m_defaultSampler = VK_NULL_HANDLE;
    // The allocator and device outlive these sets; callers retire GPU use first.
    std::vector<vk::OwnedDescriptorSet> m_descriptorSets;
    std::vector<DescriptorBindingState> m_boundDescriptors;

    std::vector<std::unique_ptr<vk::Buffer>> m_histogramBuffers;
    std::vector<std::unique_ptr<vk::Buffer>> m_exposureBuffers;
    std::unique_ptr<vk::Buffer> m_exposureHistory;
    std::vector<std::uint8_t> m_exposureSlotNeutral;
    std::vector<std::uint8_t> m_pendingNeutralFill;
};

} // namespace mgfx
