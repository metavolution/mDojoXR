// mgfx/PostProcessPipeline.h
#pragma once

#include <vulkan/vulkan.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "mgfx/FrameRenderTypes.h"
#include "mgfx/PostProcessConfig.h"
#include "mgfx/PostProcessOwnership.h"
#include "mgfx/PostProcessSettingsError.h"
#include "mgfx/PresentationAttachmentPolicy.h"
#include "mgfx/RenderQuality.h"
#include "mgfx/RenderTelemetry.h"
#include "mgfx/SceneTargetShape.h"
#include "mgfx/ShaderArtifactReport.h"
#include "mgfx/pbr/RenderSchema.h"
#include "mgfx/vk/Common.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/Descriptor.h"
#include "vk/RenderGraph.h"

#include "AutoExposurePass.h"
#include "BloomPass.h"
#include "HDRPass.h"
#include "PostProcessPass.h"
#include "TAAPass.h"

namespace mgfx {
namespace vk {
class Image;
class RenderGraph;
}  // namespace vk

// Owns the complete post-processing domain for one Engine generation.
//
// Educational ownership rule:
//   * Engine decides *which* generation exists and provides immutable policy.
//   * PostProcessPipeline owns post-process passes, extent-dependent targets,
//     descriptors, and the one runtime graph-policy toggle (auto exposure).
//   * Frame registration receives frame-local inputs explicitly; the pipeline
//     never reaches back into Engine as a service locator.
//
// Keeping this contract self-contained makes resize/quality reconstruction
// easier to reason about: every resource-owning post-process decision is either
// copied into Config at construction or passed through an explicit refresh
// transaction.
class PostProcessPipeline {
public:
    struct Config {
        std::uint32_t framesInFlight = 0;
        RenderQuality quality{};
        PostProcessConfig postProcess{};
        PresentationAttachmentPlan attachments{};
        VkFormat presentationColorFormat = VK_FORMAT_UNDEFINED;
        VkFormat presentationDepthFormat = VK_FORMAT_UNDEFINED;
        vk::Image* blackStubHDR = nullptr;  // borrowed, Engine-generation lifetime
        bool hzbDepthRequired = false;
        OpaqueSceneCaptureMode opaqueSceneCaptureMode = OpaqueSceneCaptureMode::HalfResolutionPyramid;
        // Construction-owned optional image demand.
        std::uint32_t opaqueViewCount = PresentationResourceKey::kMaxViews;
        // Active HDR view capacity; descriptor and index capacity remains fixed.
        std::uint32_t viewCapacity = PresentationResourceKey::kMaxViews;
    };

    PostProcessPipeline(vk::Context* ctx,
                        vk::DescriptorAllocator* descAlloc,
                        Config config,
                        std::uint64_t& opaqueLiveBytes,
                        std::uint64_t& opaquePeakBytes);
    ~PostProcessPipeline();

    // Invalid input is rejected before resource creation. Once initialization
    // starts, a failure or teardown requires a new pipeline owner.
    void initialize(VkExtent2D currentExtent,
                    const std::vector<vk::Buffer*>& viewBuffers,
                    const std::vector<vk::Buffer*>& atmosphereBuffers);
    void destroyTargets();

    // Extent/attachment targets participate in Engine's outer presentation
    // generation transaction. Preparation performs every fallible allocation
    // and publication precondition check while the live generation remains
    // untouched; commit is a no-throw resource/descriptor publication step.
    // VK_FORMAT_UNDEFINED keeps the committed HDR depth format. Preparation
    // failure or discard does not publish target metadata.
    bool prepareTargetsIfNeeded(VkExtent2D currentExtent, VkFormat presentationDepthFormat);
    void commitPreparedTargets() noexcept;
    void discardPreparedTargets() noexcept;
    [[nodiscard]] bool preparedHdrTargetsChanged() const noexcept {
        return m_preparedTargetRefresh && m_preparedTargetRefresh->hdrTargetsChanged;
    }

    // Compatibility wrapper for owners that do not coordinate multiple
    // presentation subsystems.
    bool recreateTargetsIfNeeded(VkExtent2D currentExtent, VkFormat presentationDepthFormat);

    void preparePresentationColorFormat(VkFormat colorFormat);
    void commitPreparedPresentationColorFormat() noexcept;
    void discardPreparedPresentationColorFormat() noexcept;

    // Rewrites descriptor relationships after the live target generation has
    // changed. This is descriptor publication only; it does not allocate
    // images or mutate presentation-transport resources.
    void refreshRuntimeState();

    // Update scalar settings consumed by already-owned post resources. The
    // HDR format and exposure resource ownership are construction-owned.
    // Unsupported requests throw PostProcessSettingsError before publication;
    // no setter allocates resources or rewrites live descriptors.
    void validateRuntimeSettings(const PostProcessConfig& settings) const;
    void setRuntimeSettings(const PostProcessConfig& settings);
    [[nodiscard]] const PostProcessConfig& runtimeSettings() const noexcept {
        return m_runtimeSettings;
    }

