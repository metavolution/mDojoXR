// Engine.cpp — façade orchestrator for renderer-wide ownership transitions
// and the frame timeline. Scene adoption lives in Engine_Scene.cpp; individual
// pass classes own their Vulkan resources. This file deliberately keeps the
// cross-owner contracts visible: initialization, transactional scene-target
// generation publication, deferred graph declarations, shared state upload,
// and runFrame's presentation -> admission -> recording flow.

#include "detail/FramePayloadLeaseAdmission.h"
#include "mgfx/core/ScopeGuard.h"
#include "mgfx/FrameSlotPolicy.h"
#include "mgfx/PresentationResourceRefresh.h"
#include "mgfx/PresentationResourceKey.h"
#include "mgfx/PresentationPipelinePlan.h"
#include "mgfx/CompositeMsaaPolicy.h"
#include "mgfx/PresentationViewFamily.h"
#include "mgfx/RenderOwnershipDrift.h"
#include "mgfx/ColorObservation.h"

#include "mgfx/Engine.h"
#include "mgfx/scene/EmbeddedSceneSourcesGuard.h"
#include "mgfx/scene/Scene.h"
#include "mgfx/scene/ISceneContributor.h"
#include "mgfx/DigitalPanel.h"
#include "mgfx/FrameOrchestrator.h"
#include "mgfx/ViewOrchestrator.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/Swapchain.h"
#include "mgfx/vk/FrameLoop.h"
#include "mgfx/vk/XRSwapchain.h"
#include "mgfx/vk/Common.h"
#include "mgfx/MaterialLibrary.h"
#include "mgfx/pbr/RenderSchema.h"
#include "mgfx/pbr/CullUniformPacker.h"
#include "mgfx/pbr/ShadowUniformPacker.h"
#include <glm/gtc/quaternion.hpp>

#include "mgfx/Drawable.h"
#include "mgfx/DrawQueue.h"
#include "MeshPass.h"
#include "CullingPass.h"
#include "LightCullingPass.h"
#include "LightRegistryUpdate.h"
#include "ScenePass.h"
#include "IBLPass.h"
#include "GraphicsImportQueue.h"
#include "PlanarReflectionPass.h"
#include "BloomPass.h"
#include "HDRPass.h"
#include "TextPass.h"
#include "PostProcessPass.h"
#include "PostProcessPipeline.h"
#include "PostDepthDemand.h"
#include "DirectForwardTargets.h"
#include "ShadowPass.h"
#include "mgfx/ShadowCasterBounds.h"
#include "mgfx/math/Projection.h"
#include "mgfx/math/Bounds.h"
#include "mgfx/pbr/MaterialPack.h"
#include "mgfx/pbr/RenderSchemaValidator.h"
#include "vk/RenderGraph.h"
#include "vk/ImageCopyFootprint.h"
#include "FrameGraphCapacity.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <exception>
#include <iterator>
#include <limits>
#include <new>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>
#ifdef __ANDROID__
#include <android/log.h>
#endif

namespace mgfx {

std::optional<Engine::DirectTargetAllocationStats>
Engine::retainedDirectTargetAllocationStats() const noexcept {
    if (!m_directTargets) return std::nullopt;
    const auto allocation = m_directTargets->allocationStats();
    return DirectTargetAllocationStats{allocation.bytes, allocation.lazyBytes,
        allocation.imageCount, allocation.transientImageCount};
}

namespace {

void logXrVisibility(const char* format, ...) {
    va_list args;
    va_start(args, format);
#ifdef __ANDROID__
    __android_log_vprint(ANDROID_LOG_INFO, "mgfx-xr-visibility", format, args);
#else
    std::vfprintf(stdout, format, args);
#endif
    va_end(args);
}

// Freeze only facts resolved for this recording; an empty value means that no
// complete view family was available for this accepted submission.
[[nodiscard]] RenderFrameSubmissionObservation snapshotRenderSubmission(
    PresentationSurfaceState surface, const SceneTargetLifecycle& targets,
    std::uint64_t targetGeneration, bool desktop,
    std::span<const FrameViewContext> views) {
    RenderFrameSubmissionObservation observation{};
    if (!surface.drawable() || targetGeneration == 0 || views.empty() ||
        views.size() > observation.outputExtents.size()) return observation;
    for (const auto& view : views) {
        if (view.extent.width == 0 || view.extent.height == 0 ||
            view.sceneTargets.extent.width == 0 || view.sceneTargets.extent.height == 0)
            return {};
    }

    observation.swapchainGeneration = surface.generation;
    observation.targetGeneration = targetGeneration;
    observation.desktop = desktop;
    observation.viewCount = static_cast<std::uint32_t>(views.size());
    observation.surfaceExtent = {surface.extent.width, surface.extent.height};
    for (std::uint32_t i = 0; i < observation.viewCount; ++i) {
        observation.outputExtents[i] = {views[i].extent.width, views[i].extent.height};
        observation.sceneExtents[i] = {views[i].sceneTargets.extent.width,
                                       views[i].sceneTargets.extent.height};
        observation.sceneSamples[i] = static_cast<std::uint32_t>(views[i].sceneTargets.samples);
        observation.translucentSamples[i] = static_cast<std::uint32_t>(views[i].sceneTargets.translucentSamples);
    }
    if (targets.requestBlocked() && targets.scaleRequestPending()) {
        auto requestedShape = targets.shape();
        const auto requestedExtent = resolveSceneExtent(surface.extent, targets.requestedRenderScale());
        for (std::uint32_t i = 0; i < requestedShape.viewCount; ++i)
            requestedShape.viewExtents[i] = requestedExtent;
        observation.usesRetainedGeneration = !(requestedShape == targets.shape()) &&
            targets.blocksRequest(surface, requestedShape);
    }
    return observation;
}

void publishRenderSubmission(RenderFrameSubmissionObservation& destination,
                             RenderFrameSubmissionObservation candidate,
                             bool accepted, std::uint64_t serial) noexcept {
    if (!accepted) return;
    if (candidate.viewCount != 0 && serial != 0) candidate.submissionSerial = serial;
    else candidate = {};
    destination = candidate;
}

constexpr std::array<std::uint8_t, 4> kWhiteRGBA = { 0xFFu, 0xFFu, 0xFFu, 0xFFu };

// Tangent-space "no perturbation" normal: (0,0,1) encoded into UNORM by
// `(n + 1) * 0.5 → 255`. Channels (R,G,B,A) = (128, 128, 255, 255).
// mesh.frag's TBN-multiply collapses to the geometric normal when this
// stub is bound, matching the no-normal-map authored case exactly.
constexpr std::array<std::uint8_t, 4> kNeutralNormalRGBA = { 0x80u, 0x80u, 0xFFu, 0xFFu };

// KHR_materials_anisotropy neutral stub (RGBA8_UNORM 255,128,255,255).
// R=1.0, G=128/255≈0.502 → decoded direction (1.0, ~0.004) → atan2≈0 rad.
// B=1.0 → strength multiplier = 1.0 (identity pass-through for anisotropyStrength).
// NOT m_whiteLinear: R=G=255 → atan2(1,1)=π/4 would add 45° spurious rotation.
constexpr std::array<std::uint8_t, 4> kAnisotropyNeutralRGBA = { 0xFFu, 0x80u, 0xFFu, 0xFFu };

// An OpenXR image must stay acquired while the render graph records and the
// Vulkan queue accepts the commands that touch it.  This guard closes the
// exceptional path before that ownership is handed to FrameLoop's post-submit
// callback; normal paths call handOffAfterSubmit().
class XRAcquiredImagesGuard {
public:
    explicit XRAcquiredImagesGuard(vk::XRSwapchain* swapchain) : m_swapchain(swapchain) {}
    ~XRAcquiredImagesGuard() {
        if (!m_handedOff && m_swapchain) {
            for (std::uint32_t index = 0; index < m_eyeCount; ++index) {
                m_swapchain->releaseImage(m_eyes[index]);
            }
        }
    }

    void add(std::uint32_t eye) {
        if (m_eyeCount >= m_eyes.size()) {
            throw std::runtime_error("XR image family exceeds the two-view presentation contract");
        }
        m_eyes[m_eyeCount++] = eye;
    }

    void handOffAfterSubmit(vk::FrameLoop& frameLoop) {
        if (m_eyeCount == 0) return;
        auto* const swapchain = m_swapchain;
        if (!frameLoop.enqueueSubmitCommit({
                .handler = &releaseImagesAfterSubmit,
                .context = swapchain,
                .payload = packEyes(m_eyes, m_eyeCount),
            })) {
            throw std::runtime_error("XR image release callback exceeded FrameLoop submission budget");
        }
        m_handedOff = true;
    }

private:
    static constexpr std::uint64_t packEyes(
        const std::array<std::uint32_t, PresentationResourceKey::kMaxViews>& eyes,
        std::uint32_t eyeCount) noexcept {
        return (static_cast<std::uint64_t>(eyeCount) << 32U) |
               (static_cast<std::uint64_t>(eyes[0]) << 16U) |
               static_cast<std::uint64_t>(eyes[1]);
    }

    static void releaseImagesAfterSubmit(
        void* context, std::uint64_t payload, bool /*submitSucceeded*/) noexcept {
        auto* const swapchain = static_cast<vk::XRSwapchain*>(context);
        const auto eyeCount = static_cast<std::uint32_t>(payload >> 32U);
        const std::array<std::uint32_t, PresentationResourceKey::kMaxViews> eyes{
            static_cast<std::uint32_t>((payload >> 16U) & 0xFFFFU),
            static_cast<std::uint32_t>(payload & 0xFFFFU),
        };
        for (std::uint32_t index = 0; index < eyeCount; ++index) {
            swapchain->releaseImage(eyes[index]);
        }
    }

