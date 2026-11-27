#pragma once

#include "mgfx/vk/Context.h"
#include "mgfx/scene/Scene.h"
#include "mgfx/scene/SceneHandle.h"
#include "mgfx/FrameDrawIndex.h"
#include "mgfx/FrameRenderTypes.h"
#include "mgfx/PresentationPipelinePlan.h"
#include "mgfx/MaterialLibrary.h"
#include "mgfx/SceneOptionalPassPolicy.h"
#include "mgfx/CommittedShaderArtifacts.h"
#include "mgfx/ShaderArtifactReport.h"
#include "mgfx/vk/Buffer.h"
#include "CullingPass.h"
#include "SkinningPass.h"
#include "HZBPass.h"
#include "OpaqueDepthIntervalPass.h"
#include "LightCullingPass.h"
#include "VolumetricFogPass.h"
#include "SSCSPass.h"
#include "VRSPass.h"
#include "mgfx/ProceduralWorldPass.h"
#include <array>
#include <optional>
#include <span>

namespace mgfx {

namespace vk {
class RenderGraph;
struct FrameContext;
}

class MeshPass;
class PostProcessPipeline;
class SkyPass;
class TextPass;

class ScenePass {
public:
    struct Dependencies {
        vk::Context* context = nullptr;
        vk::DescriptorAllocator* descriptors = nullptr;
        std::uint32_t framesInFlight = 0;
        std::uint32_t maxCullingDrawsPerFrame = FrameDrawIndex::kDefaultCullingDrawCapacity;
        VkDescriptorSetLayout viewSetLayout = VK_NULL_HANDLE;
        VkFormat colorFormat = VK_FORMAT_UNDEFINED;
        VkFormat depthFormat = VK_FORMAT_UNDEFINED;
        VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
        bool directOutput = false;
        bool fragmentDensityMap = false;
        std::uint32_t viewMask = 0;
        bool opaqueSceneCaptureOwned = false;
        // Standalone legacy normal-family default; Engine supplies its exact
        // immutable generation demand. Velocity is never a velocity-only lane.
        bool velocityBufferRequired = true;
        TemporalDepthHistoryMode temporalDepthHistoryMode = TemporalDepthHistoryMode::Disabled;
        SceneOptionalPassPlan optionalPassPlan{};
        std::span<const std::unique_ptr<vk::Buffer>> lightsBuffers;
        MeshPass* meshPass = nullptr;
        MaterialLibrary* materials = nullptr;
        bool singleSampleTranslucency = false;
        std::uint32_t viewCapacity = PresentationResourceKey::kMaxViews;
    };

    explicit ScenePass(Dependencies dependencies);
    ~ScenePass();

    void prepare(std::uint32_t width, std::uint32_t height);
    // Rebuild the image resources whose dimensions follow the presentation
    // extent. Engine normally stages these together with post-process targets
    // and format-dependent pipelines so no partial presentation generation is
    // published when a later owner fails.
    bool prepareTargetsIfNeeded(VkExtent2D extent);
    void commitPreparedTargets() noexcept;
    void discardPreparedTargets() noexcept;
    bool recreateTargetsIfNeeded(VkExtent2D extent);

    // ScenePass owns the procedural-world raster family, so depth-format
    // staging stays behind this ownership boundary rather than exposing the
    // child pass to Engine.
    bool preparePipelineFormats(VkFormat colorFormat, VkFormat depthFormat);
    void commitPreparedPipelineFormats() noexcept;
    void discardPreparedPipelineFormats() noexcept;
    void invalidatePresentationHistory() noexcept;
    [[nodiscard]] bool directOutput() const noexcept { return m_directOutput; }
    // Only the committed sky owner is reported; prepared replacements are private.
    [[nodiscard]] CommittedShaderArtifacts skyShaderArtifacts() const;
    // Current generic culling and committed HZB extent owner only. Pending
    // targets and other scene compute/graphics passes are outside this report.
    [[nodiscard]] CommittedShaderArtifacts genericCullingShaderArtifacts() const;
    // Current owners only; active owners without a committed report are
    // explicitly Unreported. No lazy construction or pending generation reads.
    [[nodiscard]] ShaderArtifactReport shaderArtifactReport() const;
    [[nodiscard]] RasterPipelineAttachments pipelineAttachments() const noexcept {
        return {m_colorFormat, m_depthFormat, m_samples, m_fragmentDensityMap, m_viewMask};
    }
    [[nodiscard]] RasterPipelineAttachments translucentPipelineAttachments() const noexcept {
        return {m_colorFormat, m_depthFormat,
                m_singleSampleTranslucency ? VK_SAMPLE_COUNT_1_BIT : m_samples,
                m_fragmentDensityMap, m_singleSampleTranslucency ? 0u : m_viewMask};
    }