    void setAutoExposureEnabled(bool enabled);
    [[nodiscard]] bool autoExposureEnabled() const noexcept {
        return m_runtimeSettings.autoExposureEnabled;
    }

    [[nodiscard]] RenderPostDisplayObservation recordedDisplayCore(
        PresentationResourceKey key, std::uint64_t targetGeneration) const;
    [[nodiscard]] RenderOutputEncodingObservation recordedOutputEncoding(
        PresentationResourceKey key, std::uint64_t targetGeneration) const;

    // Construction-owned depth consumers. The current frame may additionally
    // need depth for frozen weather; use the frame plan for actual demand.
    [[nodiscard]] bool requiresSceneDepth() const noexcept;

    HDRPass::Target& hdrTarget(std::uint32_t frameIdx) { return m_hdrPass->hdrTarget(frameIdx); }
    HDRPass::Target& normalTarget(std::uint32_t frameIdx) { return m_hdrPass->normalTarget(frameIdx); }

    HDRPass* hdrPass() const { return m_hdrPass.get(); }
    [[nodiscard]] ShaderArtifactReport shaderArtifactReport() const;
    // Null when the effective quality policy disables TAA. All consumers use
    // the same policy gate before accessing TAA-only resources.
    TAAPass* taaPass() const { return m_taaPass.get(); }
    [[nodiscard]] bool taaEnabled() const noexcept { return m_ownership.taaPass; }
    [[nodiscard]] const PostProcessOwnershipPlan& ownershipPlan() const noexcept {
        return m_ownership;
    }
    BloomPass* bloomPass() const { return m_bloomPass.get(); }
    PostProcessPass* postProcessPass() const { return m_postProcessPass.get(); }
    AutoExposurePass* autoExposurePass() const { return m_autoExposurePass.get(); }

    [[nodiscard]] VkExtent2D targetExtent(std::uint32_t viewSlot = 0) const noexcept {
        if (m_targetShape.valid()) {
            return m_targetShape.storageExtent(viewSlot);
        }
        return m_hdrPass ? m_hdrPass->extent() : VkExtent2D{0, 0};
    }
    [[nodiscard]] const SceneTargetShape& targetShape() const noexcept {
        return m_targetShape;
    }
    [[nodiscard]] std::uint64_t targetGeneration() const noexcept {
        return m_targetGeneration;
    }

    // Copy only committed attachment handles. The frame/resource-view key is
    // unrelated to an acquired swapchain image index. Missing required targets
    // fail before any scene graph registration, not during command playback.
    [[nodiscard]] FrameSceneTargets sceneTargets(PresentationResourceKey key,
                                                 bool postNeedsDepth) const;

    // Resolve one policy/time snapshot for all admitted views, publishing their
    // mapped settings and target/push values before graph command consumption.
    // Admit every target generation, sampled color/depth input and settings slot.
    void validateCompositionFamily(const vk::FrameContext& fc,
                                   std::span<const FrameViewContext> views) const;
    // Also admit graph bindings before presentation declarations or invalidation.
    // Normal demand comes from the same frozen plan used for the graph read.
    void validateCompositionGraphFamily(const vk::RenderGraph& graph,
                                        const vk::FrameContext& fc,
                                        std::span<const FrameViewContext> views,
                                        bool writeNormalGBuffer) const;
    // Success readies the whole family. Failure after the frame reset readies
    // none; validation or settings packing failure leaves prior readiness intact.
    void prepareCompositionFamily(const vk::FrameContext& fc,
                                  std::span<const FrameViewContext> views);
    // Admit prepared intermediate images before any presentation declaration.
    void validatePreparedCompositionGraphFamily(const vk::RenderGraph& graph,
                                                 const vk::FrameContext& fc,
                                                 std::span<const FrameViewContext> views) const;
    // Declare all view-local offscreen targets and producers first, then one
    // family reduction, then every final composition. The ordered graph cannot
    // move an early consumer behind a writer declared by the next eye.
    void registerEyeTargets(vk::RenderGraph& graph, const vk::FrameContext& fc,
                            const FrameViewContext& view, const FrameRenderPlan& plan);
    void registerViewPasses(vk::RenderGraph& graph, const vk::FrameContext& fc,
                            const FrameViewContext& view);
    // Side-effect-free admission for the bounded family and enabled metering.
    // The frame coordinator uses it before marking or mutating its graph.
    void validateExposureFamily(const vk::FrameContext& fc,
                                std::span<const FrameViewContext> views) const;
    // Admit pending exposure buffers and output names without publishing graph
    // work. Does not reserve capacity or roll back later declaration failures.
    void validateExposureGraphFamily(const vk::RenderGraph& graph,
                                    const vk::FrameContext& fc,
                                    std::span<const FrameViewContext> views) const;
    void registerExposurePasses(vk::RenderGraph& graph, const vk::FrameContext& fc,
                                std::span<const FrameViewContext> views);
    void registerComposition(vk::RenderGraph& graph, const vk::FrameContext& fc,
                             const FrameViewContext& view, bool writeNormalGBuffer,
                             const TextPass* textOverlay = nullptr);