    vk::XRSwapchain* m_swapchain = nullptr;
    std::array<std::uint32_t, PresentationResourceKey::kMaxViews> m_eyes{};
    std::uint32_t m_eyeCount = 0;
    bool m_handedOff = false;
};

[[nodiscard]] constexpr bool meshAmbientProbeUsesEnvironment(
    Engine::MeshAmbientProbe probe) noexcept {
    return probe == Engine::MeshAmbientProbe::EnvironmentIrradiance ||
           probe == Engine::MeshAmbientProbe::EnvironmentFull;
}

vk::FrameLoop& requireDesktopFrameLoop(vk::Swapchain& swap, vk::FrameLoop& loop) {
    if (loop.desktopSwapchain() != &swap) {
        throw std::invalid_argument(
            "Engine desktop compatibility constructor received a Swapchain not owned by FrameLoop");
    }
    return loop;
}

[[nodiscard]] const char* directDepthFormatName(VkFormat format) noexcept {
    switch (format) {
    case VK_FORMAT_X8_D24_UNORM_PACK32: return "VK_FORMAT_X8_D24_UNORM_PACK32";
    case VK_FORMAT_D16_UNORM:           return "VK_FORMAT_D16_UNORM";
    case VK_FORMAT_D24_UNORM_S8_UINT:   return "VK_FORMAT_D24_UNORM_S8_UINT";
    case VK_FORMAT_D32_SFLOAT:          return "VK_FORMAT_D32_SFLOAT";
    default:                            return "VK_FORMAT_UNDEFINED";
    }
}

[[nodiscard]] VkFormat selectCompactDirectDepthFormat(
        const vk::Device& device, VkFormat colorFormat,
        VkExtent2D presentationExtent, VkExtent2D sceneExtent,
        std::uint32_t requestedSamples, bool subsampled) noexcept {
    const VkImageCreateFlags imageFlags =
        subsampled ? VK_IMAGE_CREATE_SUBSAMPLED_BIT_EXT : 0;
    const VkSampleCountFlags colorSamples = device.attachmentSampleCounts(
        colorFormat, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, presentationExtent, imageFlags);
    const VkSampleCountFlags sampleBit = static_cast<VkSampleCountFlags>(requestedSamples);
    const VkSampleCountFlags required =
        ((sampleBit != 0) && (colorSamples & sampleBit) == sampleBit)
            ? (sampleBit | VK_SAMPLE_COUNT_1_BIT)
            : static_cast<VkSampleCountFlags>(VK_SAMPLE_COUNT_1_BIT);
    // Standard-Z ([0, 1]) prefers pure-depth compact formats first:
    // X8_D24 (24-bit UBWC/fast-Z) -> D16 -> D24_S8 -> D32 fallback.
    constexpr VkFormat kCandidates[] = {
        VK_FORMAT_X8_D24_UNORM_PACK32,
        VK_FORMAT_D16_UNORM,
        VK_FORMAT_D24_UNORM_S8_UINT,
        VK_FORMAT_D32_SFLOAT,
    };
    const bool sameExtent =
        sceneExtent.width == presentationExtent.width &&
        sceneExtent.height == presentationExtent.height;
    for (const VkFormat candidate : kCandidates) {
        if (candidate == VK_FORMAT_D24_UNORM_S8_UINT &&
            !device.supportsSeparateDepthStencilLayouts()) {
            continue;
        }
        const VkSampleCountFlags presSamples = device.attachmentSampleCounts(
            candidate, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
            presentationExtent, imageFlags);
        if ((presSamples & required) != required) continue;
        if (!sameExtent) {
            const VkSampleCountFlags sceneSamples = device.attachmentSampleCounts(
                candidate, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                sceneExtent, imageFlags);
            if ((sceneSamples & required) != required) continue;
        }
        return candidate;
    }
    return VK_FORMAT_D32_SFLOAT;
}

// Refresh only native attachment facts. Scene/feature requirements remain
// generation-owned, and missing query support never becomes an optimistic mask.
PresentationPathSupport queryPresentationAttachments(
        const vk::Device& device, const vk::FrameLoop& loop,
        const PresentationSurfaceState& surface,
        PresentationPath requestedPath, PresentationPathSupport support) {
    support.srgbColorAttachment = directPresentationColorFormat(surface.colorFormat);
    support.colorSampleMask = 0;
    support.depthSampleMask = 0;
    if (requestedPath == PresentationPath::DirectForward) {
        const auto* xr = loop.usesOpenXrCompositor() ? loop.xrCompositor() : nullptr;
        const VkImageCreateFlags imageFlags =
            (xr && xr->fixedFoveationState()) ? VK_IMAGE_CREATE_SUBSAMPLED_BIT_EXT : 0;
        support.colorSampleMask = device.attachmentSampleCounts(
            surface.colorFormat, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, surface.extent,
            imageFlags);
        // Native support for an unsupported direct depth format cannot authorize
        // resources DirectForwardTargets cannot build; D24_S8 also requires
        // separateDepthStencilLayouts for depth-only barriers.
        if (isSupportedDirectDepthFormat(surface.depthFormat) &&
            (surface.depthFormat != VK_FORMAT_D24_UNORM_S8_UINT ||
             device.supportsSeparateDepthStencilLayouts())) {
            support.depthSampleMask = device.attachmentSampleCounts(
                surface.depthFormat, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, surface.extent,
                imageFlags);
        }
        if (loop.usesOpenXrCompositor()) {
            const auto count = xr ? xr->viewCount() : 0u;
            if (count == 0 || count > PresentationResourceKey::kMaxViews) {
                support.sceneOutputSameExtent = false;
            } else {
                // The owner has one common slot/eye recipe. FrameLoop exposes
                // the maximum XR extent, which alone cannot prove eye equality.
                for (std::uint32_t eye = 0; eye < count; ++eye) {
                    const auto extent = xr->extent(eye);
                    if (extent.width != surface.extent.width || extent.height != surface.extent.height)
                        support.sceneOutputSameExtent = false;
                }
            }
        }
    }
    return support;
}

[[nodiscard]] bool isXrMultiviewDirectActive(const PresentationPathPlan& plan,
                                             const vk::FrameLoop* loop,
                                             const vk::Context* ctx,
                                             bool fixedFoveationActive) noexcept {
    (void)fixedFoveationActive;
    return plan.directForward() && loop && loop->usesOpenXrCompositor() &&
           loop->xrCompositor() && loop->xrCompositor()->stereoArraySwapchain() &&
           ctx && ctx->device().supportsMultiview();
}

DirectForwardTargets::Config directTargetConfig(
        const PresentationSurfaceState& surface, VkExtent2D sceneExtent,
        const PresentationPathPlan& plan, std::uint32_t viewCapacity,
        bool subsampled, std::uint32_t arrayLayers) {
    return {
        .extent = sceneExtent,
        .colorFormat = surface.colorFormat,
        .depthFormat = surface.depthFormat,
        .samples = static_cast<VkSampleCountFlagBits>(plan.samples),
        .subsampled = subsampled,
        .viewCapacity = viewCapacity,
        .arrayLayers = arrayLayers,
    };
}

// Check native multisample support before preparing pipelines or publishing a
// target candidate. The HDR owner repeats this at its own allocation boundary.
void requireCompositeMultisampleAttachments(const vk::Device& device,
        VkFormat color, VkFormat depth, VkExtent2D extent, std::uint32_t samples,
        bool hzbDepthRequired, bool singleSampleTranslucency) {
    if (samples == 1U) return;
    if (samples != 4U ||
        (device.attachmentSampleCounts(color, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, extent) & samples) == 0 ||
        (device.attachmentSampleCounts(depth, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, extent) & samples) == 0) {
        throw std::invalid_argument("composite MSAA requires supported four-sample color/depth attachments");
    }
    if (singleSampleTranslucency && !device.supportsCompositeTranslucentDepth(depth, extent)) {
        throw std::invalid_argument("opaque-msaa requires supported completed-opaque MIN depth resolve and a single-sample translucent depth attachment");
    }
    if (hzbDepthRequired &&
        (depth != VK_FORMAT_D32_SFLOAT || !device.supportsConservativeDepthResolve() ||
         !(device.imageSampleCounts(depth, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
             VK_IMAGE_USAGE_SAMPLED_BIT, extent) & VK_SAMPLE_COUNT_1_BIT))) {
        throw std::invalid_argument("composite MSAA HZB requires D32 depth, MAX resolve and a sampled single-sample depth attachment");
    }
}

// Validate configuration-only limits before starting renderer workers or
// acquiring native resources; resolved presentation limits are checked later.
void requireValidEngineConfig(const Engine::Config& cfg) {
    if (!validTemporalDepthHistoryMode(cfg.temporalDepthHistoryMode))
        throw std::invalid_argument("invalid temporal depth history mode");
    if (cfg.temporalInstancesEnabled &&
        (!cfg.quality.antialiasingTAA || !temporalDepthHistoryEnabled(cfg.temporalDepthHistoryMode)))
        throw std::invalid_argument("temporal instances require depth-qualified TAA");
    if (cfg.temporalInstancesEnabled && cfg.temporalWindPilot)
        throw std::invalid_argument("temporal instance and direct-wind pilots are separate supported routes");
    if (cfg.temporalWindPilot &&
        (!cfg.quality.antialiasingTAA || !temporalDepthHistoryEnabled(cfg.temporalDepthHistoryMode)))
        throw std::invalid_argument("temporal wind requires depth-qualified TAA");
    if (temporalDepthHistoryEnabled(cfg.temporalDepthHistoryMode)) {
#if !defined(MGFX_ENABLE_DEPTH_TAA) || !MGFX_ENABLE_DEPTH_TAA
        throw std::invalid_argument("temporal depth history requires MGFX_ENABLE_DEPTH_TAA=ON");
#endif
#if defined(MGFX_ENABLE_IMPLICIT_GBUFFER) && MGFX_ENABLE_IMPLICIT_GBUFFER
        throw std::invalid_argument("temporal depth history does not support implicit G-buffer builds");
#endif
        if (!cfg.quality.antialiasingTAA ||
            cfg.quality.presentationPath != PresentationPath::HdrComposite ||
            cfg.quality.compositeSamples != 1U || cfg.quality.translucentEnabled ||
            cfg.compactInstancePipelines || cfg.opaqueAlphaMaskPipelines ||
            cfg.digitalPanels)
            throw std::invalid_argument(
                "temporal depth history requires single-sample HDR TAA without translucent, compact, masked or digital-panel pipelines");
    }
    if (cfg.meshRecipes.terrainLayers && !cfg.meshRecipes.enabled)
        throw std::invalid_argument("terrain layers require enabled mesh recipes");
    if (cfg.maxSceneAdoptionPayloadBytes < 4 || cfg.maxDecodedTextureBytes < 4
        || cfg.maxConcurrentDecodedTextureBytes < 4 || cfg.maxTexturePreparationWorkspaceBytes < 4
        || cfg.maxTextureDimension == 0
        || cfg.maxAdoptionJobs == 0 || cfg.maxAdoptionJobs > 64)
        throw std::invalid_argument("invalid scene adoption budget");
    if (cfg.maxTemporalRigidObjects == 0 || cfg.maxTemporalRigidObjects > 65536U)
        throw std::invalid_argument("invalid temporal rigid history capacity");
    if (cfg.maxRetiredScenes == 0 || cfg.maxRetiredScenes > 4096)
        throw std::invalid_argument("invalid retired scene capacity");
    if (cfg.indirectDrawRecording.maxCallsPerBatch == 0U)
        throw std::invalid_argument("indirect draw recording maxCallsPerBatch must be positive");
    if (cfg.maxFrameImageLeases == 0 || cfg.maxFrameImageLeases > 4096
        || cfg.maxFrameImageLeaseBytes == 0)
        throw std::invalid_argument("invalid frame image lease budget");
    if (cfg.maxFramePayloadLeases == 0 || cfg.maxFramePayloadLeases > Engine::kMaxFramePayloadResourceBatchRequests
        || cfg.maxFramePayloadLeaseBytes == 0)
        throw std::invalid_argument("invalid frame payload lease budget");
    if (cfg.maxMaterials == 0)
        throw std::invalid_argument("Engine requires material capacity and 1..64 frame slots");
}

struct DescriptorPoolPlan {
    std::uint32_t maxSets;
    std::array<VkDescriptorPoolSize, 4> sizes;
};

// Check descriptor capacities before creating native descriptor layouts.
[[nodiscard]] DescriptorPoolPlan resolveDescriptorPoolPlan(
        const Engine::Config& cfg, const PresentationPathPlan& path) {
    const std::uint64_t F = cfg.framesInFlight;
    if (F == 0 || F > 64)
        throw std::invalid_argument("Engine requires material capacity and 1..64 frame slots");
    const std::uint64_t materialSets = static_cast<std::uint64_t>(cfg.maxMaterials) * F;
    if (materialSets > (std::numeric_limits<std::uint32_t>::max() - 65536ULL)
            / pbr::kImplementedMaterialTextureSamplerCount)
        throw std::overflow_error("Engine material descriptor budget exceeds Vulkan count range");
    const std::uint64_t M = materialSets;
    const std::uint64_t C = pbr::kNumShadowCascades;
    const std::uint64_t B = pbr::kMaxBloomMips;
    const auto poolCount = [](std::uint64_t count) {
        if (count > std::numeric_limits<std::uint32_t>::max()) {
            throw std::invalid_argument("Engine: descriptor pool demand exceeds Vulkan counts");
        }
        return static_cast<std::uint32_t>(count);
    };
    const std::uint64_t cullingSets = (cfg.maxCullingDrawsPerFrame != 0)
        ? CullingPass::descriptorSetCountForFrames(cfg.framesInFlight)
        : 0u;
    const bool clusterActive =
        cfg.quality.clusteredVolumetricFogEnabled ||
        (atmosphereIblEnabled(cfg.quality) &&
         cfg.meshAmbientProbe == Engine::MeshAmbientProbe::Stable);
    const std::uint64_t clusterSets = clusterActive
        ? LightCullingPass::descriptorSetCountForFrames(cfg.framesInFlight)
        : 0u;
    const std::uint64_t clusterStorage =
        clusterSets * LightCullingPass::kProducerStorageBindings +
        (F * PresentationResourceKey::kMaxViews) * LightCullingPass::kOutputBuffers;
    const std::uint64_t skySets = path.directForward()
        ? F * PresentationResourceKey::kMaxViews : 0;
    const std::uint64_t viewCap = ViewOrchestrator::kMaxPresentationViews;
    return {
        poolCount(F + M + F + F + F + F * B + F * 24 + cullingSets + clusterSets + skySets
                  + F * viewCap * 3),
        {{{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
              poolCount(F * 3 + F * 3 + M + skySets * 3 + F * viewCap * 10)},
          {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
              poolCount(M * pbr::kImplementedMaterialTextureSamplerCount
              + F * C + F + F + F * 2 + F * 2 + F * 4 + F + F + F * B + F * 16 + cullingSets
              + skySets * (C + 8) + F * viewCap * (2 * C + 24))},
          {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
              poolCount(F * 48 + 16 + cullingSets * 4 + clusterStorage + skySets * 10
              + F * viewCap * 12)},
          {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, poolCount(F * 16)}}}
    };
}

[[nodiscard]] const Engine::Config& requireCompatibleNativeShading(
    const vk::Context& context, const Engine::Config& config) {
    // Reject excluded effects before constructing uploads, workers or native
    // owners. Direct and composite must obey the same application policy.
    config.quality.validateProductionPolicy();
    const auto& recipes = config.meshRecipes;
    switch (recipes.opaqueSolidPreparation) {
        case OpaqueSolidPreparationStrategy::DeclaredGeneration:
            if (recipes.initialOpaqueSolidRecipeLanes != 0U)
                throw std::invalid_argument("initial solid lanes require a cold preparation strategy");
            break;
        case OpaqueSolidPreparationStrategy::ExperimentalRequests:
        case OpaqueSolidPreparationStrategy::CompiledDemand:
            if (!recipes.enabled || !recipes.selectOpaqueSolidRecipes || recipes.literalAuthoring ||
                config.quality.translucentEnabled)
                throw std::invalid_argument("cold solid preparation requires selected opaque-only recipes without literal authoring");
            if ((recipes.initialOpaqueSolidRecipeLanes & ~recipes.opaqueSolidRecipeLanes) != 0U)
                throw std::invalid_argument("initial solid lanes exceed the allowed declaration");
            break;
        default:
            throw std::invalid_argument("invalid opaque solid preparation strategy");
    }
    if (!config.compactInstancePipelines && config.meshRecipes.enabled &&
        config.meshRecipes.compact) {
        throw std::invalid_argument("declared compact mesh recipes require compact instance pipelines");
    }
    if (!config.opaqueAlphaMaskPipelines && config.meshRecipes.enabled &&
        config.meshRecipes.alphaMask) {
        throw std::invalid_argument("declared opaque alpha-mask recipes require opaque alpha-mask pipelines");
    }
    if (config.meshRecipes.selectOpaqueAlphaMaskRecipes) {
        if (!config.meshRecipes.enabled)
            throw std::invalid_argument("selected opaque alpha-mask recipes require enabled mesh recipes");
        // Engine admits exactly one immutable attachment layout to MeshPass.
        // Plan this selected family before querying/constructing native owners.
        const auto assessment = assessOpaqueAlphaMaskRecipes(
            declaredOpaqueAlphaMaskRecipes(config.meshRecipes),
            config.compactInstancePipelines, config.opaqueAlphaMaskPipelines);
        if (assessment.status == MeshRecipeStatus::Refused)
            throw std::invalid_argument("invalid selected opaque alpha-mask recipes");
        if (assessment.status == MeshRecipeStatus::Pending)
            throw std::invalid_argument("selected opaque alpha-mask recipes require " +
                std::to_string(assessment.requiredPipelines) + " pipelines; budget is " +
                std::to_string(config.meshRecipes.maxNewOpaqueAlphaMaskPipelines));
    }
    if (config.meshRecipes.selectOpaqueSolidRecipes) {
        if (!config.meshRecipes.enabled)
            throw std::invalid_argument("selected opaque solid recipes require enabled mesh recipes");
        const auto assessment = assessOpaqueSolidRecipes(
            declaredOpaqueSolidRecipes(config.meshRecipes), config.compactInstancePipelines);
        if (assessment.status == MeshRecipeStatus::Refused)
            throw std::invalid_argument("invalid selected opaque solid recipes");
        if (assessment.status == MeshRecipeStatus::Pending)
            throw std::invalid_argument("selected opaque solid recipes require " +
                std::to_string(assessment.requiredPipelines) + " pipelines; budget is " +
                std::to_string(config.meshRecipes.maxNewOpaqueSolidPipelines));
    }
    requireValidEngineConfig(config);
    if (vk::fragmentDensityConflictsWithShadingRate(
            context.device().fragmentDensityDevicePlan(),
            resolveVariableRateShadingEnabled(
                config.quality.variableRateShadingEnabled,
                context.device().supportsFragmentShadingRate()))) {
        throw vk::FragmentDensityUnavailable(
            vk::FragmentDensityUnavailableReason::ShadingRateDeviceConflict,
            "Engine KHR shading-rate request conflicts with enabled density maps; "
            "native device reconstruction is required");
    }
    if (const auto* xr = context.xrSwapchain(); xr && xr->fixedFoveationState()) {
        if (!context.device().fragmentDensityDevicePlan().fragmentDensityMap ||
            xr->fixedFoveationState()->requestedColorImageFlags !=
                VK_IMAGE_CREATE_SUBSAMPLED_BIT_EXT) {
            throw vk::FragmentDensityUnavailable(
                vk::FragmentDensityUnavailableReason::DensityRenderPathIncomplete,
                "Engine density-profile transport requires VK_EXT_fragment_density_map "
                "and subsampled color swapchains");
        }
    }
    return config;
}

}  // namespace

// ─── Engine ───────────────────────────────────────────────────────────────
Engine::Engine(vk::Context& ctx, vk::Swapchain& swap, vk::FrameLoop& loop, const Config& cfg)
    : Engine(ctx, requireDesktopFrameLoop(swap, loop), cfg) {}

Engine::Engine(vk::Context& ctx, vk::FrameLoop& loop, const Config& cfg)
    : m_cfg(requireCompatibleNativeShading(ctx, cfg)), m_runtimePostProcess(cfg.postProcess),
      m_environmentIblPlan(resolveEnvironmentIblPlan(
          cfg.quality,
          !cfg.directionalPairLighting &&
          (cfg.clusteredStudioPbr || meshAmbientProbeUsesEnvironment(cfg.meshAmbientProbe)),
          static_cast<bool>(cfg.environmentIblPayload))),
      m_ctx(&ctx), m_swap(loop.desktopSwapchain()), m_loop(&loop),
      m_gpuTimingRendererId(loop.allocateGpuTimingRendererId()),
      m_taskGraph(std::make_unique<core::TaskGraph>()),
      m_asyncUploader(std::make_unique<vk::AsyncUploader>(ctx, vk::AsyncUploaderConfig{
          .maxStagingBytes = cfg.maxUploadStagingBytes,
          .maxStagingBlocks = cfg.maxUploadStagingBlocks,
          .stagingBlockBytes = cfg.uploadStagingBlockBytes})),
      m_transferAcquires(cfg.transferAcquireCapacity),
      m_frameDrawIndex(cfg.maxDrawItemsPerFrame, cfg.maxCullingDrawsPerFrame,
                       cfg.analyticUnlitGuides, cfg.texturedUnlitMaterials, cfg.digitalPanels,
                       cfg.meshRecipes.enabled && cfg.meshRecipes.terrainLayers,
                       cfg.compactInstancePipelines, cfg.opaqueAlphaMaskPipelines,
                       cfg.meshRecipes.selectOpaqueAlphaMaskRecipes
                           ? std::optional<std::uint32_t>{declaredOpaqueAlphaMaskRecipes(cfg.meshRecipes).lanes}
                           : std::nullopt,
                       cfg.meshRecipes.selectOpaqueSolidRecipes
                           ? std::optional<std::uint32_t>{initialOpaqueSolidRecipes(cfg.meshRecipes).lanes}
                           : std::nullopt) {
    m_graphicsImports = std::make_unique<GraphicsImportQueue>(
        ctx.device().queueFamilies().transfer, ctx.device().queueFamilies().graphics,
        m_cfg.maxGraphicsImports, m_cfg.maxGraphicsImportBytes);
    m_retiredScenes.configureCapacity(cfg.maxRetiredScenes);
    if (cfg.meshRecipes.enabled && cfg.meshRecipes.literalAuthoring)
        m_retiredMeshLiteralFamilies.configureCapacity(1U);

    core::RollbackOnThrow constructionRollback([this]() noexcept {
        if (m_digitalPanelSetLayout) {
            vkDestroyDescriptorSetLayout(m_ctx->device().logical(), m_digitalPanelSetLayout, nullptr);
            m_digitalPanelSetLayout = VK_NULL_HANDLE;
        }
        if (m_materialSetLayout.handle) {
            vkDestroyDescriptorSetLayout(m_ctx->device().logical(), m_materialSetLayout.handle, nullptr);
            m_materialSetLayout.handle = VK_NULL_HANDLE;
        }
    });

    // takeItems swaps this store with DrawQueue's; both need the reservation
    // before any admitted frame. No per-frame copy or capacity growth follows.
    m_frameDrawItems.reserve(m_cfg.maxDrawItemsPerFrame);
    PresentationSurfaceState initialPresentation = loop.presentationSurfaceState();
    if (loop.usesOpenXrCompositor()) {
        initialPresentation.depthFormat = loop.requestedCompositorDepthFormat();
        loop.setOpenXrCompositorDepthFormat(initialPresentation.depthFormat);
    }
    if (!initialPresentation.drawable() ||
        initialPresentation.colorFormat == VK_FORMAT_UNDEFINED ||
        initialPresentation.depthFormat == VK_FORMAT_UNDEFINED) {
        throw std::invalid_argument(
            "Engine requires a complete presentation generation from FrameLoop");
    }
    if (cfg.validateShaderContract && cfg.shaderSourceDir) {
        m_shaderContractReport = pbr::inspectShaderContractOrThrow(cfg.shaderSourceDir);
    }

    // FrameLoop owns the slot index carried by every FrameContext. Resolve
    // config to that actual cadence before any draw queue, descriptor set, or
    // render target allocates per-frame storage; otherwise a valid loop with
    // more slots than Config could index past those resources.
    const std::uint32_t configuredFrameSlots = m_cfg.framesInFlight;
    const std::uint32_t loopFrameSlots = m_loop->framesInFlight();
    const std::uint32_t effectiveFrameSlots =
        resolveFrameSlotCount(configuredFrameSlots, loopFrameSlots);
    if (configuredFrameSlots != effectiveFrameSlots) {
        std::fprintf(stderr,
                     "[mgfx] frames-in-flight config (%u) differs from FrameLoop (%u); "
                     "using FrameLoop cadence\n",
                     configuredFrameSlots, effectiveFrameSlots);
    }
    m_cfg.framesInFlight = effectiveFrameSlots;
    m_frameImageLeases.resize(effectiveFrameSlots);
    for (auto& slot : m_frameImageLeases) slot.owners.reserve(cfg.maxFrameImageLeases);
    m_framePayloadLeases.resize(effectiveFrameSlots);
    for (auto& slot : m_framePayloadLeases) slot.owners.reserve(cfg.maxFramePayloadLeases);

    // Resolve effective capability before attachment/pass allocation. Device
    // support alone cannot enable VRS: the generated rate image has no scene
    // raster consumer yet. Keep full-rate production shading until that entire
    // resource/attachment contract is implemented.
    const bool vrsRequested = m_cfg.quality.variableRateShadingEnabled;
    const bool vrsEnabled = resolveVariableRateShadingEnabled(
        vrsRequested, ctx.device().supportsFragmentShadingRate());
    if (vrsRequested && !vrsEnabled) {
        std::fprintf(stderr,
                     "[mgfx] VRS requested but the scene shading-rate attachment consumer is unavailable; "
                     "using full-rate shading\n");
    }
    m_cfg.quality.variableRateShadingEnabled = vrsEnabled;

    // The project-level visual-safety rule is stronger than an individual
    // feature request: Basic, Mobile, Standard, and Custom must never own
    // atmospheric mesh ambient or real environment IBL. Normalize before the
    // boot banner and every subsequent resource decision so diagnostics do
    // not claim a path that the renderer deliberately fails closed.
    if (normalizeEnvironmentIblRequest(m_cfg.quality)) {
        std::fprintf(stderr,
                     "[mgfx] atmosphere/IBL is High/Ultra-only; using zero/stub ambient path\n");
    }
    m_presentationAttachmentPlan =
        resolvePresentationAttachmentPlan(m_cfg.quality);
    m_presentationAttachmentPlan.temporalWindPilot =
        m_cfg.temporalWindPilot && m_presentationAttachmentPlan.velocityBuffer;
    if (m_cfg.temporalInstancesEnabled && !m_presentationAttachmentPlan.velocityBuffer)
        throw std::invalid_argument("temporal instances require construction-owned TAA motion targets");
    m_temporalInstancesEnabled = m_cfg.temporalInstancesEnabled;
    m_presentationAttachmentPlan.temporalDepthHistoryMode = m_cfg.temporalDepthHistoryMode;
    m_presentationAttachmentPlan.temporalDepthHistory =
        temporalDepthHistoryEnabled(m_cfg.temporalDepthHistoryMode);
    if (m_presentationAttachmentPlan.velocityBuffer)
        m_temporalRigidHistory.configureCapacity(m_cfg.maxTemporalRigidObjects);

    // Resolve one graph before allocating its exclusive target/pass owners.
    // The cold opt-in does not bypass native, feature or layout admission.
    m_presentationPathSupport.stage1Lighting = !atmosphereIblEnabled(m_cfg.quality);
    m_presentationPathSupport.genericCullingCapacity = m_cfg.maxCullingDrawsPerFrame;
    m_presentationPathSupport.sceneOutputSameExtent = m_cfg.sceneRenderScale == 1.0f;
    m_presentationPathSupport.autoExposure = m_cfg.postProcess.autoExposureEnabled;
    if (!m_loop->usesOpenXrCompositor() &&
        m_cfg.desktopOutputLayout != PresentationOutputLayout::Unknown &&
        m_cfg.desktopOutputLayout != PresentationOutputLayout::SingleView &&
        m_cfg.desktopOutputLayout != PresentationOutputLayout::SharedViewports) {
        throw std::invalid_argument("Engine: invalid desktop output-layout contract");
    }
    // XRSwapchain owns one complete native swapchain per eye. Desktop WSI
    // supports mono and SBS on the same surface, so only the caller can promise
    // a fixed layout before graph/target ownership is selected.
    m_presentationPathSupport.outputLayout = m_loop->usesOpenXrCompositor()
        ? PresentationOutputLayout::IndependentXrViews : m_cfg.desktopOutputLayout;
    m_presentationPathSupport.directGraphAvailable = m_cfg.enableDirectForward;
    const bool fixedFoveationActive =
        m_loop->usesOpenXrCompositor() && m_loop->xrCompositor() &&
        m_loop->xrCompositor()->fixedFoveationState().has_value();
    const VkExtent2D initialSceneExtent =
        resolveSceneExtent(initialPresentation.extent, m_cfg.sceneRenderScale);
    if (m_loop->usesOpenXrCompositor() && m_cfg.enableDirectForward &&
        m_cfg.quality.presentationPath == PresentationPath::DirectForward &&
        initialPresentation.depthFormat == VK_FORMAT_D32_SFLOAT) {
        initialPresentation.depthFormat = selectCompactDirectDepthFormat(
            ctx.device(), initialPresentation.colorFormat,
            initialPresentation.extent, initialSceneExtent,
            m_cfg.quality.directForwardSamples, fixedFoveationActive);
    }
    m_presentationPathSupport = queryPresentationAttachments(
        ctx.device(), loop, initialPresentation, m_cfg.quality.presentationPath,
        m_presentationPathSupport);
    m_presentationPathPlan = resolvePresentationPathPlan(m_cfg.quality, m_presentationPathSupport);
    if (m_loop->usesOpenXrCompositor()) {
        if (!m_presentationPathPlan.directForward()) {
            initialPresentation.depthFormat = loop.requestedCompositorDepthFormat();
        } else {
            std::fprintf(stderr,
                         "[mgfx] XR direct-forward depth format: %s\n",
                         directDepthFormatName(initialPresentation.depthFormat));
        }
        loop.setOpenXrCompositorDepthFormat(initialPresentation.depthFormat);
    }
    if (fixedFoveationActive && !m_presentationPathPlan.directForward()) {
        throw vk::FragmentDensityUnavailable(
            vk::FragmentDensityUnavailableReason::DensityRenderPathIncomplete,
            "Engine fixed-foveation swapchain requires direct-forward presentation");
    }
    if (!m_cfg.postProcess.directDitherEnabled && !m_presentationPathPlan.directForward()) {
        // An explicit direct-output diagnostic must not silently fall back to
        // a composite experiment after native path admission.
        throw PostProcessSettingsError(
            PostProcessSettingsRejection::DirectDitherIncompatibleWithComposite);
    }
    if (m_presentationPathPlan.downgraded) {
        std::fprintf(stderr,
                     "[mgfx] direct-forward %ux unavailable (%s); using HDR composite (FXAA=%d, TAA=%d)\n",
                     m_presentationPathPlan.requestedSamples,
                     directForwardBlockerName(m_presentationPathPlan.blocker),
                     int(m_presentationPathPlan.fxaa), int(m_presentationPathPlan.taa));
    }
    // Resource consumers see the accepted graph. The immutable plan retains
    // original intent for diagnostics; a fallback never rewrites that receipt.
    m_cfg.quality.presentationPath = m_presentationPathPlan.path;
    m_cfg.quality.antialiasingFXAA = m_presentationPathPlan.fxaa;
    m_cfg.quality.antialiasingTAA = m_presentationPathPlan.taa;
    if (m_presentationPathPlan.directForward())
        m_cfg.quality.directForwardSamples = m_presentationPathPlan.samples;
    if (!m_presentationPathPlan.directForward() && m_presentationPathPlan.samples != 1U) {
        if (!compositeMsaaSupportsQuality(m_cfg.quality))
            throw std::invalid_argument(
                "composite MSAA currently requires color-only post consumers");
        requireCompositeMultisampleAttachments(ctx.device(), m_cfg.postProcess.hdrFormat,
            initialPresentation.depthFormat,
            resolveSceneExtent(initialPresentation.extent, m_cfg.sceneRenderScale),
            m_presentationPathPlan.samples, m_cfg.maxCullingDrawsPerFrame != 0U,
            m_cfg.quality.compositeRenderMode == CompositeRenderMode::OpaqueMsaa);
    }
    m_shadowOwnershipPlan = resolveShadowOwnershipPlan(
        m_cfg.quality, m_cfg.shadow.shadowAtlasSize);

    // ─── Resolve RenderQuality into the runtime scalar-knob fields ────────
    {
        const auto& q = m_cfg.quality;
        if (!q.shadowsEnabled) {
            m_cfg.shadow.shadowMapSize  = 1;
            m_cfg.shadow.shadowAtlasSize = 0;
        } else {
            if (q.shadowMapSize != 2048) m_cfg.shadow.shadowMapSize = q.shadowMapSize;
            m_cfg.shadow.shadowCascadeCount = q.shadowCascadeCount;
            if (!q.shadowAtlasEnabled)   m_cfg.shadow.shadowAtlasSize = 0;
        }

        if (!q.tonemapEnabled) m_cfg.postProcess.tonemapCurve = pbr::TonemapCurve::Linear;

        std::fprintf(stderr, "[mgfx] %s\n", q.summary().c_str());
        if (q.hasReservedFeatures()) {
            std::fprintf(stderr,
                "[mgfx] WARN: requested features not yet implemented in mGFX, "
                "ignored this run: %s\n",
                q.reservedFeaturesSummary().c_str());
        }
    }

    m_runtimePostProcess = m_cfg.postProcess;

    const auto& q = m_cfg.quality;

    m_jointArena = std::make_shared<scene::JointMatrixArena>(
        m_cfg.maxJointMatrices, m_cfg.maxJointPalettes);

    initBlackStubHDR();
    
    m_renderGraph = std::make_unique<vk::RenderGraph>(
        rendererFrameGraphCapacity(m_cfg.frameGraphContribution));
    const char* gpuTimingEnvironment = std::getenv("MGFX_GPU_TIMING");
    const bool gpuTimingRequested = m_cfg.gpuPassTimingEnabled ||
        (gpuTimingEnvironment && std::strcmp(gpuTimingEnvironment, "1") == 0);
    if (gpuTimingRequested &&
        !m_renderGraph->enableGpuTiming(*m_ctx, m_cfg.framesInFlight)) {
        std::fprintf(stderr,
                     "[mgfx] GPU pass timing requested but unavailable; continuing without it\n");
    }
    m_viewOrchestrator = std::make_unique<ViewOrchestrator>(m_ctx);
    
    initLayoutsAndPipeline();
    const bool xrMultiviewDirect = isXrMultiviewDirectActive(
        m_presentationPathPlan, m_loop, m_ctx, fixedFoveationActive);
    const std::uint32_t directViewMask = xrMultiviewDirect ? 0x3u : 0u;
    const auto pipelinePlan = resolvePresentationPipelinePlan(
        m_presentationPathPlan, m_cfg.postProcess.hdrFormat,
        initialPresentation.colorFormat, initialPresentation.depthFormat,
        fixedFoveationActive, directViewMask);
    MeshPassConfig mpCfg{};
    if (m_cfg.inlineUnlitMaterials && !pipelinePlan.directOutput) {
        throw std::invalid_argument("inline unlit materials require an admitted direct presentation generation");
    }
    if (m_cfg.analyticUnlitGuides &&
        (!m_cfg.inlineUnlitMaterials || !pipelinePlan.directOutput)) {
        throw std::invalid_argument("analytic unlit guides require inline direct presentation");
    }
    mpCfg.hdrFormat = pipelinePlan.scene.colorFormat;
    mpCfg.depthFormat = pipelinePlan.scene.depthFormat;
    mpCfg.sampleCount = pipelinePlan.scene.samples;
    mpCfg.singleSampleTranslucency = pipelinePlan.translucent.samples != pipelinePlan.scene.samples;
    mpCfg.directOutput = pipelinePlan.directOutput;
    mpCfg.inlineUnlitMaterials = m_cfg.inlineUnlitMaterials;
    mpCfg.analyticUnlitGuides = m_cfg.analyticUnlitGuides;
    mpCfg.texturedUnlitMaterials = m_cfg.texturedUnlitMaterials;
    mpCfg.digitalPanelSetLayout = m_digitalPanelSetLayout;
    mpCfg.fragmentDensityMap = pipelinePlan.scene.fragmentDensityMap;
    mpCfg.viewMask = pipelinePlan.scene.viewMask;
    if (pipelinePlan.directOutput) {
        mpCfg.directTonemapCurve = m_cfg.postProcess.tonemapCurve;
    }
    mpCfg.viewSetLayout = m_viewOrchestrator->layout();
    mpCfg.materialSetLayout = m_materialSetLayout.handle;
    mpCfg.translucentEnabled = q.translucentEnabled;
    mpCfg.shadowCascadeCount = std::clamp<std::uint32_t>(
        q.shadowCascadeCount, 1u, pbr::kNumShadowCascades);
    mpCfg.framesInFlight = m_cfg.framesInFlight;
    mpCfg.maxDrawItemsPerFrame = m_cfg.maxDrawItemsPerFrame;
    mpCfg.attachments = m_presentationAttachmentPlan;
    mpCfg.temporalDepthHistoryMode = m_presentationAttachmentPlan.temporalDepthHistoryMode;
    mpCfg.directionalPairLighting = m_cfg.directionalPairLighting;
    mpCfg.clusteredStudioPbr = m_cfg.clusteredStudioPbr;
    mpCfg.allowLiteralReload = m_cfg.meshRecipes.enabled && m_cfg.meshRecipes.literalAuthoring;
    mpCfg.allowColdSolidPreparation = m_cfg.meshRecipes.opaqueSolidPreparation !=
        OpaqueSolidPreparationStrategy::DeclaredGeneration;
    mpCfg.waterVerticesEnabled = m_cfg.meshRecipes.enabled && m_cfg.meshRecipes.water && q.translucentEnabled;
    mpCfg.rigid32VerticesEnabled = pipelinePlan.directOutput && !m_cfg.meshRecipes.enabled;
    mpCfg.terrainLayersEnabled = m_cfg.meshRecipes.enabled && m_cfg.meshRecipes.terrainLayers;
    mpCfg.compactInstancePipelines = m_cfg.compactInstancePipelines;
    mpCfg.opaqueAlphaMaskPipelines = m_cfg.opaqueAlphaMaskPipelines;
    if (m_cfg.meshRecipes.selectOpaqueAlphaMaskRecipes)
        mpCfg.opaqueAlphaMaskRecipeSelection = declaredOpaqueAlphaMaskRecipes(m_cfg.meshRecipes);
    if (m_cfg.meshRecipes.selectOpaqueSolidRecipes)
        mpCfg.opaqueSolidRecipeSelection = initialOpaqueSolidRecipes(m_cfg.meshRecipes);
    mpCfg.indirectDrawRecording = m_cfg.indirectDrawRecording;
    mpCfg.ambientProbe = atmosphereIblEnabled(q)
        ? m_cfg.meshAmbientProbe
        : Engine::MeshAmbientProbe::Stable;
    mpCfg.fullDirectLighting = atmosphereIblEnabled(q) &&
        mpCfg.ambientProbe == Engine::MeshAmbientProbe::Stable;
    mpCfg.writeNormalGBufferConstraint = m_presentationAttachmentPlan.normalGBuffer;
    m_meshPass = std::make_unique<MeshPass>(m_ctx, mpCfg);

    m_meshRecipeReport.requested = m_cfg.meshRecipes;
    m_meshRecipeReport.selectedOpaqueAlphaMaskPipelines =
        static_cast<std::uint32_t>(m_meshPass->selectedOpaqueAlphaMaskPipelineCount());
    m_meshRecipeReport.selectedOpaqueSolidPipelines =
        static_cast<std::uint32_t>(m_meshPass->selectedOpaqueSolidPipelineCount());
    m_meshRecipeReport.readyOpaqueSolidRecipeLanes =
        m_cfg.meshRecipes.selectOpaqueSolidRecipes ? initialOpaqueSolidRecipes(m_cfg.meshRecipes).lanes : 0U;
    m_meshRecipeReport.literalGeneration = 1;
    if (m_cfg.meshRecipes.enabled) {
        const auto& declared = m_cfg.meshRecipes;
        m_meshRecipeReport.reflectionVertexClipSupported = declared.planarReflection &&
            m_cfg.planarReflectionVertexClipping && m_ctx->device().supportsShaderClipDistance();
        using Request = MeshPass::RecipeRequest;
        using Surface = MeshPass::MeshSurfacePass;
        const auto store = [](MeshRecipeFamilyReport& out, MeshPass::RecipePreparation result) {
            switch (result.readiness) {
                case MeshPass::RecipeReadiness::Ready: out.status = MeshRecipeStatus::Ready; break;
                case MeshPass::RecipeReadiness::Pending: out.status = MeshRecipeStatus::Pending; break;
                case MeshPass::RecipeReadiness::Refused: out.status = MeshRecipeStatus::Refused; break;
            }
            out.newPipelines = result.newPipelines;
            out.diagnostic = std::move(result.diagnostic);
            for (auto& item : result.recipes)
                out.shaders.push_back({std::move(item.vertexPath), std::move(item.fragmentPath), item.shaders,
                    item.request.surface, item.request.doubleSided, item.request.compact,
                    item.request.waterVertex, item.request.reflectionClip, item.loadedIdentityVerified,
                    item.terrainLayers, item.coreMaterial, item.writeNormalGBuffer});
        };
        if (declared.maxNewPipelines > 2U * MeshPass::kMaxLiteralReloadSlots ||
            (!q.translucentEnabled && (declared.water || declared.translucentAlphaMask || declared.planarReflection))) {
            m_meshRecipeReport.main.status = MeshRecipeStatus::Refused;
            m_meshRecipeReport.main.diagnostic = "invalid mesh recipe budget or translucent consumer without translucent support";
        } else {
            std::vector<Request> main;
            for (bool compact : {false, true}) {
                if (compact && !m_cfg.compactInstancePipelines) continue;
                for (bool sided : {false, true}) {
                    const auto lane = (compact ? 2u : 0u) | (sided ? 1u : 0u);
                    if (!declared.selectOpaqueSolidRecipes ||
                        (m_meshRecipeReport.readyOpaqueSolidRecipeLanes & (1u << lane)) != 0u)
                        main.push_back({.surface=Surface::Opaque, .doubleSided=sided, .compact=compact});
                }
                if (compact && !declared.compact) continue;
                for (bool sided : {false, true}) {
                    if (declared.alphaMask)
                        main.push_back({.surface=Surface::OpaqueAlphaMask, .doubleSided=sided, .compact=compact});
                    if (declared.implicit)
                        main.push_back({.surface=Surface::OpaqueImplicitGBuffer, .doubleSided=sided, .compact=compact});
                }
            }
            if (q.translucentEnabled) for (bool sided : {false, true}) {
                main.push_back({.surface=Surface::Translucent, .doubleSided=sided});
                if (declared.translucentAlphaMask)
                    main.push_back({.surface=Surface::TranslucentAlphaMask, .doubleSided=sided});
                if (declared.water) {
                    main.push_back({.surface=Surface::Translucent, .doubleSided=sided, .waterVertex=true});
                    if (declared.translucentAlphaMask)
                        main.push_back({.surface=Surface::TranslucentAlphaMask, .doubleSided=sided, .waterVertex=true});
                }
            }
            store(m_meshRecipeReport.main, m_meshPass->prepareRecipes(main, declared.maxNewPipelines));
            auto remaining = declared.maxNewPipelines - m_meshRecipeReport.main.newPipelines;
            if (declared.planarReflection && m_meshRecipeReport.main.status == MeshRecipeStatus::Ready) {
                ensurePlanarReflectionPass(m_viewOrchestrator->layout());
                auto& reflection = m_planarReflectionPass->meshPassForRecipePreparation();
                std::vector<Request> fallback{{.surface=Surface::OpaqueAlphaMask, .doubleSided=true}};
                if (declared.compact)
                    fallback.push_back({.surface=Surface::OpaqueAlphaMask, .doubleSided=true, .compact=true});
                store(m_meshRecipeReport.reflectionFallback, reflection.prepareRecipes(fallback, remaining));
                remaining -= m_meshRecipeReport.reflectionFallback.newPipelines;
                if (m_meshRecipeReport.reflectionVertexClipSupported &&
                    m_meshRecipeReport.reflectionFallback.status == MeshRecipeStatus::Ready) {
                    std::vector<Request> clip;
                    for (bool compact : {false, true}) {
                        if (compact && !declared.compact) continue;
                        for (bool sided : {false, true})
                            clip.push_back({.surface=Surface::Opaque, .doubleSided=sided,
                                            .compact=compact, .reflectionClip=true});
                    }
                    store(m_meshRecipeReport.reflectionClip, reflection.prepareRecipes(clip, remaining));
                }
            }
        }
        for (const auto* family : {&m_meshRecipeReport.main, &m_meshRecipeReport.reflectionFallback,
                                   &m_meshRecipeReport.reflectionClip}) {
            if (family->status == MeshRecipeStatus::Pending || family->status == MeshRecipeStatus::Refused)
                std::fprintf(stderr, "[mgfx] mesh recipe preparation incomplete: %s\n", family->diagnostic.c_str());
        }
    }

    MaterialLibraryConfig matLibCfg{};
    matLibCfg.maxMaterials = m_cfg.maxMaterials;
    matLibCfg.framesInFlight = m_loop->framesInFlight();
    matLibCfg.materialSetLayout = m_materialSetLayout.handle;
    matLibCfg.opaqueUnlitEnabled = m_meshPass->opaqueUnlitPipelinesAvailable();
    matLibCfg.translucentUnlitEnabled = m_meshPass->translucentUnlitPipelinesAvailable();
    matLibCfg.analyticUnlitGuidesEnabled = m_meshPass->analyticUnlitGuidesAvailable();
    matLibCfg.texturedUnlitEnabled = m_meshPass->texturedUnlitPipelinesAvailable();
    matLibCfg.digitalPanelsEnabled = m_meshPass->digitalPanelPipelinesAvailable();
    m_materialLibrary = std::make_unique<MaterialLibrary>(m_ctx, m_descAlloc.get(), matLibCfg);

    initSharedBuffers();
    ShadowPassConfig spCfg = m_cfg.shadow;
    spCfg.framesInFlight = m_loop->framesInFlight();
    spCfg.shadowMapSize = m_cfg.shadow.shadowMapSize;
    spCfg.shadowCascadeCount = std::clamp<std::uint32_t>(
        m_cfg.quality.shadowCascadeCount, 1u, pbr::kNumShadowCascades);
    spCfg.shadowOrthoHalfExtent = m_cfg.shadow.shadowOrthoHalfExtent;
    spCfg.shadowZNear = m_cfg.shadow.shadowZNear;
    spCfg.shadowZFar = m_cfg.shadow.shadowZFar;
    spCfg.shadowCameraDistance = m_cfg.shadow.shadowCameraDistance;
    spCfg.shadowAtlasSize = m_shadowOwnershipPlan.shadowAtlas
        ? m_cfg.shadow.shadowAtlasSize
        : 0;
    spCfg.shadowsEnabled = m_shadowOwnershipPlan.cascadedShadows;
    spCfg.rigid32ShadowsEnabled = pipelinePlan.directOutput && !m_cfg.meshRecipes.enabled;
    m_shadowPass = std::make_unique<ShadowPass>(m_ctx, spCfg);
    m_drawQueue = std::make_unique<DrawQueue>(
        *m_ctx, m_cfg.framesInFlight, m_cfg.maxInstancesPerFrame,
        m_materialLibrary.get(), m_meshPass.get(), m_cfg.maxDrawItemsPerFrame,
        m_temporalInstancesEnabled ? m_cfg.maxTemporalRigidObjects : 0U);
    
    IBLPassConfig icfg;
    icfg.enabled = m_environmentIblPlan.allocateRealCubes;
    icfg.hdrFormat = m_cfg.postProcess.hdrFormat;
    icfg.preparedEnvironment = m_cfg.environmentIblPayload;
    m_iblPass = std::make_unique<IBLPass>(m_ctx, icfg);
    m_iblPass->initialize();                  // before initPerFrame — view set writes env IBL bindings 5/6

    // Initialize shadow pass before initPerFrame so its stubs and sampler are available
    // for ViewOrchestrator descriptor set binding.
    m_shadowPass->initialize(m_viewOrchestrator->layout(), m_materialSetLayout.handle);

    initPerFrame();
    m_sceneExtent = resolveSceneExtent(initialPresentation.extent, m_cfg.sceneRenderScale);
    // Unknown desktop layouts and XR retain both view slots.
    const std::uint32_t viewCapacity =
        m_presentationPathSupport.outputLayout == PresentationOutputLayout::SingleView
            ? 1U : PresentationResourceKey::kMaxViews;
    if (m_presentationPathPlan.directForward()) {
        m_directTargets = std::make_unique<DirectForwardTargets>(*m_ctx, m_cfg.framesInFlight);
        m_directTargets->prepareTargetsIfNeeded(
            directTargetConfig(initialPresentation, m_sceneExtent, m_presentationPathPlan,
                               viewCapacity, fixedFoveationActive,
                               xrMultiviewDirect ? 2u : 1u));
        m_directTargets->commitPreparedTargets();
        const auto allocation = m_directTargets->allocationStats();
        std::fprintf(stderr,
                     "[mgfx] direct targets: %zu images, %.2f MiB allocated (%.2f MiB lazy)\n",
                     allocation.imageCount, static_cast<double>(allocation.bytes) / (1024.0 * 1024.0),
                     static_cast<double>(allocation.lazyBytes) / (1024.0 * 1024.0));
    } else {
        m_postPipeline = std::make_unique<PostProcessPipeline>(
            m_ctx, m_descAlloc.get(),
            PostProcessPipeline::Config{
                .framesInFlight = m_cfg.framesInFlight,
                .quality = m_cfg.quality,
                .postProcess = m_cfg.postProcess,
                .attachments = m_presentationAttachmentPlan,
                .presentationColorFormat = initialPresentation.colorFormat,
                .presentationDepthFormat = initialPresentation.depthFormat,
                .blackStubHDR = m_blackStubHDR.get(),
                .hzbDepthRequired = m_cfg.maxCullingDrawsPerFrame != 0U,
                .opaqueSceneCaptureMode = m_cfg.opaqueSceneCaptureMode,
                .opaqueViewCount = viewCapacity,
                .viewCapacity = viewCapacity,
            }, m_opaqueSceneLiveBytes, m_opaqueScenePeakBytes);
        const std::uint32_t viewSlotCount = PresentationResourceKey::kMaxViews;
        std::vector<vk::Buffer*> viewBufPtrs(
            static_cast<std::size_t>(m_loop->framesInFlight()) * viewSlotCount);
        std::vector<vk::Buffer*> atmosBufPtrs(m_loop->framesInFlight());
        for (std::uint32_t i = 0; i < m_loop->framesInFlight(); ++i) {
            for (std::uint32_t viewSlot = 0; viewSlot < viewSlotCount; ++viewSlot) {
                const auto key = PresentationResourceKey{i, viewSlot};
                viewBufPtrs[key.index(m_loop->framesInFlight())] =
                    m_viewOrchestrator->viewBuffer(i, viewSlot);
            }
            atmosBufPtrs[i] = m_backgroundAtmosBuffers[i].get();
        }
        m_postPipeline->initialize(m_sceneExtent, viewBufPtrs, atmosBufPtrs);
    }

    // Publish the capacity actually owned by the committed targets. This is
    // independent of whether a particular frame submits one or two eyes.
    SceneTargetShape initialSceneShape{};
    if (m_postPipeline) {
        initialSceneShape = m_postPipeline->targetShape();
    } else {
        initialSceneShape.viewCount = viewCapacity;
        for (std::uint32_t view = 0; view < viewCapacity; ++view)
            initialSceneShape.viewExtents[view] = m_sceneExtent;
    }
    m_sceneTargets.initialize(
        m_cfg.sceneRenderScale, initialSceneShape,
        m_postPipeline ? m_postPipeline->targetGeneration() : 1U, initialPresentation);

    if (q.textOverlayEnabled) {
        initWhiteAlbedo();
        TextPassConfig tcfg = cfg.text;
        tcfg.enabled = true;
        tcfg.framesInFlight = m_loop->framesInFlight();
        tcfg.colorFormat = pipelinePlan.text.colorFormat;
        tcfg.depthFormat = pipelinePlan.text.depthFormat;
        tcfg.sampleCount = pipelinePlan.text.samples;
        tcfg.fragmentDensityMap = pipelinePlan.text.fragmentDensityMap;
        tcfg.viewMask = pipelinePlan.text.viewMask;
        m_ownedTextPass = std::make_unique<TextPass>(
            m_ctx, m_descAlloc.get(), m_whiteAlbedo.get(), tcfg);
        m_textPass = m_ownedTextPass.get();
        m_textPass->prepare();
    }
    
    m_scenePass = std::make_unique<ScenePass>(ScenePass::Dependencies{
        .context = m_ctx,
        .descriptors = m_descAlloc.get(),
        .framesInFlight = m_cfg.framesInFlight,
        .maxCullingDrawsPerFrame = m_cfg.maxCullingDrawsPerFrame,
        .viewSetLayout = m_viewOrchestrator->layout(),
        .colorFormat = pipelinePlan.scene.colorFormat,
        .depthFormat = pipelinePlan.scene.depthFormat,
        .samples = pipelinePlan.scene.samples,
        .directOutput = pipelinePlan.directOutput,
        .fragmentDensityMap = pipelinePlan.scene.fragmentDensityMap,
        .viewMask = pipelinePlan.scene.viewMask,
        .opaqueSceneCaptureOwned = m_presentationAttachmentPlan.opaqueSceneCapture,
        .velocityBufferRequired = m_presentationAttachmentPlan.velocityBuffer,
        .temporalDepthHistoryMode = m_presentationAttachmentPlan.temporalDepthHistoryMode,
        .optionalPassPlan = resolveSceneOptionalPassPlan(m_cfg.quality),
        .lightsBuffers = std::span<const std::unique_ptr<vk::Buffer>>(m_lightsBuffers),
        .meshPass = m_meshPass.get(),
        .materials = m_materialLibrary.get(),
        .singleSampleTranslucency = pipelinePlan.translucent.samples != pipelinePlan.scene.samples,
        .viewCapacity = viewCapacity,
    });
    m_scenePass->prepare(m_sceneExtent.width, m_sceneExtent.height);

    m_viewOrchestrator->bindDescriptorSources(
        ViewOrchestrator::DescriptorSources{
            .atmosphereBuffers = std::span<const std::unique_ptr<vk::Buffer>>(m_atmosBuffers),
            .lightsBuffers = std::span<const std::unique_ptr<vk::Buffer>>(m_lightsBuffers),
            .jointBuffers = std::span<const std::unique_ptr<vk::Buffer>>(m_jointBuffers),
            .temporalRigidBuffers = std::span<const std::unique_ptr<vk::Buffer>>(m_temporalRigidBuffers),
            .shadowPass = m_shadowPass.get(),
            .postPipeline = m_postPipeline.get(),
            .iblPass = m_iblPass.get(),
            .scenePass = m_scenePass.get(),
            .blackStubHDR = m_blackStubHDR.get(),
            .shadowAtlasOwned = m_shadowOwnershipPlan.shadowAtlas,
            .opaqueSceneCaptureOwned = m_presentationAttachmentPlan.opaqueSceneCapture,
            .bakedEnvironmentAmbient = m_environmentIblPlan.useBakedAmbient,
            .backgroundAtmosphereBuffers = std::span<const std::unique_ptr<vk::Buffer>>(m_backgroundAtmosBuffers),
        },
        ViewOrchestrator::GenerationPolicy{
            .cascadedShadows = m_shadowOwnershipPlan.cascadedShadows,
            .shadowZFar = m_cfg.shadow.shadowZFar,
            .shadowFilterMode = static_cast<float>(
                static_cast<std::uint32_t>(m_cfg.quality.shadowFilterMode)),
            .volumetricLighting = m_cfg.quality.volumetricLightingEnabled,
            .volumetricClouds = m_cfg.quality.volumetricCloudsEnabled,
            .presentationPath = m_presentationPathPlan.path,
        });
    m_viewOrchestrator->updateDescriptorSets(m_sceneTargets.generation());

    m_orchestrator = std::make_unique<FrameOrchestrator>(
        FrameOrchestrator::Dependencies{
            .context = m_ctx,
            .graph = m_renderGraph.get(),
            .transferAcquires = &m_transferAcquires,
            .frameLoop = m_loop,
            .iblPass = m_iblPass.get(),
            .environmentIblPlan = &m_environmentIblPlan,
            .shadowPass = m_shadowPass.get(),
            .meshPass = m_meshPass.get(),
            .materials = m_materialLibrary.get(),
            .scenePass = m_scenePass.get(),
            .postPipeline = m_postPipeline.get(),
            .textPass = m_textPass,
            .presentationPath = m_presentationPathPlan.path,
            .sceneObservationContext = this,
            .declareSceneObservation = [](void* context, vk::RenderGraph& graph,
                                          const FrameViewContext& view) {
                auto& engine = *static_cast<Engine*>(context);
                if (engine.m_sceneColorProbe.phase != SceneProbePhase::Queued) return;
                engine.registerSceneColorProbePasses(
                    graph, graph.getResourceId(view.names->nameHDRTarget),
                    (view.sceneTargets.colorResolve.valid() ? view.sceneTargets.colorResolve.image
                                                           : view.sceneTargets.color.image),
                    view.sceneTargets.extent,
                    view.sceneTargets.colorFormat, engine.m_sceneTargets.generation());
            },
        });

    if (m_environmentIblPlan.bootBake) {
        m_iblPass->bakeEnvCubes(pbr::applyWeatherToAtmosphere(m_currentAtmosphere, m_currentWeather));
    }

    validatePostInit();
    validateRuntimeOwnership();
    constructionRollback.commit();
}

void Engine::validatePostInit() {
    const auto& q = m_cfg.quality;
    std::vector<std::string> failures;
    auto require = [&](bool cond, const char* msg) {
        if (!cond) failures.emplace_back(msg);
    };
    const auto F = m_cfg.framesInFlight;
    auto requireFrameSize = [&](std::size_t got, const char* name) {
        if (got != F) {
            char buf[160];
            std::snprintf(buf, sizeof(buf),
                "%s sized to %zu, expected framesInFlight (%u)",
                name, got, F);
            failures.emplace_back(buf);
        }
    };

    require(m_ctx          != nullptr, "Vulkan context not created");
    require(m_loop         != nullptr, "FrameLoop not created");
    require(m_loop && m_loop->presentationSurfaceState().drawable(),
            "Presentation generation not created");
    require(m_meshPass     != nullptr, "MeshPass not created");
    if (m_presentationPathPlan.directForward()) {
        const bool fixedFoveationActive =
            m_loop && m_loop->usesOpenXrCompositor() && m_loop->xrCompositor() &&
            m_loop->xrCompositor()->fixedFoveationState().has_value();
        const bool xrMultiviewDirect = isXrMultiviewDirectActive(
            m_presentationPathPlan, m_loop, m_ctx, fixedFoveationActive);
        require(m_postPipeline == nullptr, "Direct generation must not own composite post processing");
        require(m_directTargets && m_directTargets->matchesConfig(
                    directTargetConfig(m_sceneTargets.acceptedSurface(), m_sceneExtent,
                                       m_presentationPathPlan, m_sceneTargets.shape().viewCount,
                                       fixedFoveationActive, xrMultiviewDirect ? 2u : 1u)),
                "Direct targets disagree with the committed generation");
        require(!m_presentationAttachmentPlan.opaqueSceneCapture &&
                !m_presentationAttachmentPlan.normalGBuffer,
                "Direct generation cannot consume post-owned attachments");
        require(!autoExposureEnabled(), "Direct generation cannot enable auto exposure");
    } else {
        require(m_directTargets == nullptr, "Composite generation must not own direct targets");
        require(m_postPipeline != nullptr && m_postPipeline->postProcessPass() != nullptr,
                "Composite post process pass not created");
    }
    requireFrameSize(m_atmosBuffers.size(), "m_atmosBuffers");
    requireFrameSize(m_backgroundAtmosBuffers.size(), "m_backgroundAtmosBuffers");
    requireFrameSize(m_lightsBuffers.size(), "m_lightsBuffers");
    require(m_blackStubHDR != nullptr, "Black-stub HDR fallback missing");
    require(m_viewOrchestrator != nullptr, "ViewOrchestrator not created");
    if (m_viewOrchestrator) m_viewOrchestrator->validate(failures);

    if (m_shadowPass) m_shadowPass->validate(failures);
    if (m_meshPass) m_meshPass->validate(failures);
    if (m_postPipeline) m_postPipeline->validate(failures);
    if (m_iblPass) m_iblPass->validate(failures);
    if (q.textOverlayEnabled) {
        require(m_textPass != nullptr, "text overlay requested but pass failed to init");
        if (m_textPass) m_textPass->validate(failures);
    }

    const auto curveId = static_cast<std::int32_t>(m_cfg.postProcess.tonemapCurve);
    require(curveId >= 0 && curveId < pbr::kTonemapCurveCount,
            "tonemapCurve out of range");

    if (!failures.empty()) {
        std::string msg = "Engine preflight failed:";
        for (const auto& f : failures) {
            msg.append("\n  - ");
            msg.append(f);
        }
        throw std::runtime_error(msg);
    }
}

void Engine::validateRuntimeOwnership() const {
    const RenderOwnershipDrift drift = assessQualityOwnership(m_cfg.quality);
    if (!drift.any()) {
        return;
    }

    std::string message =
        "Engine quality mutation requires reconstructing the renderer:";
    const auto append = [&message](bool changed, const char* feature) {
        if (changed) {
            message.append("\n  - ");
            message.append(feature);
        }
    };
    append(drift.taaPass, "TAA");
    append(drift.bloomPass, "bloom");
    append(drift.composedImageFXAA, "composed-image FXAA");
    append(drift.duotoneRecipe, "duotone shader recipe");
    append(drift.bleachBypassRecipe, "bleach-bypass shader recipe");
    append(drift.colorVisionRecipe, "color-vision shader recipe");
    append(drift.colorInvertRecipe, "color-invert shader recipe");
    append(drift.environmentIbl, "environment IBL");
    append(drift.variableRateShading, "variable-rate shading");
    append(drift.contactShadows, "contact shadows");
    append(drift.screenSpaceReflections, "screen-space reflections");
    append(drift.clusteredVolumetricFog, "clustered volumetric fog");
    append(drift.opaqueSceneCapture, "opaque-scene refraction capture");
    append(drift.normalGBuffer, "normal G-buffer");
    append(drift.velocityBuffer, "velocity buffer");
    append(drift.cascadedShadows, "cascaded shadows");
    append(drift.shadowAtlas, "shadow atlas");
    append(drift.presentationPath, "presentation graph / MSAA samples");
    throw std::runtime_error(message);
}

RenderOwnershipDrift Engine::assessQualityOwnership(const RenderQuality& requested) const {
    const bool direct = m_presentationPathPlan.directForward();
    if (!m_scenePass ||
        (direct ? (m_postPipeline != nullptr || !m_directTargets)
                : (m_postPipeline == nullptr || m_directTargets != nullptr))) {
        throw std::runtime_error("Engine quality ownership assessment requires graph-compatible pass owners");
    }
    auto support = m_presentationPathSupport;
    support.proceduralHistory = m_proceduralPayload.descriptorSet != VK_NULL_HANDLE;
    support.autoExposure = m_runtimePostProcess.autoExposureEnabled;
    return resolveRenderOwnershipDrift(requested, RenderOwnershipSnapshot{
        .postProcess = m_postPipeline ? m_postPipeline->ownershipPlan() : PostProcessOwnershipPlan{},
        .scene = m_scenePass->optionalPassPlan(),
        .environmentIbl = m_environmentIblPlan,
        .environmentIblConsumerEnabled =
            !m_cfg.directionalPairLighting &&
            (m_cfg.clusteredStudioPbr ||
             meshAmbientProbeUsesEnvironment(m_cfg.meshAmbientProbe)),
        .preparedStaticEnvironment = static_cast<bool>(m_cfg.environmentIblPayload),
        .attachments = m_presentationAttachmentPlan,
        .shadows = m_shadowOwnershipPlan,
        .presentationPath = m_presentationPathPlan,
        .presentationSupport = support,
    });
}

void Engine::setProceduralPayload(const ProceduralPayload& payload) {
    if (m_presentationPathPlan.directForward() && payload.descriptorSet != VK_NULL_HANDLE)
        throw std::invalid_argument("Procedural HDR/history payload requires a composite Engine generation");
    if (payload.descriptorSet != VK_NULL_HANDLE && !payload.validPushConstants())
        throw std::invalid_argument("Procedural push constant size must be at most 128 bytes and a multiple of 4");
    if (payload.kind() == ProceduralPayload::Kind::MistVolume &&
        (!payload.sampledImage.valid() || !payload.resourceOwner))
        throw std::invalid_argument("Mist payload requires its exact sampled field and retained owner");
    m_proceduralPayload = payload;
}

void Engine::setEnvironmentVolumePayload(const EnvironmentVolumePayload& payload) {
    if (payload.descriptorSet != VK_NULL_HANDLE &&
        (m_presentationPathPlan.directForward() || !payload.valid()))
        throw std::invalid_argument("Environment volume requires composite rendering, exact sampled field and retained owner");
    m_environmentVolumePayload = payload;
}

bool Engine::setDirectionalShadowCasterBounds(std::optional<FrameShadowCasterBounds> bounds) noexcept {
    if (bounds && !validShadowCasterBounds(*bounds)) {
        m_directionalShadowCasterBounds.reset();
        return false;
    }
    m_directionalShadowCasterBounds = bounds;
    return true;
}

bool Engine::refractionRuntimeResourcesAvailable() const {
    if (!m_postPipeline || !m_postPipeline->hdrPass()) return false;
    return m_postPipeline->hdrPass()->refractionRuntimeResourcesAvailable();
}

void Engine::prepareOpaqueSceneCapture() {
    if (!m_presentationAttachmentPlan.opaqueSceneCapture || !m_postPipeline ||
        !m_postPipeline->hdrPass()) return;
    auto& hdr = *m_postPipeline->hdrPass();
    if (hdr.opaqueSceneTargetsAllocated() || !hdr.ensureOpaqueSceneTargets()) return;
}

Engine::MaterialSetLayoutOwner::~MaterialSetLayoutOwner() {
    if (handle && device) vkDestroyDescriptorSetLayout(device, handle, nullptr);
}

bool Engine::planarReflectionSolidVertexClipAvailable() const noexcept {
    return m_planarReflectionPass && m_planarReflectionPass->solidVertexClipAvailable();
}

OrdinaryOpaqueShaderArtifacts Engine::ordinaryOpaqueShaderArtifacts() const {
    return m_meshPass ? m_meshPass->ordinaryOpaqueShaderArtifacts()
                      : OrdinaryOpaqueShaderArtifacts{};
}

MeshShaderArtifacts Engine::meshShaderArtifacts() const {
    auto artifacts = m_meshPass ? m_meshPass->shaderArtifacts() : MeshShaderArtifacts{};
    if (m_planarReflectionPass) {
        auto reflection = m_planarReflectionPass->shaderArtifacts();
        artifacts.pipelineCount += reflection.pipelineCount;
        for (auto& path : reflection.paths) artifacts.paths.push_back(std::move(path));
        std::sort(artifacts.paths.begin(), artifacts.paths.end());
        artifacts.paths.erase(std::unique(artifacts.paths.begin(), artifacts.paths.end()),
                              artifacts.paths.end());
    }
    return artifacts;
}

CommittedShaderArtifacts Engine::meshSkyPostShaderArtifacts() const {
    auto mesh = meshShaderArtifacts();
    CommittedShaderArtifacts artifacts{mesh.pipelineCount, std::move(mesh.paths)};
    const auto append = [&artifacts](CommittedShaderArtifacts other) {
        artifacts.pipelineCount += other.pipelineCount;
        for (auto& path : other.paths) artifacts.paths.push_back(std::move(path));
    };
    if (m_scenePass) append(m_scenePass->skyShaderArtifacts());
    if (m_postPipeline && m_postPipeline->postProcessPass())
        append(m_postPipeline->postProcessPass()->shaderArtifacts());
    std::sort(artifacts.paths.begin(), artifacts.paths.end());
    artifacts.paths.erase(std::unique(artifacts.paths.begin(), artifacts.paths.end()),
                          artifacts.paths.end());
    return artifacts;
}

CommittedShaderArtifacts Engine::genericCullingShaderArtifacts() const {
    return m_scenePass ? m_scenePass->genericCullingShaderArtifacts()
                       : CommittedShaderArtifacts{};
}

ShaderArtifactReport Engine::shaderArtifactReport() const {
    ShaderArtifactReport report;
    const auto addMesh = [&report](std::string_view name, MeshShaderArtifacts artifacts) {
        report.add(name, {artifacts.pipelineCount, std::move(artifacts.paths)});
    };
    addMesh("mesh/main", m_meshPass ? m_meshPass->shaderArtifacts() : MeshShaderArtifacts{});
    if (m_planarReflectionPass) addMesh("mesh/reflection", m_planarReflectionPass->shaderArtifacts());
    else report.addAbsent("mesh/reflection");
    if (m_shadowPass && !m_shadowPass->shaderArtifactsReady()) report.addUnreported("shadow");
    else if (m_shadowPass) report.add("shadow", m_shadowPass->shaderArtifacts());
    else report.addAbsent("shadow");
    // IBL is a CPU bake and transfer-image owner, including its neutral cube.
    report.add("ibl");
    if (m_scenePass) report.append(m_scenePass->shaderArtifactReport());
    else report.addAbsent("scene");
    if (m_postPipeline) report.append(m_postPipeline->shaderArtifactReport());
    else report.addAbsent("post");
    if (m_textPass && !m_textPass->hasCommittedShaderArtifacts()) report.addUnreported("text");
    else if (m_textPass) report.add("text", m_textPass->shaderArtifacts());
    else report.addAbsent("text");
    return report;
}

MeshRecipeReport Engine::meshRecipeReport() const {
    auto report = m_meshRecipeReport;
    if (m_meshPass) {
        report.mainLateAdmissions = m_meshPass->lateRecipeAdmissions();
        const auto& declared = m_cfg.meshRecipes;
        if (!declared.literalAuthoring &&
            (declared.selectOpaqueSolidRecipes || declared.selectOpaqueAlphaMaskRecipes)) {
            // Non-authoring format rebuilds may load new bytes. Inspect live
            // selected slots here instead of reporting a stale verified identity.
            std::array<MeshPass::RecipeRequest, 8> requests{};
            std::size_t count = 0;
            const auto addFamily = [&](MeshRecipeSurface surface, std::uint32_t lanes) {
                for (std::uint32_t lane = 0; lane != 4; ++lane) {
                    if ((lanes & (1u << lane)) != 0u)
                        requests[count++] = {.surface = surface,
                                             .doubleSided = (lane & 1u) != 0u,
                                             .compact = (lane & 2u) != 0u};
                }
            };
            if (declared.selectOpaqueSolidRecipes)
                addFamily(MeshRecipeSurface::Opaque, report.readyOpaqueSolidRecipeLanes);
            if (declared.selectOpaqueAlphaMaskRecipes)
                addFamily(MeshRecipeSurface::OpaqueAlphaMask, declaredOpaqueAlphaMaskRecipes(declared).lanes);
            auto current = m_meshPass->prepareRecipes(
                std::span<const MeshPass::RecipeRequest>(requests.data(), count), 0);
            std::erase_if(report.main.shaders, [&](const MeshRecipeShaderEvidence& evidence) {
                return (declared.selectOpaqueSolidRecipes && evidence.surface == MeshRecipeSurface::Opaque) ||
                       (declared.selectOpaqueAlphaMaskRecipes && evidence.surface == MeshRecipeSurface::OpaqueAlphaMask);
            });
            if (current.readiness == MeshPass::RecipeReadiness::Ready) {
                for (auto& item : current.recipes)
                    report.main.shaders.push_back({std::move(item.vertexPath), std::move(item.fragmentPath), item.shaders,
                        item.request.surface, item.request.doubleSided, item.request.compact,
                        item.request.waterVertex, item.request.reflectionClip, item.loadedIdentityVerified,
                        item.terrainLayers, item.coreMaterial, item.writeNormalGBuffer});
            } else if (report.main.status != MeshRecipeStatus::Refused) {
                report.main.status = current.readiness == MeshPass::RecipeReadiness::Pending
                    ? MeshRecipeStatus::Pending : MeshRecipeStatus::Refused;
                report.main.diagnostic = std::move(current.diagnostic);
            }
        }
    }
    if (m_planarReflectionPass)
        report.reflectionLateAdmissions = m_planarReflectionPass->meshPassForRecipePreparation().lateRecipeAdmissions();
    return report;
}

MeshSolidPreparationResult Engine::prepareOpaqueSolidRecipes(
        std::uint32_t lanes, std::uint32_t maxNewPipelines) {
    MeshSolidPreparationResult result;
    result.readyLanes = m_meshRecipeReport.readyOpaqueSolidRecipeLanes;
    if (!m_loop || m_loop->frameActive()) {
        result.diagnostic = "solid preparation requires an idle owner-thread frame boundary";
        return result;
    }
    const auto& declared = m_cfg.meshRecipes;
    if (!declared.enabled || !declared.selectOpaqueSolidRecipes || declared.literalAuthoring ||
        declared.opaqueSolidPreparation == OpaqueSolidPreparationStrategy::DeclaredGeneration ||
        !m_meshPass || m_planarReflectionPass || m_meshRecipeReport.main.status != MeshRecipeStatus::Ready) {
        result.diagnostic = "solid preparation requires a ready, construction-selected cold strategy";
        return result;
    }
    if ((lanes & ~declared.opaqueSolidRecipeLanes) != 0U) {
        result.diagnostic = "requested solid lanes exceed the construction declaration";
        return result;
    }
    // Engine owns exactly one attachment layout. Each lane needs both material
    // families; the low-level owner independently verifies actual native slots.
    result.requiredPipelines = 2U * static_cast<std::uint32_t>(
        std::popcount(lanes & ~result.readyLanes));
    using Poll = vk::FrameLoop::SubmissionCompletionPoll;
    const auto completion = m_loop->pollSubmissionCompletion(m_loop->lastSubmittedSerial());
    if (completion != Poll::Complete && completion != Poll::Pending) {
        result.diagnostic = "solid preparation requires a healthy, known submission boundary";
        return result;
    }
    try {
        std::array<MeshPass::RecipeRequest, 4> requests{};
        std::size_t count = 0;
        for (std::uint32_t lane = 0; lane != 4; ++lane)
            if ((lanes & (1U << lane)) != 0U)
                requests[count++] = {.surface = MeshRecipeSurface::Opaque,
                    .doubleSided = (lane & 1U) != 0U, .compact = (lane & 2U) != 0U};
        auto candidate = m_meshPass->prepareOpaqueSolidRecipes(
            std::span<const MeshPass::RecipeRequest>(requests.data(), count),
            maxNewPipelines, declared.opaqueSolidPreparation);
        auto& preparation = candidate.preparation;
        if (preparation.readiness != MeshPass::RecipeReadiness::Ready) {
            result.status = preparation.readiness == MeshPass::RecipeReadiness::Pending
                ? MeshRecipeStatus::Pending : MeshRecipeStatus::Refused;
            result.diagnostic = std::move(preparation.diagnostic);
            return result;
        }
        // All allocations and diagnostics precede publication. Existing slot
        // addresses, shader generation and accepted temporal history stay valid.
        auto nextReport = m_meshRecipeReport;
        std::erase_if(nextReport.main.shaders, [lanes](const MeshRecipeShaderEvidence& evidence) {
            const auto lane = (evidence.compact ? 2U : 0U) | (evidence.doubleSided ? 1U : 0U);
            return evidence.surface == MeshRecipeSurface::Opaque && (lanes & (1U << lane)) != 0U;
        });
        for (auto& evidence : preparation.recipes)
            nextReport.main.shaders.push_back({std::move(evidence.vertexPath), std::move(evidence.fragmentPath),
                evidence.shaders, evidence.request.surface, evidence.request.doubleSided, evidence.request.compact,
                evidence.request.waterVertex, evidence.request.reflectionClip, evidence.loadedIdentityVerified,
                evidence.terrainLayers, evidence.coreMaterial, evidence.writeNormalGBuffer});
        nextReport.readyOpaqueSolidRecipeLanes |= lanes;
        nextReport.selectedOpaqueSolidPipelines += preparation.newPipelines;
        nextReport.main.newPipelines = preparation.newPipelines;
        if (!m_meshPass->canCommitOpaqueSolidRecipes(candidate)) {
            result.diagnostic = "solid preparation candidate became stale";
            return result;
        }
        result.newPipelines = preparation.newPipelines;
        static_assert(std::is_nothrow_move_assignable_v<MeshRecipeReport>);
        m_meshPass->commitOpaqueSolidRecipes(std::move(candidate));
        m_frameDrawIndex.publishOpaqueSolidRecipeLanes(nextReport.readyOpaqueSolidRecipeLanes);
        m_meshRecipeReport = std::move(nextReport);
        result.readyLanes = m_meshRecipeReport.readyOpaqueSolidRecipeLanes;
        result.status = MeshRecipeStatus::Ready;
    } catch (const vk::VulkanError& error) {
        if (error.result() == VK_ERROR_DEVICE_LOST || error.result() == VK_ERROR_SURFACE_LOST_KHR) throw;
        result.diagnostic = error.what();
    } catch (const std::exception& error) {
        result.diagnostic = error.what();
    }
    return result;
}

MeshLiteralReloadResult Engine::reloadMeshShaderLiterals() {
    MeshLiteralReloadResult result;
    result.generation = m_meshRecipeReport.literalGeneration;
    if (!m_loop || m_loop->frameActive()) {
        result.diagnostic = "mesh literal reload requires an idle owner-thread frame boundary";
        return result;
    }
    if (!m_cfg.meshRecipes.enabled || !m_cfg.meshRecipes.literalAuthoring || !m_meshPass ||
        m_meshRecipeReport.main.status != MeshRecipeStatus::Ready) {
        result.diagnostic = "mesh literal reload requires an enabled, ready declared family";
        return result;
    }
    if (m_cfg.meshRecipes.planarReflection &&
        (!m_planarReflectionPass || m_meshRecipeReport.reflectionFallback.status != MeshRecipeStatus::Ready ||
         (m_meshRecipeReport.reflectionVertexClipSupported &&
          m_meshRecipeReport.reflectionClip.status != MeshRecipeStatus::Ready))) {
        result.diagnostic = "mesh literal reload requires the declared reflection family to be ready";
        return result;
    }
    // Accepted work may still run: replacement pipelines can coexist with it.
    // Terminal or uncertain submission state cannot authorize any publication.
    using Poll = vk::FrameLoop::SubmissionCompletionPoll;
    const auto completion = m_loop->pollSubmissionCompletion(m_loop->lastSubmittedSerial());
    if (completion != Poll::Complete && completion != Poll::Pending) {
        result.diagnostic = "mesh literal reload requires a healthy, known submission boundary";
        return result;
    }
    m_retiredMeshLiteralFamilies.collectCompleted(m_loop->completedSubmissionSerial());
    try {
        // Validate every actual native slot in both owners before allocating a
        // single replacement. Declared draw recipes can share or omit native
        // variants and are not an accurate compilation-work denominator.
        auto mainPlan = m_meshPass->inspectLiteralReload();
        auto& mainPreparation = mainPlan.preparation;
        auto* reflectionOwner = m_planarReflectionPass
            ? &m_planarReflectionPass->meshPassForRecipePreparation() : nullptr;
        std::optional<MeshPass::LiteralReloadPlan> reflectionPlan;
        if (reflectionOwner) reflectionPlan.emplace(reflectionOwner->inspectLiteralReload());
        MeshPass::RecipePreparation emptyReflection;
        emptyReflection.readiness = MeshPass::RecipeReadiness::Ready;
        auto& reflectionPreparation = reflectionPlan ? reflectionPlan->preparation : emptyReflection;
        for (const auto* preparation : {&mainPreparation, &reflectionPreparation}) {
            if (preparation->readiness != MeshPass::RecipeReadiness::Ready) {
                result.status = preparation->readiness == MeshPass::RecipeReadiness::Pending
                    ? MeshRecipeStatus::Pending : MeshRecipeStatus::Refused;
                result.diagnostic = preparation->diagnostic;
                return result;
            }
        }
        // Shared shader paths must name the same inspected bytes across both
        // owners, even if an authoring tool replaces files between inspections.
        std::unordered_map<std::string_view, ShaderModuleContentIdentity> inspectedModules;
        inspectedModules.reserve(2U * (mainPreparation.recipes.size() + reflectionPreparation.recipes.size()));
        const auto rememberModule = [&](const std::string& path,
                                        const ShaderModuleContentIdentity& identity) {
            const auto [found, inserted] = inspectedModules.emplace(path, identity);
            if (!inserted && (found->second.byteCount != identity.byteCount ||
                              found->second.sha256 != identity.sha256))
                throw std::runtime_error("mesh literal shader changed between family inspections: " + path);
        };
        for (const auto* preparation : {&mainPreparation, &reflectionPreparation}) {
            for (const auto& evidence : preparation->recipes) {
                rememberModule(evidence.vertexPath, evidence.shaders.vertex);
                rememberModule(evidence.fragmentPath, evidence.shaders.fragment);
            }
        }
        if (!mainPreparation.contentChanged && !reflectionPreparation.contentChanged) {
            // An explicit authoring retry may have restored files after a
            // failed format rebuild. Re-admit that candidate at the next frame.
            m_renderTargetRebuildState.clear();
            m_sceneTargets.clearBlockedRequest();
            result.status = MeshRecipeStatus::Ready;
            result.diagnostic = "mesh shader contents are unchanged";
            return result;
        }
        if (result.generation == std::numeric_limits<std::uint64_t>::max()) {
            result.diagnostic = "mesh literal generation exhausted";
            return result;
        }
        const std::uint64_t requiredPipelines =
            std::uint64_t{mainPreparation.newPipelines} + reflectionPreparation.newPipelines;
        if (requiredPipelines > m_cfg.meshRecipes.maxNewPipelines) {
            result.diagnostic = "mesh literal reload requires " + std::to_string(requiredPipelines) +
                " replacement pipelines; configured budget is " +
                std::to_string(m_cfg.meshRecipes.maxNewPipelines);
            return result;
        }
        if (!m_retiredMeshLiteralFamilies.canRetire()) {
            result.status = MeshRecipeStatus::Pending;
            result.diagnostic = "mesh literal reload is waiting for prior graphics completion";
            return result;
        }
        auto main = mainPreparation.contentChanged
            ? m_meshPass->buildLiteralReload(mainPlan) : nullptr;
        auto reflection = reflectionPreparation.contentChanged
            ? reflectionOwner->buildLiteralReload(*reflectionPlan) : nullptr;
        // Both builds checked the exact inspected identities. These reports
        // become visible only with the no-fail family publication below.
        for (auto& evidence : mainPreparation.recipes) evidence.loadedIdentityVerified = true;
        for (auto& evidence : reflectionPreparation.recipes) evidence.loadedIdentityVerified = true;
        auto nextReport = m_meshRecipeReport;
        const auto convert = [](MeshPass::RecipeEvidence& item) {
            return MeshRecipeShaderEvidence{std::move(item.vertexPath), std::move(item.fragmentPath), item.shaders,
                item.request.surface, item.request.doubleSided, item.request.compact,
                item.request.waterVertex, item.request.reflectionClip, item.loadedIdentityVerified,
                item.terrainLayers, item.coreMaterial, item.writeNormalGBuffer};
        };
        nextReport.main.shaders.clear();
        nextReport.main.shaders.reserve(mainPreparation.recipes.size());
        for (auto& item : mainPreparation.recipes) nextReport.main.shaders.push_back(convert(item));
        nextReport.main.newPipelines = mainPreparation.newPipelines;
        nextReport.main.status = MeshRecipeStatus::Ready;
        nextReport.main.diagnostic.clear();
        if (reflectionPlan) {
            nextReport.reflectionFallback.shaders.clear();
            nextReport.reflectionClip.shaders.clear();
            nextReport.reflectionFallback.newPipelines = 0;
            nextReport.reflectionClip.newPipelines = 0;
            for (auto& item : reflectionPreparation.recipes) {
                auto& target = item.request.reflectionClip ? nextReport.reflectionClip : nextReport.reflectionFallback;
                if (item.replacementRequired) ++target.newPipelines;
                target.shaders.push_back(convert(item));
            }
        }
        ++nextReport.literalGeneration;
        struct Retired {
            std::unique_ptr<MeshPass> main;
            std::unique_ptr<MeshPass> reflection;
        };
        auto retired = std::make_shared<Retired>();
        std::shared_ptr<const void> retiredOwner = retired;
        const auto retireAfter = m_loop->lastSubmittedSerial();
        static_assert(std::is_nothrow_move_assignable_v<MeshRecipeReport>);
        if (mainPreparation.contentChanged)
            m_meshPass->swapLiteralReloadPipelines(*main);
        if (reflection && reflectionPreparation.contentChanged)
            reflectionOwner->swapLiteralReloadPipelines(*reflection);
        retired->main = std::move(main);
        retired->reflection = std::move(reflection);
        m_retiredMeshLiteralFamilies.retire(m_meshRecipeReport.literalGeneration, retireAfter,
                                            std::move(retiredOwner));
        m_meshRecipeReport = std::move(nextReport);
        m_retiredMeshLiteralFamilies.collectCompleted(m_loop->completedSubmissionSerial());
        m_renderTargetRebuildState.clear();
        m_sceneTargets.clearBlockedRequest();
        result.status = MeshRecipeStatus::Ready;
        result.generation = m_meshRecipeReport.literalGeneration;
        result.retireAfterSubmission = retireAfter;
    } catch (const vk::VulkanError& error) {
        if (error.result() == VK_ERROR_DEVICE_LOST || error.result() == VK_ERROR_SURFACE_LOST_KHR) throw;
        result.diagnostic = error.what();
    } catch (const std::exception& error) {
        result.diagnostic = error.what();
    }
    return result;
}

std::uint32_t Engine::planarReflectionClipFallbackRecipes() const noexcept {
    return m_planarReflectionPass ? m_planarReflectionPass->clipFallbackRecipes() : 0;
}

std::uint64_t Engine::planarReflectionBytes() const noexcept {
    return m_planarReflectionPass ? m_planarReflectionPass->residentBytes() : 0;
}

Engine::OpaqueSceneAllocationBytes Engine::opaqueSceneAllocationBytes() const noexcept {
    const auto active = m_postPipeline && m_postPipeline->hdrPass()
        ? m_postPipeline->hdrPass()->opaqueSceneAllocationBytes() : 0;
    return {active, m_opaqueSceneLiveBytes, m_opaqueScenePeakBytes};
}

TemporalHistoryAdmission Engine::lastTemporalHistoryAdmission() const noexcept {
    return m_lastTemporalHistoryAdmission;
}

bool Engine::lastTemporalViewPredecessorValid(std::uint32_t viewSlot) const noexcept {
    return viewSlot < m_lastTemporalViewPredecessorValid.size() &&
           m_lastTemporalViewPredecessorValid[viewSlot];
}

Engine::OpaqueSceneCaptureObservation
Engine::opaqueSceneCaptureObservation(std::uint32_t viewSlot) const noexcept {
    OpaqueSceneCaptureObservation result{};
    result.requested = m_cfg.opaqueSceneCaptureMode;
    if (!m_presentationAttachmentPlan.opaqueSceneCapture || !m_postPipeline ||
        !m_postPipeline->hdrPass() || viewSlot >= m_sceneTargets.shape().viewCount ||
        m_postPipeline->targetGeneration() != m_sceneTargets.generation() ||
        m_sceneTargets.generation() == 0) return result;
    auto* hdr = m_postPipeline->hdrPass();
    if (!hdr->opaqueViewActive(viewSlot)) return result;
    const auto scene = m_sceneTargets.shape().storageExtent(viewSlot);
    const auto expected = resolveOpaqueSceneCaptureLayout(hdr->config().opaqueSceneCaptureMode,
                                                          scene.width, scene.height);
    if (!expected.valid()) return result;
    for (std::uint32_t frame = 0; frame < m_cfg.framesInFlight; ++frame) {
        const auto& color = hdr->opaqueSceneTarget(frame, viewSlot);
        const auto& depth = hdr->opaqueDepthTarget(frame, viewSlot);
        if (!color.image || !color.view || !depth.image || !depth.view ||
            color.extent.width != expected.width || color.extent.height != expected.height ||
            color.mipLevels != expected.mipLevels || depth.extent.width != scene.width ||
            depth.extent.height != scene.height) return result;
    }
    result.resourcesAvailable = true;
    result.effective = hdr->config().opaqueSceneCaptureMode;
    result.extent = {expected.width, expected.height};
    result.mipLevels = expected.mipLevels;
    result.targetGeneration = m_sceneTargets.generation();
    result.depthEncoding = hdr->config().samples == VK_SAMPLE_COUNT_4_BIT
        ? OpaqueDepthEncoding::SampleInterval : OpaqueDepthEncoding::Scalar;
    return result;
}

Engine::~Engine() {
    if (!m_ctx) return;

    m_taskGraph.reset();
    if (m_asyncUploader) {
        try { m_asyncUploader->flushAndWait(); }
        catch (const vk::VulkanError& error) {
            if (error.result() != VK_ERROR_DEVICE_LOST &&
                m_asyncUploader->retireChecked() != VK_SUCCESS) {
                std::terminate();
            }
        } catch (...) {
            if (m_asyncUploader->retireChecked() != VK_SUCCESS) std::terminate();
        }
    }
    const VkResult retirement = waitIdleChecked();
    if (retirement != VK_SUCCESS && retirement != VK_ERROR_DEVICE_LOST) {
        std::terminate();
    }
    m_retiredScenes.clear();
    m_frameImageLeases.clear();
    m_framePayloadLeases.clear();
    m_proceduralPayload = {};
    m_environmentVolumePayload = {};
    m_graphicsImports.reset();
    m_asyncUploader.reset();

    m_retiredMeshLiteralFamilies.clear();
    if (m_postPipeline) m_postPipeline->destroyTargets();
    m_directTargets.reset();
    m_scenePass.reset();
    m_shadowPass.reset();
    if (m_iblPass) m_iblPass->destroy();
    m_iblPass.reset();

    if (m_materialSetLayout.handle) {
        vkDestroyDescriptorSetLayout(
            m_ctx->device().logical(), m_materialSetLayout.handle, nullptr);
        m_materialSetLayout.handle = VK_NULL_HANDLE;
    }
    if (m_digitalPanelSetLayout) {
        vkDestroyDescriptorSetLayout(m_ctx->device().logical(), m_digitalPanelSetLayout, nullptr);
        m_digitalPanelSetLayout = VK_NULL_HANDLE;
    }
}

TemporalObjectId Engine::allocateTemporalObjectId() {
    if (m_loop && m_loop->frameActive()) {
        throw std::logic_error(
            "Engine::allocateTemporalObjectId must run outside frame recording");
    }
    if (m_nextTemporalObjectId == 0U ||
        m_nextTemporalObjectId == std::numeric_limits<std::uint64_t>::max()) {
        throw std::overflow_error("temporal object identity range exhausted");
    }
    return TemporalObjectId{m_nextTemporalObjectId++};
}

std::shared_ptr<DigitalPanel> Engine::createDigitalPanel(const DigitalPanelDescription& description,
                                                       const scene::TexturePayload& payload) {
    if(!m_cfg.digitalPanels||!m_digitalPanelSetLayout||m_loop->frameActive())
        throw std::logic_error("digital panel requires enabled cold generation preparation");
    if (!validDigitalPanelDescription(description))
        throw std::invalid_argument("digital panel description invalid");
    for (const auto& existing:m_digitalPanels)
        if (existing && existing.use_count()>1 && existing->description().contentId==description.contentId)
            throw std::invalid_argument("digital panel content ID already active");
    // Gate both queue-family paths before native preparation or slot-reuse waits.
    // Known accepted work may remain in flight while a distinct panel is built.
    using Completion = vk::FrameLoop::SubmissionCompletionPoll;
    const auto completion = m_loop->pollSubmissionCompletion(m_loop->lastSubmittedSerial());
    if (completion != Completion::Complete && completion != Completion::Pending)
        throw std::runtime_error("digital panel creation requires a healthy, known submission boundary");
    auto available=std::find_if(m_digitalPanels.begin(),m_digitalPanels.end(),[](const auto& panel){return !panel;});
    if(available==m_digitalPanels.end()) {
        available=std::find_if(m_digitalPanels.begin(),m_digitalPanels.end(),[](const auto& panel){return panel.use_count()==1;});
        if(available!=m_digitalPanels.end())waitIdle();
    }
    if(available==m_digitalPanels.end())throw std::length_error("digital panel generation capacity");
    auto panel=std::shared_ptr<DigitalPanel>(new DigitalPanel(*m_ctx,m_drawQueue.get(),m_digitalPanelSetLayout,
        m_loop->framesInFlight(),description,payload));
    if (m_ctx->device().queueFamilies().transfer != m_ctx->device().queueFamilies().graphics) {
        // The constructor completed the upload/release for the whole atlas.
        // Publish through exactly one acquire path before exposing the panel.
        const std::array imports{GraphicsImageImport{
            .owner = panel->m_atlas,
            .range = {VK_IMAGE_ASPECT_COLOR_BIT, 0, panel->m_atlas->mipLevels(), 0, 1},
            .stages = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
            .access = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
        }};
        if (!enqueueGraphicsImports(imports, {})) {
            throw std::length_error("digital panel graphics import refused: renderer unavailable or import budget exhausted");
        }
    }
    *available=panel;
    return panel;
}

void Engine::waitIdle() {
    if (m_loop->frameActive())
        throw std::logic_error("Engine::waitIdle must run outside frame recording");
    if (m_loop->waitIdleChecked() != VK_SUCCESS) {
        if (m_sceneColorProbe.phase != SceneProbePhase::Idle)
            finishSceneColorProbe(SceneColorProbeStatus::Rejected);
        throw std::runtime_error("Engine::waitIdle could not prove graphics completion");
    }
    const auto completed = m_loop->lastSubmittedSerial();
    collectSceneColorProbe(completed);
    if (m_sceneColorProbe.phase == SceneProbePhase::Queued)
        finishSceneColorProbe(SceneColorProbeStatus::Cancelled);
    for (auto& slot : m_frameImageLeases) {
        slot.owners.clear(); slot.bytes = 0; slot.submissionSerial = 0;
    }
    for (auto& slot : m_framePayloadLeases) {
        slot.owners.clear(); slot.bytes = 0; slot.submissionSerial = 0;
    }
    collectCompletedFrameResources(completed);
}

VkResult Engine::waitIdleChecked() const noexcept {
    return m_loop ? m_loop->waitIdleChecked() : VK_ERROR_INITIALIZATION_FAILED;
}

void Engine::initWhiteAlbedo() {
    m_whiteAlbedo = std::make_unique<vk::Image>(*m_ctx, vk::Image::CreateInfo{
        .width = 1, .height = 1,
        .format = VK_FORMAT_R8G8B8A8_SRGB,
    });
    m_whiteAlbedo->uploadStaged(kWhiteRGBA.data(), kWhiteRGBA.size());
}

void Engine::initBlackStubHDR() {
    const auto pixelBytes = vk::detail::uncompressedColorTexelBytes(m_cfg.postProcess.hdrFormat);
    const std::vector<std::uint8_t> zeroPixel(pixelBytes, 0u);
    m_blackStubHDR = std::make_unique<vk::Image>(*m_ctx, vk::Image::CreateInfo{
        .width  = 1, .height = 1,
        .format = m_cfg.postProcess.hdrFormat,
        .addressU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
    });
    m_blackStubHDR->uploadStaged(zeroPixel.data(), zeroPixel.size());
}

void Engine::ensurePlanarReflectionPass(VkDescriptorSetLayout viewLayout) {
    if (m_planarReflectionPass) return;
    // Recipe preflight can precede lifecycle initialization. Only that cold
    // path may use the transport format; lazy recreation uses committed state.
    const VkFormat acceptedDepthFormat = m_sceneTargets.acceptedSurface().depthFormat;
    const VkFormat depthFormat = acceptedDepthFormat != VK_FORMAT_UNDEFINED
        ? acceptedDepthFormat
        : m_loop->presentationSurfaceState().depthFormat;
    m_planarReflectionPass = std::make_unique<PlanarReflectionPass>(
        *m_ctx, *m_descAlloc, viewLayout, m_materialSetLayout.handle,
        m_cfg.postProcess.hdrFormat, depthFormat, m_cfg.framesInFlight,
        m_cfg.planarReflectionVertexClipping,
        m_cfg.meshRecipes.enabled && m_cfg.meshRecipes.literalAuthoring,
        m_cfg.indirectDrawRecording,
        m_cfg.meshRecipes.enabled && m_cfg.meshRecipes.terrainLayers,
        m_cfg.planarReflectionFullLighting,
        m_cfg.compactInstancePipelines);
}

void Engine::preparePlanarReflectionView(const vk::FrameContext& frame,
        FrameViewContext& view, const FrameRenderPlan& plan) {
    const auto disable = [&] {
        view.resources.planarReflection = vk::kInvalidResourceID;
        m_viewOrchestrator->setPlanarReflection(frame.frameIndex, view.resourceViewSlot,
            VK_NULL_HANDLE, VK_NULL_HANDLE, math::vec4(0.f));
    };
    // Reflection has its own single-sample targets. Its receiver may also be
    // single-sampled after the mixed opaque-4x resolve; uniform 4x remains
    // outside this reflection contract.
    const bool reflectionSceneSupported =
        view.sceneTargets.translucentSamples == VK_SAMPLE_COUNT_1_BIT &&
        (view.sceneTargets.samples == VK_SAMPLE_COUNT_1_BIT ||
         (view.sceneTargets.samples == VK_SAMPLE_COUNT_4_BIT &&
          m_presentationPathPlan.compositeRenderMode == CompositeRenderMode::OpaqueMsaa));
    if (m_presentationPathPlan.directForward() || !plan.translucentEnabled ||
        !reflectionSceneSupported ||
        !(plan.hasSurfaceOnlyPlanarConsumers ||
          (plan.refractionEnabled && plan.hasPlanarReflectionConsumers)) ||
        !m_meshPass->consumesLightClusters() ||
        !view.planarReflectionPlane || !std::isfinite(*view.planarReflectionPlane) ||
        !std::isfinite(view.planarReflectionScale) || view.planarReflectionScale <= 0.f ||
        m_cfg.maxPlanarReflectionBytes == 0) {
        disable();
        return;
    }
    if (view.viewSet == VK_NULL_HANDLE || view.translucentViewSet == VK_NULL_HANDLE)
        throw std::logic_error("reflection requires the current opaque and translucent view descriptors");
    ensurePlanarReflectionPass(m_viewOrchestrator->layout());
    // The presentation transaction updates this fixed pipeline recipe before
    // publishing new scene targets. Keep a defensive neutral mismatch path.
    if (m_planarReflectionPass->depthFormat() != view.sceneTargets.depthFormat) {
        disable();
        return;
    }
    const auto* source = static_cast<const pbr::ViewBlock*>(
        m_viewOrchestrator->viewBuffer(frame.frameIndex, view.resourceViewSlot)->mapped());
    if (!source) throw std::logic_error("reflection requires the current packed view");
    std::array<vk::ResourceID, pbr::kNumShadowCascades> cascades{};
    cascades.fill(vk::kInvalidResourceID);
    vk::ResourceID atlas = vk::kInvalidResourceID;
    IBLPass::GraphResources environment{};
    if (m_cfg.planarReflectionFullLighting) {
        // Shadows are declared once for this frame before the eye loop. These
        // IDs name the actual admitted maps, not stub descriptor aliases.
        if (plan.shadowsEnabled && m_shadowPass) {
            for (std::uint32_t c = 0; c < cascades.size(); ++c)
                cascades[c] = m_shadowPass->cascadeResourceId(c);
            atlas = m_shadowPass->atlasResourceId();
        }
        // Reuse the global upload's exact cube identities and entry state.
        // Reflection walks the light registry; it never reads eye clusters.
        if (m_iblPass && m_environmentIblPlan.useBakedAmbient)
            environment = m_iblPass->registerResources(*m_renderGraph);
    }
    const auto reflection = m_planarReflectionPass->registerPass(*m_renderGraph,
        view.names->passPrefix, frame.frameIndex, view.resourceViewSlot,
        view.sceneTargets.extent, view.planarReflectionScale, *view.planarReflectionPlane,
        view.viewSet, *source, m_blackStubHDR->view(), m_blackStubHDR->sampler(),
        m_frameDrawItems, m_materialLibrary.get(), cascades, atlas,
        environment.irradiance, environment.radiance, m_cfg.maxPlanarReflectionBytes);
    if (reflection == vk::kInvalidResourceID) {
        disable();
        return;
    }
    view.resources.planarReflection = reflection;
    m_viewOrchestrator->setPlanarReflection(frame.frameIndex, view.resourceViewSlot,
        m_planarReflectionPass->imageView(frame.frameIndex, view.resourceViewSlot),
        m_planarReflectionPass->sampler(frame.frameIndex, view.resourceViewSlot),
        m_planarReflectionPass->receiverParams(frame.frameIndex, view.resourceViewSlot));
}

void Engine::initLayoutsAndPipeline() {
    const auto descriptorPlan = resolveDescriptorPoolPlan(m_cfg, m_presentationPathPlan);
    auto dev = m_ctx->device().logical();

    m_viewOrchestrator->initialize();

    auto materialLayout = vk::DescriptorSetLayoutBuilder()
        .addBinding(pbr::kMaterialScalarsBinding,
                    VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                    VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT);
    for (const auto& slot : pbr::kMaterialTextureSlots) {
        if (slot.state != pbr::MaterialTextureSlotState::Implemented) continue;
        materialLayout.addBinding(slot.binding,
                                  VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                  VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT);
    }
    m_materialSetLayout.device = dev;
    m_materialSetLayout.handle = materialLayout.build(dev);
    if (m_cfg.digitalPanels) {
        m_digitalPanelSetLayout = vk::DescriptorSetLayoutBuilder()
            .addBinding(0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_SHADER_STAGE_FRAGMENT_BIT)
            .addBinding(1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_FRAGMENT_BIT)
            .build(dev);
    }

    m_descAlloc = std::make_unique<vk::DescriptorAllocator>(*m_ctx,
        descriptorPlan.maxSets,
        std::vector<VkDescriptorPoolSize>(descriptorPlan.sizes.begin(), descriptorPlan.sizes.end()));
}

void Engine::initSharedBuffers() {
    setAtmosphere(pbr::Atmosphere{});
    auto& key = m_currentLights.slots[0];
    key.kind     = pbr::LightKind::Directional;
    key.positionOrDirection = math::vec3(0.4f, -1.0f, -0.4f);
    key.color    = math::vec3(1.0f, 0.96f, 0.88f);
    key.radiance = 3.0f;
    m_currentLights.activeCount = 1;
    m_lightInputSpan = 1;
}

void Engine::initPerFrame() {
    const std::uint32_t F = m_cfg.framesInFlight;
    m_viewOrchestrator->allocate(F, m_descAlloc.get(), m_presentationPathPlan.directForward());
    m_backgroundAtmosBuffers.reserve(F);
    m_cachedBackgroundAtmosBlocks.assign(F, pbr::AtmosphereBlock{});
    m_backgroundAtmosBufferValid.assign(F, false);
    m_atmosBuffers.reserve(F);
    m_cachedAtmosBlocks.assign(F, pbr::AtmosphereBlock{});
    m_atmosBufferValid.assign(F, false);
    m_lightsBuffers.reserve(F);
    m_cachedLightBlocks.assign(F, pbr::LightsBlock{});
    m_cachedLightUploadBytes.assign(F, 0u);
    m_cachedLightSlotRevisions.assign(F, 0u);
    m_uploadedSnapshots.assign(F, UploadedFrameSnapshotCache{});
    m_uploadedLightsGenerations.assign(F, 0U);
    m_jointBuffers.reserve(F);
    m_cachedJointRevisions.assign(F, 0u);
    m_temporalRigidBuffers.reserve(F);
    m_pendingTemporalRigidFrames.resize(F);
    m_temporalRigidIndexEpoch = 0U;
    if (m_presentationAttachmentPlan.velocityBuffer) {
        m_temporalRigidIndex.assign(
            std::bit_ceil(m_temporalRigidHistory.capacity() * 2U), TemporalRigidIndexEntry{});
        m_temporalRigidPredecessorValid.assign(m_temporalRigidHistory.capacity(), 0U);
        for (auto& pending : m_pendingTemporalRigidFrames) {
            pending.poses.reserve(m_cfg.maxTemporalRigidObjects);
        }
    }
    for (std::uint32_t i = 0; i < F; ++i) {
        m_backgroundAtmosBuffers.push_back(std::make_unique<vk::Buffer>(
            *m_ctx, sizeof(pbr::AtmosphereBlock),
            VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
            vk::BufferLocation::HostVisible));
        m_atmosBuffers.push_back(std::make_unique<vk::Buffer>(
            *m_ctx, sizeof(pbr::AtmosphereBlock),
            VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
            vk::BufferLocation::HostVisible));
        m_lightsBuffers.push_back(std::make_unique<vk::Buffer>(
            *m_ctx, sizeof(pbr::LightsBlock),
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
            vk::BufferLocation::HostVisible));
            
        // Stub 64 B SSBO initially so static scenes never pay 32 MiB UMA for unused skinning slots.
        m_jointBuffers.push_back(std::make_unique<vk::Buffer>(*m_ctx,
            sizeof(math::mat4),
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
            vk::BufferLocation::HostVisible));

        const bool rigidHistoryOwned = m_presentationAttachmentPlan.velocityBuffer;
        const VkDeviceSize rigidBytes = rigidHistoryOwned
            ? static_cast<VkDeviceSize>(m_cfg.maxTemporalRigidObjects) * sizeof(math::mat4) *
                  (m_temporalInstancesEnabled ? 2U : 1U)
            : sizeof(math::mat4);
        auto rigidBuffer = std::make_unique<vk::Buffer>(*m_ctx, rigidBytes,
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
            vk::BufferLocation::HostVisible);
        if (!rigidHistoryOwned) {
            // The descriptor layout remains stable even when the shader has
            // no motion consumer. Bind a small, initialized neutral matrix.
            const math::mat4 identity{1.0f};
            rigidBuffer->write(&identity, sizeof(identity));
        }
        m_temporalRigidBuffers.push_back(std::move(rigidBuffer));
    }
}

void Engine::initInstanceArenas() {
}

FrameRenderPlan Engine::buildFrameRenderPlan(
        const FrameDrawIndex& drawIndex) const {
    FrameRenderPlan plan{};
    plan.proceduralPayload        = m_proceduralPayload;
    plan.environmentVolumePayload = m_environmentVolumePayload;
    plan.writeNormalGBuffer       = normalGBufferRequired();
    plan.translucentPipelinesAvailable = m_meshPass->translucentPipelinesAvailable();
    // The active Stage-1/2 shaders return before scene refraction. A generic
    // blended pipeline is not proof that it consumes a captured HDR image.
    plan.refractionPipelinesAvailable = plan.translucentPipelinesAvailable &&
        m_meshPass->consumesLightClusters();
    plan.shadowPipelinesAvailable = m_shadowPass ? m_shadowPass->pipelinesAvailable() : false;

    plan.hasTranslucent = drawIndex.hasTranslucent();
    plan.hasRefractionConsumers = drawIndex.hasRefractionConsumers();
    plan.hasPlanarReflectionConsumers = drawIndex.hasPlanarReflectionConsumers();
    plan.hasSurfaceOnlyPlanarConsumers = drawIndex.hasSurfaceOnlyPlanarConsumers();
    plan.hasOpaqueMeshDraws = drawIndex.hasOpaque();
    if (plan.hasOpaqueMeshDraws && !m_presentationPathPlan.directForward() &&
        m_meshPass->consumesLightClusters() && m_lightSnapshot &&
        m_lightSnapshot->activeCount != 0 &&
        m_lightSnapshot->lights[0].positionKind.w == static_cast<float>(pbr::LightKind::Directional)) {
        plan.waterReceivers = m_waterReceiverSurfaces;
        if (plan.waterReceivers[0].nx || plan.waterReceivers[1].nx) {
            // The producer publication has no accepted appearance predecessor yet.
            plan.temporalHistory.reject(TemporalHistoryRejection::UnprovenColorObservation);
        }
    }
    plan.hasGenericCullingDraws = drawIndex.hasGenericCulling();
    plan.hasShadowCasters = drawIndex.hasShadowCasters();

    const FramePassAdmission admission = resolveFramePassAdmission({
        .cascadedShadowsOwned = m_shadowOwnershipPlan.cascadedShadows,
        .shadowPipelinesAvailable = plan.shadowPipelinesAvailable,
        .hasTranslucentDraws = plan.hasTranslucent,
        .translucentPipelinesAvailable = plan.translucentPipelinesAvailable,
        .hasRefractionConsumers = plan.hasRefractionConsumers,
        .refractionPipelinesAvailable = plan.refractionPipelinesAvailable,
        .opaqueSceneCaptureOwned = m_presentationAttachmentPlan.opaqueSceneCapture,
        .refractionRuntimeResourcesAvailable = refractionRuntimeResourcesAvailable(),
        .hasShadowConsumers = plan.hasShadowCasters || m_shadowOwnershipPlan.shadowAtlas,
    });
    plan.shadowsEnabled = admission.shadowsEnabled;
    plan.translucentEnabled = admission.translucentEnabled;
    plan.refractionEnabled = admission.refractionEnabled;
    plan.featureSummary = admission.reasons;

    return plan;
}

pbr::AtmosphereBlock Engine::packAtmosphere(const pbr::Atmosphere& a) {
    if (m_cfg.directionalPairLighting)
        return pbr::packDirectionalPairAtmosphere(a, m_cfg.directionalPairAmbientStrength);
    if (!atmosphereIblEnabled(m_cfg.quality)) {
        return pbr::packAtmosphereBlock(a, false, false, 0.0f);
    }
    const float envActive = m_environmentIblPlan.useBakedAmbient ? 1.0f : 0.0f;
    const std::uint32_t radianceMips =
        (m_iblPass && m_iblPass->radianceMipLevels() > 0)
            ? m_iblPass->radianceMipLevels()
            : pbr::kEnvRadianceMips;
    const float maxLod = static_cast<float>(radianceMips - 1u);
    return pbr::packAtmosphereBlock(a, true, envActive > 0.5f, maxLod);
}

pbr::Atmosphere Engine::updateSnapshots(const vk::FrameContext& fc) {
    // ── Phase 3 Snapshot ───────────────────────────────────────────
    const auto activeAtmosphere = pbr::applyWeatherToAtmosphere(m_currentAtmosphere, m_currentWeather);
    const auto background = m_cfg.backgroundSkyEnabled
        ? pbr::packAtmosphereBlock(activeAtmosphere, true, false, 0.0f, m_cfg.backgroundSunSuppression)
        : pbr::packBackgroundAtmosphereBlock(activeAtmosphere);
    if (fc.frameIndex < m_backgroundAtmosBuffers.size()) {
        const auto slot = fc.frameIndex;
        if (!m_backgroundAtmosBufferValid[slot] ||
            std::memcmp(&m_cachedBackgroundAtmosBlocks[slot], &background, sizeof(background)) != 0) {
            m_backgroundAtmosBuffers[slot]->write(&background, sizeof(background));
            m_cachedBackgroundAtmosBlocks[slot] = background;
            m_backgroundAtmosBufferValid[slot] = true;
        }
    }
    const auto packedAtmos = packAtmosphere(activeAtmosphere);
    if (fc.frameIndex < m_atmosBuffers.size()) {
        const bool slotValid =
            fc.frameIndex < m_atmosBufferValid.size() && m_atmosBufferValid[fc.frameIndex];
        if (!slotValid ||
            std::memcmp(&m_cachedAtmosBlocks[fc.frameIndex], &packedAtmos, sizeof(packedAtmos)) != 0) {
            m_atmosBuffers[fc.frameIndex]->write(&packedAtmos, sizeof(packedAtmos));
            if (fc.frameIndex < m_cachedAtmosBlocks.size()) {
                m_cachedAtmosBlocks[fc.frameIndex] = packedAtmos;
            }
            if (fc.frameIndex < m_atmosBufferValid.size()) {
                m_atmosBufferValid[fc.frameIndex] = true;
            }
        }
    }

    const auto jointSnapshot = m_jointArena ? m_jointArena->matrices() : std::span<const math::mat4>{};
    if (!jointSnapshot.empty() && fc.frameIndex < m_jointBuffers.size()) {
        const std::uint64_t jointRevision = m_jointArena->revision();
        const bool jointSlotMatches =
            fc.frameIndex < m_cachedJointRevisions.size() &&
            m_cachedJointRevisions[fc.frameIndex] == jointRevision;
        if (!jointSlotMatches) {
            const VkDeviceSize bytes = jointSnapshot.size_bytes();
            if (bytes > m_jointBuffers[fc.frameIndex]->size()) {
                const VkDeviceSize targetBytes = std::max<VkDeviceSize>(
                    bytes, static_cast<VkDeviceSize>(m_cfg.maxJointMatrices) * sizeof(math::mat4));
                m_jointBuffers[fc.frameIndex] = std::make_unique<vk::Buffer>(
                    *m_ctx, targetBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                    vk::BufferLocation::HostVisible);
                if (m_viewOrchestrator) {
                    m_viewOrchestrator->rebindJointBuffer(fc.frameIndex);
                }
            }
            m_jointBuffers[fc.frameIndex]->write(jointSnapshot.data(), bytes);
            if (fc.frameIndex < m_cachedJointRevisions.size()) {
                m_cachedJointRevisions[fc.frameIndex] = jointRevision;
            }
        }
    }

    auto& lb = *m_lightSnapshot;
    const bool shadowAtlasActive = m_shadowPass &&
        m_shadowPass->config().shadowsEnabled && m_shadowPass->config().shadowAtlasSize > 0u;
    if (m_packedLightsRevision != m_lightsRevision || shadowAtlasActive) {
        m_cachedLightSpan = m_currentLights.occupiedSpan();

        const auto sunInfo = pbr::resolveFirstDirectionalSun(m_currentLights, m_cachedLightSpan);
        m_firstDirToSun = sunInfo.dirToSun;
        m_firstDirColor = sunInfo.preMultipliedColor;
        const auto fillInfo = pbr::resolveSecondDirectionalFill(m_currentLights, m_cachedLightSpan);
        m_secondDirToLight = fillInfo.dirToSun;
        m_secondDirColor = fillInfo.preMultipliedColor;
        m_hasSecondDir = fillInfo.found;

        lb.activeCount = m_cachedLightSpan;
        lb._pad0 = 0;
        lb._pad1 = 0;
        lb._pad2 = 0;
        m_currentLights.packSpanInto(lb.lights, m_cachedLightSpan);

        if (m_shadowPass) {
            m_shadowPass->assignShadowAtlasTiles(m_currentLights, m_cachedLightSpan, lb.lights);
        }
        m_packedLightsRevision = m_lightsRevision;
    }

    const std::uint32_t lightSpan = m_cachedLightSpan;
    const VkDeviceSize uploadBytes =
        sizeof(std::uint32_t) * 4u +
        static_cast<VkDeviceSize>(lightSpan) * sizeof(pbr::GPULightBlock);
    if (fc.frameIndex < m_lightsBuffers.size()) {
        const bool slotRevisionMatches =
            !shadowAtlasActive &&
            fc.frameIndex < m_cachedLightSlotRevisions.size() &&
            m_cachedLightSlotRevisions[fc.frameIndex] == m_lightsRevision;
        const bool lightSlotMatches =
            slotRevisionMatches ||
            (fc.frameIndex < m_cachedLightUploadBytes.size() &&
             m_cachedLightUploadBytes[fc.frameIndex] == uploadBytes &&
             fc.frameIndex < m_cachedLightBlocks.size() &&
             std::memcmp(&m_cachedLightBlocks[fc.frameIndex], &lb, uploadBytes) == 0);
        if (!lightSlotMatches) {
            m_lightsBuffers[fc.frameIndex]->write(&lb, uploadBytes);
            if (fc.frameIndex < m_cachedLightBlocks.size()) {
                std::memcpy(&m_cachedLightBlocks[fc.frameIndex], &lb, uploadBytes);
            }
            if (fc.frameIndex < m_cachedLightUploadBytes.size()) {
                m_cachedLightUploadBytes[fc.frameIndex] = uploadBytes;
            }
        }
        if (fc.frameIndex < m_cachedLightSlotRevisions.size()) {
            m_cachedLightSlotRevisions[fc.frameIndex] = m_lightsRevision;
        }
    }
    return activeAtmosphere;
}

std::optional<math::vec2>
Engine::projectToScreen(const math::vec3& worldPos) const noexcept {
    if (!m_primaryProjectionValid) {
        return m_collectingDrawable ? m_collectingDrawable->projectToScreen(worldPos)
                                    : std::nullopt;
    }
    const math::vec4 clip = m_primaryViewProjection * math::vec4(worldPos, 1.0f);
    if (clip.w <= 1e-6f) return std::nullopt;
    const float invW = 1.0f / clip.w;
    const float ndcX = clip.x * invW;
    const float ndcY = clip.y * invW;
    const float w = static_cast<float>(m_primaryViewExtent.width);
    const float h = static_cast<float>(m_primaryViewExtent.height);
    return math::vec2(
        static_cast<float>(m_primaryViewOffset.x) + (ndcX * 0.5f + 0.5f) * w,
        static_cast<float>(m_primaryViewOffset.y) + (0.5f - ndcY * 0.5f) * h);
}

void Engine::setAtmosphere(const pbr::Atmosphere& a) {
    m_currentAtmosphere = a;
}

const RenderFrameGpuTelemetry& Engine::lastRenderGpuTelemetry() const noexcept {
    static const RenderFrameGpuTelemetry kEmptySample{};
    return m_renderGraph ? m_renderGraph->lastGpuTimingSample() : kEmptySample;
}

bool Engine::gpuPassTimingEnabled() const noexcept {
    return m_renderGraph && m_renderGraph->gpuTimingEnabled();
}

const ShadowAtlasAdmission& Engine::shadowAtlasAdmission() const noexcept {
    static const ShadowAtlasAdmission empty{};
    return m_shadowPass ? m_shadowPass->shadowAtlasAdmission() : empty;
}

bool Engine::requestSceneRenderScale(float scale) noexcept {
    // Direct rendering has no independently sized scene target.
    if (m_presentationPathPlan.directForward() &&
        scale != m_sceneTargets.effectiveRenderScale()) return false;
    if (!m_sceneTargets.requestRenderScale(scale)) return false;
    // A fresh request is an explicit retry, even if it rounds to the same
    // pixel dimensions as a previously failed candidate.
    m_sceneTargets.clearBlockedRequest();
    return true;
}

void Engine::setPostProcessSettings(const PostProcessConfig& settings) {
    if (settings.hdrFormat != m_cfg.postProcess.hdrFormat) {
        throw PostProcessSettingsError(
            PostProcessSettingsRejection::HdrFormatRequiresReconstruction);
    }
    if (m_presentationPathPlan.directForward() &&
        settings.tonemapCurve != m_cfg.postProcess.tonemapCurve) {
        throw PostProcessSettingsError(
            PostProcessSettingsRejection::DirectTonemapRequiresReconstruction);
    }
    if (!settings.directDitherEnabled && !m_presentationPathPlan.directForward()) {
        throw PostProcessSettingsError(
            PostProcessSettingsRejection::DirectDitherIncompatibleWithComposite);
    }
    if (settings.autoExposureEnabled && m_presentationPathPlan.directForward()) {
        throw PostProcessSettingsError(
            PostProcessSettingsRejection::AutoExposureIncompatibleWithDirect);
    }
    if (m_postPipeline) {
        // Views and post consumers must use the same frame snapshot. A setter
        // invoked by collection changes the next-frame baseline only; validate
        // ownership now without changing the current pipeline's frozen values.
        if (m_loop->frameActive()) m_postPipeline->validateRuntimeSettings(settings);
        else m_postPipeline->setRuntimeSettings(settings);
    } else if (settings.autoExposureEnabled) {
        throw PostProcessSettingsError(
            PostProcessSettingsRejection::AutoExposureRequiresReconstruction);
    }
    m_runtimePostProcess = settings;
}

void Engine::setAutoExposureEnabled(bool enabled) {
    auto settings = m_runtimePostProcess;
    settings.autoExposureEnabled = enabled;
    setPostProcessSettings(settings);
}

bool Engine::autoExposureEnabled() const noexcept {
    return m_runtimePostProcess.autoExposureEnabled;
}

void Engine::setLights(const pbr::LightSourceRegistry& reg) {
    detail::replaceWholeLightRegistry(m_currentLights, reg, m_lightRegistryScratch);
    m_lightInputSpan = pbr::kMaxLightSlots;
    ++m_lightsRevision;
    ++m_lightsGeneration;
    if (m_lightsGeneration == 0U) {
        m_lightsGeneration = 1U;
        if (m_shadowPass) m_shadowPass->invalidateShadowAtlasAdmission();
        std::fill(m_uploadedLightsGenerations.begin(), m_uploadedLightsGenerations.end(), 0U);
    }
}

void Engine::setLights(std::span<const pbr::LightDescriptor> lights) {
    m_lightInputSpan = detail::replaceLightRegistry(m_currentLights, m_lightInputSpan, lights);
    ++m_lightsRevision;
    ++m_lightsGeneration;
    if (m_lightsGeneration == 0U) {
        m_lightsGeneration = 1U;
        if (m_shadowPass) m_shadowPass->invalidateShadowAtlasAdmission();
        std::fill(m_uploadedLightsGenerations.begin(), m_uploadedLightsGenerations.end(), 0U);
    }
}

void Engine::setEnvironment(const pbr::Atmosphere& atmosphere,
                            std::span<const pbr::LightDescriptor> lights) {
    static_assert(std::is_nothrow_copy_assignable_v<pbr::Atmosphere>);
    setLights(lights);
    m_currentAtmosphere = atmosphere;
}

bool Engine::retainFrameImage(std::shared_ptr<const vk::Image> image) {
    if (!m_loop->frameActive() || m_frameImageRecordingSlot >= m_frameImageLeases.size())
        throw std::logic_error("frame image leases require Engine recording");
    if (!image) return false;
    auto& slot = m_frameImageLeases[m_frameImageRecordingSlot];
    for (const auto& owner : slot.owners)
        if (owner.get() == image.get()) return true;
    const auto bytes = image->allocationSize();
    if (slot.owners.size() >= m_cfg.maxFrameImageLeases
        || bytes > m_cfg.maxFrameImageLeaseBytes - slot.bytes) return false;
    slot.owners.push_back(std::move(image));
    slot.bytes += bytes;
    return true;
}

bool Engine::canRetainAdditionalFramePayloadResources(std::uint64_t retainedBytes) const noexcept {
    if (!m_loop || !m_loop->frameActive() || m_frameImageRecordingSlot >= m_framePayloadLeases.size())
        return false;
    const auto& slot = m_framePayloadLeases[m_frameImageRecordingSlot];
    return slot.owners.size() < m_cfg.maxFramePayloadLeases
        && slot.bytes <= m_cfg.maxFramePayloadLeaseBytes
        && retainedBytes <= m_cfg.maxFramePayloadLeaseBytes - slot.bytes;
}

bool Engine::retainFramePayloadResources(std::shared_ptr<const void> owner,
                                         std::uint64_t retainedBytes) {
    if (!m_loop->frameActive() || m_frameImageRecordingSlot >= m_framePayloadLeases.size())
        throw std::logic_error("frame payload leases require Engine recording");
    if (!owner) return false;
    auto& slot = m_framePayloadLeases[m_frameImageRecordingSlot];
    for (const auto& lease : slot.owners) {
        if (lease.owner.get() == owner.get()) {
            if (lease.bytes != retainedBytes)
                throw std::invalid_argument("frame payload owner changed its byte accounting");
            return true;
        }
    }
    if (!canRetainAdditionalFramePayloadResources(retainedBytes)) return false;
    slot.owners.push_back({std::move(owner), retainedBytes});
    slot.bytes += retainedBytes;
    return true;
}

bool Engine::retainFramePayloadResourceBatch(
    std::span<const FramePayloadResourceRequest> requests) {
    if (!m_loop || !m_loop->frameActive() || m_frameImageRecordingSlot >= m_framePayloadLeases.size())
        throw std::logic_error("frame payload leases require Engine recording");
    auto& slot = m_framePayloadLeases[m_frameImageRecordingSlot];
    return detail::retainFramePayloadBatch(slot, requests,
        m_cfg.maxFramePayloadLeases, m_cfg.maxFramePayloadLeaseBytes,
        kMaxFramePayloadResourceBatchRequests);
}

void Engine::deferGraphPass(DeferredGraphPass declaration) {
    if (declaration) {
        m_deferredGraphPasses.push_back(std::move(declaration));
    }
}

bool Engine::setWaterReceiverSurfaces(const WaterReceiverSurfaces& surfaces) {
    m_waterReceiverSurfaces = {};
    // Receiver publication is a collection-time input, not a mutation of an
    // already frozen graph. Only the Stage-3 composite sun recipe consumes it.
    if (!m_loop->frameActive() || !m_collectingDrawable ||
        m_presentationPathPlan.directForward() || !m_meshPass->consumesLightClusters()) return false;
    const auto& limits = m_ctx->device().properties().limits;
    const auto alignment = std::max<VkDeviceSize>(1, limits.minStorageBufferOffsetAlignment);
    for (const auto& s : surfaces) {
        if (!s.nx && !s.nz) continue;
        if (s.nx < 2 || s.nz < 2 || (s.indicesPerCell != 6 && s.indicesPerCell != 12) ||
            std::uint64_t(s.nx)*s.nz > s.vertexCount ||
            std::uint64_t(s.nx-1)*(s.nz-1) > s.indexCount/s.indicesPerCell ||
            s.vertexResourceName.empty() || s.indexResourceName.empty() ||
            !s.vertices.validFor(*this) || !s.indices.validFor(*this)) return false;
        for (unsigned i=0;i<4;++i) if (!std::isfinite(s.grid[i])) return false;
        if (s.grid.z<=0 || s.grid.w<=0 ||
            !std::isfinite(s.grid.x+s.grid.z*float(s.nx-1)) ||
            !std::isfinite(s.grid.y+s.grid.w*float(s.nz-1)) ||
            !waterReceiverIorSupported(s.ior)) return false;
        for (unsigned i=0;i<3;++i)
            if (!std::isfinite(s.extinctionPerMetre[i]) || s.extinctionPerMetre[i]<0) return false;
        const auto v=s.vertices.binding(), ix=s.indices.binding();
        if (v.buffer==VK_NULL_HANDLE || ix.buffer==VK_NULL_HANDLE ||
            v.offset%alignment || ix.offset%alignment ||
            v.range==VK_WHOLE_SIZE || ix.range==VK_WHOLE_SIZE ||
            v.range>limits.maxStorageBufferRange || ix.range>limits.maxStorageBufferRange ||
            v.range<std::uint64_t(s.vertexCount)*48 || ix.range<std::uint64_t(s.indexCount)*4) return false;
    }
    auto selected = surfaces;
    for (auto& s : selected)
        if (s.nx && !waterReceiverHasExtinction(s)) s = {};
    if (!selected[0].nx && !selected[1].nx) return false;
    const auto& a=selected[0]; const auto& b=selected[1];
    if (a.nx && b.nx) {
        const auto upper=[](const auto& s) { return math::vec2(s.grid.x+s.grid.z*float(s.nx-1),s.grid.y+s.grid.w*float(s.nz-1)); };
        const auto ah=upper(a),bh=upper(b);
        if (a.grid.x<bh.x && b.grid.x<ah.x && a.grid.y<bh.y && b.grid.y<ah.y) return false;
    }
    for (const auto& s:selected) if (s.nx && (!s.vertices.retain(*this) || !s.indices.retain(*this))) return false;
    m_waterReceiverSurfaces=std::move(selected);
    return true;
}

void Engine::updateSkinning(const scene::SceneHandle& h, const std::vector<math::mat4>& joints) {
    if (joints.empty()) return;
    if (!h.jointPalette) {
        if (h.numJoints == 0) return;
        throw std::logic_error("Engine::updateSkinning received a scene without a live joint lease");
    }
    if (h.m_matLib != m_materialLibrary.get())
        throw std::invalid_argument("Engine::updateSkinning requires this Engine's adopted scene");
    // Replay caches shader offsets; the live lease, not those public numeric
    // fields, authorizes a write into this Engine's matrix storage.
    if (h.jointOffset != h.jointPalette.offset() || h.numJoints != h.jointPalette.count())
        throw std::invalid_argument("Engine::updateSkinning received inconsistent joint palette metadata");
    m_jointArena->update(h.jointPalette, joints);
}

vk::FrameOutcome Engine::runFrame(const Camera& cam,
                                  const std::function<void(Drawable&)>& cb,
                                  const PostProcessFrameIntent& postIntent,
                                  const DeformationFrameIntent& deformationIntent) {
    return runFrameFamily(cam, cam, false, cb, postIntent, deformationIntent);
}

vk::FrameOutcome Engine::runStereoFrame(const Camera& leftCam, const Camera& rightCam,
                                        const std::function<void(Drawable&)>& cb,
                                        const PostProcessFrameIntent& postIntent,
                                        const DeformationFrameIntent& deformationIntent) {
    return runFrameFamily(leftCam, rightCam, true, cb, postIntent, deformationIntent);
}

std::optional<vk::FrameOutcome> Engine::preparePresentationGeneration() {
    const PresentationSurfaceState currentPresentationSurface =
        m_loop->presentationSurfaceState();
    const VkExtent2D extent = currentPresentationSurface.extent;
    const VkExtent2D sceneExtent = resolveSceneExtent(
        extent, m_sceneTargets.requestedRenderScale());

    if (m_renderTargetRebuildState.blocks(
            currentPresentationSurface.generation, extent, sceneExtent)) {
        return vk::FrameOutcome::SkippedRenderTargetRebuildFailed;
    }

    const PresentationRefreshDecision refreshDecision = resolvePresentationRefresh(
        m_sceneTargets.acceptedSurface(), currentPresentationSurface);
    const bool recoveringFromBlockedGeneration = m_renderTargetRebuildState.blocked;
    const bool extentChanged = sceneExtent.width != m_sceneExtent.width ||
                               sceneExtent.height != m_sceneExtent.height;
    const bool scaleOnly = m_sceneTargets.scaleRequestPending() && extentChanged &&
        !refreshDecision.generationChanged && !refreshDecision.extentChanged &&
        !refreshDecision.requiresPipelineRebuild();
    auto requestedShape = m_sceneTargets.shape();
    for (std::uint32_t view = 0; view < requestedShape.viewCount; ++view)
        requestedShape.viewExtents[view] = sceneExtent;

    // A failed optional scale candidate leaves the current surface and target
    // family usable. Continue rendering it until another request is made.
    if (scaleOnly && m_sceneTargets.blocksRequest(currentPresentationSurface, requestedShape))
        return std::nullopt;

    const bool refreshTargets =
        refreshDecision.requiresTargetRecreation() ||
        (m_directTargets && refreshDecision.colorFormatChanged) || extentChanged ||
        (refreshDecision.generationChanged && recoveringFromBlockedGeneration);
    const bool replacementRequired = refreshTargets || refreshDecision.requiresPipelineRebuild();
    if (replacementRequired) {
        // Commit replaces all frame slots and rewrites shared descriptors.
        // Preparation itself can also initialize shared owner state, so prove
        // the whole accepted queue is complete before doing either operation.
        using Poll = vk::FrameLoop::SubmissionCompletionPoll;
        switch (m_loop->pollSubmissionCompletion(m_loop->lastSubmittedSerial())) {
        case Poll::Complete: break;
        case Poll::Pending:
            return vk::FrameOutcome::SkippedRenderTargetRetirementPending;
        case Poll::DeviceLost:
            return vk::FrameOutcome::DeviceReconstructionRequired;
        case Poll::InvalidSerial:
        case Poll::Unavailable:
            throw std::runtime_error("render-target replacement cannot prove submission retirement");
        }
    }
    auto discardPreparedPresentationGeneration = [&]() noexcept {
        if (m_planarReflectionPass) m_planarReflectionPass->discardPreparedDepthFormat();
        if (m_directTargets) m_directTargets->discardPreparedTargets();
        if (m_postPipeline) {
            m_postPipeline->discardPreparedPresentationColorFormat();
            m_postPipeline->discardPreparedTargets();
        }
        if (m_textPass) m_textPass->discardPreparedPipelineFormats();
        if (m_meshPass) m_meshPass->discardPreparedPipelineFormats();
        if (m_scenePass) {
            m_scenePass->discardPreparedPipelineFormats();
            m_scenePass->discardPreparedTargets();
        }
    };
    auto preparedSupport = m_presentationPathSupport;
    bool hdrTargetsChanged = false;
    bool publishSceneGeneration = false;
    const auto nextSceneGeneration = m_sceneTargets.nextGeneration();
    const auto failPreparation = [&](const char* diagnostic) -> std::optional<vk::FrameOutcome> {
        if (scaleOnly) {
            std::fprintf(stderr,
                         "[mgfx] scene-scale target rebuild failed at %ux%u: %s; keeping the current scale until a fresh request\n",
                         sceneExtent.width, sceneExtent.height, diagnostic);
            m_sceneTargets.blockRequest(currentPresentationSurface, requestedShape);
            return std::nullopt;
        }
        std::fprintf(stderr,
                     "[mgfx] render-target rebuild failed at %ux%u: %s; presentation suspended until a fresh presentation generation or extent\n",
                     extent.width, extent.height, diagnostic);
        m_renderTargetRebuildState.block(
            currentPresentationSurface.generation, extent, sceneExtent);
        return vk::FrameOutcome::SkippedRenderTargetRebuildFailed;
    };
    try {
        // Candidates remain private until all owners pass preparation. One
        // guard releases them before any failure is reported or rethrown.
        core::RollbackOnThrow rollback(discardPreparedPresentationGeneration);
        // The committed recipe was validated at construction or replacement.
        // Native capability queries belong to replacement, not steady-state frames.
        if (replacementRequired && !m_presentationPathPlan.directForward())
            requireCompositeMultisampleAttachments(m_ctx->device(), m_cfg.postProcess.hdrFormat,
                currentPresentationSurface.depthFormat, sceneExtent, m_presentationPathPlan.samples,
                m_cfg.maxCullingDrawsPerFrame != 0U,
                m_cfg.quality.compositeRenderMode == CompositeRenderMode::OpaqueMsaa);
        preparedSupport.sceneOutputSameExtent =
            sceneExtent.width == extent.width && sceneExtent.height == extent.height;
        if (refreshDecision.generationChanged || refreshDecision.extentChanged ||
            refreshDecision.requiresPipelineRebuild()) {
            preparedSupport = queryPresentationAttachments(
                m_ctx->device(), *m_loop, currentPresentationSurface,
                m_presentationPathPlan.requestedPath, preparedSupport);
            auto effectiveSupport = preparedSupport;
            effectiveSupport.autoExposure = m_runtimePostProcess.autoExposureEnabled;
            effectiveSupport.proceduralHistory = m_proceduralPayload.descriptorSet != VK_NULL_HANDLE;
            // Refresh the recipe actually owned by this renderer. A request
            // that originally fell back to composite must not silently promote
            // to Direct just because a later scale or surface makes it eligible.
            auto ownedQuality = m_cfg.quality;
            ownedQuality.presentationPath = m_presentationPathPlan.path;
            const auto compatiblePlan = resolvePresentationPathPlan(ownedQuality, effectiveSupport);
            if (compatiblePlan.path != m_presentationPathPlan.path ||
                compatiblePlan.samples != m_presentationPathPlan.samples) {
                throw std::runtime_error("presentation replacement requires a new renderer recipe");
            }
        }

        if (m_directTargets && replacementRequired &&
            (!m_loop->usesDesktopWsi() || !refreshDecision.generationChanged)) {
            throw std::runtime_error("Direct replacement requires a retired WSI generation or XR reconstruction");
        }

        if (refreshDecision.colorFormatChanged) {
            if (m_postPipeline) {
                m_postPipeline->preparePresentationColorFormat(
                    currentPresentationSurface.colorFormat);
            }
        }

        const bool fixedFoveationActive =
            m_loop->usesOpenXrCompositor() && m_loop->xrCompositor() &&
            m_loop->xrCompositor()->fixedFoveationState().has_value();
        const bool xrMultiviewDirect = isXrMultiviewDirectActive(
            m_presentationPathPlan, m_loop, m_ctx, fixedFoveationActive);
        const std::uint32_t directViewMask = xrMultiviewDirect ? 0x3u : 0u;

        if (refreshDecision.requiresPipelineRebuild()) {
            const auto pipelinePlan = resolvePresentationPipelinePlan(
                m_presentationPathPlan, m_cfg.postProcess.hdrFormat,
                currentPresentationSurface.colorFormat, currentPresentationSurface.depthFormat,
                fixedFoveationActive, directViewMask);
            if (m_scenePass) m_scenePass->preparePipelineFormats(
                pipelinePlan.scene.colorFormat, pipelinePlan.scene.depthFormat);
            if (m_meshPass) m_meshPass->preparePipelineFormats(
                pipelinePlan.scene.colorFormat, pipelinePlan.scene.depthFormat);
            if (m_textPass) m_textPass->preparePipelineFormats(
                pipelinePlan.text.colorFormat, pipelinePlan.text.depthFormat);
            if (m_planarReflectionPass)
                m_planarReflectionPass->prepareDepthFormat(pipelinePlan.scene.depthFormat);
        }

        bool postProcessTargetsChanged = false;
        if (refreshTargets) {
            if (m_directTargets) {
                m_directTargets->prepareTargetsIfNeeded(
                    directTargetConfig(currentPresentationSurface, sceneExtent,
                                       m_presentationPathPlan, requestedShape.viewCount,
                                       fixedFoveationActive, xrMultiviewDirect ? 2u : 1u));
            }
            postProcessTargetsChanged =
                m_postPipeline && m_postPipeline->prepareTargetsIfNeeded(
                    sceneExtent, currentPresentationSurface.depthFormat);
            hdrTargetsChanged =
                m_postPipeline && m_postPipeline->preparedHdrTargetsChanged();
            if (m_scenePass) m_scenePass->prepareTargetsIfNeeded(sceneExtent);
        }

        publishSceneGeneration = postProcessTargetsChanged ||
            (m_directTargets && refreshTargets);
        if (publishSceneGeneration && !nextSceneGeneration) {
            throw std::overflow_error("scene target generation exhausted");
        }
        if (refreshDecision.depthFormatChanged && m_planarReflectionPass &&
            !publishSceneGeneration) {
            throw std::logic_error("reflection depth replacement requires a new target generation");
        }

        rollback.commit();
    } catch (const vk::VulkanError& error) {
        if (error.result() == VK_ERROR_DEVICE_LOST) {
            throw;
        }
        return failPreparation(error.what());
    } catch (const std::exception& error) {
        return failPreparation(error.what());
    } catch (...) {
        return failPreparation("unknown exception");
    }

    // Preparation is complete. Only noexcept owner commits and value publication
    // follow; a published generation cannot be rolled back as a failed candidate.
    if (refreshDecision.colorFormatChanged) {
        if (m_postPipeline) m_postPipeline->commitPreparedPresentationColorFormat();
    }
    if (refreshDecision.requiresPipelineRebuild()) {
        if (m_scenePass) m_scenePass->commitPreparedPipelineFormats();
        if (m_meshPass) m_meshPass->commitPreparedPipelineFormats();
        if (m_textPass) m_textPass->commitPreparedPipelineFormats();
        if (m_planarReflectionPass) m_planarReflectionPass->commitPreparedDepthFormat();
    }
    if (refreshTargets) {
        if (m_directTargets) m_directTargets->commitPreparedTargets();
        if (m_postPipeline) m_postPipeline->commitPreparedTargets();
        if (m_scenePass) m_scenePass->commitPreparedTargets();
    }
    if (publishSceneGeneration) {
        auto shape = m_postPipeline ? m_postPipeline->targetShape() : m_sceneTargets.shape();
        if (!m_postPipeline) {
            for (std::uint32_t view = 0; view < shape.viewCount; ++view)
                shape.viewExtents[view] = sceneExtent;
        }
        m_sceneTargets.publish(shape, m_postPipeline
            ? m_postPipeline->targetGeneration() : *nextSceneGeneration);
    } else if (m_sceneTargets.scaleRequestPending()) {
        // Different scale values may resolve to the same pixel shape.
        m_sceneTargets.acceptRequestedScale();
    }
    m_sceneTargets.acceptSurface(currentPresentationSurface);
    if (hdrTargetsChanged && m_scenePass) {
        m_scenePass->invalidatePresentationHistory();
    }

    // The queue is drained; each slot refreshes its cached view descriptors
    // after its fence wait and before that slot is recorded again.
    m_sceneExtent = sceneExtent;
    m_presentationPathSupport = preparedSupport;
    m_renderTargetRebuildState.clear();
    m_sceneTargets.clearBlockedRequest();

    return std::nullopt;
}

void Engine::settleTemporalFrame(std::uint32_t frameSlot, bool accepted) noexcept {
    const bool rendered = accepted && m_pendingRenderSequence != 0;
    if (frameSlot < m_pendingTemporalRigidFrames.size()) {
        auto& pending = m_pendingTemporalRigidFrames[frameSlot];
        if (rendered && m_presentationAttachmentPlan.velocityBuffer) {
            if (!pending.coherent ||
                !m_temporalRigidHistory.commit(pending.poses, m_pendingRenderSequence)) {
                m_temporalRigidHistory.invalidateAt(m_pendingRenderSequence);
            }
        }
        pending.poses.clear();
        pending.coherent = true;
    }
    if (m_viewOrchestrator) m_viewOrchestrator->settleTemporalFrame(frameSlot, rendered);
    if (m_postPipeline) m_postPipeline->settleTemporalFrame(
        frameSlot, rendered, m_loop->queueSubmissionAttempted());
    if (m_shadowPass) m_shadowPass->settleTemporalFrame(frameSlot, rendered);
    if (rendered) {
        m_lastAcceptedRenderSequence = m_pendingRenderSequence;
        m_sceneTargets.noteSubmitted(m_sceneTargets.generation(), m_loop->lastSubmittedSerial());
    }
    m_pendingRenderSequence = 0;
}

vk::FrameOutcome Engine::runFrameFamily(const Camera& leftCam, const Camera& rightCam,
                                        bool stereoRequested,
                                        const std::function<void(Drawable&)>& cb,
                                        const PostProcessFrameIntent& postIntent,
                                        const DeformationFrameIntent& deformationIntent) {
    if (!deformationIntent.valid()) {
        throw std::invalid_argument("deformation frame intent requires finite values and gust strength in [0,1]");
    }
    if (m_presentationAttachmentPlan.temporalWindPilot && deformationIntent.temporalViewEpoch == 0) {
        throw std::invalid_argument("temporal wind requires a nonzero view epoch; increment it on camera/scene cuts");
    }
    if (!postIntent.valid()) {
        throw std::invalid_argument("post frame intent requires finite values, a positive auto-exposure target, a color-vision type in [0,3] and a valid temporal sampling mode");
    }
    const bool jitterScene = postIntent.temporalSampling == TemporalSampling::Jittered;
    if (jitterScene && (!m_postPipeline || !m_postPipeline->taaEnabled())) {
        throw std::invalid_argument("jittered frame sampling requires an owned TAA pass");
    }
    if (!m_loop->usesOpenXrCompositor()) {
        const auto layout = m_presentationPathSupport.outputLayout;
        if ((layout == PresentationOutputLayout::SingleView && stereoRequested) ||
            (layout == PresentationOutputLayout::SharedViewports && !stereoRequested)) {
            throw std::invalid_argument("Engine frame request violates its desktop output-layout contract");
        }
    }
    collectSceneColorProbe(m_loop->completedSubmissionSerial());
    struct ProbeAttemptSettlement {
        Engine& engine;
        std::uint64_t before;
        ~ProbeAttemptSettlement() { engine.settleSceneColorProbeAttempt(before); }
    } probeSettlement{*this, m_loop->lastSubmittedSerial()};

    RenderFrameSubmissionObservation submissionCandidate{};
    return m_loop->drawFrameOutcome([&](const vk::FrameContext& fc) {
        // FrameLoop has waited this slot's fence before entering the callback.
        // Retire its previous graph queries before recording can reset them.
        m_renderGraph->collectGpuTiming(fc.frameIndex);
        vk::FramePhaseScope viewPreparation(fc.timing, vk::FrameCpuPhase::ViewsAndSnapshots);
        // Reserve the renderer's one bounded commit before beginning materials,
        // replacing slot leases, or letting application adapters consume capacity.
        // The inline overload settles admission failure synchronously; no frame
        // state has been staged yet, so a refused registration needs no rollback.
        if (!m_loop->enqueueSubmitCommit([this, &submissionCandidate, frameSlot = fc.frameIndex](bool accepted) noexcept {
                if (accepted) {
                    const auto serial = m_loop->lastSubmittedSerial();
                    publishRenderSubmission(m_lastRenderSubmissionObservation,
                                            submissionCandidate, true, serial);
                    m_renderGraph->markGpuTimingSubmitted(frameSlot, serial);
                    if (frameSlot < m_frameImageLeases.size())
                        m_frameImageLeases[frameSlot].submissionSerial = serial;
                    if (frameSlot < m_framePayloadLeases.size())
                        m_framePayloadLeases[frameSlot].submissionSerial = serial;
                }
                if (m_materialLibrary && (accepted || !m_loop->queueSubmissionAttempted())) {
                    m_materialLibrary->settleFrame(
                        accepted ? m_loop->lastSubmittedSerial() : 0U);
                }
                if (m_graphicsImports) {
                    m_graphicsImports->settle(
                        accepted ? m_loop->lastSubmittedSerial() : 0U,
                        m_loop->queueSubmissionAttempted());
                }
                if (m_iblPass) {
                    m_iblPass->settleUpload(
                        accepted ? m_loop->lastSubmittedSerial() : 0U,
                        m_loop->queueSubmissionAttempted());
                }
                settleTemporalFrame(frameSlot, accepted);
                // A failed native submit cannot prove that its reads never began.
                // Leave materials active (preventing reference recycling) and
                // zero-serial leases retained until checked session teardown.
                // FrameLoop does not admit another recording after this failure.
                m_frameImageRecordingSlot = ~0U;
            })) {
            throw std::runtime_error("Engine frame settlement exceeded FrameLoop submission budget");
        }

        // FrameLoop has waited this slot's fence before entering the callback.
        m_frameImageRecordingSlot = fc.frameIndex;
        m_pendingRenderSequence = 0;
        if (fc.frameIndex < m_frameImageLeases.size()) {
            auto& imageLeases = m_frameImageLeases[fc.frameIndex];
            imageLeases.owners.clear();
            imageLeases.bytes = 0;
            imageLeases.submissionSerial = 0;
        }
        if (fc.frameIndex < m_framePayloadLeases.size()) {
            auto& payloadLeases = m_framePayloadLeases[fc.frameIndex];
            payloadLeases.owners.clear();
            payloadLeases.bytes = 0;
            payloadLeases.submissionSerial = 0;
        }
        if (m_frameRecordingAttempt == std::numeric_limits<std::uint64_t>::max())
            throw std::overflow_error("frame recording attempt range exhausted");
        ++m_frameRecordingAttempt;
        // This slot's fence wait may have advanced completion since preflight.
        collectCompletedFrameResources(m_loop->completedSubmissionSerial());
        if (m_materialLibrary) {
            m_materialLibrary->beginFrame(fc.frameIndex, m_loop->completedSubmissionSerial());
        }
        m_viewOrchestrator->ensureTargetGenerationForFrame(
            fc.frameIndex, m_sceneTargets.generation());
        m_waterReceiverSurfaces = {};
        m_deferredGraphPasses.clear();
        m_drawQueue->resetPerFrame(fc.frameIndex);
        if (m_meshPass) m_meshPass->resetPerFrame(fc.frameIndex);
        if (m_textPass) m_textPass->resetPerFrame(fc.frameIndex);
        if (m_shadowPass) m_shadowPass->resetPerFrame(fc.frameIndex);
        m_currentFbExtent = fc.extent;
        m_activeFrameIndex = fc.frameIndex;
        const float rawPresentationSeconds = static_cast<float>(fc.totalSeconds);
        const float presentationSeconds = std::isfinite(rawPresentationSeconds) ? rawPresentationSeconds : 0.0f;
        const double precisePresentationSeconds = std::isfinite(fc.totalSeconds) ? fc.totalSeconds : 0.0;
        m_elapsedTime = presentationSeconds;

        const auto activeAtmosphere = updateSnapshots(fc);
        const auto framePost = postIntent.resolve(m_runtimePostProcess);
        if (m_postPipeline) m_postPipeline->setRuntimeSettings(framePost);
        const auto frameDeformation = deformationIntent.resolve(
            m_currentWeather.windDir * m_currentWeather.windSpeed, presentationSeconds);
        // Wind multiplies phase by the admitted speed (at most six) and 2.5.
        // Leave room for those products and spatial phase terms. Finite input
        // alone does not prevent inf/NaN geometry; check resolved fallback time
        // too, before any view packing or draw recording for the pilot.
        if (m_presentationAttachmentPlan.temporalWindPilot &&
            std::abs(static_cast<double>(frameDeformation.w)) >
                static_cast<double>(std::numeric_limits<float>::max()) /
                    (4.0 * math::kMaxAdmittedWindSpeed)) {
            throw std::invalid_argument("temporal wind phase exceeds the safe shader arithmetic range");
        }
        const float frameGustStrength = deformationIntent.gustStrength.value_or(1.0f);
        if (m_iblPass && m_environmentIblPlan.tickBake) {
            // Bake bounded CPU tiles outside command recording. Staging remains
            // immutable until the preceding accepted upload has completed.
            m_iblPass->prepareFrame(activeAtmosphere, m_loop->completedSubmissionSerial());
        }
        ViewOrchestrator::FrameInputs viewFrameInputs{
            .lightsBlock = static_cast<const pbr::LightsBlock*>(
                m_lightsBuffers[fc.frameIndex]->mapped()),
            .weather = m_currentWeather,
            .firstDirToSun = m_firstDirToSun,
            .firstDirColor = m_firstDirColor,
            .secondDirToLight = m_secondDirToLight,
            .secondDirColor = m_secondDirColor,
            .hasSecondDir = m_hasSecondDir,
            .elapsedTime = presentationSeconds,
            .taaEnabled = m_postPipeline && m_postPipeline->taaEnabled(),
            .sceneExtent = m_sceneExtent,
            .tuning = ViewOrchestrator::RuntimeTuning{
                .volumetricStrength = framePost.volumetricStrength,
                .volumetricHeightFalloff = framePost.volumetricHeightFalloff,
                .volumetricDistanceDensity = framePost.volumetricDistanceDensity,
                .volumetricBaseHeight = framePost.volumetricBaseHeight,
                .volumetricTint = math::vec3(framePost.volumetricTint),
                .volumetricNoiseAmplitude = framePost.volumetricNoiseAmplitude,
                .volumetricInScatterStrength = framePost.volumetricInScatterStrength,
                .volumetricPhaseG = framePost.volumetricPhaseG,
            },
            .present = [&] {
                const pbr::PostProcessPushConstantBlock ppc =
                    pbr::packPostProcessPushConstants(m_cfg.quality, framePost, 0.0f);
                return pbr::ViewPackerPresentInput{
                    .exposure = ppc.exposure,
                    .curveId = ppc.curveId,
                    .ditherAmplitude = framePost.directDitherCodeAmplitude(),
                };
            }(),
        };

        PresentationViewFamily viewFamily(
            *m_loop, fc, leftCam, rightCam, stereoRequested);
        if (m_presentationPathPlan.directForward() && viewFamily.viewsValid() &&
            viewFamily.outputLayout() != m_presentationPathSupport.outputLayout) {
            throw std::logic_error("Engine: resolved view layout disagrees with the accepted direct generation");
        }
        std::array<ViewOrchestrator::ViewSnapshot,
                   PresentationResourceKey::kMaxViews> viewSnapshots{};
        std::optional<math::vec3> primaryEyeOrigin;
        m_primaryProjectionValid = false;
        FrameViews frameViews{};
        frameViews.targetGeneration = m_sceneTargets.generation();
        frameViews.recordingAttempt = m_frameRecordingAttempt;
        frameViews.directionalCasterBounds = m_directionalShadowCasterBounds;
        frameViews.planarReflectionPlane = m_planarReflectionPlane;
        frameViews.planarReflectionScale = m_planarReflectionScale;
        frameViews.layout = viewFamily.usesOpenXr() ? PresentationLayout::XR
            : (stereoRequested ? PresentationLayout::DesktopSideBySide : PresentationLayout::DesktopMono);
        if (viewFamily.viewsValid()) {
            if (m_lastAcceptedRenderSequence == std::numeric_limits<std::uint64_t>::max())
                throw std::overflow_error("Engine temporal render sequence exhausted");
            frameViews.renderSequence = m_lastAcceptedRenderSequence + 1U;
            frameViews.count = viewFamily.viewCount();
            const auto& primaryView = viewFamily.resolvedView(0);
            viewFrameInputs.shadowCamera = primaryView.camera;
            viewFrameInputs.primaryXrPose = primaryView.xrPosePtr();
            viewFrameInputs.clusteredVolumetricFogEnabled = m_cfg.quality.clusteredVolumetricFogEnabled;
            viewFrameInputs.secondaryXrPose =
                (viewFamily.usesOpenXr() && viewFamily.viewCount() > 1u)
                    ? viewFamily.resolvedView(1u).xrPosePtr()
                    : nullptr;
            // Freeze every actual eye before fitting family-wide shadow
            // coverage or packing any per-eye uniform block.
            for (std::uint32_t viewIndex = 0; viewIndex < viewFamily.viewCount(); ++viewIndex) {
                const auto& presentationView = viewFamily.resolvedView(viewIndex);
                if (!presentationView.camera)
                    throw std::runtime_error("Engine: presentation view is missing its camera input");
                frameViews.views[presentationView.resourceViewSlot] = m_viewOrchestrator->prepareView(
                    *presentationView.camera, frameViews.renderSequence,
                    {m_sceneExtent.width, m_sceneExtent.height},
                    {presentationView.extent.width, presentationView.extent.height},
                    presentationView.xrPosePtr(), jitterScene);
            }
            if (m_shadowOwnershipPlan.cascadedShadows && m_shadowPass &&
                m_shadowPass->pipelinesAvailable()) {
                frameViews.shadows = m_shadowPass->prepareCascadeFrame(
                    viewFrameInputs.lightsBlock, frameViews, fc.frameIndex);
                if (!frameViews.shadows) m_shadowPass->resetPerFrame(fc.frameIndex);
            }
            for (std::uint32_t viewIndex = 0; viewIndex < viewFamily.viewCount(); ++viewIndex) {
                const auto& presentationView = viewFamily.resolvedView(viewIndex);
                if (!presentationView.camera) {
                    throw std::runtime_error(
                        "Engine: presentation view is missing its camera input");
                }
                auto snapshot = m_viewOrchestrator->writeViewUBO(
                    fc, frameViews, presentationView.resourceViewSlot, viewFrameInputs,
                    frameDeformation, frameGustStrength, deformationIntent.temporalViewEpoch,
                    m_presentationAttachmentPlan.velocityBuffer,
                    m_meshRecipeReport.literalGeneration);
                viewSnapshots[presentationView.resourceViewSlot] = snapshot;

                if (presentationView.resourceViewSlot == 0) {
                    m_primaryViewProjection = snapshot.viewProjection;
                    m_primaryViewExtent = presentationView.extent;
                    m_primaryViewOffset = presentationView.offset;
                    m_primaryProjectionValid = true;
                    primaryEyeOrigin = snapshot.eyePos;
                } else if (!primaryEyeOrigin.has_value()) {
                    primaryEyeOrigin = snapshot.eyePos;
                }
            }
        }
        viewPreparation.finish();

        vk::FramePhaseScope collection(fc.timing, vk::FrameCpuPhase::DrawCollection);
        Drawable drawable(*this, *m_drawQueue, frameViews, m_textPass, m_currentFbExtent,
                          presentationSeconds, precisePresentationSeconds);
        {
            struct CollectionScope {
                const Drawable*& current;
                const Drawable* previous;
                CollectionScope(const Drawable*& slot, const Drawable& value) noexcept
                    : current(slot), previous(slot) { current = &value; }
                ~CollectionScope() { current = previous; }
            } scope(m_collectingDrawable, drawable);
            cb(drawable);
        }
        collection.finish();

        vk::FramePhaseScope classification(fc.timing, vk::FrameCpuPhase::DrawClassification);
        m_drawQueue->takeItems(m_frameDrawItems);
        m_loop->setRecordedDigitalPanels(m_drawQueue->digitalPanelFrameSample());
        m_loop->setRecordedEmission(m_drawQueue->emissionFrameSample());
        m_frameDrawIndex.rebuild(std::span<Drawable::Item>{m_frameDrawItems},
                                m_cfg.maxCullingDrawsPerFrame,
                                primaryEyeOrigin,
                                m_meshPass->opaqueUnlitPipelinesAvailable() &&
                                    !m_presentationAttachmentPlan.normalGBuffer,
                                m_meshPass->texturedUnlitPipelinesAvailable() &&
                                    !m_presentationAttachmentPlan.normalGBuffer,
                                FrameDrawIndex::GenericHzbPolicy{
                                    m_cfg.adaptiveGenericHzb,
                                    m_cfg.minGenericDrawsForTwoPhaseHzb,
                                    m_cfg.minGenericIndicesForTwoPhaseHzb});
        const std::span<const Drawable::Item> frameDrawItems{m_frameDrawItems};
        // A one-shot XR capture is already an explicit diagnostic request.
        // Record its actual view and the CPU visibility inputs once per eye;
        // these are classification facts, not GPU completion or pixel proof.
        const char* xrCaptureDebug = std::getenv("MGFX_XR_CAPTURE");
        if (xrCaptureDebug && std::strcmp(xrCaptureDebug, "1") == 0 &&
            m_loop->captureInputsRequested() && viewFamily.usesOpenXr() && viewFamily.viewsValid()) {
            for (std::uint32_t eye = 0; eye < viewFamily.viewCount(); ++eye) {
                const auto slot = viewFamily.resolvedView(eye).resourceViewSlot;
                const auto& snap = viewSnapshots[slot];
                math::vec4 planes[pbr::kNumFrustumClipPlanes]{};
                pbr::extractFrustumClipPlanes(snap.viewProjection, planes);
                std::size_t opaque = 0, eligible = 0, accepted = 0, rejected = 0, unknown = 0;
                std::size_t details = 0;
                for (std::size_t index = 0; index < frameDrawItems.size(); ++index) {
                    const auto& item = frameDrawItems[index];
                    if (item.translucent || (item.viewMask & kDrawViewMain) == 0u) continue;
                    ++opaque;
                    if (item.cullingEligible && !item.isIndirect && !item.hasSkinning) ++eligible;
                    if (!item.worldBoundsValid) ++unknown;
                    const bool visible = pbr::isSphereWithinFrustum(
                        item.worldBounds, item.cullingEligible, item.isIndirect, item.hasSkinning, planes);
                    visible ? ++accepted : ++rejected;
                    if (details++ < 16) {
                        const auto& b = item.worldBounds;
                        logXrVisibility("eye=%u item=%zu instances=%u first=%u "
                                    "bounds=%.5f,%.5f,%.5f,%.5f valid=%d eligible=%d visible=%d "
                                    "placement=%.5f,%.5f,%.5f\n", eye, index,
                                    item.instanceCount, item.firstInstance,
                                    b.center.x, b.center.y, b.center.z, b.radius,
                                    int(item.worldBoundsValid), int(item.cullingEligible), int(visible),
                                    item.groupModel[3][0], item.groupModel[3][1], item.groupModel[3][2]);
                    }
                }
                logXrVisibility("eye=%u sequence=%llu targetGeneration=%llu "
                            "eyePos=%.6f,%.6f,%.6f opaque=%zu eligible=%zu accepted=%zu rejected=%zu unknownBounds=%zu\n",
                            eye, static_cast<unsigned long long>(snap.renderSequence),
                            static_cast<unsigned long long>(frameViews.targetGeneration),
                            snap.eyePos.x, snap.eyePos.y, snap.eyePos.z, opaque, eligible, accepted, rejected, unknown);
                for (const auto bucket : FrameDrawIndex::opaqueBucketOrder()) {
                    const auto indices = m_frameDrawIndex.opaqueIndices(OpaqueDrawPhase::Early, bucket);
                    if (indices.empty()) continue;
                    const auto& bounds = m_frameDrawIndex.opaqueBucketBounds(OpaqueDrawPhase::Early, bucket);
                    const auto decision = pbr::classifyBucketFrustum(bounds, planes);
                    logXrVisibility("eye=%u bucket=%u items=%zu bucketFrustum=%u "
                                "bounds=%.5f,%.5f,%.5f,%.5f allCullable=%d\n",
                                eye, static_cast<unsigned>(bucket), indices.size(),
                                static_cast<unsigned>(decision), bounds.worldBounds.center.x,
                                bounds.worldBounds.center.y, bounds.worldBounds.center.z,
                                bounds.worldBounds.radius, int(bounds.allItemsCullable));
                }
                for (unsigned row = 0; row < 4; ++row) {
                    logXrVisibility("eye=%u matrixRow=%u view=%.6f,%.6f,%.6f,%.6f "
                                "projection=%.6f,%.6f,%.6f,%.6f\n", eye, row,
                                snap.view[0][row], snap.view[1][row], snap.view[2][row], snap.view[3][row],
                                snap.projection[0][row], snap.projection[1][row], snap.projection[2][row], snap.projection[3][row]);
                }
            }
        }
        FrameRenderPlan framePlan = buildFrameRenderPlan(m_frameDrawIndex);
        if (m_postPipeline) {
            // Use the frozen weather packed for this frame, not setters called
            // during collection. Positive finite rain/snow survives the UBO's
            // [0,1] clamp and makes post sample depth even without an AO/fog flag.
            framePlan.postNeedsDepth = postDepthDemand(
                m_postPipeline->requiresSceneDepth(),
                viewFrameInputs.weather.rainIntensity,
                viewFrameInputs.weather.snowIntensity);
        }
        prepareTemporalRigidFrame(fc.frameIndex, std::span<Drawable::Item>{m_frameDrawItems}, framePlan);
        // Publish only the small observation facts, without retaining a plan's
        // resource owners. This describes preparation even if recording refuses.
        m_lastTemporalHistoryAdmission = framePlan.temporalHistory;
        for (std::size_t view = 0; view < viewSnapshots.size(); ++view)
            m_lastTemporalViewPredecessorValid[view] = viewSnapshots[view].temporalHistoryValid;
        // Do not alter raster matrices after callbacks have observed them, or
        // present jittered HDR through the unsupported-content bypass. Cold
        // supported rigid content may seed history without prior-frame motion.
        if (jitterScene && !framePlan.temporalHistory.allowsResolve()) {
            throw std::invalid_argument(
                "jittered frame contains unsupported temporal content (rejection mask " +
                std::to_string(framePlan.temporalHistory.rejectionMask) +
                "); use unjittered sampling");
        }
        m_viewOrchestrator->setOpaqueSceneSampling(fc.frameIndex, framePlan.refractionEnabled);

        if (m_sceneColorProbe.phase == SceneProbePhase::Queued && viewFamily.viewsValid()) {
            if (m_presentationPathPlan.directForward() || frameViews.count != 1U) {
                finishSceneColorProbe(SceneColorProbeStatus::Unsupported);
            } else {
                m_sceneColorProbe.result.view = frameViews.views[0];
                m_sceneColorProbe.result.targetGeneration = frameViews.targetGeneration;
                m_sceneColorProbe.result.refractionEnabled = framePlan.refractionEnabled;
            }
        }

        m_renderGraph->reset();
        classification.finish();

        {
            vk::FramePhaseScope phase(fc.timing, vk::FrameCpuPhase::GraphDeclaration);
            // RenderGraph executes in declaration order. Complete imported
            // upload ownership before any global, deferred, or view consumer.
            // Scene adoption uses the separate transfer queue; never publish
            // one native resource through both acquisition paths.
            m_graphicsImports->registerAcquirePass(*m_renderGraph);
            m_orchestrator->recordGlobalPasses(fc, activeAtmosphere);
            for (auto& declaration : m_deferredGraphPasses) {
                declaration(*m_renderGraph);
            }
            m_deferredGraphPasses.clear();
            // Producer declarations run first. Never re-register a receiver with
            // an invented broad initial state: exact identity preserves the real
            // compute/upload producer edge and rejects stale or aliased names.
            for (const auto& receiver : framePlan.waterReceivers) {
                if (!receiver.nx) continue;
                if (!receiver.vertices.validFor(*this) || !receiver.indices.validFor(*this))
                    throw std::invalid_argument("water receiver publication expired during collection");
                const auto vertices = receiver.vertices.binding();
                const auto indices = receiver.indices.binding();
                (void)m_renderGraph->requireBufferBinding(receiver.vertexResourceName,
                    vertices.buffer, vertices.offset, vertices.range);
                (void)m_renderGraph->requireBufferBinding(receiver.indexResourceName,
                    indices.buffer, indices.offset, indices.range);
            }
            for (std::uint32_t eye = 0; eye < frameViews.count; ++eye) {
                m_viewOrchestrator->setWaterReceivers(*this, fc.frameIndex,
                    viewFamily.resolvedView(eye).resourceViewSlot, framePlan.waterReceivers);
            }
        }

        {
            vk::FramePhaseScope phase(fc.timing, vk::FrameCpuPhase::ScenePreparation);
            m_scenePass->prepareFrame(
                fc.frameIndex, frameDrawItems, m_frameDrawIndex);
        }

        if (viewFamily.viewsValid() && viewFamily.viewCount() != 0u) {
            vk::FramePhaseScope phase(fc.timing, vk::FrameCpuPhase::GraphDeclaration);
            const auto& shadowView = viewFamily.resolvedView(0);
            const VkDescriptorSet shadowViewSet = m_viewOrchestrator->viewSet(
                fc.frameIndex, shadowView.resourceViewSlot);
            m_orchestrator->recordShadowPasses(
                fc, framePlan, shadowViewSet, frameDrawItems, m_frameDrawIndex);
        }
        m_renderGraph->markStageBoundary(
            static_cast<std::uint32_t>(vk::GpuStageMarker::ShadowsAndGlobalEnd));

        std::uint32_t guideRecordedViewMask = 0;
        const bool recordGuideCommands = m_cfg.analyticUnlitGuides &&
            m_loop->recordedRenderInputsRequested() && m_presentationPathPlan.directForward() &&
            viewFamily.viewsValid() && viewFamily.viewCount() >= 1u && viewFamily.viewCount() <= 2u;
        std::array<FrameViewContext, PresentationResourceKey::kMaxViews> frameViewContexts{};
        if (viewFamily.viewsValid()) {
            const std::uint32_t viewCount = viewFamily.viewCount();
            const bool useXR = viewFamily.usesOpenXr();
            const bool fixedFoveationActive =
                useXR && m_loop->xrCompositor() &&
                m_loop->xrCompositor()->fixedFoveationState().has_value();
            const bool xrMultiviewDirect =
                useXR && isXrMultiviewDirectActive(
                    m_presentationPathPlan, m_loop, m_ctx, fixedFoveationActive) &&
                m_scenePass && m_scenePass->pipelineAttachments().viewMask == 0x3u;
            const bool xrSharedCompositeTarget =
                useXR && !m_presentationPathPlan.directForward() &&
                viewCount > 1u && m_loop->xrCompositor() &&
                m_loop->xrCompositor()->stereoArraySwapchain();

            for (std::uint32_t viewIndex = 0; viewIndex < viewCount; ++viewIndex) {
                vk::FramePhaseScope eyeWait(useXR ? fc.timing : nullptr,
                                           vk::FrameCpuPhase::XrViewAcquireWait);
                auto& presentationView = viewFamily.acquireView(viewIndex);
                eyeWait.finish();
                vk::FramePhaseScope declaration(fc.timing, vk::FrameCpuPhase::GraphDeclaration);
                const auto& viewSnapshot =
                    viewSnapshots[presentationView.resourceViewSlot];

                FrameViewContext& viewCtx = frameViewContexts[viewIndex];
                viewCtx.eyeIndex = presentationView.eyeIndex;
                viewCtx.resourceViewSlot = presentationView.resourceViewSlot;
                viewCtx.viewCount = viewCount;
                viewCtx.useXR = useXR;
                viewCtx.names = &m_orchestrator->getViewNames(
                    presentationView.resourceViewSlot, viewCount, useXR,
                    xrSharedCompositeTarget ||
                        (!m_presentationPathPlan.directForward() &&
                         presentationView.stereoArrayTargetImageView != VK_NULL_HANDLE));

                viewCtx.targetImage = presentationView.targetImage;
                viewCtx.targetImageView = presentationView.targetImageView;
                viewCtx.stereoArrayTargetImageView = presentationView.stereoArrayTargetImageView;
                viewCtx.densityMap = {
                    presentationView.densityMap.image,
                    presentationView.densityMap.view,
                };
                viewCtx.extent = presentationView.extent;
                viewCtx.offset = presentationView.offset;

                const PresentationResourceKey targetKey{
                    fc.frameIndex, presentationView.resourceViewSlot};
                if (m_directTargets && xrMultiviewDirect && viewIndex > 0) {
                    viewCtx.sceneTargets = frameViewContexts[0].sceneTargets;
                    viewCtx.sceneTargets.key = targetKey;
                } else {
                    viewCtx.sceneTargets = m_directTargets
                        ? m_directTargets->sceneTargets(targetKey, viewCtx)
                        : m_postPipeline->sceneTargets(targetKey, framePlan.postNeedsDepth);
                }
                const VkFormat sceneColor = m_presentationPathPlan.directForward()
                    ? m_sceneTargets.acceptedSurface().colorFormat : m_cfg.postProcess.hdrFormat;
                if (viewCtx.sceneTargets.extent.width != m_sceneExtent.width ||
                    viewCtx.sceneTargets.extent.height != m_sceneExtent.height ||
                    viewCtx.sceneTargets.depthFormat != m_sceneTargets.acceptedSurface().depthFormat ||
                    viewCtx.sceneTargets.colorFormat != sceneColor ||
                    viewCtx.sceneTargets.samples != m_presentationPathPlan.samples) {
                    throw std::logic_error("Engine: scene targets disagree with the committed generation");
                }
                viewCtx.viewSet = m_viewOrchestrator->viewSet(
                    fc.frameIndex, presentationView.resourceViewSlot);
                viewCtx.translucentViewSet = m_viewOrchestrator->translucentViewSet(
                    fc.frameIndex, presentationView.resourceViewSlot);
                if (m_presentationPathPlan.directForward()) {
                    viewCtx.skyViewSet = m_viewOrchestrator->skyViewSet(
                        fc.frameIndex, presentationView.resourceViewSlot);
                }
                viewCtx.cullingViewIndex = presentationView.resourceViewSlot;
                viewCtx.targetGeneration = frameViews.targetGeneration;
                viewCtx.renderSequence = frameViews.renderSequence;
                viewCtx.temporalHistoryValid = viewSnapshot.temporalHistoryValid;
                viewCtx.temporalHistory = framePlan.temporalHistory;
                viewCtx.zNear = frameViews.views[presentationView.resourceViewSlot].nearPlane;
                viewCtx.zFar = frameViews.views[presentationView.resourceViewSlot].farPlane;
                viewCtx.fog = viewSnapshot.fog;
                viewCtx.postTime = viewSnapshot.postTime;
                viewCtx.planarReflectionPlane = frameViews.planarReflectionPlane;
                viewCtx.planarReflectionScale = frameViews.planarReflectionScale;

                viewCtx.viewProj = viewSnapshot.viewProjection;
                viewCtx.view = viewSnapshot.view;
                viewCtx.proj = viewSnapshot.projection;
                pbr::extractFrustumClipPlanes(viewCtx.viewProj, viewCtx.frustumPlanes);
                viewCtx.frustumPlanesValid = true;

                if (!m_presentationPathPlan.directForward()) {
                    preparePlanarReflectionView(fc, viewCtx, framePlan);
                    viewCtx.fogVolume = m_orchestrator->recordEyePasses(
                        fc, viewCtx, framePlan, frameDrawItems, m_frameDrawIndex);
                }
            }
            vk::FramePhaseScope declaration(fc.timing, vk::FrameCpuPhase::GraphDeclaration);
            const std::span<const FrameViewContext> family{frameViewContexts.data(), viewCount};
            if (m_presentationPathPlan.directForward()) {
                m_orchestrator->recordDirectFamily(
                    fc, family, framePlan, frameDrawItems, m_frameDrawIndex,
                    recordGuideCommands ? &guideRecordedViewMask : nullptr);
            } else {
                m_orchestrator->recordPresentationPasses(fc, family, framePlan);
            }
        }

        vk::FramePhaseScope compile(fc.timing, vk::FrameCpuPhase::GraphCompile);
        m_renderGraph->compile();
        compile.finish();
        vk::RenderGraph::GpuTimingContext gpuTiming{
            .frameSlot = fc.frameIndex,
            .targetGeneration = frameViews.targetGeneration,
            .viewCount = viewFamily.viewsValid() ? viewFamily.viewCount() : 0U,
        };
        for (std::uint32_t view = 0; view < gpuTiming.viewCount; ++view) {
            const auto extent = frameViewContexts[view].sceneTargets.extent;
            gpuTiming.viewPixelCounts[view] =
                static_cast<std::uint64_t>(extent.width) * extent.height;
        }
        submissionCandidate = snapshotRenderSubmission(
            m_sceneTargets.acceptedSurface(), m_sceneTargets, frameViews.targetGeneration,
            !viewFamily.usesOpenXr(),
            std::span<const FrameViewContext>{frameViewContexts.data(), gpuTiming.viewCount});
        // The comparison contract currently qualifies a single prepared post
        // view. Do not present one eye's display values as a stereo-family fact.
        // These candidates publish only through the existing accepted submit hook.
        if (m_postPipeline && submissionCandidate.viewCount == 1U &&
            frameViewContexts[0].targetGeneration == submissionCandidate.targetGeneration) {
            const PresentationResourceKey key{fc.frameIndex, frameViewContexts[0].resourceViewSlot};
            submissionCandidate.displayCore = m_postPipeline->recordedDisplayCore(
                key, submissionCandidate.targetGeneration);
            submissionCandidate.outputEncodings[0] = m_postPipeline->recordedOutputEncoding(
                key, submissionCandidate.targetGeneration);
        }
        vk::FramePhaseScope recording(fc.timing, vk::FrameCpuPhase::GraphRecord);
        const bool captureMeshDiagnostic = xrCaptureDebug && std::strcmp(xrCaptureDebug, "1") == 0 &&
            m_loop->captureInputsRequested() && viewFamily.usesOpenXr() && viewFamily.viewsValid();
        const char* unlitProbe = std::getenv("MGFX_XR_UNLIT_PROBE");
        m_meshPass->setCaptureDiagnostics(captureMeshDiagnostic,
            unlitProbe && std::strcmp(unlitProbe, "1") == 0);
        struct ResetMeshCaptureDiagnostic {
            MeshPass* pass;
            ~ResetMeshCaptureDiagnostic() { pass->setCaptureDiagnostics(false); }
        } resetMeshCaptureDiagnostic{m_meshPass.get()};
        m_renderGraph->execute(
            fc.cmd,
            [](void* userData, VkCommandBuffer cmdBuf, std::uint32_t stageIdx) noexcept {
                static_cast<vk::FrameLoop*>(userData)->writeGpuBoundaryTimestamp(
                    cmdBuf, stageIdx);
            },
            m_loop, &gpuTiming);
        recording.finish();
        m_pendingRenderSequence = frameViews.renderSequence;
        if (fc.timing && viewFamily.viewsValid() && viewFamily.viewCount()>0 &&
            viewFamily.viewCount()<=vk::RecordedViewOrigins::kMaxViews) {
            vk::RecordedViewOrigins origins{};
            origins.viewCount=viewFamily.viewCount();
            for(std::uint32_t i=0;i<origins.viewCount;++i) {
                const auto& view=viewFamily.resolvedView(i);
                origins.eyes[i]=vk::resolvedViewOrigin(viewFamily.usesOpenXr(),view.hasXrPose,
                                                       view.camera!=nullptr,view.xrPose.origin);
            }
            fc.timing->viewOrigins=origins;
        }
        if(m_loop->captureInputsRequested() && viewFamily.viewsValid() &&
           fc.frameIndex<m_cachedBackgroundAtmosBlocks.size() &&
           fc.frameIndex<m_cachedAtmosBlocks.size() &&
           fc.frameIndex<m_backgroundAtmosBufferValid.size() && m_backgroundAtmosBufferValid[fc.frameIndex] &&
           fc.frameIndex<m_atmosBufferValid.size() && m_atmosBufferValid[fc.frameIndex]) {
            const auto slot=viewFamily.resolvedView(0).resourceViewSlot;
            const auto& snapshot=viewSnapshots[slot];
            vk::CapturedViewInputs inputs{};
            inputs.known=true;inputs.viewCount=viewFamily.viewCount();inputs.resourceViewSlot=slot;
            inputs.rendererSeconds=presentationSeconds;
            for(unsigned column=0;column<4;++column)for(unsigned row=0;row<4;++row)
                inputs.packedViewProjection[4*column+row]=snapshot.viewProjection[column][row];
            for(unsigned i=0;i<3;++i) {
                inputs.eyePosition[i]=snapshot.packedEyePosition[i];
                inputs.keyDirection[i]=snapshot.packedKeyDirection[i];
                inputs.keyRadiance[i]=snapshot.packedKeyRadiance[i];
            }
            inputs.packedFill={snapshot.packedFill.x,snapshot.packedFill.y};
            const auto copyAtmosphere=[](const pbr::AtmosphereBlock& block,std::array<float,16>& target) {
                const math::vec4 lanes[]{block.horizonTint,block.zenithTint,block.atmosControl,block.groundTint};
                for(unsigned lane=0;lane<4;++lane)for(unsigned component=0;component<4;++component)
                    target[4*lane+component]=lanes[lane][component];
            };
            copyAtmosphere(m_cachedBackgroundAtmosBlocks[fc.frameIndex],inputs.backgroundAtmosphere);
            copyAtmosphere(m_cachedAtmosBlocks[fc.frameIndex],inputs.meshAtmosphere);
            m_loop->setRecordedViewInputs(inputs);
        }
        if (recordGuideCommands) {
            m_loop->setRecordedGuideDrawRecording({
                .known = true,
                .viewCount = viewFamily.viewCount(),
                .recordedViewMask = guideRecordedViewMask,
            });
        }
        vk::GpuImageFormation imageFormation{};
        if (m_loop->recordedRenderInputsRequested() &&
            viewFamily.viewsValid()) {
            for (std::uint32_t i = 0; i < viewFamily.viewCount(); ++i) {
                const auto slot = viewFamily.resolvedView(i).resourceViewSlot;
                vk::GpuImageFormation recorded{};
                if (m_presentationPathPlan.directForward()) {
                    const auto& present = viewSnapshots[slot].presentParams;
                    recorded = {.known = true, .exposureScale = present.x,
                        .tonemapCurve = static_cast<std::uint32_t>(present.y),
                        .domain = vk::GpuImageDomain::DirectFragment,
                        .ditherCodeAmplitude = present.z};
                } else {
                    recorded = m_postPipeline->postProcessPass()->recordedImageFormation(
                        {fc.frameIndex, slot}, m_postPipeline->autoExposureEnabled());
                }
                if (i == 0) imageFormation = recorded;
                else if (recorded != imageFormation) {
                    imageFormation = {};
                    break;
                }
            }
        }
        m_loop->setRecordedImageFormation(imageFormation);
        vk::GpuSyntheticViewRecipe syntheticView{};
        if (m_loop->recordedRenderInputsRequested() &&
            viewFamily.viewsValid() && viewFamily.usesOpenXr() &&
            viewFamily.viewCount() == syntheticView.eyes.size() && !viewFrameInputs.taaEnabled) {
            syntheticView.known = true;
            syntheticView.generator = viewFamily.resolvedView(0).xrPose.diagnosticRecipe;
            for (std::uint32_t i = 0; i < viewFamily.viewCount(); ++i) {
                const auto& view = viewFamily.resolvedView(i);
                if (!view.hasXrPose || view.xrPose.diagnosticRecipe != syntheticView.generator) {
                    syntheticView = {};
                    break;
                }
                const auto& snapshot = viewSnapshots[view.resourceViewSlot];
                auto& projection = syntheticView.eyes[i];
                projection.nearM = snapshot.projectionClipPlanes.x;
                projection.farM = snapshot.projectionClipPlanes.y;
                for (std::uint32_t j = 0; j < projection.fov.size(); ++j)
                    projection.fov[j] = view.xrPose.fov[j];
                for (std::uint32_t column = 0; column < 4; ++column)
                    for (std::uint32_t row = 0; row < 4; ++row)
                        projection.matrix[4 * column + row] = snapshot.projection[column][row];
            }
        }
        m_loop->setRecordedSyntheticView(syntheticView);
        if (viewFamily.viewsValid()) {
            m_loop->setRecordedPassSelection({
                .known = true,
                .shadowImagesOwned = m_shadowOwnershipPlan.cascadedShadows,
                .hasShadowCasters = framePlan.hasShadowCasters,
                .shadowRasterEnabled = framePlan.shadowsEnabled,
                .translucentEnabled = framePlan.translucentEnabled,
                .hasGenericCullingDraws = framePlan.hasGenericCullingDraws,
            });
        }
        m_loop->setRecordedViewCount(viewFamily.viewsValid() ? viewFamily.viewCount() : 0);
        vk::FramePhaseScope handoff(fc.timing, vk::FrameCpuPhase::SubmitHandoff);
        viewFamily.handOffAfterSubmit();
        m_frameImageRecordingSlot = ~0U;
        handoff.finish();
    }, vk::FrameLoop::Preparation{
        .handler = [](void* context, vk::GpuTimingWorkload& workload) {
            auto& engine = *static_cast<Engine*>(context);
            const auto outcome = engine.preparePresentationGeneration();
            if (!outcome) {
                const auto extent = engine.m_sceneExtent;
                workload.sceneWidth = extent.width;
                workload.sceneHeight = extent.height;
                workload.renderRecipe = {
                    .known = true,
                    .presentation = engine.m_presentationPathPlan,
                    .sceneColorFormat = static_cast<std::uint32_t>(engine.m_meshPass->colorFormat()),
                    .sceneDepthFormat = static_cast<std::uint32_t>(engine.m_meshPass->depthFormat()),
                    .outputColorFormat = static_cast<std::uint32_t>(engine.m_sceneTargets.acceptedSurface().colorFormat),
                    .bloomEnabled = engine.m_cfg.quality.bloomEnabled,
                    .autoExposureEnabled = engine.autoExposureEnabled(),
                };
            }
            return outcome;
        },
        .context = this,
        .gpuTimingWorkload = {m_gpuTimingRendererId,
                             static_cast<std::uint32_t>(m_cfg.quality.tier),
                             (stereoRequested || m_loop->usesOpenXrCompositor()) ? 2u : 1u},
    });
}

bool Engine::normalGBufferRequired() const {
    return m_presentationAttachmentPlan.normalGBuffer;
}

void Engine::setFont(std::span<const std::byte> ttfBytes, float pixelHeight, std::uint32_t atlasSize) {
    if (!m_textPass) return;
    if (m_loop->frameActive())
        throw std::logic_error("Engine::setFont must run outside frame recording");
    m_textPass->setFont(ttfBytes, pixelHeight, atlasSize);
}

void Engine::setFontFromFile(const char* path, float pixelHeight, std::uint32_t atlasSize) {
    if (!m_textPass) return;
    if (m_loop->frameActive())
        throw std::logic_error("Engine::setFontFromFile must run outside frame recording");
    const auto bytes = vk::readTtfFile(path);
    setFont(bytes, pixelHeight, atlasSize);
}

bool Engine::hasFont() const noexcept {
    return m_textPass && m_textPass->hasFont();
}

float Engine::textLineHeight() const noexcept {
    return hasFont() ? m_textPass->font()->lineHeight() : 0.0f;
}

float Engine::textAscent() const noexcept {
    return hasFont() ? m_textPass->font()->ascent() : 0.0f;
}

float Engine::textWidth(std::string_view s) const noexcept {
    return hasFont() ? m_textPass->font()->measureWidth(s) : 0.0f;
}

std::optional<vk::TextHorizontalBounds> Engine::textHorizontalBounds(std::string_view s) const noexcept {
    if (!hasFont()) return std::nullopt;
    const auto& font = *m_textPass->font();
    const float height = font.pixelHeight();
    if (!std::isfinite(height) || height <= 0.0f) return std::nullopt;
    auto bounds = font.horizontalBounds(s);
    bounds.left /= height;
    bounds.right /= height;
    if (!std::isfinite(bounds.left) || !std::isfinite(bounds.right)) return std::nullopt;
    return bounds;
}

void Engine::setWeather(const pbr::Weather& w) noexcept {
    static_assert(std::is_nothrow_copy_assignable_v<pbr::Weather>);
    m_currentWeather = w;
}

void Engine::collectCompletedFrameLeases(std::uint64_t completedSubmission) noexcept {
    const auto collect = [completedSubmission](auto& slots) noexcept {
        for (auto& slot : slots) {
            if (slot.submissionSerial == 0 || slot.submissionSerial > completedSubmission)
                continue;
            slot.owners.clear();
            slot.bytes = 0;
            slot.submissionSerial = 0;
        }
    };
    collect(m_frameImageLeases);
    collect(m_framePayloadLeases);
}

void Engine::collectCompletedFrameResources(std::uint64_t completedSubmission) {
    collectCompletedFrameLeases(completedSubmission);
    if (m_graphicsImports) {
        m_graphicsImports->collectCompleted(completedSubmission);
    }
    m_retiredMeshLiteralFamilies.collectCompleted(completedSubmission);
    collectRetiredSceneResources(completedSubmission);
}

void Engine::collectRetiredSceneResources(std::uint64_t completedSubmission) noexcept {
    if (m_materialLibrary) m_materialLibrary->collectCompleted(completedSubmission);
    m_retiredScenes.collectCompleted(completedSubmission);
    if (m_materialLibrary) m_materialLibrary->collectCompleted(completedSubmission);
}

bool Engine::tryRetireScene(scene::SceneHandle& handle) {
    if (m_loop->frameActive())
        throw std::logic_error("scene retirement must run outside frame recording");
    if (handle.m_matLib != m_materialLibrary.get())
        throw std::invalid_argument("scene retirement requires this Engine's adopted scene");
    using Completion = vk::FrameLoop::SubmissionCompletionPoll;
    const auto submission = m_loop->lastSubmittedSerial();
    const auto completion = m_loop->pollSubmissionCompletion(submission);
    if (completion != Completion::Complete && completion != Completion::Pending) return false;
    collectRetiredSceneResources(m_loop->completedSubmissionSerial());
    if (!m_retiredScenes.canRetire()) return false;
    m_retiredScenes.retire(0U, submission, std::move(handle));
    collectRetiredSceneResources(m_loop->completedSubmissionSerial());
    return true;
}

bool Engine::enqueueGraphicsImports(
    std::span<const GraphicsImageImport> images,
    std::span<const GraphicsBufferImport> buffers) {
    if (m_loop->frameActive())
        throw std::logic_error("graphics imports must publish outside frame recording");
    for (const auto& image : images) {
        if (image.owner && !image.owner->belongsTo(*m_ctx))
            throw std::invalid_argument("graphics image import belongs to another Context");
    }
    for (const auto& buffer : buffers) {
        if (buffer.owner && !buffer.owner->belongsTo(*m_ctx))
            throw std::invalid_argument("graphics buffer import belongs to another Context");
    }
    // A completed transfer does not prove that graphics can accept its acquire.
    // Known in-flight work is safe; terminal or uncertain use refuses new owners.
    using Completion = vk::FrameLoop::SubmissionCompletionPoll;
    const auto completion = m_loop->pollSubmissionCompletion(m_loop->lastSubmittedSerial());
    if (completion != Completion::Complete && completion != Completion::Pending) return false;
    m_graphicsImports->collectCompleted(m_loop->completedSubmissionSerial());
    return m_graphicsImports->enqueue(images, buffers);
}

void Engine::addSceneContributor(scene::ISceneContributor* contributor) {
    if (contributor) {
        auto it = std::find(m_sceneContributors.begin(), m_sceneContributors.end(), contributor);
        if (it == m_sceneContributors.end()) {
            m_sceneContributors.push_back(contributor);
        }
    }
}

void Engine::removeSceneContributor(scene::ISceneContributor* contributor) {
    auto it = std::find(m_sceneContributors.begin(), m_sceneContributors.end(), contributor);
    if (it != m_sceneContributors.end()) {
        m_sceneContributors.erase(it);
    }
}

scene::Scene Engine::snapshotSceneContributors(const math::mat4& rootTransform) const {
    scene::Scene combined;
    scene::EmbeddedSceneSourcesGuard sourcesGuard(combined);
    // Callbacks may change registration; traverse the borrowed entry list.
    const auto contributors = m_sceneContributors;
    for (scene::ISceneContributor* contributor : contributors) {
        if (!contributor || !contributor->isContributorActive()) continue;
        contributor->contribute(combined, rootTransform);
    }
    // After dismissal, even a non-elided return must transfer cleanup safely.
    static_assert(std::is_nothrow_move_constructible_v<scene::Scene>,
                  "Scene snapshots must transfer without throwing");
    sourcesGuard.dismiss();
    return combined;
}

scene::SceneHandle Engine::adoptSceneContributors(const math::mat4& rootTransform) {
    if (m_loop && m_loop->frameActive()) {
        throw std::logic_error("Engine::adoptSceneContributors must run outside frame recording");
    }
    const scene::Scene snapshot = snapshotSceneContributors(rootTransform);
    return adopt(snapshot);
}

std::vector<math::vec3> Engine::collectContributorInstanceVelocities() const {
    std::vector<math::vec3> velocities;
    for (const scene::ISceneContributor* contributor : m_sceneContributors) {
        if (!contributor || !contributor->isContributorActive()) continue;
        const auto span = contributor->instanceVelocities();
        velocities.insert(velocities.end(), span.begin(), span.end());
    }
    return velocities;
}

std::optional<math::BoundingSphere> Engine::contributorBoundingSphere() const noexcept {
    std::optional<math::BoundingSphere> merged;
    for (const scene::ISceneContributor* contributor : m_sceneContributors) {
        if (!contributor || !contributor->isContributorActive()) continue;
        const auto sphere = contributor->boundingSphere();
        if (!std::isfinite(sphere.center.x) || !std::isfinite(sphere.center.y) ||
            !std::isfinite(sphere.center.z) || !std::isfinite(sphere.radius) ||
            sphere.radius < 0.0f) {
            continue;
        }
        merged = merged ? math::mergeBoundingSpheres(*merged, sphere) : sphere;
    }
    return merged;
}

VkFormat Engine::presentationColorFormat() const noexcept {
    if (m_ctx && m_ctx->hasXR() && m_ctx->xrSwapchain()) {
        const VkFormat xrFormat = m_ctx->xrSwapchain()->colorFormat();
        if (xrFormat != VK_FORMAT_UNDEFINED) {
            return xrFormat;
        }
    }
    return m_swap ? m_swap->colorFormat()
                  : (m_loop ? m_loop->presentationSurfaceState().colorFormat : VK_FORMAT_UNDEFINED);
}

DrawCommandCounts Engine::meshDrawCommandCounts() const noexcept {
    return m_meshPass ? m_meshPass->drawCommandCounts() : DrawCommandCounts{};
}

} // namespace mgfx
