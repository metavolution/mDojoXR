#pragma once

#include "mgfx/IRenderPass.h"
#include "mgfx/CommittedShaderArtifacts.h"
#include "mgfx/PresentationResourceKey.h"
#include "mgfx/SceneTargetShape.h"
#include "mgfx/TemporalDepthHistory.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/Pipeline.h"
#include <array>
#include <cstdint>
#include <memory>
#include <vector>
#include <vulkan/vulkan.h>

namespace mgfx {

class TAAPass : public IRenderPass {
public:
    explicit TAAPass(vk::Context* ctx, bool depthHistory = false);
    explicit TAAPass(vk::Context* ctx, TemporalDepthHistoryMode depthHistoryMode);
    ~TAAPass() override;

    void prepare() override;
    void cleanup() override;
    void execute(const vk::FrameContext& fc) override;
    void validate(std::vector<std::string>& failures) const override;

    // One native initialization attempt per owner. Invalid preflight is
    // correctable; after a native attempt use a new owner, even after destroy.
    void initialize(VkExtent2D extent, std::uint32_t framesInFlight);
    void initialize(const SceneTargetShape& targetShape, std::uint32_t framesInFlight = 2);
    void resize(const SceneTargetShape& targetShape);

    // Extent-only refresh retains the committed view count. Shape refresh owns
    // full-size active views plus 1x1 dormant images at the fixed descriptor keys.
    // Images and shape remain private until commit; discard publishes neither.
    bool prepareTargetsIfNeeded(VkExtent2D extent, std::uint32_t framesInFlight);
    bool prepareTargetsIfNeeded(const SceneTargetShape& targetShape, std::uint32_t framesInFlight);
    void commitPreparedTargets() noexcept;
    void discardPreparedTargets() noexcept;

    void recreateTargetsIfNeeded(VkExtent2D extent, std::uint32_t framesInFlight);
    void recreateTargetsIfNeeded(const SceneTargetShape& targetShape, std::uint32_t framesInFlight);
    void destroy();

    // Complete initialization only; target replacements retain this snapshot.
    // Query at an externally synchronized boundary.
    [[nodiscard]] bool hasCommittedShaderArtifacts() const noexcept {
        return m_shaderArtifacts.pipelineCount != 0;
    }
    [[nodiscard]] CommittedShaderArtifacts shaderArtifacts() const;

    void prepareView(std::uint32_t frameIndex, std::uint32_t viewSlot,
                     VkImageView hdrImageView, VkImageView velocityImageView,
                     VkImageView depthImageView);
    struct PreparedView {
        VkImage priorHistory = VK_NULL_HANDLE;
        VkImage currentHistory = VK_NULL_HANDLE;
        bool useHistory = false;
        bool currentInitialized = false;
        VkImage priorDepthHistory = VK_NULL_HANDLE;
        VkImage currentDepthHistory = VK_NULL_HANDLE;
    };
    [[nodiscard]] PreparedView prepareView(
        std::uint32_t frameIndex, std::uint32_t viewSlot,
        std::uint64_t renderSequence, std::uint64_t targetGeneration,
        bool viewHistoryValid, bool contentHistoryReusable,
        VkImageView hdrImageView, VkImageView velocityImageView,
        VkImageView depthImageView,
        VkImageView expectedPreviousDepthView = VK_NULL_HANDLE);
    void recordDispatch(VkCommandBuffer cmd, std::uint32_t frameIndex,
                        std::uint32_t viewSlot);

    void recordWithVelocity(VkCommandBuffer cmd, std::uint32_t frameIndex, std::uint32_t viewSlot,
                            VkImageView hdrView, VkImageView velocityView, VkImageView depthView);
    void updateDescriptorsWithVelocity(std::uint32_t frameIndex, std::uint32_t viewSlot,
                                      VkImageView hdrView, VkImageView velocityView, VkImageView depthView);

    // Compatibility wrapper for single-call execution.
    void execute(VkCommandBuffer cmd, std::uint32_t frameIndex, std::uint32_t viewSlot,
                 VkImageView hdrImageView, VkImageView velocityImageView,
                 VkImageView depthImageView);

    void execute(VkCommandBuffer cmd,
                 std::uint32_t frameIndex,
                 std::uint32_t viewSlot,
                 std::uint64_t renderSequence,
                 std::uint64_t targetGeneration,
                 bool viewHistoryValid,
                 bool contentHistoryReusable,
                 VkImage hdrImage,
                 VkImageView hdrImageView,
                 VkImageView velocityImageView,
                 VkImageView depthImageView);

    void stageBypass(std::uint32_t frameIndex,
                     std::uint32_t viewSlot,
                     std::uint64_t renderSequence,
                     std::uint64_t targetGeneration);
    // A staged bypass selects the current HDR source for this recording.
    [[nodiscard]] bool isBypassed(std::uint32_t frameIndex,
                                  std::uint32_t viewSlot) const noexcept;
    void settleTemporalFrame(std::uint32_t frameIndex, bool accepted,
                             bool submissionAttempted = false) noexcept;

    VkImageView resolvedTarget(std::uint32_t frameIndex, std::uint32_t viewSlot) const {
        return m_resolvedTargets[key(frameIndex, viewSlot)].view;
    }