    void settleTemporalFrame(std::uint32_t frameIndex, bool accepted,
                             bool submissionAttempted = false) noexcept;

    bool refractionRuntimeResourcesAvailable() const;
    void validate(std::vector<std::string>& failures) const;

private:
    void bindExposureDescriptors() noexcept;
    void publishRuntimeState();
    [[nodiscard]] std::size_t validateViewKey(PresentationResourceKey key) const;
    void validateViewFamily(std::uint32_t frameIndex,
                            std::span<const FrameViewContext> views) const;
    [[nodiscard]] const vk::Image* validatePreparedCompositionTarget(
        const vk::RenderGraph& graph, PresentationResourceKey key,
        const FrameViewContext& view) const;
    pbr::PostProcessPushConstantBlock resolvePushConstants() const;
    pbr::PostProcessPushConstantBlock resolvePushConstants(const PostProcessConfig& post) const;
    pbr::PostProcessSettingsUBO resolveSettingsUBO(float presentationSeconds) const;
    pbr::PostProcessSettingsUBO resolveSettingsUBO(const PostProcessConfig& post,
                                                   float presentationSeconds = 0.0f) const;
    // One color-source decision drives native descriptor publication and graph
    // naming. These borrows expire when the accepted target generation changes.
    struct ColorSource {
        enum class Kind { HDR, TAA };
        Kind kind = Kind::HDR;
        VkImage image = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
        VkExtent2D extent{0, 0};

        [[nodiscard]] const std::string& resourceName(const FrameViewNames& names) const noexcept {
            if (kind == Kind::TAA) return names.nameTAATarget;
            return names.nameHDRTarget;
        }
    };

    [[nodiscard]] ColorSource resolveColorSource(std::uint32_t frameIndex,
                                                 std::uint32_t viewSlot) const;

    // Native input admission is shared by family preflight and declaration.
    // Graph binding identity is shared by family preflight and declaration.
    struct CompositionInputs {
        ColorSource color;
        VkImage depthImage = VK_NULL_HANDLE;
        VkImageView depthView = VK_NULL_HANDLE;
        VkSampler depthSampler = VK_NULL_HANDLE;
    };
    [[nodiscard]] CompositionInputs resolveCompositionInputs(
        PresentationResourceKey key, const FrameViewContext& view) const;
    [[nodiscard]] std::array<CompositionInputs, PresentationResourceKey::kMaxViews>
    resolveCompositionFamily(const vk::FrameContext& fc,
                             std::span<const FrameViewContext> views) const;
    void validateCompositionGraphInputs(const vk::RenderGraph& graph,
        const vk::FrameContext& fc, const FrameViewContext& view,
        const CompositionInputs& inputs, bool writeNormalGBuffer) const;
    void validateExposureGraphInputs(const vk::RenderGraph& graph,
        const vk::FrameContext& fc, std::span<const FrameViewContext> views) const;
    // Value, optional shared history, optional histogram; registration and
    // preflight use the same handles and construction-owned entry recipes.
    [[nodiscard]] std::array<VkBuffer, 3> exposureGraphBuffers(std::uint32_t frameIndex) const;
    // Fixed publication scratch is allocated once for the construction-owned
    // frame/view capacity. Filling it borrows live views and never allocates.
    void fillColorSourceViews() noexcept;
    void publishTargetDescriptors() noexcept;

    vk::Context* m_ctx = nullptr;
    vk::DescriptorAllocator* m_descAlloc = nullptr;
    Config m_config{};
    PostProcessConfig m_runtimeSettings{};
    bool m_postEffectsNeedTime = true;
    bool m_initialized = false;
    bool m_initializationAttempted = false;

    std::unique_ptr<HDRPass> m_hdrPass;
    std::unique_ptr<TAAPass> m_taaPass;
    std::unique_ptr<BloomPass> m_bloomPass;
    std::unique_ptr<PostProcessPass> m_postProcessPass;
    std::unique_ptr<AutoExposurePass> m_autoExposurePass;
    std::unique_ptr<vk::Buffer> m_neutralExposureBuffer;

    // Immutable resource-owning policy. Graph/resize/destruction decisions
    // consume this same value, preventing quality checks from drifting away
    // from what this pipeline actually constructed.
    PostProcessOwnershipPlan m_ownership;
    SceneTargetShape m_targetShape{};
    std::uint64_t m_targetGeneration = 0;

    struct PreparedTargetRefresh {
        bool hdrTargetsChanged = false;
        bool bloomTargetsChanged = false;
    };
    std::optional<PreparedTargetRefresh> m_preparedTargetRefresh;
    // Bloom source publication needs all fixed slots, including dormant views.
    // This is scratch, not candidate resource ownership; Basic keeps it empty.
    std::vector<VkImageView> m_colorSourceViews;
};

}  // namespace mgfx
