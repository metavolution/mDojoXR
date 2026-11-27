// src/HDRPass.h
#pragma once

#include "mgfx/IRenderPass.h"
#include "mgfx/OpaqueSceneCapturePolicy.h"
#include "mgfx/PresentationResourceKey.h"
#include "mgfx/SceneTargetLifecycle.h"
#include "mgfx/SceneTargetShape.h"
#include "mgfx/TemporalDepthHistory.h"
#include "mgfx/vk/Context.h"
#include <memory>
#include <optional>
#include <vector>
#include <vulkan/vulkan.h>

namespace mgfx {

struct HDRPassConfig {
    VkFormat hdrFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
    VkFormat depthFormat = VK_FORMAT_D32_SFLOAT;
    std::uint32_t framesInFlight = 2;
    bool refractionEnabled = false;
    OpaqueSceneCaptureMode opaqueSceneCaptureMode = OpaqueSceneCaptureMode::HalfResolutionPyramid;
    bool normalGBufferRequired = false;
    // The current composite ABI supports velocity only with a normal target.
    bool velocityBufferRequired = false;
    bool temporalWindPilot = false;
    // Construction-owned generic culling capacity; allocation is not frame demand.
    bool hzbDepthRequired = false;
    // Composite 4x uses separate raster and resolved observations; HDR output remains 1x.
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
    // Construction-owned demand for optional opaque-family images.
    std::uint32_t opaqueViewCount = PresentationResourceKey::kMaxViews;
    // Composite4 may draw the sorted translucent pass into single-sample HDR.
    bool singleSampleTranslucency = false;
    // Construction-owned full-size view capacity; fixed dormant slots remain valid.
    std::uint32_t viewCapacity = PresentationResourceKey::kMaxViews;
    TemporalDepthHistoryMode temporalDepthHistoryMode = TemporalDepthHistoryMode::Disabled;
};

class HDRPass : public IRenderPass {
public:
    friend class PostProcessPipeline;
    struct Target {
        VkImage        image     = VK_NULL_HANDLE;
        VkDeviceMemory memory    = VK_NULL_HANDLE;
        VkImageView    view      = VK_NULL_HANDLE;
        VkImageLayout  layout    = VK_IMAGE_LAYOUT_UNDEFINED;
        VkExtent2D     extent    = {};
        std::uint32_t  mipLevels = 1U;
        VkDeviceSize   opaqueAllocationBytes = 0;
    };

    HDRPass(vk::Context* ctx, const HDRPassConfig& cfg);
    HDRPass(vk::Context* ctx, const HDRPassConfig& cfg,
            std::uint64_t& opaqueLiveBytes, std::uint64_t& opaquePeakBytes);
    ~HDRPass() override;

    void prepare() override;
    void cleanup() override;
    void execute(const vk::FrameContext& fc) override;
    void validate(std::vector<std::string>& failures) const override;

    void initialize(VkExtent2D currentExtent);
    void initialize(const SceneTargetShape& targetShape);
    void resize(const SceneTargetShape& targetShape);
    void destroy();

    bool prepareTargetsIfNeeded(VkExtent2D currentExtent, const HDRPassConfig& cfg);
    void commitPreparedTargets() noexcept;
    void discardPreparedTargets() noexcept;

    bool recreateTargetsIfNeeded(VkExtent2D currentExtent, const HDRPassConfig& cfg);
    bool recreateTargetsIfNeeded(const SceneTargetShape& targetShape, const HDRPassConfig& cfg);

    VkExtent2D extent(std::uint32_t viewSlot = 0) const {
        if (m_targetShape.valid()) {
            return m_targetShape.storageExtent(viewSlot);
        }
        return m_extent;
    }
    const SceneTargetShape& targetShape() const { return m_targetShape; }
    const HDRPassConfig& config() const { return m_cfg; }
    bool opaqueViewActive(std::uint32_t viewSlot) const noexcept { return viewSlot < m_cfg.opaqueViewCount; }
    VkSampler hdrSampler() const { return m_hdrSampler; }
    VkSampler depthSampler() const { return m_depthSampler; }
    VkSampler normalSampler() const { return m_normalSampler; }
    VkSampler opaqueSceneSampler() const { return m_opaqueSceneSampler; }

