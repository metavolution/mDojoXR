#include "ScenePass.h"
#include "CompositeSceneTargetPolicy.h"
#include "SkyPass.h"
#include "PostProcessPipeline.h"
#include "HDRPass.h"
#include "OpaqueSceneCaptureRecording.h"
#include "MeshPass.h"
#include "ShadowPass.h"
#include "VRSPass.h"
#include "mgfx/FrameOrchestrator.h"
#include "mgfx/ViewOrchestrator.h"
#include "mgfx/pbr/CullUniformPacker.h"
#include "mgfx/pbr/ClusterDepth.h"
#include "mgfx/vk/BarrierHelper.h"
#include "mgfx/vk/Swapchain.h"
#include <algorithm>
#include <limits>
#include <optional>
#include <stdexcept>

namespace mgfx {

ScenePass::ScenePass(Dependencies dependencies)
    : m_ctx(dependencies.context),
      m_framesInFlight(dependencies.framesInFlight),
      m_viewCapacity(dependencies.viewCapacity),
      m_maxCullingDrawsPerFrame(dependencies.maxCullingDrawsPerFrame),
      m_viewSetLayout(dependencies.viewSetLayout),
      m_colorFormat(dependencies.colorFormat),
      m_depthFormat(dependencies.depthFormat),
      m_samples(dependencies.samples),
      m_directOutput(dependencies.directOutput),
      m_fragmentDensityMap(dependencies.fragmentDensityMap),
      m_viewMask(dependencies.viewMask),
      m_velocityBufferRequired(dependencies.velocityBufferRequired),
      m_temporalDepthHistoryMode(dependencies.temporalDepthHistoryMode),
      m_singleSampleTranslucency(dependencies.singleSampleTranslucency),
      m_lightsBuffers(dependencies.lightsBuffers),
      m_meshPass(dependencies.meshPass),
      m_materials(dependencies.materials),
      m_optionalPassPlan(dependencies.optionalPassPlan) {
    // Also guard direct construction: a hand-written optional plan must not
    // schedule a rate image that dynamic rendering never consumes.
    if (m_optionalPassPlan.variableRateShading) {
        throw std::invalid_argument(
            "ScenePass: variable-rate shading attachment consumption is not implemented");
    }
    if (m_optionalPassPlan.contactShadows) {
        throw std::invalid_argument(
            "ScenePass: contact shadows require a coherent current-frame depth/lighting path");
    }
    if (!m_ctx || !dependencies.descriptors || m_framesInFlight == 0 ||
        m_viewCapacity == 0 || m_viewCapacity > PresentationResourceKey::kMaxViews ||
        m_viewSetLayout == VK_NULL_HANDLE ||
        m_colorFormat == VK_FORMAT_UNDEFINED ||
        m_depthFormat == VK_FORMAT_UNDEFINED ||
        m_lightsBuffers.size() != m_framesInFlight || !m_meshPass || !m_materials) {
        throw std::invalid_argument(
            "ScenePass requires one complete scene-render generation contract");
    }
    const auto translucentSamples = m_singleSampleTranslucency ? VK_SAMPLE_COUNT_1_BIT : m_samples;
    const auto translucentViewMask = m_singleSampleTranslucency ? 0u : m_viewMask;
    if (!validTemporalDepthHistoryMode(m_temporalDepthHistoryMode) ||
        m_meshPass->temporalDepthHistoryMode() != m_temporalDepthHistoryMode ||
        (temporalDepthHistoryEnabled(m_temporalDepthHistoryMode) &&
         (m_directOutput || m_samples != VK_SAMPLE_COUNT_1_BIT || !m_velocityBufferRequired)) ||
        m_meshPass->pipelineAttachments() != RasterPipelineAttachments{m_colorFormat, m_depthFormat, m_samples, m_fragmentDensityMap, m_viewMask} ||
        m_meshPass->translucentPipelineAttachments() != RasterPipelineAttachments{m_colorFormat, m_depthFormat, translucentSamples, m_fragmentDensityMap, translucentViewMask} ||
        (m_singleSampleTranslucency && (m_directOutput || m_samples != VK_SAMPLE_COUNT_4_BIT || m_fragmentDensityMap || m_velocityBufferRequired)) ||
        m_meshPass->directOutput() != m_directOutput ||
        (!m_directOutput && m_fragmentDensityMap) ||
        (m_viewMask != 0 && (!m_directOutput || m_singleSampleTranslucency ||
                             m_viewCapacity < 2u || m_viewMask != 0x3u ||
                             !m_ctx->device().supportsMultiview())) ||
        (m_viewMask != 0 && m_fragmentDensityMap &&
         m_ctx->device().fragmentDensityMapCapabilities().maxSubsampledArrayLayers < 2u) ||
        (m_directOutput && (m_maxCullingDrawsPerFrame != 0 ||
         m_optionalPassPlan.variableRateShading || m_optionalPassPlan.contactShadows ||
         m_optionalPassPlan.clusteredVolumetricFog))) {
        throw std::invalid_argument("ScenePass: incompatible construction pipeline recipe");
    }
    // -------------------------------------------------------------------------
    // [EDUCATIONAL: Demand-Driven Sub-Pass Allocation]
    // Construct GPU compute/graphics sub-passes only when the generation's
    // immutable capacity and feature plan can actually admit their work:
    //   - `CullingPass` (`culling.comp.spv` + per-view descriptor sets) is
    //     allocated only when `m_maxCullingDrawsPerFrame != 0`. Single-pass
    //     tiers (`Mobile Low`, `Mobile High`, `Desktop Low`) skip it entirely.
    //   - `ProceduralWorldPass` (10 fullscreen raymarch/mist pipelines) is
    //     lazy-initialized via `ensureProceduralWorldPass()` only if a frame
    //     submits a non-null `ProceduralPayload`.
    //   - `SkinningPass` (`skinning.comp.spv` + 2,048-set descriptor pool) is
    //     lazy-initialized via `ensureSkinningPass()` only if compute skinning
    //     dispatches are actually scheduled (standard vertex skinning runs in
    //     `mesh.vert` / `shadow.vert`).
    // -------------------------------------------------------------------------
    if (m_maxCullingDrawsPerFrame != 0) {
        m_cullingPass = std::make_unique<CullingPass>(m_ctx, dependencies.descriptors);
    }
    if (!m_directOutput && m_samples == VK_SAMPLE_COUNT_4_BIT && dependencies.opaqueSceneCaptureOwned)
        m_opaqueDepthIntervalPass = std::make_unique<OpaqueDepthIntervalPass>(*m_ctx, m_framesInFlight);
    m_lightCullingPass = std::make_unique<LightCullingPass>(m_ctx, dependencies.descriptors);
    if (m_optionalPassPlan.clusteredVolumetricFog) {
        m_volumetricFogPass = std::make_unique<VolumetricFogPass>(m_ctx);
    }
}

ScenePass::~ScenePass() {
    discardPreparedTargets();
    discardPreparedPipelineFormats();
    if (m_cullingPass) m_cullingPass->cleanup();
    if (m_skinningPass) m_skinningPass->cleanup();
    if (m_hzbPass) m_hzbPass->cleanup();
    m_lightCullingPass->cleanup();
}

CommittedShaderArtifacts ScenePass::skyShaderArtifacts() const {
    return m_skyPass ? m_skyPass->shaderArtifacts() : CommittedShaderArtifacts{};
}

CommittedShaderArtifacts ScenePass::genericCullingShaderArtifacts() const {
    auto artifacts = m_cullingPass ? m_cullingPass->shaderArtifacts()
                                  : CommittedShaderArtifacts{};
    if (m_hzbPass) {
        auto hzb = m_hzbPass->shaderArtifacts();
        artifacts.pipelineCount += hzb.pipelineCount;
        for (auto& path : hzb.paths) artifacts.paths.push_back(std::move(path));
    }
    std::sort(artifacts.paths.begin(), artifacts.paths.end());
    artifacts.paths.erase(std::unique(artifacts.paths.begin(), artifacts.paths.end()),
                          artifacts.paths.end());
    return artifacts;
}

ShaderArtifactReport ScenePass::shaderArtifactReport() const {
    ShaderArtifactReport report;
    if (!m_prepared) report.addUnreported("scene/unprepared");
    const auto addKnown = [&report](std::string_view name, const auto* owner) {
        if (owner) report.add(name, owner->shaderArtifacts());
        else report.addAbsent(name);
    };
    addKnown("scene/sky", m_skyPass.get());
    addKnown("scene/culling", m_cullingPass.get());
    addKnown("scene/hzb", m_hzbPass.get());
    report.add("scene/light-culling", m_lightCullingPass->shaderArtifacts());
    if (!m_opaqueDepthIntervalPass) report.addAbsent("scene/opaque-depth-interval");
    else if (!m_opaqueDepthIntervalPass->hasCommittedShaderArtifacts())
        report.addUnreported("scene/opaque-depth-interval");
    else report.add("scene/opaque-depth-interval", m_opaqueDepthIntervalPass->shaderArtifacts());
    const auto addOptional = [&report](std::string_view name, bool present) {
        if (present) report.addUnreported(name);
        else report.addAbsent(name);
    };
    addOptional("scene/skinning", bool(m_skinningPass));
    addOptional("scene/procedural-world", bool(m_proceduralWorldPass));
    if (!m_volumetricFogPass) report.addAbsent("scene/volumetric-fog");
    else if (!m_volumetricFogPass->hasCommittedShaderArtifacts())
        report.addUnreported("scene/volumetric-fog");
    else report.add("scene/volumetric-fog", m_volumetricFogPass->shaderArtifacts());
    if (!m_sscsPass) report.addAbsent("scene/contact-shadows");
    else if (!m_sscsPass->hasCommittedShaderArtifacts())
        report.addUnreported("scene/contact-shadows");
    else report.add("scene/contact-shadows", m_sscsPass->shaderArtifacts());
    addOptional("scene/variable-rate-shading", bool(m_vrsPass));
    return report;
}

bool ScenePass::requiresClusteredLightCulling() const noexcept {
    return m_optionalPassPlan.clusteredVolumetricFog ||
           (m_meshPass != nullptr && m_meshPass->consumesLightClusters());
}

void ScenePass::ensureProceduralWorldPass() {
    if (m_directOutput) throw std::logic_error("direct scenes cannot use HDR history");
    if (temporalDepthHistoryEnabled(m_temporalDepthHistoryMode))
        throw std::logic_error("procedural writers require a temporal observation attachment adapter");
    if (!m_proceduralWorldPass) {
        m_proceduralWorldPass = std::make_unique<ProceduralWorldPass>(
            m_ctx, ProceduralWorldPass::Config{
                .framesInFlight = m_framesInFlight,
                .viewSetLayout = m_viewSetLayout,
                .hdrFormat = m_colorFormat,
                .depthFormat = m_depthFormat,
                .velocityBufferRequired = m_velocityBufferRequired,
            });
    }
}

void ScenePass::ensureSkinningPass() {
    if (!m_skinningPass) {
        m_skinningPass = std::make_unique<SkinningPass>(m_ctx);
        m_skinningPass->prepare(m_framesInFlight);
    }
}

void ScenePass::prepare(std::uint32_t width, std::uint32_t height) {
    m_prepared = false;
    if (m_directOutput) {
        m_skyPass = std::make_unique<SkyPass>(m_ctx, SkyPassConfig{
            .colorFormat = m_colorFormat, .depthFormat = m_depthFormat,
            .sampleCount = m_samples, .viewSetLayout = m_viewSetLayout,
            .sharedLayout = m_meshPass ? m_meshPass->sharedPipelineLayout() : VK_NULL_HANDLE,
            .directOutput = true,
            .directTonemapCurve = m_meshPass->directTonemapCurve(),
            .fragmentDensityMap = m_fragmentDensityMap,
            .viewMask = m_viewMask});
    }
    prepareCullingBuffers();
    const std::uint32_t framesInFlight = m_framesInFlight;
    if (m_cullingPass) {
        m_cullingPass->prepare(framesInFlight);
    }
    if (m_skinningPass) {
        m_skinningPass->prepare(framesInFlight);
    }
    m_lightCullingPass->prepare(
        framesInFlight, m_lightsBuffers, requiresClusteredLightCulling());
    
    VkExtent2D ext{width, height};
    // Optional screen-space and volumetric compute passes (SSCS, Froxel Fog):
    // Initialize GPU pipelines and targets only when the quality policy enables
    // each pass (`m_optionalPassPlan`). Both compute shaders (`sscs.comp`,
    // `volumetric_fog_inject.comp`) consume the canonical `set = 0`
    // `m_viewSetLayout` (`binding 1` std430 `LightsBlock` SSBO, `binding 2`
    // std140 `ViewBlock` UBO). When disabled, `ViewOrchestrator` binds safe
    // fallback stubs so shaders never sample `VK_NULL_HANDLE`.
    if (m_optionalPassPlan.clusteredVolumetricFog) {
        m_volumetricFogPass->initialize(m_viewSetLayout, framesInFlight);
    }
    recreateTargetsIfNeeded(ext);
    m_prepared = true;
}

void ScenePass::prepareCullingBuffers() {
    // This is generation construction, before the engine can record frames.
    // Re-preparing a live bundle would invalidate sealed descriptor identity.
    if (!m_frameData.empty()) {
        throw std::logic_error("ScenePass: culling buffers already prepared");
    }

    const VkDeviceSize capacity = m_maxCullingDrawsPerFrame;
    const VkDeviceSize viewCapacity = capacity * PresentationResourceKey::kMaxViews;
    const VkDeviceSize boundsBytes = capacity * sizeof(math::BoundingSphere);
    const VkDeviceSize inputBytes = capacity * sizeof(VkDrawIndexedIndirectCommand);
    const VkDeviceSize outputBytes = viewCapacity * sizeof(VkDrawIndexedIndirectCommand);
    const VkDeviceSize historyBytes = viewCapacity * sizeof(std::uint32_t);
    const auto& limits = m_ctx->device().properties().limits;
    // culling.comp uses 64 invocations per workgroup and 32-bit lane offsets.
    // Widen before multiplying/rounding so invalid budgets cannot wrap valid.
    const VkDeviceSize groupCount = (capacity + 63u) / 64u;
    if (viewCapacity > std::numeric_limits<std::uint32_t>::max() ||
        boundsBytes > limits.maxStorageBufferRange ||
        inputBytes > limits.maxStorageBufferRange ||
        outputBytes > limits.maxStorageBufferRange ||
        historyBytes > limits.maxStorageBufferRange ||
        groupCount > limits.maxComputeWorkGroupCount[0]) {
        throw std::invalid_argument(
            "ScenePass: culling capacity exceeds device or shader addressing limits");
    }

    std::vector<FrameCullingData> candidate(m_framesInFlight);
    if (capacity != 0) {
        // Early reads the previous visibility lane; cold history must start
        // visible. Reuse one seed across slots. uploadStaged waits for the
        // graphics queue here, never in the per-frame culling path.
        const std::vector<std::uint32_t> seedVisible(
            static_cast<std::size_t>(viewCapacity), 1u);
        for (auto& fd : candidate) {
            fd.boundsBuffer = std::make_unique<vk::Buffer>(*m_ctx, boundsBytes,
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, vk::BufferLocation::HostVisible);
            fd.indirectIn = std::make_unique<vk::Buffer>(*m_ctx, inputBytes,
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, vk::BufferLocation::HostVisible);
            fd.indirectOutEarly = std::make_unique<vk::Buffer>(*m_ctx, outputBytes,
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT,
                vk::BufferLocation::HostVisible);
            fd.indirectOutLate = std::make_unique<vk::Buffer>(*m_ctx, outputBytes,
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT,
                vk::BufferLocation::HostVisible);
            fd.historyBuffer = std::make_unique<vk::Buffer>(*m_ctx, historyBytes,
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, vk::BufferLocation::DeviceLocal);
            fd.historyBuffer->uploadStaged(seedVisible.data(), historyBytes);
            fd.capacity = capacity;
        }
    }
    // No slot observes mixed capacities or a partially seeded replacement.
    // RAII discards the private candidate if any allocation/upload throws.
    m_frameData.swap(candidate);
}

bool ScenePass::prepareTargetsIfNeeded(VkExtent2D extent) {
    discardPreparedTargets();
    if (extent.width == 0 || extent.height == 0) {
        return false;
    }

    // Direct single-pass generations (maxCullingDrawsPerFrame == 0) never admit
    // generic 2-phase HZB indirect culling, so allocating full-resolution
    // per-frame/per-view Hi-Z depth pyramids would waste VRAM and resize time.
    const bool wantsHZB = m_maxCullingDrawsPerFrame != 0;
    const bool wantsVRS = m_optionalPassPlan.variableRateShading;
    const bool wantsSSCS = m_optionalPassPlan.contactShadows;
    const std::uint32_t sscsDivisor =
        m_optionalPassPlan.contactShadowsResolutionDivisor;
    const bool hzbMatchesPolicy = wantsHZB
        ? (m_hzbPass && m_hzbPass->width() == extent.width && m_hzbPass->height() == extent.height &&
           m_hzbPass->viewCapacity() == m_viewCapacity)
        : !m_hzbPass;
    const bool vrsMatchesPolicy = wantsVRS
        ? (m_vrsPass && m_vrsPass->matchesExtent(extent))
        : !m_vrsPass;
    const bool sscsMatchesPolicy = wantsSSCS
        ? (m_sscsPass && m_sscsPass->matchesExtent(extent, sscsDivisor))
        : !m_sscsPass;
    if (hzbMatchesPolicy && vrsMatchesPolicy && sscsMatchesPolicy) {
        return false;
    }

    // Build the complete extent-owned scene generation privately. Publishing
    // is deferred until Engine has also prepared every other presentation
    // owner participating in the same swapchain generation.
    const std::uint32_t framesInFlight = m_framesInFlight;
    auto pending = std::make_unique<TargetGeneration>();
    pending->extent = extent;
    if (wantsHZB) {
        pending->hzbPass = std::make_unique<HZBPass>(m_ctx);
        pending->hzbPass->prepare(extent.width, extent.height, framesInFlight, m_viewCapacity);
    }

    if (wantsVRS) {
        pending->vrsPass = std::make_unique<VRSPass>(m_ctx);
        pending->vrsPass->initialize(extent, framesInFlight);
    }

    if (wantsSSCS) {
        pending->sscsPass = std::make_unique<SSCSPass>(m_ctx);
        pending->sscsPass->initialize(
            extent, m_viewSetLayout, framesInFlight, sscsDivisor);
    }

    m_preparedTargets = std::move(pending);
    return true;
}

void ScenePass::commitPreparedTargets() noexcept {
    if (!m_preparedTargets) return;
    m_hzbPass.swap(m_preparedTargets->hzbPass);
    m_vrsPass.swap(m_preparedTargets->vrsPass);
    m_sscsPass.swap(m_preparedTargets->sscsPass);
    if (m_cullingPass) {
        m_cullingPass->invalidateBindings();
    }
    m_preparedTargets.reset();
}

void ScenePass::discardPreparedTargets() noexcept {
    m_preparedTargets.reset();
}

bool ScenePass::recreateTargetsIfNeeded(VkExtent2D extent) {
    const bool changed = prepareTargetsIfNeeded(extent);
    if (changed) commitPreparedTargets();
    return changed;
}

bool ScenePass::preparePipelineFormats(VkFormat colorFormat, VkFormat depthFormat) {
    discardPreparedPipelineFormats();
    if (colorFormat == m_colorFormat && depthFormat == m_depthFormat) return false;
    if (colorFormat == VK_FORMAT_UNDEFINED || depthFormat == VK_FORMAT_UNDEFINED ||
        (!m_directOutput && colorFormat != m_colorFormat)) {
        throw std::invalid_argument("ScenePass: unsupported live color/depth replacement");
    }
    if (m_directOutput) {
        m_preparedSkyPass = std::make_unique<SkyPass>(m_ctx, SkyPassConfig{
            .colorFormat = colorFormat, .depthFormat = depthFormat,
            .sampleCount = m_samples, .viewSetLayout = m_viewSetLayout,
            .sharedLayout = m_meshPass ? m_meshPass->sharedPipelineLayout() : VK_NULL_HANDLE,
            .directOutput = true,
            .directTonemapCurve = m_meshPass->directTonemapCurve(),
            .fragmentDensityMap = m_fragmentDensityMap,
            .viewMask = m_viewMask});
    } else if (m_proceduralWorldPass) {
        m_proceduralWorldPass->prepareDepthFormat(depthFormat);
    }
    m_preparedColorFormat = colorFormat;
    m_preparedDepthFormat = depthFormat;
    return true;
}

void ScenePass::commitPreparedPipelineFormats() noexcept {
    if (m_preparedColorFormat == VK_FORMAT_UNDEFINED) return;
    m_colorFormat = m_preparedColorFormat;
    m_depthFormat = m_preparedDepthFormat;
    if (m_preparedSkyPass) m_skyPass.swap(m_preparedSkyPass);
    if (m_proceduralWorldPass) m_proceduralWorldPass->commitPreparedDepthFormat();
    discardPreparedPipelineFormats();
}

void ScenePass::discardPreparedPipelineFormats() noexcept {
    m_preparedColorFormat = VK_FORMAT_UNDEFINED;
    m_preparedDepthFormat = VK_FORMAT_UNDEFINED;
    m_preparedSkyPass.reset();
    if (m_proceduralWorldPass) m_proceduralWorldPass->discardPreparedDepthFormat();
}

void ScenePass::invalidatePresentationHistory() noexcept {
    if (m_proceduralWorldPass) {
        m_proceduralWorldPass->invalidateTemporalHistory();
    }
    if (m_vrsPass) {
        m_vrsPass->invalidateBindings();
    }
    if (m_sscsPass) {
        m_sscsPass->invalidateBindings();
    }
}

void ScenePass::validateSceneDrawSubmission(
        std::span<const Drawable::Item> items,
        const FrameDrawIndex& drawIndex,
        const FrameRenderPlan* plan) const {
    if (!drawIndex.referencesItems(items)) {
        throw std::invalid_argument("ScenePass: draw index and frame items differ");
    }
    if (plan) {
        // A guide item has no safe generic-material fallback. Reject a mismatched
        // index/plan/pipeline generation before declaring any eye in the graph;
        // otherwise opaque playback would silently skip the unavailable pipeline.
        const bool hasGuides =
            !drawIndex.opaqueIndices(OpaqueDrawPhase::Early,
                FrameDrawIndex::OpaqueBucket::GuideSingleFull).empty() ||
            !drawIndex.opaqueIndices(OpaqueDrawPhase::Early,
                FrameDrawIndex::OpaqueBucket::GuideDoubleFull).empty();
        if (hasGuides && (!plan->hasOpaqueMeshDraws || !m_meshPass ||
                          !m_meshPass->analyticUnlitGuidesAvailable())) {
            throw std::invalid_argument("ScenePass: guide draws require an admitted direct guide pipeline");
        }
    }
}

bool ScenePass::matchesSceneTargetGeneration(
        const FrameSceneTargets& targets,
        PresentationResourceKey expectedKey,
        VkExtent2D expectedExtent,
        VkOffset2D expectedOffset) const noexcept {
    return targets.key.frameSlot == expectedKey.frameSlot &&
           targets.key.viewSlot == expectedKey.viewSlot &&
           targets.colorFormat == m_colorFormat &&
           targets.depthFormat == m_depthFormat &&
           targets.samples == m_samples &&
           targets.color.valid() &&
           targets.depth.valid() &&
           expectedExtent.width != 0 &&
           expectedExtent.height != 0 &&
           targets.extent.width == expectedExtent.width &&
           targets.extent.height == expectedExtent.height &&
           expectedOffset.x == 0 &&
           expectedOffset.y == 0;
}

void ScenePass::prepareFrame(std::uint32_t frameIndex, std::span<const Drawable::Item> items, const FrameDrawIndex& drawIndex) {
    // Culling indices and bounds borrow the classified frame's exact storage.
    // Reject an unrelated span before resetting any slot or writing buffers.
    validateSceneDrawSubmission(items, drawIndex);
    auto& fd = m_frameData.at(frameIndex);
    // Admission must precede retiring the previous slot's view seals and
    // changing mapped buffers. The index borrows the submitted items, so a
    // late mismatch must not leave a partially written culling stream.
    const auto cullingItems = drawIndex.genericCullingIndices();
    if (cullingItems.size() > fd.capacity) {
        throw std::logic_error("ScenePass: culling admission exceeds prepared capacity");
    }
    std::uint32_t expectedCullingIndex = 0;
    for (const FrameDrawIndex::ItemIndex itemIndex : cullingItems) {
        if (itemIndex >= items.size() ||
            items[itemIndex].cullingIndex != expectedCullingIndex ||
            !DrawQueue::usesGenericCulling(items[itemIndex])) {
            throw std::logic_error("ScenePass: culling classification no longer matches draw submission");
        }
        ++expectedCullingIndex;
    }
    // Engine reaches preparation only after FrameLoop retires this slot. Keep
    // native binding caches but expire every prior declaration's input seal,
    // including empty frames that still rebuild zero-light cluster contents.
    m_lightCullingPass->beginFrame(frameIndex);
    if (m_hzbPass) m_hzbPass->beginFrame(frameIndex);
    if (m_opaqueDepthIntervalPass) m_opaqueDepthIntervalPass->beginFrame(frameIndex);
    if (m_cullingPass) m_cullingPass->beginFrame(frameIndex);
    if (m_vrsPass) m_vrsPass->beginFrame(frameIndex);
    if (m_sscsPass) m_sscsPass->beginFrame(frameIndex);
    if (m_proceduralWorldPass) m_proceduralWorldPass->beginGeometryFrame(frameIndex);
    if (m_skinningPass) m_skinningPass->resetPerFrame(frameIndex);
    for (auto& dispatches : fd.viewDispatches) dispatches.prepared = false;
    // This state belongs to the current frame slot, never the previous scene.
    // Without the reset, an empty frame after a populated one re-dispatched
    // stale culling commands and could re-use old indirect draw data.
    fd.drawCount = 0;
    if (items.empty()) return;

    // Engine has already classified the immutable draw submission and assigned
    // compact culling addresses. Consume only the generic-culling subset here
    // instead of rescanning unrelated direct/translucent items.
    const std::uint32_t cullingDrawCount =
        static_cast<std::uint32_t>(cullingItems.size());
    if (cullingDrawCount == 0) return;

    // Pack per-item culling inputs into the HostVisible SSBOs the CullingPass reads:
    // a valid conservative affine world-space BoundingSphere for frustum/HZB
    // tests (unavailable bounds remain direct), plus one indexed indirect draw
    // command per admitted opaque item. Buffers are generation-owned, so even
    // a new draw-count high-water mark requires only these mapped writes.
    auto* boundsDst = static_cast<math::BoundingSphere*>(fd.boundsBuffer->mapped());
    auto* inDrawsDst = static_cast<VkDrawIndexedIndirectCommand*>(fd.indirectIn->mapped());
    std::uint32_t outputIndex = 0;
    for (const FrameDrawIndex::ItemIndex itemIndex : cullingItems) {
        const auto& it = items[itemIndex];
        const std::uint32_t i = outputIndex++;
        const std::uint32_t baseFirstIndex =
            (it.mesh && it.dynamicVbo == VK_NULL_HANDLE) ? it.mesh->baseFirstIndex() : 0u;
        const std::int32_t baseVertex =
            (it.mesh && it.dynamicVbo == VK_NULL_HANDLE) ? it.mesh->baseVertex() : 0;
        boundsDst[i] = it.worldBounds;
        inDrawsDst[i].indexCount = it.indexCount;
        inDrawsDst[i].instanceCount = it.instanceCount;
        inDrawsDst[i].firstIndex = baseFirstIndex + it.firstIndex;
        inDrawsDst[i].vertexOffset = baseVertex;
        inDrawsDst[i].firstInstance = it.firstInstance;
    }

    fd.drawCount = cullingDrawCount;
}

void ScenePass::validateCullingForView(std::uint32_t frameIndex, const FrameViewContext& view) const {
    const PresentationResourceKey key{frameIndex, view.resourceViewSlot};
    (void)key.index(m_framesInFlight);
    if (view.cullingViewIndex != key.viewSlot) {
        throw std::invalid_argument("ScenePass: culling and resource views must agree");
    }
    const auto& fd = m_frameData.at(frameIndex);
    if (fd.drawCount == 0 || !fd.boundsBuffer || !fd.indirectIn ||
        !fd.indirectOutEarly || !fd.indirectOutLate || !fd.historyBuffer ||
        !m_hzbPass || !m_cullingPass) {
        throw std::logic_error("ScenePass: admitted culling requires prepared frame resources");
    }
    if (fd.viewDispatches[key.viewSlot].prepared) {
        throw std::logic_error("ScenePass: culling view was already declared for this frame");
    }
}

ScenePass::CullingDispatchPair ScenePass::buildCullingForView(
        std::uint32_t frameIndex, const FrameViewContext& view) const {
    validateCullingForView(frameIndex, view);
    const PresentationResourceKey key{frameIndex, view.resourceViewSlot};
    const auto& fd = m_frameData[frameIndex];

    CullingPass::CullingDispatchContext ctx{};
    ctx.drawCount = fd.drawCount;
    ctx.boundsBuffer = fd.boundsBuffer->handle();
    ctx.indirectBufferIn = fd.indirectIn->handle();
    ctx.indirectBufferOut = fd.indirectOutEarly->handle();
    ctx.historyBuffer = fd.historyBuffer->handle();
    ctx.hzbView = m_hzbPass->hzbView(frameIndex, key.viewSlot);
    ctx.hzbSampler = m_hzbPass->hzbSampler();
    ctx.view = view.view;
    ctx.proj = view.proj;
    ctx.outOffset = key.viewSlot * fd.capacity;
    ctx.cullMode = static_cast<std::uint32_t>(OpaqueDrawPhase::Early);
    ctx.historyBase = key.viewSlot * static_cast<std::uint32_t>(fd.capacity);
    ctx.hzbWidth = static_cast<float>(m_hzbPass->width());
    ctx.hzbHeight = static_cast<float>(m_hzbPass->height());
    if (view.frustumPlanesValid) {
        for (std::uint32_t i = 0; i < pbr::kNumFrustumClipPlanes; ++i) {
            ctx.clipPlanes[i] = view.frustumPlanes[i];
        }
        ctx.hasPrecomputedClipPlanes = true;
    }

    CullingDispatchPair candidates{};
    candidates[0] = ctx;
    ctx.indirectBufferOut = fd.indirectOutLate->handle();
    ctx.cullMode = static_cast<std::uint32_t>(OpaqueDrawPhase::Late);
    candidates[1] = ctx;
    return candidates;
}

void ScenePass::prepareCullingForView(
        PresentationResourceKey key, const CullingDispatchPair& candidates) {
    m_cullingPass->prepareDispatch(key, candidates[0]);
    m_cullingPass->prepareDispatch(key, candidates[1]);
    auto& dispatches = m_frameData[key.frameSlot].viewDispatches[key.viewSlot];
    dispatches.early = candidates[0];
    dispatches.late = candidates[1];
    dispatches.prepared = true;
}

void ScenePass::executeCullingForView(VkCommandBuffer cmd, PresentationResourceKey key, OpaqueDrawPhase phase) {
    (void)key.index(m_framesInFlight);
    const auto& dispatches = m_frameData[key.frameSlot].viewDispatches[key.viewSlot];
    if (!m_cullingPass || !dispatches.prepared ||
        (phase != OpaqueDrawPhase::Early && phase != OpaqueDrawPhase::Late)) {
        throw std::logic_error("ScenePass: culling dispatch was not admitted");
    }
    const auto& ctx = phase == OpaqueDrawPhase::Early ? dispatches.early : dispatches.late;
    m_cullingPass->execute(cmd, key, ctx);
}

void ScenePass::getCullingBufferAndOffset(std::uint32_t frameIndex, std::uint32_t viewIndex, OpaqueDrawPhase phase, VkBuffer& outIndirectBuffer, VkDeviceSize& outIndirectOffset) const {
    const auto& fd = m_frameData[frameIndex];
    outIndirectBuffer = (phase == OpaqueDrawPhase::Late) ? (fd.indirectOutLate ? fd.indirectOutLate->handle() : VK_NULL_HANDLE) : (fd.indirectOutEarly ? fd.indirectOutEarly->handle() : VK_NULL_HANDLE);
    outIndirectOffset = viewIndex * fd.capacity * sizeof(VkDrawIndexedIndirectCommand);
}

ScenePass::PassPreflight ScenePass::preflightPasses(
        const vk::FrameContext& fc, const FrameViewContext& view,
        const FrameRenderPlan& plan, std::span<const Drawable::Item> drawItems,
        const FrameDrawIndex& drawIndex, VkExtent2D renderExtent,
        VkOffset2D renderOffset) const {
    validateSceneDrawSubmission(drawItems, drawIndex, &plan);
    const auto& targets = view.sceneTargets;
    const PresentationResourceKey expectedKey{fc.frameIndex, view.resourceViewSlot};
    if (!view.names || m_directOutput ||
        !matchesSceneTargetGeneration(targets, expectedKey, renderExtent, renderOffset) ||
        !compositeSceneTargetsPresent(targets, expectedKey, plan) ||
        targets.temporalDepthHistoryMode != m_temporalDepthHistoryMode ||
        targets.translucentSamples != (m_singleSampleTranslucency ? VK_SAMPLE_COUNT_1_BIT : m_samples)) {
        throw std::logic_error("ScenePass: incompatible scene target snapshot");
    }
    if (temporalDepthHistoryEnabled(m_temporalDepthHistoryMode) &&
        (!plan.writeNormalGBuffer || !plan.writeVelocityBuffer)) {
        throw std::invalid_argument("ScenePass: temporal depth requires the constructed motion attachment recipe");
    }
    if (temporalDepthHistoryEnabled(m_temporalDepthHistoryMode) &&
        (plan.primaryKind != ProceduralPayload::Kind::None ||
         plan.proceduralPayload.descriptorSet != VK_NULL_HANDLE ||
         plan.proceduralPayload.sampledImage.valid() || plan.proceduralPayload.resourceOwner ||
         plan.environmentVolumePayload.descriptorSet != VK_NULL_HANDLE ||
         plan.environmentVolumePayload.sampledImage.valid() || plan.environmentVolumePayload.resourceOwner)) {
        throw std::invalid_argument("ScenePass: procedural and volume writers do not support temporal depth attachments");
    }
    if (view.resources.planarReflection != vk::kInvalidResourceID &&
        (view.translucentViewSet == VK_NULL_HANDLE || !plan.translucentEnabled ||
         !(plan.hasSurfaceOnlyPlanarConsumers ||
           (plan.refractionEnabled && plan.hasPlanarReflectionConsumers)))) {
        throw std::logic_error("ScenePass: planar reflection requires its admitted translucent view");
    }
    if (plan.hasGenericCullingDraws != drawIndex.hasGenericCulling()) {
        throw std::invalid_argument("ScenePass: culling plan disagrees with the draw index");
    }
    if (plan.refractionEnabled) {
        const OpaqueSceneCaptureRecording capture{
            targets.samples == VK_SAMPLE_COUNT_1_BIT ? targets.color.image : targets.colorResolve.image,
            targets.opaqueCopy.image, targets.extent, targets.opaqueCopyExtent,
            targets.opaqueCopyMipLevels, targets.opaqueCaptureMode};
        if (!capture.valid())
            throw std::invalid_argument("ScenePass: invalid opaque scene capture snapshot");
    }
    // Retained 4x scopes support HZB and the separately admitted optical
    // depth interval. The independent single-sample planar producer is also
    // supported when the translucent receiver uses the mixed 4x/1x recipe.
    const bool mixedPlanarReceiver = m_singleSampleTranslucency &&
        targets.translucentSamples == VK_SAMPLE_COUNT_1_BIT;
    if (targets.samples == VK_SAMPLE_COUNT_4_BIT &&
        ((plan.hasRefractionConsumers && !plan.refractionEnabled) ||
         ((plan.hasPlanarReflectionConsumers || plan.hasSurfaceOnlyPlanarConsumers) && !mixedPlanarReceiver) ||
         (plan.hasTranslucent && !plan.translucentEnabled) ||
         plan.primaryKind != ProceduralPayload::Kind::None ||
         plan.proceduralPayload.descriptorSet != VK_NULL_HANDLE ||
         plan.proceduralPayload.sampledImage.valid() || plan.proceduralPayload.resourceOwner ||
         plan.environmentVolumePayload.descriptorSet != VK_NULL_HANDLE ||
         plan.environmentVolumePayload.sampledImage.valid() || plan.environmentVolumePayload.resourceOwner ||
         m_optionalPassPlan.variableRateShading || m_optionalPassPlan.contactShadows ||
         (view.fog.effective != FogMode::Disabled && view.fog.strength > 0.0f))) {
        throw std::invalid_argument("ScenePass: unsupported 4x composite scene feature");
    }
    if (targets.samples == VK_SAMPLE_COUNT_4_BIT && plan.refractionEnabled) {
        if (!m_opaqueDepthIntervalPass || targets.opaqueDepthEncoding != OpaqueDepthEncoding::SampleInterval)
            throw std::invalid_argument("ScenePass: 4x refraction requires the optical depth interval owner");
        m_opaqueDepthIntervalPass->validateDispatch({fc.frameIndex, view.resourceViewSlot}, {
            targets.depth.image, targets.depth.view, targets.opaqueDepth.image, targets.opaqueDepth.view,
            targets.extent, view.targetGeneration});
    }
    if (plan.writeNormalGBuffer && plan.writeVelocityBuffer != m_velocityBufferRequired)
        throw std::invalid_argument("scene motion writes disagree with the construction-owned attachment recipe");
    if (m_optionalPassPlan.variableRateShading && !plan.writeVelocityBuffer)
        throw std::invalid_argument("VRS requires an admitted velocity attachment");
    const PresentationResourceKey resourceKey{fc.frameIndex, view.resourceViewSlot};
    (void)resourceKey.index(m_framesInFlight);
    PassPreflight result{};
    if (plan.hasGenericCullingDraws) {
        if (!m_hzbPass) {
            throw std::logic_error("ScenePass: admitted culling requires an HZB generation");
        }
        if (!targets.hzbDepth.valid() || m_hzbPass->width() != targets.extent.width ||
            m_hzbPass->height() != targets.extent.height ||
            m_frameData.at(fc.frameIndex).drawCount != drawIndex.genericCullingIndices().size()) {
            throw std::logic_error("ScenePass: culling requires the matching HZB depth and draw stream");
        }
        m_hzbPass->validateDispatch(resourceKey, targets.hzbDepth.view);
        result.cullingCandidates.emplace(buildCullingForView(fc.frameIndex, view));
        m_cullingPass->validateDispatch(resourceKey, (*result.cullingCandidates)[0]);
        m_cullingPass->validateDispatch(resourceKey, (*result.cullingCandidates)[1]);
    }
    const bool media = plan.primaryKind == ProceduralPayload::Kind::MistVolume ||
        plan.environmentVolumePayload.valid();
    if (media && (targets.samples != VK_SAMPLE_COUNT_1_BIT || view.targetGeneration == 0 ||
                  targets.depth.image == VK_NULL_HANDLE || targets.depth.view == VK_NULL_HANDLE))
        throw std::invalid_argument("media requires a generation-qualified single-sample opaque depth view");
    if (plan.primaryKind == ProceduralPayload::Kind::MistVolume &&
        (!plan.proceduralPayload.sampledImage.valid() || !plan.proceduralPayload.resourceOwner))
        throw std::invalid_argument("mist requires its exact sampled field and retained owner");
    if (view.fog.needsFroxel()) {
        const FogClusterDomain domain{view.zNear, view.zFar};
        if (!m_optionalPassPlan.clusteredVolumetricFog || !m_volumetricFogPass ||
            !m_volumetricFogPass->ready(resourceKey) || !domain.valid() ||
            view.viewSet == VK_NULL_HANDLE || view.targetGeneration == 0 ||
            view.renderSequence == 0 || !view.names || view.names->nameVolumetricFogAccum.empty()) {
            throw std::invalid_argument("ScenePass: incomplete froxel fog observation");
        }
    }
    result.meshReadsClusters = m_meshPass->consumesLightClusters() &&
        ((plan.hasOpaqueMeshDraws && drawIndex.opaqueMayReadClusters()) ||
         (plan.translucentEnabled && drawIndex.translucentMayReadClusters()));
    result.fogReadsClusters = view.fog.needsLightScattering();
    result.clusterActive = result.meshReadsClusters || result.fogReadsClusters;
    if (result.clusterActive) {
        if (!m_lightCullingPass->isActive())
            throw std::logic_error("ScenePass: cluster reader has no owned light culling generation");
        if (!pbr::makeClusterDepthMapping(view.zNear, view.zFar)) {
            throw std::invalid_argument("ScenePass: cluster depth mapping cannot represent view clip range");
        }
        m_lightCullingPass->validateDispatch(resourceKey, renderExtent);
    }
    return result;
}

FrameFogVolumeObservation ScenePass::registerPasses(vk::RenderGraph& graph, const vk::FrameContext& fc, const FrameViewContext& view, const FrameRenderPlan& plan, ShadowPass* shadowPass, PostProcessPipeline* postPipeline, std::span<const Drawable::Item> drawItems, const FrameDrawIndex& drawIndex, VkExtent2D renderExtent, VkOffset2D renderOffset) {
    const auto preflight = preflightPasses(
        fc, view, plan, drawItems, drawIndex, renderExtent, renderOffset);
    if (!postPipeline || !postPipeline->hdrPass())
        throw std::logic_error("ScenePass: composite targets require a post-process owner");
    if (postPipeline->hdrPass()->config().temporalDepthHistoryMode != m_temporalDepthHistoryMode)
        throw std::logic_error("ScenePass: HDR and mesh temporal attachment recipes differ");
    if (view.fog.needsLightScattering() && shadowPass && shadowPass->shadowedLightCount() > 0 &&
        (!plan.shadowsEnabled || shadowPass->atlasResourceId() == vk::kInvalidResourceID)) {
        throw std::logic_error("ScenePass: froxel shadow atlas is not published for this frame");
    }
    // Admit scene inputs once before the HDR owner publishes its graph targets;
    // the same preflight values then drive this eye's scene declarations.
    postPipeline->registerEyeTargets(graph, fc, view, plan);
    // RenderGraph records and executes synchronously inside Engine's frame
    // transaction. Engine deliberately keeps fc/view/plan and drawItems alive
    // through execute(), so callbacks borrow those frame facts instead of
    // copying matrices, the procedural payload, or the complete draw list into
    // every graph closure. Ownership remains with the frame coordinator.
    const std::uint32_t frameIndex = fc.frameIndex;
    const FrameViewContext* frameView = &view;
    const FrameRenderPlan* framePlan = &plan;
    const FrameDrawIndex* frameDrawIndex = &drawIndex;
    const PresentationResourceKey resourceKey{frameIndex, view.resourceViewSlot};
    FrameFogVolumeObservation fogObservation{};
    // =========================================================================
    // [EDUCATIONAL: Declarative Scene Render-Graph Stage Schedule]
    // -------------------------------------------------------------------------
    // Methodical Principle:
    //   `ScenePass::registerPasses()` translates the immutable generation
    //   policy (`m_optionalPassPlan`, `m_lightCullingPass->isActive()`) and the
    //   current frame's `FrameRenderPlan` (`plan`) into a strictly ordered DAG
    //   of Vulkan 1.3 `RenderGraph` stages:
    //     Stage 0: `LightCull`        (if `clusterActive`)
    //     Stage 1: `EarlyCull`        (if `plan.hasGenericCullingDraws`)
    //     Stage 2: `EarlyOpaqueScene` (always; fuses translucent when `!hasIntermediateScenePasses`)
    //     Stage 3: `ProceduralWorld`  (if `plan.proceduralPayload.descriptorSet != VK_NULL_HANDLE`)
    //     Stage 4: `HZBBuild`         (if `plan.hasGenericCullingDraws`)
    //     Stage 5: `VRSGenerate`      (if `m_optionalPassPlan.variableRateShading`)
    //     Stage 6: `SSCS`             (if `m_optionalPassPlan.contactShadows`)
    //     Stage 7: `VolumetricFog`    (if the resolved view needs a froxel volume)
    //     Stage 8: `LateCull`         (if `plan.hasGenericCullingDraws`)
    //     Stage 9: `LateOpaqueScene`  (if `plan.hasGenericCullingDraws`)
    //     Stage 10: `OpaqueSceneCopy` (if `plan.refractionEnabled`)
    //     Stage 11: `TranslucentScene`(if `plan.translucentEnabled && !fuseTranslucentIntoEarlyOpaque`)
    // =========================================================================
    std::array<vk::ResourceID, kMaxWaterReceiverSurfaces * 2> receiverInputs{};
    receiverInputs.fill(vk::kInvalidResourceID);
    for (std::size_t i = 0; i < plan.waterReceivers.size(); ++i) {
        const auto& receiver = plan.waterReceivers[i];
        if (!receiver.nx) continue;
        const auto vertices = receiver.vertices.binding();
        const auto indices = receiver.indices.binding();
        receiverInputs[i * 2] = graph.requireBufferBinding(receiver.vertexResourceName,
            vertices.buffer, vertices.offset, vertices.range);
        receiverInputs[i * 2 + 1] = graph.requireBufferBinding(receiver.indexResourceName,
            indices.buffer, indices.offset, indices.range);
    }
    const auto readWaterReceivers = [&receiverInputs](vk::RenderGraph::PassBuilder& pass) {
        for (auto resource : receiverInputs) {
            if (resource != vk::kInvalidResourceID)
                pass.readBuffer(resource,
                    VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                    VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        }
    };

    const bool meshReadsClusters = preflight.meshReadsClusters;
    const bool fogReadsClusters = preflight.fogReadsClusters;
    const bool clusterActive = preflight.clusterActive;
    // Engine declares all used views before graph execution. Camera-derived
    // constants and depth descriptors are sealed here, never in callbacks.
    if (clusterActive) {
        m_lightCullingPass->prepareDispatch(resourceKey, view.view, view.proj, renderExtent,
                                           view.zNear, view.zFar);
    }
    if (plan.hasGenericCullingDraws) {
        // Engine declares all eyes before graph execution. Populate every
        // frame/view/phase set now; callbacks never mutate bound descriptors.
        const auto& hzbName = view.sceneTargets.samples == VK_SAMPLE_COUNT_4_BIT
            ? view.names->nameHZBDepth : view.names->nameDepth;
        (void)graph.requireImageBinding(hzbName, view.sceneTargets.hzbDepth.image,
                                        VK_IMAGE_ASPECT_DEPTH_BIT);
        m_hzbPass->prepareDispatch(resourceKey, view.sceneTargets.hzbDepth.view);
        prepareCullingForView(resourceKey, *preflight.cullingCandidates);
    }
    if (view.sceneTargets.samples == VK_SAMPLE_COUNT_4_BIT && plan.refractionEnabled) {
        (void)graph.requireImageBinding(view.names->nameDepth, view.sceneTargets.depth.image,
                                        VK_IMAGE_ASPECT_DEPTH_BIT);
        (void)graph.requireImageBinding(view.names->nameOpaqueDepth, view.sceneTargets.opaqueDepth.image,
                                        VK_IMAGE_ASPECT_COLOR_BIT);
        m_opaqueDepthIntervalPass->prepareDispatch(resourceKey, {
            view.sceneTargets.depth.image, view.sceneTargets.depth.view,
            view.sceneTargets.opaqueDepth.image, view.sceneTargets.opaqueDepth.view,
            view.sceneTargets.extent, view.targetGeneration});
    }
    // 0. LIGHT CULL
    // Outputs belong to this exact retired frame slot and view. Rebind their
    // physical identities each graph epoch; input lights stay shared per slot.
    vk::ResourceID clusterGrid = vk::kInvalidResourceID;
    vk::ResourceID clusterIndices = vk::kInvalidResourceID;
    if (clusterActive) {
        clusterGrid = graph.registerBuffer(
            view.names->nameClusterGrid, m_lightCullingPass->clusterGridBuffer(resourceKey));
        clusterIndices = graph.registerBuffer(
            view.names->nameClusterIndices, m_lightCullingPass->clusterIndicesBuffer(resourceKey));
        graph.addPass(view.names->nameLightCull)
            .writeBuffer(clusterGrid, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                         VK_ACCESS_2_SHADER_WRITE_BIT)
            .writeBuffer(clusterIndices,
                         VK_PIPELINE_STAGE_2_CLEAR_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                         VK_ACCESS_2_TRANSFER_WRITE_BIT | VK_ACCESS_2_SHADER_READ_BIT |
                             VK_ACCESS_2_SHADER_WRITE_BIT)
            .execute([this, resourceKey](VkCommandBuffer cmd) {
                this->m_lightCullingPass->execute(cmd, resourceKey);
            }).build();
    }

    // 1. EARLY CULL
    // Transparent-only, empty, and external-indirect-only scenes still run
    // EarlyOpaqueScene below to establish deterministic clear values, but do
    // not own CPU-authored indirect-culling work.
    if (plan.hasGenericCullingDraws) {
        graph.addPass(view.names->nameEarlyCull)
            .execute([this, resourceKey](VkCommandBuffer cmd) {
                this->executeCullingForView(cmd, resourceKey, OpaqueDrawPhase::Early);
                vk::cmdGlobalMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT,
                                           VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT, VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT);
            }).build();
    }

    // =========================================================================
    // [EDUCATIONAL: Single-Pass Fused Opaque + Translucent TBDR Optimization]
    // -------------------------------------------------------------------------
    // Methodical Principle:
    //   When no intermediate compute or transfer pass (`HZBBuild`, `LateCull`,
    //   `LateOpaqueScene`, `ProceduralWorld`, `VRSGenerate`, `SSCS`,
    //   `VolumetricFog`, or `OpaqueSceneCopy` for refraction) needs to sample
    //   the opaque depth or color buffer before translucent blending begins,
    //   closing `EarlyOpaqueScene` (`vkCmdEndRendering`) and immediately
    //   reopening `TranslucentScene` (`vkCmdBeginRendering` with `LOAD_OP_LOAD`)
    //   forces an unnecessary tile-memory (GMEM -> DRAM -> GMEM) round-trip on
    //   mobile/XR TBDR GPUs (such as Meta Quest 3's Adreno 740).
    //
    //   Under `fuseTranslucentIntoEarlyOpaque`, both `playbackOpaqueMainPass`
    //   and `playbackTranslucentMainPass` execute sequentially inside a single
    //   `vkCmdBeginRendering` / `vkCmdEndRendering` scope (`LOAD_OP_CLEAR` ->
    //   Opaque -> Skybox -> Depth-Sorted Translucent -> `STORE_OP_STORE`),
    //   keeping color and depth tiles 100% resident in on-chip SRAM.
    // =========================================================================
    const bool hasIntermediateScenePasses =
        plan.hasGenericCullingDraws ||
        plan.proceduralPayload.descriptorSet != VK_NULL_HANDLE ||
        plan.environmentVolumePayload.valid() ||
        m_optionalPassPlan.variableRateShading ||
        m_optionalPassPlan.contactShadows ||
        view.fog.needsFroxel() ||
        plan.refractionEnabled;
    const bool fuseTranslucentIntoEarlyOpaque =
        plan.translucentEnabled && !hasIntermediateScenePasses && !m_singleSampleTranslucency;

    // 2. EARLY DRAW (Opaque, or Consolidated Opaque + Translucent)
    {
        auto earlyPass = graph.addPass(view.names->nameEarlyOpaqueScene);
        readWaterReceivers(earlyPass);
        if (fuseTranslucentIntoEarlyOpaque &&
            view.resources.planarReflection != vk::kInvalidResourceID) {
            earlyPass.read(view.resources.planarReflection,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
        }
        if (meshReadsClusters) {
            // The graph accumulates read-after-read scopes without a new barrier.
            // Its first write-to-read boundary must make cluster writes visible to
            // EVERY admitted shader reader, including later compute fog injection.
            const VkPipelineStageFlags2 clusterReaders = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                (fogReadsClusters ? VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT : 0);
            earlyPass
                .readBuffer(clusterGrid, clusterReaders, VK_ACCESS_2_SHADER_READ_BIT)
                .readBuffer(clusterIndices, clusterReaders, VK_ACCESS_2_SHADER_READ_BIT);
        }
        const VkAccessFlags2 hdrColorAccess = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT |
            (fuseTranslucentIntoEarlyOpaque ? VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT : 0);
        earlyPass.write(view.names->nameDepth, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
            VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT,
            VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT,
            VK_IMAGE_ASPECT_DEPTH_BIT);
        const bool multisampled = view.sceneTargets.samples == VK_SAMPLE_COUNT_4_BIT;
        if (multisampled) {
            earlyPass.write(view.names->nameHDRRaster, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, hdrColorAccess,
                VK_IMAGE_ASPECT_COLOR_BIT);
            if (plan.hasGenericCullingDraws) {
                earlyPass.write(view.names->nameHZBDepth, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                    VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT,
                    VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_IMAGE_ASPECT_DEPTH_BIT);
            }
            if (m_singleSampleTranslucency && plan.translucentEnabled && !plan.hasGenericCullingDraws)
                earlyPass.write(view.names->nameTranslucentDepth, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                    VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT,
                    VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_IMAGE_ASPECT_DEPTH_BIT);
        }
        if (!multisampled || !plan.hasGenericCullingDraws) {
            earlyPass.write(view.names->nameHDRTarget, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                multisampled ? VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT : hdrColorAccess,
                VK_IMAGE_ASPECT_COLOR_BIT);
        }
        if (plan.writeNormalGBuffer) {
            earlyPass.write(view.names->nameNormal, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
            // Velocity is the G-buffer's third attachment (mesh.frag location 2).
            // Declare it when the admitted temporal consumer needs motion.
            if (plan.writeVelocityBuffer)
                earlyPass.write(view.names->nameVelocity, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
            if (separateTemporalExpectedDepth(m_temporalDepthHistoryMode))
                earlyPass.write(view.names->nameExpectedPreviousDepth, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                    VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                    VK_IMAGE_ASPECT_COLOR_BIT);
        }
        earlyPass.execute([this, frameIndex, frameView, drawItems, frameDrawIndex, framePlan, renderExtent, renderOffset, fuseTranslucentIntoEarlyOpaque](VkCommandBuffer cmd) {
            this->recordOpaqueScene(
                cmd, frameIndex, *frameView, drawItems, *frameDrawIndex, *framePlan,
                OpaqueDrawPhase::Early, renderExtent, renderOffset,
                fuseTranslucentIntoEarlyOpaque);
        }).build();
    }

    // Later rendering scopes LOAD and STORE the color attachments. The graph
    // barrier must make prior stores visible to the attachment LOAD as well as
    // order the next writes, including attachments with masked shader writes.
    constexpr VkAccessFlags2 loadedColorAccess =
        VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;

    // 2.5 PROCEDURAL WORLD PASS
    // A payload owns descriptor set 1; the pass's temporal history owns set
    // 2. Running it without a payload bound the temporal set in slot 1 and
    // omitted slot 2 entirely, yielding an invalid descriptor layout and a
    // catastrophic live GPU stall even for ordinary mesh-only scenes.
    if (plan.primaryKind == ProceduralPayload::Kind::Geometry) {
        ensureProceduralWorldPass();
        m_proceduralWorldPass->prepareGeometry();
        auto* owner = m_proceduralWorldPass.get();
        const auto* geometryDraw = &owner->prepareGeometryDraw(
            fc, view, plan, *postPipeline, renderExtent, renderOffset);
        (void)graph.requireImageBinding(view.names->nameHDRTarget,
            geometryDraw->hdrTarget.image, VK_IMAGE_ASPECT_COLOR_BIT);
        (void)graph.requireImageBinding(view.names->nameDepth,
            geometryDraw->depthTarget.image, VK_IMAGE_ASPECT_DEPTH_BIT);
        if (geometryDraw->writeNormalGBuffer)
            (void)graph.requireImageBinding(view.names->nameNormal,
                geometryDraw->normalTarget.image, VK_IMAGE_ASPECT_COLOR_BIT);
        if (geometryDraw->writeVelocityBuffer)
            (void)graph.requireImageBinding(view.names->nameVelocity,
                geometryDraw->velocityTarget.image, VK_IMAGE_ASPECT_COLOR_BIT);
        auto procPass = graph.addPass(view.names->nameProceduralWorld);
        if (plan.proceduralPayload.sampledImage.valid()) {
            const auto& sampled = plan.proceduralPayload.sampledImage;
            const auto field = graph.requireImageBinding(sampled.graphResourceName,
                sampled.image, sampled.aspectMask);
            procPass.read(field, sampled.sampledLayout,
                sampled.sampledStageMask | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                sampled.sampledAccessMask | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, sampled.aspectMask);
        }
        procPass
            .write(view.names->nameDepth, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT, VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT, VK_IMAGE_ASPECT_DEPTH_BIT)
            .write(view.names->nameHDRTarget, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, loadedColorAccess, VK_IMAGE_ASPECT_COLOR_BIT);
        
        if (plan.writeNormalGBuffer) {
            procPass.write(view.names->nameNormal, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, loadedColorAccess, VK_IMAGE_ASPECT_COLOR_BIT);
            if (plan.writeVelocityBuffer)
                procPass.write(view.names->nameVelocity, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, loadedColorAccess, VK_IMAGE_ASPECT_COLOR_BIT);
        }
        
        procPass.execute([owner, geometryDraw](VkCommandBuffer cmd) {
            owner->execute(cmd, *geometryDraw);
        }).build();
    }

    // 3. HZB BUILD
    // The pyramid exists solely to refine LateCull. Avoid its layout transition
    // and compute dispatch when no opaque indirect draw can consume it.
    if (plan.hasGenericCullingDraws) {
        graph.addPass(view.names->nameHZBBuild)
            .read(view.sceneTargets.samples == VK_SAMPLE_COUNT_4_BIT ? view.names->nameHZBDepth : view.names->nameDepth,
                  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                  VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_IMAGE_ASPECT_DEPTH_BIT)
            .execute([this, resourceKey](VkCommandBuffer cmd) {
                // The graph transitions the exact prepared early-depth observation
                // before the pyramid samples it.
                this->m_hzbPass->execute(cmd, resourceKey);
            }).build();
    }

    // 3.4. VRS (Variable Rate Shading Generation) — P1 sentinel discipline:
    // register the rate-image compute pass only when the feature is enabled.
    // When off, ViewOrchestrator binds the 1×1 rate stub, so the rasterizer
    // shades at full 1×1 everywhere and this dispatch costs nothing.
    if (m_optionalPassPlan.variableRateShading && m_vrsPass) {
        const VkImageView hdrView =
            view.sceneTargets.color.view;
        const VkImageView velocityView =
            view.sceneTargets.velocity.view;
        if (hdrView != VK_NULL_HANDLE && velocityView != VK_NULL_HANDLE) {
            m_vrsPass->prepareDispatch(resourceKey, hdrView, velocityView);
            graph.addPass(view.names->nameVRSGenerate)
                .read(view.names->nameHDRTarget, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                      VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT,
                      VK_IMAGE_ASPECT_COLOR_BIT)
                .read(view.names->nameVelocity, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                      VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT,
                      VK_IMAGE_ASPECT_COLOR_BIT)
                .execute([this, resourceKey](VkCommandBuffer cmd) {
                    this->m_vrsPass->execute(cmd, resourceKey);
                }).build();
        }
    }

    // 3.5. SSCS (Screen Space Contact Shadows) — P1 sentinel discipline: skip
    // registration entirely when disabled. ViewOrchestrator then binds the
    // shadow-atlas stub at binding 12 (mask ≈ 1.0), so mesh.frag's
    // `min(sscs, cascade)` contributes no contact darkening and never samples
    // a stale mask image.
    if (m_optionalPassPlan.contactShadows && m_sscsPass && view.sceneTargets.depth.view != VK_NULL_HANDLE) {
        m_sscsPass->prepareDispatch(resourceKey, view.sceneTargets.depth.view);
        graph.addPass(view.names->nameSSCS)
            .read(view.names->nameDepth, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT, VK_IMAGE_ASPECT_DEPTH_BIT)
            .execute([this, resourceKey, viewSet = view.viewSet](VkCommandBuffer cmd) {
                this->m_sscsPass->execute(cmd, resourceKey, viewSet);
            }).build();
    }

    // Publish the view-qualified volume only when post will observe it.
    if (view.fog.needsFroxel()) {
        const VkImage fogImage = m_volumetricFogPass->getFogTargetImage(resourceKey);
        const auto fogResource = graph.registerImage(view.names->nameVolumetricFogAccum,
            fogImage, VK_IMAGE_ASPECT_COLOR_BIT,
            {VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
             VK_IMAGE_ASPECT_COLOR_BIT});
        auto fogPass = graph.addPass(view.names->nameVolumetricFog);
        fogPass.write(fogResource, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                      VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
        if (view.fog.needsLightScattering()) {
            fogPass.readBuffer(clusterGrid, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT)
                   .readBuffer(clusterIndices, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT);
        }
        if (view.fog.needsLightScattering() && shadowPass && shadowPass->shadowedLightCount() > 0) {
            fogPass.read(shadowPass->atlasResourceId(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                         VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                         VK_IMAGE_ASPECT_DEPTH_BIT);
        }
        const FogClusterDomain domain{view.zNear, view.zFar};
        fogPass.execute([this, resourceKey, viewSet = view.viewSet, domain](VkCommandBuffer cmd) {
            this->m_volumetricFogPass->execute(cmd, resourceKey, viewSet, domain);
        }).build();
        fogObservation = {{frameIndex, view.resourceViewSlot, view.targetGeneration, view.renderSequence},
                          fogResource, fogImage, m_volumetricFogPass->getFogTargetView(resourceKey),
                          m_volumetricFogPass->sampler()};
    }

    // 5. LATE CULL
    if (plan.hasGenericCullingDraws) {
        graph.addPass(view.names->nameLateCull)
            .execute([this, resourceKey](VkCommandBuffer cmd) {
                this->executeCullingForView(cmd, resourceKey, OpaqueDrawPhase::Late);
                vk::cmdGlobalMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT,
                                           VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT, VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT);
            }).build();
    }

    // 5. LATE DRAW
    // LateOpaqueScene exists only for the generic HZB-culling stream. Direct,
    // external and bounds-unknown opaque work was already drawn exactly once in
    // EarlyOpaqueScene and must never be replayed merely because the frame owns
    // other cullable geometry.
    if (plan.hasGenericCullingDraws) {
        auto latePass = graph.addPass(view.names->nameLateOpaqueScene);
        readWaterReceivers(latePass);
        if (meshReadsClusters) {
            latePass
                .readBuffer(clusterGrid, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT)
                .readBuffer(clusterIndices, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT);
        }
        const auto& lateColor = view.sceneTargets.samples == VK_SAMPLE_COUNT_4_BIT
            ? view.names->nameHDRRaster : view.names->nameHDRTarget;
        latePass
            .write(view.names->nameDepth, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT,
                VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                VK_IMAGE_ASPECT_DEPTH_BIT)
            .write(lateColor, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, loadedColorAccess, VK_IMAGE_ASPECT_COLOR_BIT);
        if (view.sceneTargets.samples == VK_SAMPLE_COUNT_4_BIT &&
            (!plan.translucentEnabled || plan.refractionEnabled || m_singleSampleTranslucency)) {
            latePass.write(view.names->nameHDRTarget, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                VK_IMAGE_ASPECT_COLOR_BIT);
        }
        if (m_singleSampleTranslucency && plan.translucentEnabled)
            latePass.write(view.names->nameTranslucentDepth, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT,
                VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_IMAGE_ASPECT_DEPTH_BIT);
        if (plan.writeNormalGBuffer) {
            latePass.write(view.names->nameNormal, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, loadedColorAccess, VK_IMAGE_ASPECT_COLOR_BIT);
            if (plan.writeVelocityBuffer)
                latePass.write(view.names->nameVelocity, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, loadedColorAccess, VK_IMAGE_ASPECT_COLOR_BIT);
            if (separateTemporalExpectedDepth(m_temporalDepthHistoryMode))
                latePass.write(view.names->nameExpectedPreviousDepth, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                    VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, loadedColorAccess, VK_IMAGE_ASPECT_COLOR_BIT);
        }
        latePass.execute([this, frameIndex, frameView, drawItems, frameDrawIndex, framePlan, renderExtent, renderOffset](VkCommandBuffer cmd) {
            this->recordOpaqueScene(
                cmd, frameIndex, *frameView, drawItems, *frameDrawIndex, *framePlan,
                OpaqueDrawPhase::Late, renderExtent, renderOffset);
        }).build();
    }

    // Both media lanes see completed opaque depth, including procedural
    // geometry and late HZB survivors. Their color-only scopes precede the
    // refraction snapshot and all separate translucent draws.
    const bool mist = plan.primaryKind == ProceduralPayload::Kind::MistVolume;
    const bool environment = plan.environmentVolumePayload.valid();
    if (mist || environment) {
        if (!postPipeline || !postPipeline->hdrPass())
            throw std::logic_error("media requires the composite HDR/depth owner");
        ensureProceduralWorldPass();
        auto* hdr = postPipeline->hdrPass();
        const auto& depthTarget = hdr->depthTarget(frameIndex, view.resourceViewSlot);
        if (depthTarget.image != view.sceneTargets.depth.image ||
            depthTarget.view != view.sceneTargets.depth.view)
            throw std::invalid_argument("media depth owner differs from the frozen scene view");
        const auto depth = m_proceduralWorldPass->prepareMediaDepth(
            frameIndex, view.resourceViewSlot, view.targetGeneration,
            depthTarget.image, depthTarget.view, hdr->depthSampler(), depthTarget.extent);
        const auto depthResource = graph.requireImageBinding(view.names->nameDepth,
            depth.image, VK_IMAGE_ASPECT_DEPTH_BIT);
        const auto registerMedia = [&](ProceduralWorldPass::MediaKind kind,
                VkDescriptorSet producerSet, const NativeSampledImageView& sampled,
                const std::string& name) {
            if (!sampled.valid() || sampled.aspectMask != VK_IMAGE_ASPECT_COLOR_BIT ||
                (sampled.sampledLayout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL &&
                 sampled.sampledLayout != VK_IMAGE_LAYOUT_GENERAL))
                throw std::invalid_argument("media requires its exact readable color-field identity");
            const auto field = graph.requireImageBinding(sampled.graphResourceName,
                sampled.image, sampled.aspectMask);
            const ProceduralWorldPass::PreparedMediaDraw draw{
                .kind = kind, .viewSet = view.viewSet, .producerSet = producerSet,
                .depth = depth, .hdrTarget = view.sceneTargets.color.view,
                .extent = renderExtent, .offset = renderOffset,
            };
            if (!draw.valid()) throw std::invalid_argument("invalid prepared media view");
            auto* owner = m_proceduralWorldPass.get();
            graph.addPass(name)
                .read(field, sampled.sampledLayout,
                    sampled.sampledStageMask | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                    sampled.sampledAccessMask | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                    sampled.aspectMask)
                .read(depthResource, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                    VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_IMAGE_ASPECT_DEPTH_BIT)
                .write(view.names->nameHDRTarget, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                    VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                    VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                    VK_IMAGE_ASPECT_COLOR_BIT)
                .execute([owner, draw](VkCommandBuffer cmd) {
                    owner->executeMedia(cmd, draw);
                }).build();
        };
        if (mist) registerMedia(ProceduralWorldPass::MediaKind::Mist,
            plan.proceduralPayload.descriptorSet, plan.proceduralPayload.sampledImage,
            view.names->nameMistVolume);
        if (environment) registerMedia(ProceduralWorldPass::MediaKind::Environment,
            plan.environmentVolumePayload.descriptorSet, plan.environmentVolumePayload.sampledImage,
            view.names->nameEnvironmentVolume);
    }

    // The interval samples completed opaque raster depth. HZB's earlier MAX
    // resolve remains a separate culling observation.
    if (view.sceneTargets.samples == VK_SAMPLE_COUNT_4_BIT && plan.refractionEnabled) {
        auto* interval = m_opaqueDepthIntervalPass.get();
        graph.addPass(view.names->nameOpaqueDepthInterval)
            .read(view.names->nameDepth, VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL,
                  VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                  VK_IMAGE_ASPECT_DEPTH_BIT)
            .write(view.names->nameOpaqueDepth, VK_IMAGE_LAYOUT_GENERAL,
                   VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                   VK_IMAGE_ASPECT_COLOR_BIT)
            .execute([interval, resourceKey](VkCommandBuffer cmd) { interval->execute(cmd, resourceKey); })
            .build();
    }

    // Refraction samples the opaque scene, never the in-progress blend target.
    // Copy after both opaque phases and before the translucent phase so the
    // graph owns the transfer-write -> fragment-sample dependency instead of
    // exposing an allocated but uninitialized descriptor image.
    if (plan.refractionEnabled) {
        const auto& targets = view.sceneTargets;
        const OpaqueSceneCaptureRecording capture{
            targets.samples == VK_SAMPLE_COUNT_1_BIT ? targets.color.image : targets.colorResolve.image,
            targets.opaqueCopy.image, targets.extent, targets.opaqueCopyExtent,
            targets.opaqueCopyMipLevels, targets.opaqueCaptureMode};
        graph.addPass(view.names->nameOpaqueSceneCopy)
            .read(view.names->nameHDRTarget, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                  VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
                  VK_IMAGE_ASPECT_COLOR_BIT)
            .write(view.names->nameOpaqueCopy, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                   VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                   VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT,
                   VK_IMAGE_ASPECT_COLOR_BIT)
            .execute([capture](VkCommandBuffer cmd) {
                recordOpaqueSceneCapture(cmd, capture);
            }).build();
    }

    // 5.5. TRANSLUCENT DRAW — depth-tested (no write), blended on top of the
    // fully-resolved opaque scene. Registered as a separate RenderGraph pass
    // ONLY when an intermediate pass separated it from EarlyOpaqueScene; when
    // `fuseTranslucentIntoEarlyOpaque` is true, translucent draws have already
    // been recorded inside `EarlyOpaqueScene`'s dynamic rendering scope.
    if (plan.translucentEnabled) {
        if (!fuseTranslucentIntoEarlyOpaque) {
            auto translucentPass = graph.addPass(view.names->nameTranslucentScene);
            readWaterReceivers(translucentPass);
            if (view.resources.planarReflection != vk::kInvalidResourceID) {
                translucentPass.read(view.resources.planarReflection,
                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                    VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
            }
            if (meshReadsClusters) {
                translucentPass
                    .readBuffer(clusterGrid, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT)
                    .readBuffer(clusterIndices, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT);
            }
            translucentPass
                .read(m_singleSampleTranslucency ? view.names->nameTranslucentDepth : view.names->nameDepth, VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL,
                    VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                        (plan.refractionEnabled && view.sceneTargets.samples == VK_SAMPLE_COUNT_1_BIT
                            ? VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT : 0),
                    VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                        (plan.refractionEnabled && view.sceneTargets.samples == VK_SAMPLE_COUNT_1_BIT
                            ? VK_ACCESS_2_SHADER_SAMPLED_READ_BIT : 0),
                    VK_IMAGE_ASPECT_DEPTH_BIT);
            const auto& translucentColor = view.sceneTargets.samples == VK_SAMPLE_COUNT_4_BIT && !m_singleSampleTranslucency
                ? view.names->nameHDRRaster : view.names->nameHDRTarget;
            translucentPass
                .write(translucentColor, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                    VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                    VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                    VK_IMAGE_ASPECT_COLOR_BIT);
            if (view.sceneTargets.samples == VK_SAMPLE_COUNT_4_BIT && !m_singleSampleTranslucency) {
                translucentPass.write(view.names->nameHDRTarget, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                    VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                    VK_IMAGE_ASPECT_COLOR_BIT);
            }
            // The refraction descriptor is sampled by mesh.frag during this pass.
            // Declare it here so RenderGraph transitions the just-copied opaque
            // image from TRANSFER_DST to SHADER_READ_ONLY before fragment work.
            // Without this dependency the descriptor's declared layout and the
            // image's tracked layout could diverge even though the copy succeeded.
            if (plan.refractionEnabled) {
                translucentPass.read(view.names->nameOpaqueCopy,
                                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                     VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                                     VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                                     VK_IMAGE_ASPECT_COLOR_BIT);
                if (view.sceneTargets.samples == VK_SAMPLE_COUNT_4_BIT)
                    translucentPass.read(view.names->nameOpaqueDepth, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                         VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                                         VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
            }
            if (plan.writeNormalGBuffer) {
                // Translucent pipelines still declare this attachment for dynamic-
                // rendering format compatibility, but mask its color writes
                // (MeshPass::makeMeshPipelineCreateInfo's maskAdditionalAttachmentsForBlend) —
                // blended surfaces must never corrupt the opaque-authored normal G-buffer.
                translucentPass.write(view.names->nameNormal, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, loadedColorAccess, VK_IMAGE_ASPECT_COLOR_BIT);
                // Same as nameNormal: the translucent pipeline declares the velocity
                // attachment for format compatibility but masks its writes, so it can't
                // corrupt the opaque-authored motion vectors.
                if (plan.writeVelocityBuffer)
                    translucentPass.write(view.names->nameVelocity, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, loadedColorAccess, VK_IMAGE_ASPECT_COLOR_BIT);
                if (separateTemporalExpectedDepth(m_temporalDepthHistoryMode))
                    translucentPass.write(view.names->nameExpectedPreviousDepth, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, loadedColorAccess, VK_IMAGE_ASPECT_COLOR_BIT);
            }
            translucentPass.execute([this, frameIndex, frameView, drawItems, frameDrawIndex, framePlan, renderExtent, renderOffset](VkCommandBuffer cmd) {
                this->recordTranslucentScene(
                    cmd, frameIndex, *frameView, drawItems, *frameDrawIndex, *framePlan,
                    renderExtent, renderOffset);
            }).build();
        }
    }

    return fogObservation;
}

void ScenePass::recordScenePassImpl(
    VkCommandBuffer cmd, std::uint32_t frameIndex, const FrameViewContext& view,
    std::span<const Drawable::Item> items, const FrameDrawIndex& drawIndex,
    const FrameRenderPlan& plan, bool isTranslucent, OpaqueDrawPhase phase,
    VkExtent2D renderExtent,
    VkOffset2D renderOffset, bool fuseTranslucent) {
    MeshPass* meshPass = m_meshPass;
    if (!meshPass) return;

    // Every scene sub-pass (EarlyOpaqueScene, LateOpaqueScene, TranslucentScene)
    // draws into the *same* HDR/normal/depth targets across the same frame —
    // dynamic rendering has no persistent render-pass object to hold them
    // open, so each one opens its own vkCmdBeginRendering/EndRendering scope
    // here. Only the very first EarlyOpaqueScene may clear; every later
    // scene pass must LOAD so it accumulates instead of erasing what came
    // before it.
    const bool isFirstSceneWrite = !isTranslucent && phase == OpaqueDrawPhase::Early;
    const bool mixedTranslucency = view.sceneTargets.samples == VK_SAMPLE_COUNT_4_BIT &&
        view.sceneTargets.translucentSamples == VK_SAMPLE_COUNT_1_BIT;
    const VkAttachmentLoadOp loadOp = isFirstSceneWrite ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;

    // EDUCATIONAL: Vulkan Dynamic Rendering (VK_KHR_dynamic_rendering)
    // By eschewing static VkRenderPass and VkFramebuffer objects, we gain extreme 
    // flexibility in adding/removing attachments (like velocity/normal buffers) on the fly.
    // However, the bound pipeline's `colorAttachmentCount` MUST exactly match the number 
    // of attachments provided to `vkCmdBeginRendering`! If the shader writes to 3 targets 
    // (location 0, 1, 2), we must supply 3 targets, otherwise the draw is spec-invalid.
    //
    // The separate-depth recipe adds expected previous depth at location 3.
    VkRenderingAttachmentInfo colorAtts[4]{};
    colorAtts[0].sType             = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    colorAtts[0].imageView         = isTranslucent && mixedTranslucency
        ? view.sceneTargets.colorResolve.view : view.sceneTargets.color.view;
    colorAtts[0].imageLayout       = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    colorAtts[0].loadOp            = loadOp;
    colorAtts[0].storeOp           = VK_ATTACHMENT_STORE_OP_STORE;
    const bool multisampled = view.sceneTargets.samples == VK_SAMPLE_COUNT_4_BIT;
    const bool finalSceneScope = (isTranslucent && !mixedTranslucency) ||
        (phase == OpaqueDrawPhase::Early && !plan.hasGenericCullingDraws &&
         (fuseTranslucent || !plan.translucentEnabled)) ||
        (phase == OpaqueDrawPhase::Late && !plan.translucentEnabled);
    const bool opaqueObservation = !isTranslucent && (plan.refractionEnabled ||
        (mixedTranslucency && plan.translucentEnabled)) &&
        ((phase == OpaqueDrawPhase::Early && !plan.hasGenericCullingDraws) ||
         (phase == OpaqueDrawPhase::Late && plan.hasGenericCullingDraws));
    if (multisampled && (finalSceneScope || opaqueObservation)) {
        colorAtts[0].resolveMode = VK_RESOLVE_MODE_AVERAGE_BIT;
        colorAtts[0].resolveImageView = view.sceneTargets.colorResolve.view;
        colorAtts[0].resolveImageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        if (finalSceneScope || (mixedTranslucency && opaqueObservation))
            colorAtts[0].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    }
    colorAtts[0].clearValue.color  = {{0.0f, 0.0f, 0.0f, 0.0f}};

    std::uint32_t colorCount = 1;
    if (plan.writeNormalGBuffer) {
        colorAtts[1].sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        colorAtts[1].imageView   = view.sceneTargets.normal.view;
        colorAtts[1].imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        colorAtts[1].loadOp      = loadOp;
        colorAtts[1].storeOp     = VK_ATTACHMENT_STORE_OP_STORE;

        colorCount = 2;
    }
    if (plan.writeVelocityBuffer) {
        colorAtts[2].sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        colorAtts[2].imageView   = view.sceneTargets.velocity.view;
        colorAtts[2].imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        colorAtts[2].loadOp      = loadOp;
        colorAtts[2].storeOp     = VK_ATTACHMENT_STORE_OP_STORE;
        colorAtts[2].clearValue.color = {{0.0f, 0.0f, 0.0f, 0.0f}};
        colorCount = 3;
    }
    if (separateTemporalExpectedDepth(m_temporalDepthHistoryMode)) {
        colorAtts[3].sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        colorAtts[3].imageView = view.sceneTargets.expectedPreviousDepth.view;
        colorAtts[3].imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        colorAtts[3].loadOp = loadOp;
        colorAtts[3].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        colorAtts[3].clearValue.color = {{kTemporalInvalidExpectedDepth, 0.0f, 0.0f, 0.0f}};
        colorCount = 4;
    }

    // Preserve raster depth across the later scene scopes and consumers.
    const bool hasIntermediateDepthConsumers =
        plan.hasGenericCullingDraws ||
        plan.proceduralPayload.descriptorSet != VK_NULL_HANDLE ||
        plan.environmentVolumePayload.valid() ||
        m_optionalPassPlan.variableRateShading ||
        m_optionalPassPlan.contactShadows ||
        plan.refractionEnabled;
    const bool hasLaterSceneDepthLoad =
        !isTranslucent &&
        ((phase == OpaqueDrawPhase::Early && plan.hasGenericCullingDraws) ||
         (plan.translucentEnabled && !fuseTranslucent && !mixedTranslucency) ||
         (mixedTranslucency && plan.refractionEnabled));
    const bool retainDepthAfterPass = hasLaterSceneDepthLoad ||
        (!multisampled && (hasIntermediateDepthConsumers || view.sceneTargets.postReadsDepth));

    VkRenderingAttachmentInfo depthAtt{};
    depthAtt.sType                     = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    depthAtt.imageView                 = isTranslucent && mixedTranslucency
        ? view.sceneTargets.translucentDepth.view : view.sceneTargets.depth.view;
    depthAtt.imageLayout               = isTranslucent
        ? VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
    depthAtt.loadOp                    = loadOp;
    depthAtt.storeOp                   = retainDepthAfterPass
        ? VK_ATTACHMENT_STORE_OP_STORE
        : VK_ATTACHMENT_STORE_OP_DONT_CARE;
    depthAtt.clearValue.depthStencil   = {1.0f, 0};
    if (multisampled && isFirstSceneWrite && plan.hasGenericCullingDraws) {
        depthAtt.resolveMode = VK_RESOLVE_MODE_MAX_BIT;
        depthAtt.resolveImageView = view.sceneTargets.hzbDepth.view;
        depthAtt.resolveImageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
    } else if (multisampled && mixedTranslucency && opaqueObservation && plan.translucentEnabled) {
        depthAtt.resolveMode = VK_RESOLVE_MODE_MIN_BIT;
        depthAtt.resolveImageView = view.sceneTargets.translucentDepth.view;
        depthAtt.resolveImageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
    }

    VkRenderingInfo ri{};
    ri.sType                = VK_STRUCTURE_TYPE_RENDERING_INFO;
    ri.renderArea.offset    = renderOffset;
    ri.renderArea.extent    = renderExtent;
    ri.layerCount           = 1;
    ri.colorAttachmentCount = colorCount;
    ri.pColorAttachments    = colorAtts;
    ri.pDepthAttachment     = &depthAtt;

    VkBuffer indirectBuffer = VK_NULL_HANDLE;
    VkDeviceSize indirectOffset = 0;
    // Allocation reflects configured capacity, not this frame's admission.
    // A direct-only frame must pass a null buffer to enable MeshPass's CPU
    // frustum and direct batching paths.
    if (!isTranslucent && plan.hasOpaqueMeshDraws && plan.hasGenericCullingDraws) {
        getCullingBufferAndOffset(
            frameIndex, view.cullingViewIndex, phase, indirectBuffer, indirectOffset);
    }

    // Extract the 6 Gribb-Hartmann frustum clip planes from `view.viewProj`
    // only when CPU frustum culling will actually consume them (direct-draw
    // opaque passes without a GPU indirect buffer, or translucent passes) AND
    // `Engine::runFrameFamily` has not already populated `view.frustumPlanes`.
    // Reusing `view.frustumPlanes` avoids redundant matrix checks and 6 plane
    // normalizations (`std::sqrt`) per scene sub-pass.
    const bool needsCpuFrustumPlanes =
        isTranslucent ||
        (fuseTranslucent && plan.translucentEnabled) ||
        (plan.hasOpaqueMeshDraws && indirectBuffer == VK_NULL_HANDLE);
    math::vec4 viewFrustumPlanes[pbr::kNumFrustumClipPlanes]{};
    const math::vec4* activeViewFrustumPlanes =
        view.frustumPlanesValid ? view.frustumPlanes : viewFrustumPlanes;
    if (needsCpuFrustumPlanes && !view.frustumPlanesValid) {
        pbr::extractFrustumClipPlanes(view.viewProj, viewFrustumPlanes);
    }

    vkCmdBeginRendering(cmd, &ri);
    if (isTranslucent) {
        // Translucent draws are depth-sorted and issued directly (no indirect
        // cull buffer — the two-pass HZB indirect path is opaque-only).
        // The CPU depth keys use the same current matrix as viewSet's UBO.
        meshPass->playbackTranslucentMainPass(
            cmd, view.translucentViewSet != VK_NULL_HANDLE ? view.translucentViewSet : view.viewSet,
            items, drawIndex, plan, view.view,
            renderExtent, renderOffset, m_materials,
            VK_NULL_HANDLE, 0, activeViewFrustumPlanes, nullptr, true,
            view.resources.planarReflection != vk::kInvalidResourceID);
    } else {
        const math::vec4* activePlanes = (indirectBuffer == VK_NULL_HANDLE) ? activeViewFrustumPlanes : nullptr;
        recordFusedSceneScope(cmd, view, items, drawIndex, plan, renderExtent, renderOffset,
                              fuseTranslucent,
                              view.resources.planarReflection != vk::kInvalidResourceID,
                              activePlanes, indirectBuffer, indirectOffset,
                              phase, true);
    }
    vkCmdEndRendering(cmd);
}

void ScenePass::recordFusedSceneScope(
    VkCommandBuffer cmd,
    const FrameViewContext& view,
    std::span<const Drawable::Item> items,
    const FrameDrawIndex& drawIndex,
    const FrameRenderPlan& plan,
    VkExtent2D extent,
    VkOffset2D offset,
    bool allowTranslucent,
    bool hasPlanarReflection,
    const math::vec4* frustumClipPlanes,
    VkBuffer indirectBuffer,
    VkDeviceSize indirectOffset,
    OpaqueDrawPhase phase,
    bool setViewport,
    std::uint32_t* guideRecordedViewMask,
    const math::vec4* secondaryFrustumClipPlanes) const {
    MeshPass* meshPass = m_meshPass;
    if (!meshPass) return;

    MeshPass::DrawBindingState bindingState{};
    bool viewportEstablished = false;

    if (plan.hasOpaqueMeshDraws) {
        bool guideCommandRecorded = false;
        meshPass->playbackOpaqueMainPass(
            cmd, view.viewSet, items, drawIndex, plan, extent, offset,
            m_materials, indirectBuffer, indirectOffset, phase,
            frustumClipPlanes, &bindingState, setViewport,
            guideRecordedViewMask ? &guideCommandRecorded : nullptr,
            secondaryFrustumClipPlanes);
        if (guideRecordedViewMask && guideCommandRecorded) {
            if (m_viewMask == 0x3u) {
                *guideRecordedViewMask |= 0x3u;
            } else if (view.eyeIndex < 2u) {
                *guideRecordedViewMask |= 1u << view.eyeIndex;
            }
        }
        viewportEstablished = setViewport;
    }

    if (m_skyPass) {
        m_skyPass->record(
            cmd,
            view.skyViewSet != VK_NULL_HANDLE ? view.skyViewSet : view.viewSet,
            extent, offset, !viewportEstablished && setViewport,
            &bindingState.viewSet);
        viewportEstablished = viewportEstablished || setViewport;
    }

    if (allowTranslucent && plan.translucentEnabled && (!m_directOutput || plan.hasTranslucent)) {
        // Single-pass TBDR fusion: blend depth-sorted translucent geometry
        // immediately after opaque + skybox draws inside the same dynamic
        // rendering scope, avoiding a full-screen tile store/load cycle
        // while preserving VBO/IBO/InstanceBuffer/Viewport state continuity.
        meshPass->playbackTranslucentMainPass(
            cmd,
            view.translucentViewSet != VK_NULL_HANDLE ? view.translucentViewSet : view.viewSet,
            items, drawIndex, plan, view.view,
            extent, offset, m_materials,
            VK_NULL_HANDLE, 0, frustumClipPlanes,
            &bindingState, !viewportEstablished,
            hasPlanarReflection, secondaryFrustumClipPlanes);
    }
}

void ScenePass::recordOpaqueScene(
    VkCommandBuffer cmd, std::uint32_t frameIndex, const FrameViewContext& view,
    std::span<const Drawable::Item> items, const FrameDrawIndex& drawIndex,
    const FrameRenderPlan& plan, OpaqueDrawPhase phase,
    VkExtent2D renderExtent,
    VkOffset2D renderOffset, bool fuseTranslucent) {
    recordScenePassImpl(cmd, frameIndex, view, items, drawIndex, plan, false,
                        phase, renderExtent, renderOffset,
                        fuseTranslucent);
}

void ScenePass::recordTranslucentScene(
    VkCommandBuffer cmd, std::uint32_t frameIndex, const FrameViewContext& view,
    std::span<const Drawable::Item> items, const FrameDrawIndex& drawIndex,
    const FrameRenderPlan& plan,
    VkExtent2D renderExtent, VkOffset2D renderOffset) {
    // The phase value is ignored for translucent playback; using Early keeps
    // this shared dynamic-rendering helper free of a sentinel integer mode.
    recordScenePassImpl(cmd, frameIndex, view, items, drawIndex, plan, true,
                        OpaqueDrawPhase::Early,
                        renderExtent, renderOffset, false);
}

} // namespace mgfx
