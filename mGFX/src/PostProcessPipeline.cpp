#include "PostProcessPipeline.h"
#include "CompositeSceneTargetPolicy.h"
#include "mgfx/CompositeMsaaPolicy.h"
#include "mgfx/PostEffectCatalog.h"
#include "mgfx/PostProcessTimeObservation.h"
#include "mgfx/PresentationResourceKey.h"
#include "mgfx/core/ScopeGuard.h"
#include "mgfx/pbr/PostProcessUniformPacker.h"
#include "mgfx/vk/Buffer.h"
#include "mgfx/vk/Image.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace mgfx {

namespace {
constexpr char kExposureHistogram[] = "Shared_AutoExposureHistogram";
constexpr char kExposureValue[] = "Shared_AutoExposureValue";
constexpr char kExposureHistory[] = "Shared_AutoExposureHistory";
constexpr vk::ResourceState kComposedTargetEntry{
    VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE, 0};
constexpr std::array<std::string_view, 3> kExposureBufferNames{
    kExposureValue, kExposureHistory, kExposureHistogram};
// Persistent buffers include construction writes and prior family consumers.
// Keep these exact entry states shared by read-only admission and registration.
constexpr std::array<vk::ResourceState, 3> kExposureBufferEntries{{
    {VK_IMAGE_LAYOUT_UNDEFINED,
     VK_PIPELINE_STAGE_2_TRANSFER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
         VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
     VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT |
         VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT, 0},
    {VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_TRANSFER_BIT,
     VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT, 0},
    {VK_IMAGE_LAYOUT_UNDEFINED,
     VK_PIPELINE_STAGE_2_TRANSFER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
     VK_ACCESS_2_TRANSFER_WRITE_BIT | VK_ACCESS_2_SHADER_READ_BIT |
         VK_ACCESS_2_SHADER_WRITE_BIT, 0}}};

[[nodiscard]] HDRPassConfig makeHdrPassConfig(const PostProcessPipeline::Config& config,
                                               VkFormat depthFormat) {
    return {.hdrFormat = config.postProcess.hdrFormat,
            .depthFormat = depthFormat,
            .framesInFlight = config.framesInFlight,
            .refractionEnabled = config.attachments.opaqueSceneCapture,
            .opaqueSceneCaptureMode = config.opaqueSceneCaptureMode,
            .normalGBufferRequired = config.attachments.normalGBuffer,
            .velocityBufferRequired = config.attachments.velocityBuffer,
            .temporalWindPilot = config.attachments.temporalWindPilot,
            .hzbDepthRequired = config.hzbDepthRequired,
            .samples = static_cast<VkSampleCountFlagBits>(config.quality.compositeSamples),
            .opaqueViewCount = config.opaqueViewCount,
            .singleSampleTranslucency = config.quality.compositeRenderMode == CompositeRenderMode::OpaqueMsaa,
            .viewCapacity = config.viewCapacity,
            .temporalDepthHistoryMode = config.attachments.temporalDepthHistoryMode};
}

// Resolve only a complete publication from this exact eye and frame. An absent
// froxel producer keeps the analytical fallback and the neutral descriptor.
[[nodiscard]] FogMode resolveViewFogMode(const vk::FrameContext& fc,
                                         const FrameViewContext& view) {
    const auto& volume = view.fogVolume;
    if (volume.resource == vk::kInvalidResourceID) {
        if (volume.image || volume.imageView || volume.sampler ||
            volume.identity.targetGeneration || volume.identity.renderSequence)
            throw std::logic_error("PostProcessPipeline: incomplete fog publication");
        return view.fog.effective == FogMode::Froxel ? FogMode::Analytical : view.fog.effective;
    }
    const FogVolumeIdentity expected{fc.frameIndex, view.resourceViewSlot,
                                     view.targetGeneration, view.renderSequence};
    if (!view.fog.needsFroxel() || !volume.identity.matches(expected) ||
        !volume.image || !volume.imageView || !volume.sampler)
        throw std::logic_error("PostProcessPipeline: stale or incomplete fog publication");
    return FogMode::Froxel;
}
}

PostProcessPipeline::PostProcessPipeline(vk::Context* ctx,
                                             vk::DescriptorAllocator* descAlloc,
                                             Config config,
                                             std::uint64_t& opaqueLiveBytes,
                                             std::uint64_t& opaquePeakBytes)
    : m_ctx(ctx), m_descAlloc(descAlloc), m_config(std::move(config)),
      m_runtimeSettings(m_config.postProcess)
{
    if (!m_ctx || !m_descAlloc || !m_config.blackStubHDR ||
        m_config.framesInFlight == 0 || m_config.viewCapacity == 0 ||
        m_config.viewCapacity > PresentationResourceKey::kMaxViews ||
        m_config.opaqueViewCount == 0 || m_config.opaqueViewCount > m_config.viewCapacity ||
        m_config.postProcess.hdrFormat == VK_FORMAT_UNDEFINED ||
        m_config.presentationColorFormat == VK_FORMAT_UNDEFINED ||
        m_config.presentationDepthFormat == VK_FORMAT_UNDEFINED) {
        throw std::invalid_argument("PostProcessPipeline requires a complete generation config");
    }
    m_config.quality.validateProductionPolicy();
    const auto depthMode = m_config.attachments.temporalDepthHistoryMode;
    if (!validTemporalDepthHistoryMode(depthMode) ||
        m_config.attachments.temporalDepthHistory != temporalDepthHistoryEnabled(depthMode)) {
        throw std::invalid_argument("PostProcessPipeline: inconsistent temporal observation layout");
    }
    if (m_config.attachments.temporalWindPilot && !temporalDepthHistoryEnabled(depthMode))
        throw std::invalid_argument("PostProcessPipeline: temporal wind requires depth-qualified TAA");
    if (temporalDepthHistoryEnabled(depthMode) &&
        (!temporalDepthHistoryBuilt() || !m_config.quality.antialiasingTAA || m_config.quality.translucentEnabled)) {
        throw std::invalid_argument("PostProcessPipeline: depth TAA requires the opaque TAA route");
    }
    m_postEffectsNeedTime = selectedPostEffectsNeedPresentationTime(m_config.quality);
    if (!compositeMsaaSupportsQuality(m_config.quality) ||
        (m_config.quality.compositeSamples != 1U &&
         (m_config.attachments.normalGBuffer || m_config.attachments.velocityBuffer ||
          m_config.attachments.temporalDepthHistory))) {
        throw std::invalid_argument(
            "PostProcessPipeline: composite MSAA currently requires color-only post consumers");
    }
    if (m_config.quality.antialiasingTAA &&
        (!m_config.attachments.velocityBuffer || !m_config.attachments.normalGBuffer)) {
        throw std::invalid_argument(
            "PostProcessPipeline: TAA requires normal/velocity attachments");
    }

    m_ownership = resolvePostProcessOwnership(m_config.quality);
    // The first HDR images must match the scene pipelines and bloom from the
    // same generation, not only a later resize/recreation candidate.
    // Engine owns these counters across target candidates and replacements.
    // Their lifetime must exceed the pipeline and its HDR allocations.
    m_hdrPass = std::make_unique<HDRPass>(
        m_ctx, makeHdrPassConfig(m_config, m_config.presentationDepthFormat),
        opaqueLiveBytes, opaquePeakBytes);
    // TAA owns a compute pipeline plus per-frame/per-view history images.
    // Construct it only for the effective quality policy: graph registration
    // already uses this same flag, so an off feature must not spend startup
    // work or resize churn on resources it can never consume.
    if (m_ownership.taaPass) {
        m_taaPass = std::make_unique<TAAPass>(m_ctx, depthMode);
    }

    BloomPassConfig bcfg;
    bcfg.framesInFlight = m_config.framesInFlight;
    bcfg.hdrFormat = m_config.postProcess.hdrFormat;
    bcfg.mipCount = m_config.quality.bloomMipCount;
    // Bloom owns its own image chain, descriptors, and graphics pipeline.
    // Basic and Mobile deliberately leave it off, while Standard and above
    // keep the existing active path. The render graph and validation already
    // use the same policy, so ownership must follow it as well.
    if (m_ownership.bloomPass) {
        m_bloomPass = std::make_unique<BloomPass>(m_ctx, m_descAlloc, bcfg);
    }

    m_postProcessPass = std::make_unique<PostProcessPass>(m_ctx, m_descAlloc, m_config.framesInFlight, m_config.presentationColorFormat, m_config.quality);

    // Construction fixes exposure ownership for this generation. An initially
    // disabled pass costs only a neutral SSBO: no exposure shaders, histograms
    // or exposure descriptor sets. Live setters may toggle a pass constructed
    // below, but cannot add one or rewrite descriptors used by in-flight frames.
    m_neutralExposureBuffer = std::make_unique<vk::Buffer>(
        *m_ctx, sizeof(float),
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
        vk::BufferLocation::HostVisible);
    const float neutralExposure = 1.0f;
    m_neutralExposureBuffer->write(&neutralExposure, sizeof(float));

    if (autoExposureEnabled()) {
        m_autoExposurePass = std::make_unique<AutoExposurePass>(
            m_ctx, m_descAlloc, m_config.framesInFlight);
    }
}

PostProcessPipeline::~PostProcessPipeline() {
    destroyTargets();
}

ShaderArtifactReport PostProcessPipeline::shaderArtifactReport() const {
    ShaderArtifactReport report;
    if (!m_initialized) report.addUnreported("post/uninitialized");
    report.add("post/hdr-targets"); // image ownership and copies, no shaders
    report.add("post/final", m_postProcessPass ? m_postProcessPass->shaderArtifacts() : CommittedShaderArtifacts{});
    if (!m_taaPass) report.addAbsent("post/taa");
    else if (!m_taaPass->hasCommittedShaderArtifacts()) report.addUnreported("post/taa");
    else report.add("post/taa", m_taaPass->shaderArtifacts());
    if (!m_bloomPass) report.addAbsent("post/bloom");
    else if (!m_bloomPass->hasCommittedShaderArtifacts()) report.addUnreported("post/bloom");
    else report.add("post/bloom", m_bloomPass->shaderArtifacts());
    if (!m_autoExposurePass) report.addAbsent("post/auto-exposure");
    else if (!m_autoExposurePass->prepared()) report.addUnreported("post/auto-exposure");
    else report.add("post/auto-exposure", m_autoExposurePass->shaderArtifacts());
    return report;
}