    Target& hdrTarget(std::uint32_t frameIdx, std::uint32_t viewSlot = 0) { return m_hdrTargets[key(frameIdx, viewSlot)]; }
    Target& colorRasterTarget(std::uint32_t frameIdx, std::uint32_t viewSlot = 0) {
        return m_cfg.samples == VK_SAMPLE_COUNT_1_BIT ? hdrTarget(frameIdx, viewSlot)
                                                     : m_colorRasterTargets[key(frameIdx, viewSlot)];
    }
    const Target& colorRasterTarget(std::uint32_t frameIdx, std::uint32_t viewSlot = 0) const {
        return colorRasterTargets()[key(frameIdx, viewSlot)];
    }
    Target& depthTarget(std::uint32_t frameIdx, std::uint32_t viewSlot = 0) { return m_depthTargets.at(key(frameIdx, viewSlot)); }
    Target& hzbDepthTarget(std::uint32_t frameIdx, std::uint32_t viewSlot = 0) {
        return m_cfg.samples == VK_SAMPLE_COUNT_1_BIT ? depthTarget(frameIdx, viewSlot)
            : m_hzbDepthTargets.at(key(frameIdx, viewSlot));
    }
    const Target& hzbDepthTarget(std::uint32_t frameIdx, std::uint32_t viewSlot = 0) const {
        return hzbDepthTargets().at(key(frameIdx, viewSlot));
    }
    // The mixed Composite4 recipe resolves nearest opaque depth to this
    // depth attachment. Other recipes use the ordinary raster depth.
    Target& translucentDepthTarget(std::uint32_t frameIdx, std::uint32_t viewSlot = 0) {
        return m_cfg.samples == VK_SAMPLE_COUNT_4_BIT && m_cfg.singleSampleTranslucency
            ? m_translucentDepthTargets.at(key(frameIdx, viewSlot)) : depthTarget(frameIdx, viewSlot);
    }
    const Target& translucentDepthTarget(std::uint32_t frameIdx, std::uint32_t viewSlot = 0) const {
        return translucentDepthTargets().at(key(frameIdx, viewSlot));
    }
    // At 1x the optical observation aliases raster depth; at 4x refraction
    // owns a separate full-resolution RG32F min/max interval image.
    Target& opaqueDepthTarget(std::uint32_t frameIdx, std::uint32_t viewSlot = 0) {
        return m_cfg.samples == VK_SAMPLE_COUNT_1_BIT ? depthTarget(frameIdx, viewSlot)
            : m_opaqueDepthTargets.at(key(frameIdx, viewSlot));
    }
    const Target& opaqueDepthTarget(std::uint32_t frameIdx, std::uint32_t viewSlot = 0) const {
        return opaqueDepthTargets().at(key(frameIdx, viewSlot));
    }
    Target& normalTarget(std::uint32_t frameIdx, std::uint32_t viewSlot = 0) { return m_normalTargets[key(frameIdx, viewSlot)]; }
    Target& velocityTarget(std::uint32_t frameIdx, std::uint32_t viewSlot = 0) { return m_velocityTargets[key(frameIdx, viewSlot)]; }
    Target& expectedPreviousDepthTarget(std::uint32_t frameIdx, std::uint32_t viewSlot = 0) { return m_expectedPreviousDepthTargets.at(key(frameIdx, viewSlot)); }
    Target& opaqueSceneTarget(std::uint32_t frameIdx, std::uint32_t viewSlot = 0) { return m_opaqueSceneTargets[key(frameIdx, viewSlot)]; }

    const std::vector<Target>& hdrTargets() const { return m_hdrTargets; }
    const std::vector<Target>& colorRasterTargets() const {
        return m_cfg.samples == VK_SAMPLE_COUNT_1_BIT ? m_hdrTargets : m_colorRasterTargets;
    }
    const std::vector<Target>& depthTargets() const { return m_depthTargets; }
    const std::vector<Target>& hzbDepthTargets() const {
        return m_cfg.samples == VK_SAMPLE_COUNT_1_BIT ? m_depthTargets : m_hzbDepthTargets;
    }
    const std::vector<Target>& translucentDepthTargets() const {
        return m_cfg.samples == VK_SAMPLE_COUNT_4_BIT && m_cfg.singleSampleTranslucency
            ? m_translucentDepthTargets : m_depthTargets;
    }
    const std::vector<Target>& opaqueDepthTargets() const {
        return m_cfg.samples == VK_SAMPLE_COUNT_1_BIT ? m_depthTargets : m_opaqueDepthTargets;
    }
    const std::vector<Target>& normalTargets() const { return m_normalTargets; }
    const std::vector<Target>& velocityTargets() const { return m_velocityTargets; }
    const std::vector<Target>& expectedPreviousDepthTargets() const { return m_expectedPreviousDepthTargets; }
    const std::vector<Target>& opaqueSceneTargets() const { return m_opaqueSceneTargets; }