    void prepareFrame(std::uint32_t frameIndex, std::span<const Drawable::Item> items, const FrameDrawIndex& drawIndex);
    
    void getCullingBufferAndOffset(std::uint32_t frameIndex, std::uint32_t viewIndex, OpaqueDrawPhase phase, VkBuffer& outIndirectBuffer, VkDeviceSize& outIndirectOffset) const;

    // Borrow the resolved view only through synchronous graph execution. Its
    // descriptor set, matrices and depth target belong to the same observation.
    // Offscreen scene rectangles stay explicit: view.extent/offset describe
    // native composition (including SBS placement), not these HDR attachments.
    void recordOpaqueScene(VkCommandBuffer cmd,
                           std::uint32_t frameIndex,
                           const FrameViewContext& view,
                           std::span<const Drawable::Item> items,
                           const FrameDrawIndex& drawIndex,
                           const FrameRenderPlan& plan,
                           OpaqueDrawPhase phase,
                           VkExtent2D renderExtent,
                           VkOffset2D renderOffset,
                           bool fuseTranslucent = false);

    void recordTranslucentScene(VkCommandBuffer cmd,
                                std::uint32_t frameIndex,
                                const FrameViewContext& view,
                                std::span<const Drawable::Item> items,
                                const FrameDrawIndex& drawIndex,
                                const FrameRenderPlan& plan,
                                VkExtent2D renderExtent,
                                VkOffset2D renderOffset);

    [[nodiscard]] FrameFogVolumeObservation registerPasses(vk::RenderGraph& graph,
                        const vk::FrameContext& fc,
                        const FrameViewContext& view,
                        const FrameRenderPlan& plan,
                        class ShadowPass* shadowPass,
                        PostProcessPipeline* postPipeline,
                        std::span<const Drawable::Item> drawItems,
                        const FrameDrawIndex& drawIndex,
                        VkExtent2D renderExtent,
                        VkOffset2D renderOffset);

    // All views are admitted before graph mutation. The caller retains the
    // family, plan and the exact storage classified by drawIndex through
    // synchronous execution, and owns
    // global shadows plus final transport transitions after the family.
    void registerDirectFamily(vk::RenderGraph& graph, const vk::FrameContext& fc,
                              std::span<const FrameViewContext> views,
                              const FrameRenderPlan& plan, const TextPass* text,
                              std::span<const Drawable::Item> items,
                              const FrameDrawIndex& drawIndex,
                              std::uint32_t* guideRecordedViewMask = nullptr);

private:
    // Construction-only: validate and publish the complete slot buffer bundle.
    void prepareCullingBuffers();
    void validateCullingForView(std::uint32_t frameIndex, const FrameViewContext& view) const;
    using CullingDispatchPair = std::array<CullingPass::CullingDispatchContext, 2>;
    struct PassPreflight {
        std::optional<CullingDispatchPair> cullingCandidates;
        bool meshReadsClusters = false;
        bool fogReadsClusters = false;
        bool clusterActive = false;
    };
    [[nodiscard]] PassPreflight preflightPasses(
        const vk::FrameContext& fc, const FrameViewContext& view,
        const FrameRenderPlan& plan, std::span<const Drawable::Item> drawItems,
        const FrameDrawIndex& drawIndex, VkExtent2D renderExtent,
        VkOffset2D renderOffset) const;
    // Build and admit both lanes before publishing either descriptor or the
    // borrowed per-view contexts used by synchronous graph execution.
    [[nodiscard]] CullingDispatchPair buildCullingForView(
        std::uint32_t frameIndex, const FrameViewContext& view) const;
    void prepareCullingForView(PresentationResourceKey key, const CullingDispatchPair& candidates);
    void executeCullingForView(VkCommandBuffer cmd, PresentationResourceKey key, OpaqueDrawPhase phase);
    [[nodiscard]] bool requiresClusteredLightCulling() const noexcept;
    void ensureProceduralWorldPass();
    void ensureSkinningPass();