bool PostProcessPipeline::requiresSceneDepth() const noexcept {
    const auto& q = m_config.quality;
    return m_ownership.taaPass ||
           q.ambientOcclusionEnabled ||
           q.screenSpaceReflectionsEnabled ||
           q.volumetricLightingEnabled ||
           q.clusteredVolumetricFogEnabled ||
           q.contactShadowsEnabled;
}

void PostProcessPipeline::bindExposureDescriptors() noexcept {
    if (!m_postProcessPass) return;
    for (std::uint32_t frameIndex = 0; frameIndex < m_config.framesInFlight; ++frameIndex) {
        vk::Buffer* expBuf = m_autoExposurePass
            ? m_autoExposurePass->getExposureBuffer(frameIndex)
            : m_neutralExposureBuffer.get();
        for (std::uint32_t viewSlot = 0; viewSlot < PresentationResourceKey::kMaxViews; ++viewSlot) {
            // Both eyes sample one per-slot value after family reduction (or the neutral 1.0f fallback).
            m_postProcessPass->updateExposureDescriptor(frameIndex, viewSlot, expBuf);
        }
    }
}

PostProcessPipeline::ColorSource PostProcessPipeline::resolveColorSource(
        std::uint32_t frameIndex, std::uint32_t viewSlot) const {
    if (m_ownership.taaPass && !m_taaPass->isBypassed(frameIndex, viewSlot)) {
        return {ColorSource::Kind::TAA, m_taaPass->resolvedImage(frameIndex, viewSlot),
                m_taaPass->resolvedTarget(frameIndex, viewSlot),
                m_taaPass->targetShape().storageExtent(viewSlot)};
    }
    const auto& target = m_hdrPass->hdrTarget(frameIndex, viewSlot);
    return {ColorSource::Kind::HDR, target.image, target.view, target.extent};
}

void PostProcessPipeline::fillColorSourceViews() noexcept {
    std::size_t index = 0;
    for (std::uint32_t frameIndex = 0; frameIndex < m_config.framesInFlight; ++frameIndex) {
        for (std::uint32_t viewSlot = 0; viewSlot < PresentationResourceKey::kMaxViews; ++viewSlot) {
            m_colorSourceViews[index++] = resolveColorSource(frameIndex, viewSlot).view;
        }
    }
}

void PostProcessPipeline::validateRuntimeSettings(const PostProcessConfig& settings) const {
    if (settings.hdrFormat != m_config.postProcess.hdrFormat) {
        throw PostProcessSettingsError(
            PostProcessSettingsRejection::HdrFormatRequiresReconstruction);
    }
    if (settings.autoExposureEnabled && !m_autoExposurePass) {
        throw PostProcessSettingsError(
            PostProcessSettingsRejection::AutoExposureRequiresReconstruction);
    }
}

void PostProcessPipeline::setRuntimeSettings(const PostProcessConfig& settings) {
    validateRuntimeSettings(settings);
    // All ownership checks precede this scalar-only publication. Resident
    // exposure buffers retain their last adapted value while disabled.
    m_runtimeSettings = settings;
}

void PostProcessPipeline::setAutoExposureEnabled(bool enabled) {
    auto settings = m_runtimeSettings;
    settings.autoExposureEnabled = enabled;
    setRuntimeSettings(settings);
}

void PostProcessPipeline::initialize(VkExtent2D currentExtent, const std::vector<vk::Buffer*>& viewBuffers,
                                     const std::vector<vk::Buffer*>& atmosphereBuffers) {
    if (m_initializationAttempted)
        throw std::logic_error("PostProcessPipeline: initialization requires a new owner");
    if (currentExtent.width == 0 || currentExtent.height == 0 ||
        static_cast<std::size_t>(m_config.framesInFlight) >
            std::numeric_limits<std::size_t>::max() / PresentationResourceKey::kMaxViews ||
        viewBuffers.size() != static_cast<std::size_t>(m_config.framesInFlight) *
            PresentationResourceKey::kMaxViews ||
        atmosphereBuffers.size() < m_config.framesInFlight ||
        !m_config.blackStubHDR || !m_config.blackStubHDR->view() || !m_config.blackStubHDR->sampler()) {
        throw std::invalid_argument("PostProcessPipeline: incomplete initialization inputs");
    }
    const auto validUniform = [](const vk::Buffer* buffer, VkDeviceSize size) {
        return buffer && buffer->handle() != VK_NULL_HANDLE && buffer->size() >= size &&
               (buffer->usage() & VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT) != 0;
    };
    for (const auto* buffer : viewBuffers) {
        if (!validUniform(buffer, sizeof(pbr::ViewBlock)))
            throw std::invalid_argument("PostProcessPipeline: invalid view buffer");
    }
    for (std::uint32_t frame = 0; frame < m_config.framesInFlight; ++frame) {
        if (!validUniform(atmosphereBuffers[frame], sizeof(pbr::AtmosphereBlock)))
            throw std::invalid_argument("PostProcessPipeline: invalid atmosphere buffer");
    }
    // Partial construction is destroyed with this owner; descriptor and pass
    // owners are not a reusable transaction after an allocation failure.
    m_initializationAttempted = true;
    if (m_bloomPass) m_colorSourceViews.resize(viewBuffers.size(), VK_NULL_HANDLE);
    m_hdrPass->initialize(currentExtent);
    if (m_taaPass) {
        m_taaPass->initialize(m_hdrPass->targetShape(), m_config.framesInFlight);
    }
    // Motion blur is permanently disabled by project policy. Do not allocate
    // its resources: preserving mathematical detail and stereo correspondence
    // takes priority over cinematic smearing.
    m_postProcessPass->prepare();
    m_postProcessPass->initDescriptors(viewBuffers, atmosphereBuffers);
    // post.frag statically declares bloomColor at set 0 / binding 1 even
    // when the effective quality tier does not own a BloomPass. A zero bloom
    // strength suppresses its contribution, but it does not make the Vulkan
    // descriptor optional. Bind the existing black HDR stub so Basic/Mobile
    // never sample an uninitialised descriptor.
    if (!m_bloomPass) {
        const VkDescriptorImageInfo bloomStub = m_config.blackStubHDR->descriptorInfo();
        for (const VkDescriptorSet postSet : m_postProcessPass->descriptorSets()) {
            VkWriteDescriptorSet write{};
            write.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            write.dstSet          = postSet;
            write.dstBinding      = pbr::kPostBloomBinding;
            write.descriptorCount = 1;
            write.descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            write.pImageInfo      = &bloomStub;
            vkUpdateDescriptorSets(m_ctx->device().logical(), 1, &write, 0, nullptr);
        }
    }
    if (m_autoExposurePass) {
        m_autoExposurePass->prepare();
    }
    bindExposureDescriptors();

    if (m_bloomPass) {
        fillColorSourceViews();
        m_bloomPass->initialize(m_hdrPass->targetShape(), m_colorSourceViews, m_postProcessPass->descriptorSets());
    }
    
    publishRuntimeState();
    m_targetShape = m_hdrPass->targetShape();
    m_targetGeneration = 1;
    m_initialized = true;
}

void PostProcessPipeline::preparePresentationColorFormat(VkFormat colorFormat) {
    if (!m_initialized || !m_postProcessPass)
        throw std::logic_error("PostProcessPipeline: color format preparation requires an initialized owner");
    m_postProcessPass->prepareColorFormat(colorFormat);
}

void PostProcessPipeline::commitPreparedPresentationColorFormat() noexcept {
    if (m_initialized && m_postProcessPass) m_postProcessPass->commitPreparedColorFormat();
}

void PostProcessPipeline::discardPreparedPresentationColorFormat() noexcept {
    if (m_postProcessPass) m_postProcessPass->discardPreparedColorFormat();
}

void PostProcessPipeline::destroyTargets() {
    // Invalidate public target access before tearing down referenced handles.
    m_initialized = false;
    m_initializationAttempted = true;
    discardPreparedTargets();
    discardPreparedPresentationColorFormat();
    if (m_hdrPass) m_hdrPass->destroy();
    if (m_taaPass) m_taaPass->destroy();
    if (m_bloomPass) m_bloomPass->destroy();
    if (m_autoExposurePass) m_autoExposurePass->cleanup();
    // m_postProcessPass handles destruction in its destructor
}

bool PostProcessPipeline::prepareTargetsIfNeeded(VkExtent2D currentExtent, VkFormat presentationDepthFormat) {
    if (!m_initialized)
        throw std::logic_error("PostProcessPipeline: target refresh requires an initialized owner");
    discardPreparedTargets();
    if (currentExtent.width == 0 || currentExtent.height == 0) return false;

    const auto& cfg = m_config;
    const VkFormat depthFmt = presentationDepthFormat != VK_FORMAT_UNDEFINED
        ? presentationDepthFormat
        : m_hdrPass->config().depthFormat;

    if (m_hdrPass->config().framesInFlight != cfg.framesInFlight ||
        (m_bloomPass && m_bloomPass->config().framesInFlight != cfg.framesInFlight)) {
        throw std::runtime_error(
            "PostProcessPipeline frames-in-flight changed without rebuilding stable descriptor capacity");
    }

    const std::size_t expectedResourceCount =
        static_cast<std::size_t>(cfg.framesInFlight) * PresentationResourceKey::kMaxViews;
    const auto& postSets = m_postProcessPass->descriptorSets();
    PreparedTargetRefresh pending{};
    // Every unsuccessful exit drops private target candidates. Stable resources
    // and accepted-source bindings may be prepared idempotently along the way.
    core::RollbackOnThrow rollback([this]() noexcept { discardPreparedTargets(); });

    if (m_bloomPass) {
        fillColorSourceViews();
        m_bloomPass->ensureRuntimeResources(m_colorSourceViews, m_hdrPass->extent());
    }

    const bool hdrTargetsChanged = m_hdrPass->prepareTargetsIfNeeded(
        currentExtent, makeHdrPassConfig(cfg, depthFmt));
    // Capacity is construction-owned; only the candidate extents change.
    // The accepted HDR/TAA shapes remain untouched until the outer commit.
    auto candidateShape = m_hdrPass->targetShape();
    for (std::uint32_t view = 0; view < candidateShape.viewCount; ++view)
        candidateShape.viewExtents[view] = currentExtent;
    const bool taaTargetsChanged =
        m_taaPass && m_taaPass->prepareTargetsIfNeeded(candidateShape, cfg.framesInFlight);
    const bool bloomTargetsChanged =
        m_bloomPass && m_bloomPass->prepareTargetsIfNeeded(candidateShape);
    if (!hdrTargetsChanged && !taaTargetsChanged && !bloomTargetsChanged) return false;

    if (m_targetGeneration == std::numeric_limits<std::uint64_t>::max()) {
        throw std::overflow_error("PostProcessPipeline: target generation exhausted");
    }
    // Validate publication while every resource owner still holds a private
    // candidate. Engine can then commit the complete family without allocation.
    if (postSets.size() != expectedResourceCount) {
        throw std::runtime_error(
            "PostProcessPipeline target publication descriptor cardinality mismatch");
    }
    for (const VkDescriptorSet set : postSets) {
        if (set == VK_NULL_HANDLE) {
            throw std::runtime_error(
                "PostProcessPipeline target publication contains a null post descriptor set");
        }
    }
    if (m_bloomPass) m_bloomPass->validateTargetPublication(postSets);

    pending.hdrTargetsChanged = hdrTargetsChanged;
    pending.bloomTargetsChanged = bloomTargetsChanged;
    m_preparedTargetRefresh.emplace(pending);
    rollback.commit();
    return true;
}