    VkImage velocityImage(std::uint32_t frameIdx = 0, std::uint32_t viewSlot = 0) const {
        const std::size_t idx = key(frameIdx, viewSlot);
        return idx < m_velocityTargets.size() ? m_velocityTargets[idx].image : VK_NULL_HANDLE;
    }
    VkImageView velocityView(std::uint32_t frameIdx = 0, std::uint32_t viewSlot = 0) const {
        const std::size_t idx = key(frameIdx, viewSlot);
        return idx < m_velocityTargets.size() ? m_velocityTargets[idx].view : VK_NULL_HANDLE;
    }
    bool hasVelocityTarget(std::uint32_t frameIdx = 0, std::uint32_t viewSlot = 0) const {
        return velocityView(frameIdx, viewSlot) != VK_NULL_HANDLE;
    }
    // Cannot introduce a velocity attachment into a generation that did not own it.
    bool ensureVelocityTarget(std::uint32_t frameIdx = 0, std::uint32_t viewSlot = 0);
    bool ensureOpaqueColorCopy();

    bool refractionRuntimeResourcesAvailable() const;
    [[nodiscard]] bool ensureOpaqueSceneTargets();
    [[nodiscard]] bool opaqueSceneTargetsAllocated() const noexcept;
    [[nodiscard]] std::uint64_t opaqueSceneAllocationBytes() const noexcept;

private:
    struct TargetGeneration {
        HDRPassConfig cfg{};
        VkExtent2D extent{0, 0};
        std::vector<Target> hdrTargets;
        std::vector<Target> colorRasterTargets;
        std::vector<Target> depthTargets;
        std::vector<Target> hzbDepthTargets;
        std::vector<Target> translucentDepthTargets;
        std::vector<Target> opaqueDepthTargets;
        std::vector<Target> normalTargets;
        std::vector<Target> velocityTargets;
        std::vector<Target> expectedPreviousDepthTargets;
        std::vector<Target> opaqueSceneTargets;
    };

    [[nodiscard]] std::size_t key(std::uint32_t frameIdx, std::uint32_t viewSlot) const { return PresentationResourceKey{frameIdx, viewSlot}.index(m_cfg.framesInFlight); }
    void allocImage(Target& t, VkExtent2D extent, VkFormat fmt, VkImageUsageFlags usage,
                    VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT,
                    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT);
    void allocImage(Target& t, VkFormat fmt, VkImageUsageFlags usage,
                    VkExtent2D extent,
                    VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT,
                    std::uint32_t mipLevels = 1U, bool accountOpaque = false,
                    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT,
                    VkDeviceSize maxAllocationBytes = VK_WHOLE_SIZE);
    void destroyTarget(Target& target) noexcept;
    void releaseTarget(Target& target) noexcept;
    void destroyGeneration(TargetGeneration& generation) noexcept;

    vk::Context* m_ctx = nullptr;
    HDRPassConfig m_cfg;
    std::uint64_t m_localOpaqueLiveBytes = 0;
    std::uint64_t m_localOpaquePeakBytes = 0;
    std::uint64_t& m_opaqueLiveBytes;
    std::uint64_t& m_opaquePeakBytes;
    SceneTargetShape m_targetShape{};
    VkExtent2D m_extent = {0, 0};

    VkSampler m_hdrSampler = VK_NULL_HANDLE;
    VkSampler m_depthSampler = VK_NULL_HANDLE;
    VkSampler m_normalSampler = VK_NULL_HANDLE;
    VkSampler m_opaqueSceneSampler = VK_NULL_HANDLE;

    std::vector<Target> m_hdrTargets;
    std::vector<Target> m_colorRasterTargets;
    std::vector<Target> m_depthTargets;
    std::vector<Target> m_hzbDepthTargets;
    std::vector<Target> m_translucentDepthTargets;
    std::vector<Target> m_opaqueDepthTargets;
    std::vector<Target> m_normalTargets;
    std::vector<Target> m_velocityTargets;
    std::vector<Target> m_expectedPreviousDepthTargets;
    std::vector<Target> m_opaqueSceneTargets;
    std::unique_ptr<TargetGeneration> m_preparedTargets;
    static constexpr std::uint32_t kOpaqueRetryDemandCalls = 120;
    std::optional<std::uint64_t> m_opaqueRefusalLiveBytes;
    std::uint32_t m_opaqueRetryCooldown = 0;
};

} // namespace mgfx