    // Wraps the actual mesh draw playback (opaque, translucent, or fused
    // single-pass opaque + translucent) in its own vkCmdBeginRendering/EndRendering
    // scope against the shared HDR/normal/depth targets. `phase` names the opaque
    // visibility phase and also determines whether this is the first scene write:
    // EarlyOpaqueScene clears; every later separate scene pass loads and
    // accumulates on top — see the RenderGraph pass ordering in registerPasses.
    void recordScenePassImpl(VkCommandBuffer cmd,
                             std::uint32_t frameIndex,
                             const FrameViewContext& view,
                             std::span<const Drawable::Item> items,
                             const FrameDrawIndex& drawIndex,
                             const FrameRenderPlan& plan,
                             bool isTranslucent,
                             OpaqueDrawPhase phase,
                             VkExtent2D renderExtent,
                             VkOffset2D renderOffset,
                             bool fuseTranslucent = false);

    // Direct view family preflight validation (attachments, layouts, aliasing, draw queue).
    void validateDirectViewFamily(const vk::FrameContext& fc,
                                  std::span<const FrameViewContext> views,
                                  const FrameRenderPlan& plan,
                                  const TextPass* text,
                                  std::span<const Drawable::Item> items,
                                  const FrameDrawIndex& drawIndex) const;

    // Shared draw-submission & guide-pipeline admission across prepareFrame,
    // HdrComposite preflightPasses, and DirectForward validateDirectViewFamily.
    void validateSceneDrawSubmission(std::span<const Drawable::Item> items,
                                     const FrameDrawIndex& drawIndex,
                                     const FrameRenderPlan* plan = nullptr) const;

    // Shared scene target generation/format/sample/extent admission across
    // HdrComposite preflightPasses and DirectForward validateDirectViewFamily.
    [[nodiscard]] bool matchesSceneTargetGeneration(
        const FrameSceneTargets& targets,
        PresentationResourceKey expectedKey,
        VkExtent2D expectedExtent,
        VkOffset2D expectedOffset) const noexcept;

    // Fused Opaque -> Sky -> Translucent dynamic rendering scope execution.
    void recordFusedSceneScope(VkCommandBuffer cmd,
                               const FrameViewContext& view,
                               std::span<const Drawable::Item> items,
                               const FrameDrawIndex& drawIndex,
                               const FrameRenderPlan& plan,
                               VkExtent2D extent,
                               VkOffset2D offset,
                               bool allowTranslucent,
                               bool hasPlanarReflection = false,
                               const math::vec4* frustumClipPlanes = nullptr,
                               VkBuffer indirectBuffer = VK_NULL_HANDLE,
                               VkDeviceSize indirectOffset = 0,
                               OpaqueDrawPhase phase = OpaqueDrawPhase::Early,
                               bool setViewport = true,
                               std::uint32_t* guideRecordedViewMask = nullptr,
                               const math::vec4* secondaryFrustumClipPlanes = nullptr) const;