void PostProcessPipeline::commitPreparedTargets() noexcept {
    if (!m_preparedTargetRefresh) return;

    const auto pending = *m_preparedTargetRefresh;
    // Moving an optional does not empty it. Consume the publication token before
    // committing children so repeated commit calls cannot advance the generation.
    m_preparedTargetRefresh.reset();

    // All fallible construction and validation has already completed. Publish
    // the image generations first, then rewrite descriptors to those live
    // views. No allocation occurs after the first commit.
    m_hdrPass->commitPreparedTargets();
    if (m_taaPass) m_taaPass->commitPreparedTargets();
    if (m_bloomPass) m_bloomPass->commitPreparedTargets();

    const auto& postSets = m_postProcessPass->descriptorSets();
    if (m_bloomPass) {
        fillColorSourceViews();
        m_bloomPass->publishSourceDescriptors(m_colorSourceViews, m_hdrPass->extent(), true);
        if (pending.bloomTargetsChanged) {
            m_bloomPass->publishTargetDescriptors(postSets);
        }
    }

    publishTargetDescriptors();
    m_targetShape = m_hdrPass->targetShape();
    ++m_targetGeneration;
}

void PostProcessPipeline::discardPreparedTargets() noexcept {
    m_preparedTargetRefresh.reset();
    if (m_bloomPass) m_bloomPass->discardPreparedTargets();
    if (m_taaPass) m_taaPass->discardPreparedTargets();
    if (m_hdrPass) m_hdrPass->discardPreparedTargets();
}

bool PostProcessPipeline::recreateTargetsIfNeeded(VkExtent2D currentExtent, VkFormat presentationDepthFormat) {
    const bool changed = prepareTargetsIfNeeded(currentExtent, presentationDepthFormat);
    if (changed) commitPreparedTargets();
    return changed;
}

void PostProcessPipeline::publishTargetDescriptors() noexcept {
    if (!m_hdrPass || !m_config.blackStubHDR) return;
    const std::uint32_t framesInFlight = m_config.framesInFlight;

    if (m_autoExposurePass) {
        for (std::uint32_t frameIndex = 0; frameIndex < framesInFlight; ++frameIndex) {
            for (std::uint32_t viewSlot = 0;
                 viewSlot < PresentationResourceKey::kMaxViews;
                 ++viewSlot) {
                m_autoExposurePass->updateDescriptors(
                    frameIndex, viewSlot,
                    m_hdrPass->hdrTarget(frameIndex, viewSlot).view,
                    m_hdrPass->hdrSampler());
            }
        }
    }

    if (m_postProcessPass) {
        const VkImageView stubView = m_config.blackStubHDR->view();
        const VkSampler stubSampler = m_config.blackStubHDR->sampler();
        const bool normalGBufferOwned = m_config.attachments.normalGBuffer;
        // Per-frame depth demand is not known at generation publication.
        // Begin with a valid neutral binding; a retired slot selects the real
        // depth image only when its frozen frame plan declares a graph read.

        for (std::uint32_t frameIndex = 0; frameIndex < framesInFlight; ++frameIndex) {
            for (std::uint32_t viewSlot = 0;
                 viewSlot < PresentationResourceKey::kMaxViews;
                 ++viewSlot) {
                const ColorSource source = resolveColorSource(frameIndex, viewSlot);
                m_postProcessPass->updateHdrDescriptor(
                    frameIndex, viewSlot, source.view, m_hdrPass->hdrSampler());

                const auto& normalTarget = m_hdrPass->normalTarget(frameIndex, viewSlot);
                const bool useRealNormal =
                    normalGBufferOwned &&
                    normalTarget.view != VK_NULL_HANDLE &&
                    m_hdrPass->normalSampler() != VK_NULL_HANDLE;
                const VkImageView normalView =
                    useRealNormal ? normalTarget.view : stubView;
                const VkSampler normalSampler =
                    useRealNormal ? m_hdrPass->normalSampler() : stubSampler;

                m_postProcessPass->updateDepthAndNormalsDescriptor(
                    frameIndex, viewSlot, stubView, stubSampler,
                    normalView, normalSampler);
            }
        }
    }
}

void PostProcessPipeline::refreshRuntimeState() {
    if (!m_initialized)
        throw std::logic_error("PostProcessPipeline: runtime refresh requires an initialized owner");
    publishRuntimeState();
}

void PostProcessPipeline::publishRuntimeState() {
    if (m_bloomPass) {
        fillColorSourceViews();
        // The sampled source belongs to the accepted target generation, even
        // when a host has requested a different extent for a pending candidate.
        m_bloomPass->refreshRuntimeState(m_colorSourceViews, m_hdrPass->targetShape());
    }

    publishTargetDescriptors();
}

pbr::PostProcessPushConstantBlock PostProcessPipeline::resolvePushConstants() const {
    return resolvePushConstants(m_runtimeSettings);
}

pbr::PostProcessPushConstantBlock PostProcessPipeline::resolvePushConstants(
    const PostProcessConfig& post) const {
    const float activeBloomStrength =
        (m_ownership.bloomPass && m_bloomPass) ? m_bloomPass->config().strength : 0.0f;
    return pbr::packPostProcessPushConstants(
        m_config.quality, post, activeBloomStrength);
}

pbr::PostProcessSettingsUBO PostProcessPipeline::resolveSettingsUBO(float presentationSeconds) const {
    return resolveSettingsUBO(m_runtimeSettings, presentationSeconds);
}

pbr::PostProcessSettingsUBO PostProcessPipeline::resolveSettingsUBO(
    const PostProcessConfig& post, float presentationSeconds) const {
    return pbr::packPostProcessSettingsBlock(
        m_config.quality, post, presentationSeconds);
}

void PostProcessPipeline::settleTemporalFrame(
        std::uint32_t frameIndex, bool accepted, bool submissionAttempted) noexcept {
    if (m_taaPass) m_taaPass->settleTemporalFrame(frameIndex, accepted, submissionAttempted);
}

std::size_t PostProcessPipeline::validateViewKey(PresentationResourceKey key) const {
    const auto index = key.index(m_config.framesInFlight);
    if (key.viewSlot >= m_config.viewCapacity) {
        throw std::out_of_range("PostProcessPipeline: view slot exceeds active capacity");
    }
    return index;
}

FrameSceneTargets PostProcessPipeline::sceneTargets(PresentationResourceKey key,
                                                    bool postNeedsDepth) const {
    if (!m_initialized || !m_hdrPass) {
        throw std::logic_error("PostProcessPipeline::sceneTargets requires initialized targets");
    }
    const auto index = validateViewKey(key);
    const auto borrow = [index](const std::vector<HDRPass::Target>& targets) {
        const auto& target = targets.at(index);
        return FrameImageTarget{target.image, target.view};
    };
    const auto& capture = m_hdrPass->opaqueSceneTargets().at(index);
    FrameSceneTargets targets{
        .key = key,
        .extent = m_hdrPass->extent(key.viewSlot),
        .colorFormat = m_hdrPass->config().hdrFormat,
        .depthFormat = m_hdrPass->config().depthFormat,
        .samples = m_hdrPass->config().samples,
        .color = borrow(m_hdrPass->colorRasterTargets()),
        .depth = borrow(m_hdrPass->depthTargets()),
        .hzbDepth = m_hdrPass->config().samples == VK_SAMPLE_COUNT_1_BIT || m_config.hzbDepthRequired
            ? borrow(m_hdrPass->hzbDepthTargets()) : FrameImageTarget{},
        .colorResolve = m_hdrPass->config().samples != VK_SAMPLE_COUNT_1_BIT
            ? borrow(m_hdrPass->hdrTargets()) : FrameImageTarget{},
        .normal = borrow(m_hdrPass->normalTargets()),
        .velocity = borrow(m_hdrPass->velocityTargets()),
        .opaqueCopy = borrow(m_hdrPass->opaqueSceneTargets()),
        .densityMap = {},
        .postReadsDepth = postNeedsDepth,
        .opaqueCaptureMode = m_hdrPass->config().opaqueSceneCaptureMode,
        .opaqueCopyExtent = capture.image ? capture.extent : VkExtent2D{},
        .opaqueCopyMipLevels = capture.image ? capture.mipLevels : 0U,
        .opaqueDepth = m_hdrPass->config().samples == VK_SAMPLE_COUNT_1_BIT ||
                       m_config.attachments.opaqueSceneCapture
            ? borrow(m_hdrPass->opaqueDepthTargets()) : FrameImageTarget{},
        .opaqueDepthEncoding = m_hdrPass->config().samples == VK_SAMPLE_COUNT_4_BIT &&
                               m_config.attachments.opaqueSceneCapture
            ? OpaqueDepthEncoding::SampleInterval : OpaqueDepthEncoding::Scalar,
        .translucentDepth = borrow(m_hdrPass->translucentDepthTargets()),
        .translucentSamples = m_hdrPass->config().singleSampleTranslucency
            ? VK_SAMPLE_COUNT_1_BIT : m_hdrPass->config().samples,
        .expectedPreviousDepth = separateTemporalExpectedDepth(m_config.attachments.temporalDepthHistoryMode)
            ? borrow(m_hdrPass->expectedPreviousDepthTargets()) : FrameImageTarget{},
        .temporalDepthHistoryMode = m_config.attachments.temporalDepthHistoryMode,
    };
    if (targets.extent.width == 0 || targets.extent.height == 0 ||
        targets.colorFormat == VK_FORMAT_UNDEFINED ||
        targets.depthFormat == VK_FORMAT_UNDEFINED ||
        !targets.color.valid() || !targets.depth.valid() || !targets.translucentDepth.valid() ||
        (m_hdrPass->config().singleSampleTranslucency &&
         (targets.samples != VK_SAMPLE_COUNT_4_BIT ||
          targets.translucentDepth.image == targets.depth.image ||
          targets.translucentDepth.view == targets.depth.view)) ||
        ((targets.samples == VK_SAMPLE_COUNT_1_BIT || m_config.hzbDepthRequired) &&
         !targets.hzbDepth.valid()) ||
        (targets.samples == VK_SAMPLE_COUNT_4_BIT && m_config.hzbDepthRequired &&
         (targets.hzbDepth.image == targets.depth.image || targets.hzbDepth.view == targets.depth.view)) ||
        (targets.samples == VK_SAMPLE_COUNT_4_BIT && postNeedsDepth) ||
        (targets.samples != VK_SAMPLE_COUNT_1_BIT && !targets.colorResolve.valid()) ||
        (m_config.attachments.normalGBuffer && !targets.normal.valid()) ||
        (m_config.attachments.velocityBuffer && !targets.velocity.valid()) ||
        (separateTemporalExpectedDepth(targets.temporalDepthHistoryMode) &&
         !targets.expectedPreviousDepth.valid()) ||
        (m_config.attachments.opaqueSceneCapture &&
         (!targets.opaqueCopy.valid() || !targets.opaqueDepth.valid()))) {
        throw std::logic_error("PostProcessPipeline: incomplete committed scene targets");
    }
    return targets;
}