    VkImage resolvedImage(std::uint32_t frameIndex, std::uint32_t viewSlot) const {
        return m_resolvedTargets[key(frameIndex, viewSlot)].image;
    }

    [[nodiscard]] const SceneTargetShape& targetShape() const noexcept {
        return m_targetShape;
    }
    [[nodiscard]] TemporalDepthHistoryMode depthHistoryMode() const noexcept {
        return m_depthHistoryMode;
    }
    [[nodiscard]] VkImageView boundVelocityView() const noexcept {
        return m_boundVelocityView;
    }
    [[nodiscard]] VkImageView zeroVelocityFallback() const noexcept {
        return m_zeroVelocityFallback.view;
    }

private:
    struct Target {
        VkImage        image  = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkImageView    view   = VK_NULL_HANDLE;
        VkExtent2D     extent = {0, 0};
    };

    struct TargetGeneration {
        VkExtent2D extent{0, 0};
        SceneTargetShape targetShape{};
        std::uint32_t framesInFlight = 0;
        std::vector<Target> historyTargets;
        std::vector<Target> historyDepthTargets;
        std::vector<Target> resolvedTargets;
    };

    struct DescriptorBindingState {
        VkImageView hdrView      = VK_NULL_HANDLE;
        VkImageView velocityView = VK_NULL_HANDLE;
        VkImageView historyView  = VK_NULL_HANDLE;
        VkImageView resolvedView = VK_NULL_HANDLE;
        VkImageView depthView    = VK_NULL_HANDLE;
        VkImageView historyDepthView = VK_NULL_HANDLE;
        VkImageView outputDepthView = VK_NULL_HANDLE;
        VkImageView expectedPreviousDepthView = VK_NULL_HANDLE;

        [[nodiscard]] bool operator==(const DescriptorBindingState&) const noexcept = default;
    };

    struct AcceptedHistoryState {
        std::uint64_t renderSequence = 0;
        std::uint64_t targetGeneration = 0;
        bool reusable = false;
        bool valid = false;
    };

    struct PendingHistoryFrame {
        std::uint64_t renderSequence = 0;
        std::uint64_t targetGeneration = 0;
        std::uint32_t writeIndex = 0;
        bool reusable = false;
        bool historyWritten = false;
        bool valid = false;
        bool bypass = false;
        bool useHistory = false;
        bool currentInitialized = false;
    };

    void allocImage(Target& t, VkExtent2D extent, VkFormat fmt, VkImageUsageFlags usage);
    void cleanTarget(Target& t) noexcept;
    void destroyGeneration(TargetGeneration& generation) noexcept;
    void requireSettledTemporalWork() const;
    void updateDescriptors(std::uint32_t frameIndex, std::uint32_t viewSlot,
                           VkImageView hdrView, VkImageView velocityView,
                           VkImageView depthView, VkImageView historyView,
                           VkImageView historyDepthView = VK_NULL_HANDLE,
                           VkImageView outputDepthView = VK_NULL_HANDLE,
                           VkImageView expectedPreviousDepthView = VK_NULL_HANDLE);
    [[nodiscard]] std::size_t key(std::uint32_t frameIndex, std::uint32_t viewSlot) const {
        return PresentationResourceKey{frameIndex, viewSlot}.index(m_framesInFlight);
    }
    [[nodiscard]] std::size_t historyKey(std::uint32_t viewSlot, std::uint32_t pingPongIndex) const noexcept {
        return static_cast<std::size_t>(viewSlot) * 2U + pingPongIndex;
    }

    vk::Context* m_ctx = nullptr;
    TemporalDepthHistoryMode m_depthHistoryMode = TemporalDepthHistoryMode::Disabled;
    SceneTargetShape m_targetShape{};
    VkExtent2D m_extent = {0, 0};
    std::uint32_t m_framesInFlight = 0;

    std::unique_ptr<vk::Pipeline> m_pipeline;
    CommittedShaderArtifacts m_shaderArtifacts;
    bool m_initializationAttempted = false;
    VkDescriptorSetLayout m_setLayout = VK_NULL_HANDLE;
    VkDescriptorPool m_descPool = VK_NULL_HANDLE;
    std::vector<VkDescriptorSet> m_descriptorSets;
    std::vector<DescriptorBindingState> m_boundDescriptors;

    VkSampler m_sampler = VK_NULL_HANDLE;
    VkImageView m_boundVelocityView = VK_NULL_HANDLE;
    Target m_zeroVelocityFallback{};

    std::vector<Target> m_historyTargets;
    std::vector<Target> m_historyDepthTargets;
    std::vector<Target> m_resolvedTargets;
    std::array<std::array<bool, 2>, PresentationResourceKey::kMaxViews> m_historyInitialized{};
    std::unique_ptr<TargetGeneration> m_preparedTargets;

    std::vector<AcceptedHistoryState> m_acceptedHistory;
    std::vector<PendingHistoryFrame> m_pendingHistory;
    std::vector<bool> m_legacyPrepared;
    bool m_temporalUncertain = false;
};

} // namespace mgfx