    vk::Context* m_ctx = nullptr;
    bool m_prepared = false;
    std::uint32_t m_framesInFlight = 0;
    std::uint32_t m_viewCapacity = PresentationResourceKey::kMaxViews;
    std::uint32_t m_maxCullingDrawsPerFrame = 0;
    VkDescriptorSetLayout m_viewSetLayout = VK_NULL_HANDLE;
    VkFormat m_colorFormat = VK_FORMAT_UNDEFINED;
    VkFormat m_depthFormat = VK_FORMAT_UNDEFINED;
    VkFormat m_preparedColorFormat = VK_FORMAT_UNDEFINED;
    VkFormat m_preparedDepthFormat = VK_FORMAT_UNDEFINED;
    VkSampleCountFlagBits m_samples = VK_SAMPLE_COUNT_1_BIT;
    bool m_directOutput = false;
    bool m_fragmentDensityMap = false;
    std::uint32_t m_viewMask = 0;
    bool m_velocityBufferRequired = true;
    TemporalDepthHistoryMode m_temporalDepthHistoryMode = TemporalDepthHistoryMode::Disabled;
    bool m_singleSampleTranslucency = false;
    std::unique_ptr<SkyPass> m_skyPass;
    std::unique_ptr<SkyPass> m_preparedSkyPass;
    std::span<const std::unique_ptr<vk::Buffer>> m_lightsBuffers;
    MeshPass* m_meshPass = nullptr;
    MaterialLibrary* m_materials = nullptr;
    // Immutable effective policy for all optional scene-space pass stages.
    SceneOptionalPassPlan m_optionalPassPlan{};
    
    std::unique_ptr<CullingPass> m_cullingPass;
    std::unique_ptr<class SkinningPass> m_skinningPass;
    std::unique_ptr<HZBPass> m_hzbPass;
    std::unique_ptr<OpaqueDepthIntervalPass> m_opaqueDepthIntervalPass;
    std::unique_ptr<LightCullingPass> m_lightCullingPass;
    std::unique_ptr<VolumetricFogPass> m_volumetricFogPass;
    std::unique_ptr<SSCSPass> m_sscsPass;
    std::unique_ptr<VRSPass> m_vrsPass;
    std::unique_ptr<ProceduralWorldPass> m_proceduralWorldPass;

    struct TargetGeneration {
        VkExtent2D extent{0, 0};
        std::unique_ptr<HZBPass> hzbPass;
        std::unique_ptr<VRSPass> vrsPass;
        std::unique_ptr<SSCSPass> sscsPass;
    };
    std::unique_ptr<TargetGeneration> m_preparedTargets;
public:
    LightCullingPass* lightCullingPass() const { return m_lightCullingPass.get(); }
    VolumetricFogPass* volumetricFogPass() const { return m_volumetricFogPass.get(); }
    SSCSPass* sscsPass() const { return m_sscsPass.get(); }
    VRSPass* vrsPass() const { return m_vrsPass.get(); }
    [[nodiscard]] const SceneOptionalPassPlan& optionalPassPlan() const noexcept {
        return m_optionalPassPlan;
    }
private:
    
    struct FrameCullingData {
        struct ViewDispatches {
            CullingPass::CullingDispatchContext early{};
            CullingPass::CullingDispatchContext late{};
            bool prepared = false;
        };
        std::array<ViewDispatches, PresentationResourceKey::kMaxViews> viewDispatches{};
        std::unique_ptr<vk::Buffer> boundsBuffer;
        std::unique_ptr<vk::Buffer> indirectIn;
        std::unique_ptr<vk::Buffer> indirectOutEarly;
        std::unique_ptr<vk::Buffer> indirectOutLate;
        // One visibility lane per supported presentation view. Early/late
        // culling for an eye share that eye's lane, while stereo eyes remain
        // independent within the same recorded frame.
        std::unique_ptr<vk::Buffer> historyBuffer;
        std::unique_ptr<vk::Buffer> dynamicVbo;
        VkDeviceSize capacity = 0;
        VkDeviceSize vertexCapacity = 0;
        std::uint32_t drawCount = 0;
        std::vector<SkinningPass::DispatchContext> skinningDispatches;
    };
    std::vector<FrameCullingData> m_frameData;
};

} // namespace mgfx