void PostProcessPipeline::registerEyeTargets(
        vk::RenderGraph& graph, const vk::FrameContext& fc,
        const FrameViewContext& view, const FrameRenderPlan& plan) {
    if (!m_initialized || !m_hdrPass || !view.names) {
        throw std::logic_error("PostProcessPipeline::registerEyeTargets requires initialized HDRPass and view names");
    }
    const std::uint32_t frameIndex = fc.frameIndex;
    const std::uint32_t viewSlot = view.resourceViewSlot;
    (void)validateViewKey({frameIndex, viewSlot});
    const FrameViewNames& names = *view.names;
    const vk::ResourceState kColorUndefined{
        VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
        VK_IMAGE_ASPECT_COLOR_BIT};
    const vk::ResourceState kDepthUndefined{
        VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
        VK_IMAGE_ASPECT_DEPTH_BIT};

    const auto& targets = view.sceneTargets;
    if (!compositeSceneTargetsPresent(targets,{frameIndex,viewSlot},plan)) {
        throw std::logic_error("PostProcessPipeline: scene target snapshot does not match the frame plan");
    }
    // Later post-process descriptors read the HDR owner's committed images.
    // A valid-looking snapshot from another view or generation must not make
    // scene writes and those reads refer to different physical resources.
    const auto committedExtent = m_hdrPass->extent(viewSlot);
    const auto& committedConfig = m_hdrPass->config();
    if (committedExtent.width == 0 || committedExtent.height == 0 ||
        committedConfig.hdrFormat == VK_FORMAT_UNDEFINED ||
        committedConfig.depthFormat == VK_FORMAT_UNDEFINED ||
        targets.extent.width != committedExtent.width ||
        targets.extent.height != committedExtent.height ||
        targets.colorFormat != committedConfig.hdrFormat ||
        targets.depthFormat != committedConfig.depthFormat ||
        targets.samples != committedConfig.samples ||
        targets.temporalDepthHistoryMode != committedConfig.temporalDepthHistoryMode ||
        targets.translucentSamples != (committedConfig.singleSampleTranslucency
            ? VK_SAMPLE_COUNT_1_BIT : committedConfig.samples) ||
        view.targetGeneration != m_targetGeneration ||
        targets.postReadsDepth != plan.postNeedsDepth ||
        (requiresSceneDepth() && !targets.postReadsDepth) ||
        (targets.postReadsDepth && m_hdrPass->depthSampler() == VK_NULL_HANDLE)) {
        throw std::logic_error("PostProcessPipeline: scene target metadata is not the committed HDR generation");
    }
    const auto targetIndex = PresentationResourceKey{frameIndex, viewSlot}.index(m_config.framesInFlight);
    const auto& committedCapture = m_hdrPass->opaqueSceneTargets().at(targetIndex);
    if (targets.opaqueCaptureMode != committedConfig.opaqueSceneCaptureMode ||
        targets.opaqueDepthEncoding != (committedConfig.samples == VK_SAMPLE_COUNT_4_BIT &&
                                       committedConfig.refractionEnabled
            ? OpaqueDepthEncoding::SampleInterval : OpaqueDepthEncoding::Scalar) ||
        targets.opaqueCopyExtent.width != (committedCapture.image ? committedCapture.extent.width : 0U) ||
        targets.opaqueCopyExtent.height != (committedCapture.image ? committedCapture.extent.height : 0U) ||
        targets.opaqueCopyMipLevels != (committedCapture.image ? committedCapture.mipLevels : 0U)) {
        throw std::logic_error("PostProcessPipeline: capture layout is not the committed HDR generation");
    }
    const auto matchesCommitted = [targetIndex](const FrameImageTarget& candidate,
                                                const std::vector<HDRPass::Target>& committed) {
        const auto& target = committed.at(targetIndex);
        return candidate.image == target.image && candidate.view == target.view;
    };
    if (!matchesCommitted(targets.color, m_hdrPass->colorRasterTargets()) ||
        (targets.samples != VK_SAMPLE_COUNT_1_BIT &&
         !matchesCommitted(targets.colorResolve, m_hdrPass->hdrTargets())) ||
        !matchesCommitted(targets.depth, m_hdrPass->depthTargets()) ||
        !matchesCommitted(targets.translucentDepth, m_hdrPass->translucentDepthTargets()) ||
        ((committedConfig.samples == VK_SAMPLE_COUNT_1_BIT || committedConfig.refractionEnabled)
             ? !matchesCommitted(targets.opaqueDepth, m_hdrPass->opaqueDepthTargets())
             : (targets.opaqueDepth.image != VK_NULL_HANDLE || targets.opaqueDepth.view != VK_NULL_HANDLE)) ||
        ((committedConfig.samples == VK_SAMPLE_COUNT_1_BIT || committedConfig.hzbDepthRequired)
             ? !matchesCommitted(targets.hzbDepth, m_hdrPass->hzbDepthTargets())
             : (targets.hzbDepth.image != VK_NULL_HANDLE || targets.hzbDepth.view != VK_NULL_HANDLE)) ||
        !matchesCommitted(targets.opaqueCopy, m_hdrPass->opaqueSceneTargets()) ||
        !matchesCommitted(targets.normal, m_hdrPass->normalTargets()) ||
        !matchesCommitted(targets.velocity, m_hdrPass->velocityTargets()) ||
        (separateTemporalExpectedDepth(committedConfig.temporalDepthHistoryMode)
            ? !matchesCommitted(targets.expectedPreviousDepth, m_hdrPass->expectedPreviousDepthTargets())
            : (targets.expectedPreviousDepth.image != VK_NULL_HANDLE ||
               targets.expectedPreviousDepth.view != VK_NULL_HANDLE))) {
        throw std::logic_error("PostProcessPipeline: scene target snapshot is not the committed HDR generation");
    }
    // Check every enabled name and existing graph binding before any target
    // is declared. The graph remains the owner of identity/epoch rules.
    struct EyeTarget {
        std::string_view name;
        VkImage image;
        VkImageAspectFlags aspect;
        vk::ResourceState initial;
    };
    std::array<EyeTarget, 10> eyeTargets{};
    std::size_t targetCount = 0;
    const bool multisampled = targets.samples != VK_SAMPLE_COUNT_1_BIT;
    eyeTargets[targetCount++] = {names.nameHDRTarget,
                                 multisampled ? targets.colorResolve.image : targets.color.image,
                                 VK_IMAGE_ASPECT_COLOR_BIT, kColorUndefined};
    if (multisampled)
        eyeTargets[targetCount++] = {names.nameHDRRaster, targets.color.image,
                                     VK_IMAGE_ASPECT_COLOR_BIT, kColorUndefined};
    eyeTargets[targetCount++] = {names.nameDepth, targets.depth.image,
                                 VK_IMAGE_ASPECT_DEPTH_BIT, kDepthUndefined};
    if (multisampled && committedConfig.singleSampleTranslucency)
        eyeTargets[targetCount++] = {names.nameTranslucentDepth, targets.translucentDepth.image,
                                     VK_IMAGE_ASPECT_DEPTH_BIT, kDepthUndefined};
    if (multisampled && committedConfig.hzbDepthRequired)
        eyeTargets[targetCount++] = {names.nameHZBDepth, targets.hzbDepth.image,
                                     VK_IMAGE_ASPECT_DEPTH_BIT, kDepthUndefined};
    if (plan.refractionEnabled)
        eyeTargets[targetCount++] = {names.nameOpaqueCopy, targets.opaqueCopy.image,
                                     VK_IMAGE_ASPECT_COLOR_BIT, kColorUndefined};
    if (multisampled && plan.refractionEnabled)
        eyeTargets[targetCount++] = {names.nameOpaqueDepth, targets.opaqueDepth.image,
                                     VK_IMAGE_ASPECT_COLOR_BIT, kColorUndefined};
    if (plan.writeNormalGBuffer) {
        eyeTargets[targetCount++] = {names.nameNormal, targets.normal.image,
                                     VK_IMAGE_ASPECT_COLOR_BIT, kColorUndefined};
    }
    if (plan.writeVelocityBuffer) {
        eyeTargets[targetCount++] = {names.nameVelocity, targets.velocity.image,
                                     VK_IMAGE_ASPECT_COLOR_BIT, kColorUndefined};
    }
    if (separateTemporalExpectedDepth(targets.temporalDepthHistoryMode)) {
        eyeTargets[targetCount++] = {names.nameExpectedPreviousDepth, targets.expectedPreviousDepth.image,
                                     VK_IMAGE_ASPECT_COLOR_BIT, kColorUndefined};
    }
    for (std::size_t i = 0; i < targetCount; ++i) {
        if (eyeTargets[i].name.empty()) {
            throw std::invalid_argument("PostProcessPipeline: eye target names must be nonempty and distinct");
        }
        for (std::size_t j = 0; j < i; ++j) {
            if (eyeTargets[i].name == eyeTargets[j].name ||
                eyeTargets[i].image == eyeTargets[j].image) {
                throw std::invalid_argument("PostProcessPipeline: eye target names and images must be distinct");
            }
        }
    }
    for (std::size_t i = 0; i < targetCount; ++i)
        (void)graph.validateImageRegistration(eyeTargets[i].name, eyeTargets[i].image,
                                              eyeTargets[i].aspect, eyeTargets[i].initial);
    for (std::size_t i = 0; i < targetCount; ++i)
        graph.registerImage(eyeTargets[i].name, eyeTargets[i].image,
                            eyeTargets[i].aspect, eyeTargets[i].initial);
}

void PostProcessPipeline::registerViewPasses(vk::RenderGraph& graph, const vk::FrameContext& fc,
                                            const FrameViewContext& view) {
    if (!view.names) throw std::invalid_argument("PostProcessPipeline: missing view names");
    if (!m_initialized || !m_hdrPass || !m_postProcessPass ||
        (m_ownership.taaPass && !m_taaPass)) {
        throw std::logic_error("PostProcessPipeline: view pass owners are not initialized");
    }
    const auto& names = *view.names;
    const auto viewSlot = view.resourceViewSlot;
    // RenderGraph executes within the current Engine frame transaction;
    // retain only immutable scalar timing/index facts in deferred callbacks.
    const std::uint32_t frameIndex = fc.frameIndex;
    const auto targetIndex = validateViewKey({frameIndex, viewSlot});
    const bool executeTAA = m_ownership.taaPass && view.temporalHistory.allowsResolve();
    if (executeTAA && view.targetGeneration != m_targetGeneration) {
        throw std::logic_error("PostProcessPipeline: TAA target generation is stale");
    }
    if (m_ownership.taaPass && !executeTAA) {
        m_taaPass->stageBypass(frameIndex, viewSlot, view.renderSequence, view.targetGeneration);
    }
    const ColorSource colorSource = resolveColorSource(frameIndex, viewSlot);
    if (colorSource.image == VK_NULL_HANDLE || colorSource.view == VK_NULL_HANDLE ||
        colorSource.extent.width == 0 || colorSource.extent.height == 0) {
        throw std::logic_error("PostProcessPipeline: admitted view has no published color source");
    }
    // Register the transient post-process targets before any pass references
    // them: RenderGraph resolves resource names eagerly in .read()/.write(),
    // so an unregistered name throws. Only register the ones that will
    // actually be produced this frame, matching the enable guards below. Their
    // images are stable after recreateTargetsIfNeeded(), which runs earlier in
    // the frame, before this graph declaration transaction begins.
    const vk::ResourceState kInitialUndefined{VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0, VK_IMAGE_ASPECT_COLOR_BIT};
    if (executeTAA) {
        const auto& hdr = m_hdrPass->hdrTargets().at(targetIndex);
        const auto& velocity = m_hdrPass->velocityTargets().at(targetIndex);
        const auto& depth = m_hdrPass->depthTargets().at(targetIndex);
        const bool qualified = temporalDepthHistoryEnabled(m_taaPass->depthHistoryMode());
        const bool separateDepth = separateTemporalExpectedDepth(m_taaPass->depthHistoryMode());
        const auto* expectedDepth = separateDepth
            ? &m_hdrPass->expectedPreviousDepthTargets().at(targetIndex) : nullptr;
        const auto committedExtent = m_hdrPass->extent(viewSlot);
        const auto taaExtent = m_taaPass->targetShape().storageExtent(viewSlot);
        if (view.sceneTargets.extent.width != m_hdrPass->extent().width ||
            view.sceneTargets.extent.height != m_hdrPass->extent().height) {
            throw std::invalid_argument("TAA requires equal per-view scene extents");
        }
        const auto complete = [committedExtent](const HDRPass::Target& target) {
            return target.image != VK_NULL_HANDLE && target.view != VK_NULL_HANDLE &&
                   target.extent.width == committedExtent.width &&
                   target.extent.height == committedExtent.height;
        };
        if (committedExtent.width == 0 || committedExtent.height == 0 ||
            committedExtent.width != view.sceneTargets.extent.width ||
            committedExtent.height != view.sceneTargets.extent.height ||
            taaExtent.width != committedExtent.width || taaExtent.height != committedExtent.height ||
            m_hdrPass->config().samples != VK_SAMPLE_COUNT_1_BIT ||
            m_hdrPass->config().temporalDepthHistoryMode != m_taaPass->depthHistoryMode() ||
            !complete(hdr) || !complete(velocity) || !complete(depth) ||
            (expectedDepth && !complete(*expectedDepth))) {
            throw std::logic_error("PostProcessPipeline: incomplete or incompatible committed TAA inputs");
        }
        // Names must identify the exact native images whose views TAA samples.
        const auto hdrResource = graph.requireImageBinding(
            names.nameHDRTarget, hdr.image, VK_IMAGE_ASPECT_COLOR_BIT);
        const auto velocityResource = graph.requireImageBinding(
            names.nameVelocity, velocity.image, VK_IMAGE_ASPECT_COLOR_BIT);
        const auto depthResource = graph.requireImageBinding(
            names.nameDepth, depth.image, VK_IMAGE_ASPECT_DEPTH_BIT);
        auto expectedDepthResource = vk::kInvalidResourceID;
        if (expectedDepth) {
            expectedDepthResource = graph.requireImageBinding(
                names.nameExpectedPreviousDepth, expectedDepth->image, VK_IMAGE_ASPECT_COLOR_BIT);
        }
        graph.registerImage(names.nameTAATarget, m_taaPass->resolvedImage(frameIndex, viewSlot), VK_IMAGE_ASPECT_COLOR_BIT, kInitialUndefined);
        const auto history = m_taaPass->prepareView(
            frameIndex, viewSlot, view.renderSequence, view.targetGeneration,
            view.temporalHistoryValid && view.temporalHistory.allowsReprojection(),
            view.temporalHistory.allowsResolve(),
            hdr.view, velocity.view, depth.view,
            expectedDepth ? expectedDepth->view : VK_NULL_HANDLE);
        const auto currentIndex = static_cast<std::uint32_t>((view.renderSequence - 1U) & 1U);
        const vk::ResourceState sampled{VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
            VK_IMAGE_ASPECT_COLOR_BIT};
        const auto writtenHistory = graph.registerImage(names.nameTAAHistory[currentIndex],
            history.currentHistory, VK_IMAGE_ASPECT_COLOR_BIT,
            history.currentInitialized ? sampled : kInitialUndefined);
        auto priorHistory = vk::kInvalidResourceID;
        auto writtenDepth = vk::kInvalidResourceID;
        auto priorDepth = vk::kInvalidResourceID;
        if (qualified) {
            writtenDepth = graph.registerImage(names.nameTAADepthHistory[currentIndex],
                history.currentDepthHistory, VK_IMAGE_ASPECT_COLOR_BIT,
                history.currentInitialized ? sampled : kInitialUndefined);
        }
        if (history.useHistory) {
            priorHistory = graph.registerImage(names.nameTAAHistory[1U - currentIndex],
                history.priorHistory, VK_IMAGE_ASPECT_COLOR_BIT, sampled);
            if (qualified) {
                priorDepth = graph.registerImage(names.nameTAADepthHistory[1U - currentIndex],
                    history.priorDepthHistory, VK_IMAGE_ASPECT_COLOR_BIT, sampled);
            }
        }
        auto pass = graph.addPass(names.nameTAA);
        pass
            .read(hdrResource, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_IMAGE_ASPECT_COLOR_BIT)
            .read(velocityResource, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_IMAGE_ASPECT_COLOR_BIT)
            .read(depthResource, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_IMAGE_ASPECT_DEPTH_BIT)
            .write(names.nameTAATarget, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT, VK_IMAGE_ASPECT_COLOR_BIT)
            .write(writtenHistory, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                   VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT)
            .imageExit(writtenHistory, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                       VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT)
            .imageExit(names.nameTAATarget, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                       VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT)
            .execute([this, frameIndex, viewSlot](VkCommandBuffer cmd) {
                m_taaPass->recordDispatch(cmd, frameIndex, viewSlot);
            });
        if (history.useHistory) {
            pass.read(priorHistory, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                      VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
            if (qualified) {
                pass.read(priorDepth, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                          VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
            }
        }
        if (qualified) {
            pass.write(writtenDepth, VK_IMAGE_LAYOUT_GENERAL,
                       VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT)
                .imageExit(writtenDepth, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                           VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        }
        if (separateDepth) {
            pass.read(expectedDepthResource, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                      VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                      VK_IMAGE_ASPECT_COLOR_BIT);
        }
        pass.build();
    }

    // A graph name alone does not prove it identifies the native sampled image.
    (void)graph.requireImageBinding(colorSource.resourceName(names), colorSource.image,
                                    VK_IMAGE_ASPECT_COLOR_BIT);
    // This frame slot has already passed its fence. Keep composition and bloom
    // descriptors in step with the exact source named in the graph.
    m_postProcessPass->updateHdrDescriptor(
        frameIndex, viewSlot, colorSource.view, m_hdrPass->hdrSampler());
    if (m_bloomPass && m_ownership.bloomPass) {
        m_bloomPass->bindSourceDescriptor(
            PresentationResourceKey{frameIndex, viewSlot}.index(m_config.framesInFlight), colorSource.view);
        // The retired slot's chain is completely overwritten before sampling.
        // prepareView also proves the declared source is the published binding.
        const BloomPass::Output output = m_bloomPass->prepareView(
            frameIndex, viewSlot, colorSource.view, colorSource.extent);
        const vk::ResourceID outputResource = graph.registerImage(
            names.nameBloomTarget, output.image, VK_IMAGE_ASPECT_COLOR_BIT, kInitialUndefined);

        if (viewSlot < vk::kGpuBloomViews)
            graph.markStageBoundary(vk::bloomBoundary(viewSlot, false));
        graph.addPass(names.nameBloom)
            .read(colorSource.resourceName(names), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                  VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT)
            .write(outputResource, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                   VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT)
            .imageExit(outputResource, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                       VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                       VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT)
            .execute([this, frameIndex, viewSlot](VkCommandBuffer cmd) {
                m_bloomPass->render(cmd, frameIndex, viewSlot);
            }).build();
        if (viewSlot < vk::kGpuBloomViews)
            graph.markStageBoundary(vk::bloomBoundary(viewSlot, true));
    }

}

void PostProcessPipeline::validateViewFamily(std::uint32_t frameIndex,
                                            std::span<const FrameViewContext> views) const {
    if (views.empty() || views.size() > m_config.viewCapacity) {
        throw std::invalid_argument("PostProcessPipeline: requires a bounded view family");
    }
    std::array<bool, PresentationResourceKey::kMaxViews> seen{};
    for (const auto& view : views) {
        (void)validateViewKey({frameIndex, view.resourceViewSlot});
        if (!view.names || view.viewCount != views.size() || seen[view.resourceViewSlot]) {
            throw std::invalid_argument("PostProcessPipeline: inconsistent view family");
        }
        seen[view.resourceViewSlot] = true;
    }
}

std::array<PostProcessPipeline::CompositionInputs, PresentationResourceKey::kMaxViews>
PostProcessPipeline::resolveCompositionFamily(const vk::FrameContext& fc,
                                              std::span<const FrameViewContext> views) const {
    if (!m_initialized || !m_postProcessPass) {
        throw std::logic_error("PostProcessPipeline: composition owner is not initialized");
    }
    validateViewFamily(fc.frameIndex, views);
    std::array<CompositionInputs, PresentationResourceKey::kMaxViews> inputs{};
    for (std::size_t i = 0; i < views.size(); ++i) {
        const auto& view = views[i];
        const PresentationResourceKey key{fc.frameIndex, view.resourceViewSlot};
        (void)resolveViewFogMode(fc, view);
        m_postProcessPass->validateViewInputs(key, view);
        inputs[i] = resolveCompositionInputs(key, view);
    }
    return inputs;
}

void PostProcessPipeline::validateCompositionFamily(const vk::FrameContext& fc,
                                                    std::span<const FrameViewContext> views) const {
    (void)resolveCompositionFamily(fc, views);
}

void PostProcessPipeline::validateCompositionGraphFamily(
        const vk::RenderGraph& graph, const vk::FrameContext& fc,
        std::span<const FrameViewContext> views, bool writeNormalGBuffer) const {
    // This call-local family snapshot admits every native input before graph checks.
    const auto inputs = resolveCompositionFamily(fc, views);
    for (std::size_t i = 0; i < views.size(); ++i) {
        validateCompositionGraphInputs(graph, fc, views[i], inputs[i], writeNormalGBuffer);
    }
    validateExposureGraphInputs(graph, fc, views);
}

PostProcessPipeline::CompositionInputs PostProcessPipeline::resolveCompositionInputs(
        PresentationResourceKey key, const FrameViewContext& view) const {
    // Reject stale input before a family can reset snapshots, upload settings or
    // declare exposure/target work. The accepted generation remains authoritative.
    if (view.targetGeneration != m_targetGeneration) {
        throw std::logic_error("PostProcessPipeline: composition target generation is stale");
    }
    CompositionInputs inputs{};
    inputs.color = resolveColorSource(key.frameSlot, key.viewSlot);
    if (inputs.color.image == VK_NULL_HANDLE ||
        !m_postProcessPass->hasHdrDescriptor(key, inputs.color.view, m_hdrPass->hdrSampler())) {
        throw std::logic_error("PostProcessPipeline: composition HDR descriptor is not current");
    }
    inputs.depthView = m_config.blackStubHDR->view();
    inputs.depthSampler = m_config.blackStubHDR->sampler();
    if (view.sceneTargets.postReadsDepth) {
        const auto& committed = m_hdrPass->depthTarget(key.frameSlot, key.viewSlot);
        if (m_hdrPass->config().samples != VK_SAMPLE_COUNT_1_BIT ||
            committed.image == VK_NULL_HANDLE || committed.view == VK_NULL_HANDLE ||
            committed.image != view.sceneTargets.depth.image ||
            committed.view != view.sceneTargets.depth.view ||
            m_hdrPass->depthSampler() == VK_NULL_HANDLE) {
            throw std::logic_error("PostProcessPipeline: post depth is not the committed sampleable target");
        }
        inputs.depthImage = committed.image;
        inputs.depthView = committed.view;
        inputs.depthSampler = m_hdrPass->depthSampler();
    }
    return inputs;
}

void PostProcessPipeline::validateCompositionGraphInputs(
        const vk::RenderGraph& graph, const vk::FrameContext& fc,
        const FrameViewContext& view, const CompositionInputs& inputs,
        bool writeNormalGBuffer) const {
    const auto& names = *view.names;
    (void)graph.requireImageBinding(inputs.color.resourceName(names), inputs.color.image,
                                    VK_IMAGE_ASPECT_COLOR_BIT);
    if (writeNormalGBuffer) {
        // Normals are generation-published, unlike the frame-selected HDR source.
        // The current normal attachment has no multisample resolve path.
        if (!m_config.attachments.normalGBuffer ||
            m_hdrPass->config().samples != VK_SAMPLE_COUNT_1_BIT) {
            throw std::logic_error("PostProcessPipeline: sampleable post normal is not owned");
        }
        const auto& normal = m_hdrPass->normalTarget(fc.frameIndex, view.resourceViewSlot);
        if (normal.image == VK_NULL_HANDLE || normal.view == VK_NULL_HANDLE ||
            normal.image != view.sceneTargets.normal.image ||
            normal.view != view.sceneTargets.normal.view ||
            !m_postProcessPass->hasNormalsDescriptor(
                {fc.frameIndex, view.resourceViewSlot}, normal.view, m_hdrPass->normalSampler())) {
            throw std::logic_error("PostProcessPipeline: post normal is not the committed sampleable target");
        }
        (void)graph.requireImageBinding(names.nameNormal, normal.image,
                                        VK_IMAGE_ASPECT_COLOR_BIT);
    }
    if (m_ownership.bloomPass) {
        if (!m_bloomPass) {
            throw std::logic_error("PostProcessPipeline: composition Bloom owner is unavailable");
        }
        const auto bloom = m_bloomPass->prepareView(
            fc.frameIndex, view.resourceViewSlot, inputs.color.view, inputs.color.extent);
        // The descriptor samples this owner's chain, regardless of the supplied graph name.
        (void)graph.requireImageBinding(names.nameBloomTarget, bloom.image,
                                        VK_IMAGE_ASPECT_COLOR_BIT);
    }
    const FogMode fogMode = resolveViewFogMode(fc, view);
    if (fogMode == FogMode::Froxel &&
        graph.requireImageBinding(names.nameVolumetricFogAccum,
                                  view.fogVolume.image, VK_IMAGE_ASPECT_COLOR_BIT) !=
            view.fogVolume.resource) {
        throw std::logic_error("PostProcessPipeline: fog publication differs from graph producer");
    }
    if (view.sceneTargets.postReadsDepth) {
        (void)graph.requireImageBinding(names.nameDepth, inputs.depthImage,
                                        VK_IMAGE_ASPECT_DEPTH_BIT);
    }
}

void PostProcessPipeline::prepareCompositionFamily(const vk::FrameContext& fc,
                                                   std::span<const FrameViewContext> views) {
    validateCompositionFamily(fc, views);
    // Resolve shared policy/time once, then apply the eye-qualified fog mode
    // to each view's independently owned settings buffer.
    const auto push = resolvePushConstants();
    const auto settings = resolveSettingsUBO(static_cast<float>(fc.totalSeconds));
    m_postProcessPass->beginFrame(fc.frameIndex);
    try {
        for (const auto& view : views) {
            auto viewSettings = settings;
            viewSettings.fogMode = static_cast<std::int32_t>(resolveViewFogMode(fc, view));
            // Only canonicalize the clock when immutable selected effects and this
            // view's known weather both prove that no post shader path reads it.
            if (!requiresPostProcessTime(m_postEffectsNeedTime, view.postTime)) {
                viewSettings.time = 0.0f;
            }
            const PresentationResourceKey key{fc.frameIndex, view.resourceViewSlot};
            m_postProcessPass->prepareView(key, view, push, viewSettings);
            m_postProcessPass->recordExposureInputs(key, autoExposureEnabled(),
                m_runtimeSettings.autoExposureMinLogLum, m_runtimeSettings.autoExposureMaxLogLum,
                autoExposureEnabled() || !m_autoExposurePass);
        }
    } catch (...) {
        // Family readiness is all-or-none; retain reusable preparation work for retry.
        m_postProcessPass->beginFrame(fc.frameIndex);
        throw;
    }
}

const vk::Image* PostProcessPipeline::validatePreparedCompositionTarget(
        const vk::RenderGraph& graph, PresentationResourceKey key,
        const FrameViewContext& view) const {
    if (!m_initialized || !m_postProcessPass) {
        throw std::logic_error("PostProcessPipeline: composition owner is not initialized");
    }
    if (!view.names) {
        throw std::invalid_argument("PostProcessPipeline: composition view names are missing");
    }
    (void)validateViewKey(key);
    if (view.targetGeneration != m_targetGeneration) {
        throw std::logic_error("PostProcessPipeline: composition target generation is stale");
    }
    m_postProcessPass->validatePreparedView(key, view);
    const auto* target = m_postProcessPass->composedTarget(key);
    if (!target) return nullptr;

    const auto& names = *view.names;
    if (names.namePostComposedTarget.empty() || names.nameTarget.empty() ||
        view.targetImage == VK_NULL_HANDLE || view.targetImageView == VK_NULL_HANDLE ||
        target->handle() == VK_NULL_HANDLE || target->view() == VK_NULL_HANDLE ||
        target->width() != view.extent.width || target->height() != view.extent.height) {
        throw std::logic_error("PostProcessPipeline: incomplete composed or presentation target");
    }
    if (names.namePostComposedTarget == names.nameTarget ||
        target->handle() == view.targetImage || target->view() == view.targetImageView) {
        throw std::invalid_argument("PostProcessPipeline: composed target aliases presentation target");
    }
    // These buffers are declared after this preflight in the same family.
    if (names.namePostComposedTarget == kExposureValue ||
        (m_autoExposurePass && names.namePostComposedTarget == kExposureHistory) ||
        (autoExposureEnabled() && names.namePostComposedTarget == kExposureHistogram)) {
        throw std::invalid_argument("PostProcessPipeline: composed target name aliases exposure buffer");
    }
    (void)graph.validateImageRegistration(
        names.namePostComposedTarget, target->handle(), VK_IMAGE_ASPECT_COLOR_BIT,
        kComposedTargetEntry);
    return target;
}

void PostProcessPipeline::validatePreparedCompositionGraphFamily(
        const vk::RenderGraph& graph, const vk::FrameContext& fc,
        std::span<const FrameViewContext> views) const {
    if (!m_initialized || !m_postProcessPass) {
        throw std::logic_error("PostProcessPipeline: composition owner is not initialized");
    }
    validateViewFamily(fc.frameIndex, views);
    std::array<const vk::Image*, PresentationResourceKey::kMaxViews> targets{};
    for (std::size_t i = 0; i < views.size(); ++i) {
        targets[i] = validatePreparedCompositionTarget(
            graph, {fc.frameIndex, views[i].resourceViewSlot}, views[i]);
    }
    for (std::size_t i = 0; i < views.size(); ++i) {
        if (!targets[i]) continue;
        const auto& name = views[i].names->namePostComposedTarget;
        for (std::size_t j = 0; j < views.size(); ++j) {
            if (name == views[j].names->nameTarget ||
                targets[i]->handle() == views[j].targetImage ||
                targets[i]->view() == views[j].targetImageView) {
                throw std::invalid_argument("PostProcessPipeline: composed target aliases family presentation target");
            }
            if (j < i && targets[j] &&
                (name == views[j].names->namePostComposedTarget ||
                 targets[i]->handle() == targets[j]->handle() ||
                 targets[i]->view() == targets[j]->view())) {
                throw std::invalid_argument("PostProcessPipeline: composed targets must be distinct");
            }
        }
    }
}

RenderPostDisplayObservation PostProcessPipeline::recordedDisplayCore(
        PresentationResourceKey key, std::uint64_t targetGeneration) const {
    if (!m_postProcessPass || targetGeneration != m_targetGeneration) return {};
    try { return m_postProcessPass->recordedDisplayCore(key, targetGeneration); }
    catch (const std::logic_error&) { return {}; }
}

RenderOutputEncodingObservation PostProcessPipeline::recordedOutputEncoding(
        PresentationResourceKey key, std::uint64_t targetGeneration) const {
    if (!m_postProcessPass || targetGeneration != m_targetGeneration) return {};
    try { return m_postProcessPass->recordedOutputEncoding(key, targetGeneration); }
    catch (const std::logic_error&) { return {}; }
}

// ---------------------------------------------------------------------------
// [EDUCATIONAL: Temporal Log-Luminance Histogram Auto-Exposure]
//
// Why does auto-exposure use a 3-pass shared compute pipeline instead of a
// per-eye mipmap downsample?
//   1. Outlier Rejection via Log2 Histogram (`Shared_AutoExposureReset` +
//      `view.names->nameAutoExposure`):
//      Each HDR texel luminance Y = dot(rgb, vec3(0.2126, 0.7152, 0.0722)) is
//      mapped into a 256-bin log2 histogram spanning [minLogLum, maxLogLum] EV:
//        bin = clamp((log2(Y) - minLogLum) / (maxLogLum - minLogLum), 0, 1) * 254 + 1
//      (bin 0 is reserved for near-black background pixels).
//   2. Stereo Coherence Across XR Views:
//      In binocular XR, adapting left and right eyes independently causes
//      severe visual fatigue (inter-ocular luminance rivalry) whenever a bright
//      emissive saber or laser enters one eye's peripheral field first. By
//      accumulating all admitted views into a single shared histogram buffer
//      and running `Shared_AutoExposureReduce` once per frame family, both eyes
//      are guaranteed to sample the exact same adapted exposure scalar.
//   3. Immutable Declaration Capture:
//      All Vulkan handles (`hdrExtent`, `histogram`) and scalar metering bounds
//      (`minLogLum`, `maxLogLum`, `frameDeltaSeconds`) are resolved eagerly
//      when declaring the RenderGraph passes so deferred `.execute()` lambdas
//      never read mutable member state during command recording.
// ---------------------------------------------------------------------------
void PostProcessPipeline::validateExposureFamily(
        const vk::FrameContext& fc, std::span<const FrameViewContext> views) const {
    // The low-level exposure owner can be used independently before full
    // pipeline initialization. Once initialization starts, a failed or torn
    // down generation must never publish exposure work.
    if (m_initializationAttempted && !m_initialized)
        throw std::logic_error("PostProcessPipeline: exposure generation is not available");
    validateViewFamily(fc.frameIndex, views);
    if (autoExposureEnabled() && !m_autoExposurePass) {
        throw std::logic_error("Enabled auto exposure requires a construction-owned pass");
    }
    if (autoExposureEnabled()) {
        const float minLogLum = m_runtimeSettings.autoExposureMinLogLum;
        const float maxLogLum = m_runtimeSettings.autoExposureMaxLogLum;
        const float frameDeltaSeconds = static_cast<float>(fc.deltaSeconds);
        const float range = maxLogLum - minLogLum;
        if (!std::isfinite(minLogLum) || !std::isfinite(maxLogLum) ||
            !std::isfinite(range) || range <= 0.0f || !std::isfinite(1.0f / range) ||
            !std::isfinite(frameDeltaSeconds) || frameDeltaSeconds < 0.0f) {
            throw std::invalid_argument("PostProcessPipeline: invalid exposure metering inputs");
        }
    }
    // Even disabled adaptation retains its last exposure from the owned pass.
    // Admit every buffer needed by this family before any graph declaration.
    const vk::Buffer* exposure = m_autoExposurePass
        ? m_autoExposurePass->getExposureBuffer(fc.frameIndex)
        : m_neutralExposureBuffer.get();
    const vk::Buffer* histogram = autoExposureEnabled()
        ? m_autoExposurePass->getHistogramBuffer(fc.frameIndex) : nullptr;
    const vk::Buffer* history = m_autoExposurePass
        ? m_autoExposurePass->getExposureHistoryBuffer() : nullptr;
    if ((m_autoExposurePass && (!m_autoExposurePass->prepared() ||
         !history || history->handle() == VK_NULL_HANDLE)) ||
        !exposure || exposure->handle() == VK_NULL_HANDLE ||
        (autoExposureEnabled() && (!histogram || histogram->handle() == VK_NULL_HANDLE))) {
        throw std::logic_error("PostProcessPipeline: exposure buffers are not ready");
    }
    // The initialized owner publishes its HDR bindings after each accepted
    // target generation. Buffers alone cannot prove that every sampled view
    // still names that generation after an unsuccessful descriptor update.
    // Lower-level standalone exposure fixtures deliberately own their bindings
    // separately and do not cross the initialized-owner publication boundary.
    if (m_initialized && autoExposureEnabled()) {
        const VkSampler sampler = m_hdrPass->hdrSampler();
        for (const auto& view : views) {
            const auto& target = m_hdrPass->hdrTarget(fc.frameIndex, view.resourceViewSlot);
            if (!m_autoExposurePass->hasHdrDescriptor(
                    fc.frameIndex, view.resourceViewSlot, target.view, sampler)) {
                throw std::logic_error("PostProcessPipeline: exposure HDR descriptor is not current");
            }
        }
    }
}

void PostProcessPipeline::validateExposureGraphInputs(
        const vk::RenderGraph& graph, const vk::FrameContext& fc,
        std::span<const FrameViewContext> views) const {
    if (m_initialized && autoExposureEnabled()) {
        // Exposure meters HDR even when composition selects the TAA image.
        for (const auto& view : views) {
            const auto& target = m_hdrPass->hdrTarget(fc.frameIndex, view.resourceViewSlot);
            (void)graph.requireImageBinding(view.names->nameHDRTarget, target.image,
                                            VK_IMAGE_ASPECT_COLOR_BIT);
        }
    }
}

std::array<VkBuffer, 3> PostProcessPipeline::exposureGraphBuffers(
        std::uint32_t frameIndex) const {
    // validateExposureFamily has admitted owner readiness and all live handles.
    return {
        m_autoExposurePass ? m_autoExposurePass->getExposureBuffer(frameIndex)->handle()
                          : m_neutralExposureBuffer->handle(),
        m_autoExposurePass ? m_autoExposurePass->getExposureHistoryBuffer()->handle()
                          : VK_NULL_HANDLE,
        autoExposureEnabled() ? m_autoExposurePass->getHistogramBuffer(frameIndex)->handle()
                              : VK_NULL_HANDLE};
}

void PostProcessPipeline::validateExposureGraphFamily(const vk::RenderGraph& graph,
        const vk::FrameContext& fc, std::span<const FrameViewContext> views) const {
    validateExposureFamily(fc, views);
    validateExposureGraphInputs(graph, fc, views);
    const auto buffers = exposureGraphBuffers(fc.frameIndex);
    for (std::size_t i = 0; i < buffers.size(); ++i) {
        if (buffers[i] == VK_NULL_HANDLE) continue;
        (void)graph.validateBufferRegistration(
            kExposureBufferNames[i], buffers[i], kExposureBufferEntries[i]);
        // Each exposure owner declares a whole buffer. Pending declarations are
        // not visible to the graph query yet, so equal handles would overlap.
        for (std::size_t j = 0; j < i; ++j) {
            if (buffers[j] == buffers[i]) {
                throw std::invalid_argument("PostProcessPipeline: exposure buffers alias");
            }
        }
        for (const auto& view : views) {
            if (view.names->nameTarget == kExposureBufferNames[i]) {
                throw std::invalid_argument(
                    "PostProcessPipeline: presentation target name aliases exposure buffer");
            }
        }
    }
}

void PostProcessPipeline::registerExposurePasses(vk::RenderGraph& graph,
        const vk::FrameContext& fc, std::span<const FrameViewContext> views) {
    // Standalone declarations and the coordinator share the same admission.
    validateExposureGraphFamily(graph, fc, views);
    const std::uint32_t frameIndex = fc.frameIndex;
    const auto buffers = exposureGraphBuffers(frameIndex);
    for (std::size_t i = 0; i < buffers.size(); ++i) {
        if (buffers[i] != VK_NULL_HANDLE)
            graph.registerBuffer(kExposureBufferNames[i], buffers[i], kExposureBufferEntries[i]);
    }
    // A generation without an exposure owner keeps its existing neutral SSBO.
    if (!m_autoExposurePass) return;
    const bool adaptationEnabled = autoExposureEnabled();
    auto preparation = graph.addPass("Shared_AutoExposurePrepare")
        .readBuffer(kExposureHistory, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT)
        .writeBuffer(kExposureValue, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    if (adaptationEnabled) {
        preparation.writeBuffer(kExposureHistogram,
            VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    }
    preparation.execute([this, frameIndex, adaptationEnabled](VkCommandBuffer cmd) {
        m_autoExposurePass->seedExposure(cmd, frameIndex);
        // Reset once per family; each eye then accumulates into the same bins.
        if (adaptationEnabled) m_autoExposurePass->resetHistogram(cmd, frameIndex);
    }).build();
    // Disabled adaptation retains the latest history, not an older slot value.
    if (!adaptationEnabled) return;

    // Freeze one sanitized snapshot for every eye and the family reduction.
    const auto pc = pbr::packAutoExposurePushConstants(
        m_runtimeSettings.autoExposureMinLogLum, m_runtimeSettings.autoExposureMaxLogLum,
        static_cast<float>(fc.deltaSeconds), m_runtimeSettings.autoExposureSpeed,
        m_runtimeSettings.autoExposureBrightenSpeed, m_runtimeSettings.autoExposureDarkenSpeed,
        {m_runtimeSettings.autoExposureMinGain, m_runtimeSettings.autoExposureMaxGain},
        m_runtimeSettings.autoExposureTargetLuminance);

    constexpr VkAccessFlags2 computeReadWrite =
        VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT;
    const VkExtent2D hdrExtent = m_hdrPass->extent();
    for (const auto& view : views) {
        graph.addPass(view.names->nameAutoExposure)
            .read(view.names->nameHDRTarget, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                  VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT)
            .writeBuffer(kExposureHistogram, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, computeReadWrite)
            .execute([this, frameIndex, viewSlot = view.resourceViewSlot, hdrExtent, pc](VkCommandBuffer cmd) {
                m_autoExposurePass->recordHistogram(cmd, frameIndex, viewSlot, hdrExtent, pc);
            }).build();
    }
    // Exactly one adaptation step consumes the combined histogram, before any
    // final composition reads the exposure value. The shader also clears bins.
    graph.addPass("Shared_AutoExposureReduce")
        .writeBuffer(kExposureHistogram, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, computeReadWrite)
        .writeBuffer(kExposureValue, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, computeReadWrite)
        .execute([this, frameIndex, pc](VkCommandBuffer cmd) {
            m_autoExposurePass->recordAverage(cmd, frameIndex, pc);
        }).build();
    // Publish only through queued GPU work. Unsubmitted recordings do not
    // advance history; accepted work advances it regardless of presentation.
    graph.addPass("Shared_AutoExposurePublish")
        .readBuffer(kExposureValue, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT)
        .writeBuffer(kExposureHistory, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT)
        .execute([this, frameIndex](VkCommandBuffer cmd) {
            m_autoExposurePass->publishExposure(cmd, frameIndex);
        }).build();
}

void PostProcessPipeline::registerComposition(vk::RenderGraph& graph,
        const vk::FrameContext& fc, const FrameViewContext& view,
        bool writeNormalGBuffer, const TextPass* textOverlay) {
    if (!m_initialized || !m_postProcessPass) {
        throw std::logic_error("PostProcessPipeline: composition owner is not initialized");
    }
    if (!view.names) {
        throw std::invalid_argument("PostProcessPipeline: composition view names are missing");
    }
    const std::uint32_t frameIndex = fc.frameIndex;
    const std::uint32_t viewSlot = view.resourceViewSlot;
    const FrameViewNames& names = *view.names;
    const PresentationResourceKey key{frameIndex, viewSlot};
    // Keep the graph's admitted target tuple paired with the native snapshot
    // command recording consumes; reject drift before declaring the pass.
    const vk::Image* composedTarget = validatePreparedCompositionTarget(graph, key, view);
    const auto inputs = resolveCompositionInputs(key, view);
    validateCompositionGraphInputs(graph, fc, view, inputs, writeNormalGBuffer);
    const FogMode fogMode = resolveViewFogMode(fc, view);
    const auto fogResource = view.fogVolume.resource;
    // EDUCATIONAL: The final PostProcess pass reads the HDR target (and optionally Normal/Depth buffers)
    // and writes to the final target (swapchain or XR view image). By dynamically adding .read()
    // dependencies only when needed, we minimize unnecessary barriers and pipeline stalls.
    const auto& colorSource = inputs.color;

    m_postProcessPass->updateFroxelFogDescriptor(
        frameIndex, viewSlot,
        fogMode == FogMode::Froxel ? view.fogVolume.imageView : VK_NULL_HANDLE,
        fogMode == FogMode::Froxel ? view.fogVolume.sampler : VK_NULL_HANDLE);
    m_postProcessPass->updateDepthDescriptor(frameIndex, viewSlot, inputs.depthView, inputs.depthSampler);

    if (composedTarget) {
        // This private image is completely overwritten after its frame fence.
        // Discard prior contents; the graph owns write -> sampled transitions.
        graph.registerImage(names.namePostComposedTarget, composedTarget->handle(),
                            VK_IMAGE_ASPECT_COLOR_BIT, kComposedTargetEntry);
    }
    auto postPass = graph.addPass(composedTarget ? names.namePostComposition : names.namePostProcess)
        .read(colorSource.resourceName(names), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_IMAGE_ASPECT_COLOR_BIT)
        .readBuffer(kExposureValue, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT)
        .write(composedTarget ? names.namePostComposedTarget : names.nameTarget,
               VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
               composedTarget ? VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT
                              : VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT,
               VK_IMAGE_ASPECT_COLOR_BIT);

    if (m_bloomPass && m_ownership.bloomPass) {
        postPass.read(names.nameBloomTarget, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                      VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    }
    if (fogMode == FogMode::Froxel) {
        postPass.read(fogResource, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                      VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                      VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    }
    
    if (writeNormalGBuffer) {
        postPass.read(names.nameNormal, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    }
    // The retired slot's descriptor and this graph read use the same frozen
    // demand that required the scene to store depth.
    if (view.sceneTargets.postReadsDepth) {
        postPass.read(names.nameDepth, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_IMAGE_ASPECT_DEPTH_BIT);
    }

    if (composedTarget) {
        postPass.execute([this, key](VkCommandBuffer cmd) {
            m_postProcessPass->executeCompositionView(cmd, key);
        }).build();
        graph.addPass(names.namePostProcess)
            .read(names.namePostComposedTarget, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                  VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                  VK_IMAGE_ASPECT_COLOR_BIT)
            .write(names.nameTarget, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                   VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                   VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT,
                   VK_IMAGE_ASPECT_COLOR_BIT)
            .execute([this, key, textOverlay](VkCommandBuffer cmd) {
                m_postProcessPass->executeView(cmd, key, textOverlay);
            }).build();
    } else {
        postPass.execute([this, key, textOverlay](VkCommandBuffer cmd) {
            m_postProcessPass->executeView(cmd, key, textOverlay);
        }).build();
    }
}

bool PostProcessPipeline::refractionRuntimeResourcesAvailable() const {
    return m_hdrPass->refractionRuntimeResourcesAvailable();
}

void PostProcessPipeline::validate(std::vector<std::string>& failures) const {
    const PresentationAttachmentPlan& attachments = m_config.attachments;
    const bool bloomEnabled = m_ownership.bloomPass;
    const std::uint32_t framesInFlight = m_config.framesInFlight;
    const std::uint32_t presentationResourceCount =
        framesInFlight * PresentationResourceKey::kMaxViews;
    auto requireFrameSize = [&](std::size_t got, const char* name) {
        if (got != presentationResourceCount) {
            char buf[160];
            std::snprintf(buf, sizeof(buf), "%s sized to %zu, expected frame × view resources (%u)",
                          name, got, presentationResourceCount);
            failures.emplace_back(buf);
        }
    };

    if (m_hdrPass) {
        requireFrameSize(m_hdrPass->hdrTargets().size(), "m_hdrTargets");
        if (!m_hdrPass->hdrTargets().empty() && m_hdrPass->hdrTargets().front().view == VK_NULL_HANDLE) {
            failures.push_back("HDR target view missing");
        }
        if (m_hdrPass->config().singleSampleTranslucency) {
            requireFrameSize(m_hdrPass->translucentDepthTargets().size(), "m_translucentDepthTargets");
            for (const auto& target : m_hdrPass->translucentDepthTargets()) {
                if (!target.image || !target.view) {
                    failures.push_back("single-sample translucent depth target missing");
                    break;
                }
            }
        }
        if (m_hdrPass->config().samples == VK_SAMPLE_COUNT_4_BIT && m_config.hzbDepthRequired) {
            requireFrameSize(m_hdrPass->hzbDepthTargets().size(), "m_hzbDepthTargets");
            for (const auto& target : m_hdrPass->hzbDepthTargets()) {
                if (target.image == VK_NULL_HANDLE || target.view == VK_NULL_HANDLE) {
                    failures.push_back("HZB depth target missing");
                    break;
                }
            }
        }
    }
    
    if (m_postProcessPass) {
        requireFrameSize(m_postProcessPass->descriptorSets().size(), "m_postSets");
        m_postProcessPass->validate(failures);
    }
    
    if (bloomEnabled && m_bloomPass == nullptr) {
        failures.push_back("bloomPass missing");
    }
    if (attachments.opaqueSceneCapture) {
        if (m_hdrPass->opaqueSceneTargets().empty() || m_hdrPass->opaqueSceneTargets().front().image == VK_NULL_HANDLE) {
            failures.push_back("owned opaque-scene capture image missing");
        }
        requireFrameSize(m_hdrPass->opaqueSceneTargets().size(), "m_opaqueSceneTargets");
        requireFrameSize(m_hdrPass->opaqueDepthTargets().size(), "m_opaqueDepthTargets");
        if (!m_hdrPass->refractionRuntimeResourcesAvailable())
            failures.push_back("owned opaque optical observation missing");
    }
    if (attachments.normalGBuffer) {
        if (m_hdrPass->normalTargets().empty() || 
            m_hdrPass->normalTargets().front().image == VK_NULL_HANDLE || 
            m_hdrPass->normalTargets().front().view == VK_NULL_HANDLE) {
            failures.push_back("post normal consumers enabled but normal G-buffer target missing");
        }
        requireFrameSize(m_hdrPass->normalTargets().size(), "m_normalTargets");
    }
    if (attachments.velocityBuffer) {
        if (m_hdrPass->velocityTargets().empty() ||
            m_hdrPass->velocityTargets().front().image == VK_NULL_HANDLE ||
            m_hdrPass->velocityTargets().front().view == VK_NULL_HANDLE) {
            failures.push_back("motion consumers enabled but velocity target missing");
        }
        requireFrameSize(m_hdrPass->velocityTargets().size(), "m_velocityTargets");
    }
    if (separateTemporalExpectedDepth(attachments.temporalDepthHistoryMode)) {
        requireFrameSize(m_hdrPass->expectedPreviousDepthTargets().size(), "m_expectedPreviousDepthTargets");
        for (const auto& target : m_hdrPass->expectedPreviousDepthTargets()) {
            if (!target.image || !target.view) {
                failures.push_back("split temporal expected-depth target missing");
                break;
            }
        }
    }
}

} // namespace mgfx
