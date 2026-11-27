#include "mgfx/TransferAcquireBarrier.h"
#include "mgfx/FrameOrchestrator.h"
#include "MeshPass.h"
#include "ScenePass.h"
#include "PostProcessPipeline.h"
#include "HDRPass.h"
#include "BloomPass.h"
#include "PostProcessPass.h"
#include "ShadowPass.h"
#include "TextPass.h"
#include "vk/RenderGraph.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/XRSwapchain.h"
#include "IBLPass.h"

#include <array>
#include <stdexcept>

namespace mgfx {

void FrameViewNames::init(const std::string& prefix) {
    passPrefix = prefix;
    nameHDRTarget = prefix + "HDRTarget";
    nameHDRRaster = prefix + "HDRRaster";
    nameDepth = prefix + "Depth";
    nameHZBDepth = prefix + "HZBDepth";
    nameTranslucentDepth = prefix + "TranslucentDepth";
    nameOpaqueCopy = prefix + "OpaqueCopy";
    nameOpaqueDepth = prefix + "OpaqueDepth";
    nameOpaqueDepthInterval = prefix + "OpaqueDepthInterval";
    nameNormal = prefix + "Normal";
    nameVelocity = prefix + "Velocity";
    nameExpectedPreviousDepth = prefix + "ExpectedPreviousDepth";
    nameCulling = prefix + "Culling";
    nameVisibilityHistory = prefix + "VisibilityHistory";
    nameEarlyIndirect = prefix + "EarlyIndirect";
    nameLateIndirect = prefix + "LateIndirect";
    nameOpaqueScene = prefix + "OpaqueScene";
    nameTranslucentScene = prefix + "TranslucentScene";
    nameTextOverlay = prefix + "TextOverlay";
    nameTarget = prefix + "Target";
    nameFinalTransition = prefix + "FinalTransition";
    nameDirectColor = prefix + "DirectColor";
    nameDirectScene = prefix + "DirectScene";
    nameDensityMap = prefix + "DensityMap";
    nameTAA = prefix + "TAA";
    nameTAATarget = prefix + "TAATarget";
    nameTAAHistory = {prefix + "TAAHistory0", prefix + "TAAHistory1"};
    nameTAADepthHistory = {prefix + "TAADepthHistory0", prefix + "TAADepthHistory1"};
    nameBloom = prefix + "Bloom";
    nameBloomTarget = prefix + "BloomTarget";
    nameAutoExposure = prefix + "AutoExposure";
    namePostProcess = prefix + "PostProcess";
    namePostComposition = prefix + "PostComposition";
    namePostComposedTarget = prefix + "PostComposedTarget";
    nameLightCull = prefix + "LightCull";
    nameClusterGrid = prefix + "ClusterGrid";
    nameClusterIndices = prefix + "ClusterIndices";
    nameClusterLightGrid = prefix + "ClusterLightGrid";
    nameClusterLightIndices = prefix + "ClusterLightIndices";
    nameEarlyCull = prefix + "EarlyCull";
    nameEarlyOpaqueScene = prefix + "EarlyOpaqueScene";
    nameOpaqueSceneCopy = prefix + "OpaqueSceneCopy";
    nameProceduralWorld = prefix + "ProceduralWorldPass";
    nameMistVolume = prefix + "MistVolume";
    nameEnvironmentVolume = prefix + "EnvironmentVolume";
    nameHZBPyramid = prefix + "HZBPyramid";
    nameHZBBuild = prefix + "HZBBuild";
    nameVRSGenerate = prefix + "VRSGenerate";
    nameSSCS = prefix + "SSCS";
    nameVolumetricFog = prefix + "VolumetricFog";
    nameVolumetricFogAccum = prefix + "VolumetricFogAccum";
    nameFogViewUniform = prefix + "FogViewUniform";
    nameLateCull = prefix + "LateCull";
    nameLateOpaqueScene = prefix + "LateOpaqueScene";
    nameReflectionHdr = prefix + "ReflectionHDR";
}

FrameViewNameSet::FrameViewNameSet() {
    m_mono.init("");
    m_left.init("Left_");
    m_right.init("Right_");
    m_sbsLeft = m_left;
    m_sbsRight = m_right;
    // Desktop stereo shares one native target; the scene resources are per eye.
    m_sbsLeft.nameTarget = m_sbsRight.nameTarget = "DesktopStereoTarget";
    m_xrSharedLeft = m_left;
    m_xrSharedRight = m_right;
    // Stereo-array OpenXR swapchains share one 2D_ARRAY VkImage across eye layers.
    m_xrSharedLeft.nameTarget = m_xrSharedRight.nameTarget = "XRStereoTarget";
}

const FrameViewNames& FrameViewNameSet::get(
        std::uint32_t viewSlot, std::uint32_t viewCount, bool useXR, bool sharedTarget) const {
    if (viewCount == 0 || viewCount > PresentationResourceKey::kMaxViews ||
        viewSlot >= viewCount) {
        throw std::out_of_range("FrameViewNameSet: view family exceeds presentation capacity");
    }
    if (viewCount == 1) return m_mono;
    if (!useXR) return viewSlot == 0 ? m_sbsLeft : m_sbsRight;
    if (sharedTarget) return viewSlot == 0 ? m_xrSharedLeft : m_xrSharedRight;
    return viewSlot == 0 ? m_left : m_right;
}

FrameOrchestrator::FrameOrchestrator(Dependencies dependencies)
    : m_dependencies(dependencies), m_graph(dependencies.graph) {
    if (!m_dependencies.context || !m_graph || !m_dependencies.transferAcquires ||
        !m_dependencies.frameLoop ||
        !m_dependencies.environmentIblPlan || !m_dependencies.meshPass ||
        !m_dependencies.materials || !m_dependencies.scenePass) {
        throw std::invalid_argument(
            "FrameOrchestrator requires explicit frame-scheduling dependencies");
    }
    const bool direct = m_dependencies.presentationPath == PresentationPath::DirectForward;
    if ((m_dependencies.presentationPath != PresentationPath::HdrComposite && !direct) ||
        (direct ? m_dependencies.postPipeline != nullptr : m_dependencies.postPipeline == nullptr) ||
        m_dependencies.meshPass->directOutput() != direct ||
        m_dependencies.scenePass->directOutput() != direct ||
        m_dependencies.scenePass->pipelineAttachments() != m_dependencies.meshPass->pipelineAttachments() ||
        m_dependencies.scenePass->translucentPipelineAttachments() !=
            m_dependencies.meshPass->translucentPipelineAttachments() ||
        (direct && m_dependencies.textPass &&
         m_dependencies.textPass->pipelineAttachments() != m_dependencies.meshPass->pipelineAttachments())) {
        throw std::invalid_argument(
            "FrameOrchestrator: dependencies disagree with accepted presentation path");
    }
    const auto capacity = m_dependencies.transferAcquires->capacity();
    m_transferFrames.resize(m_dependencies.frameLoop->framesInFlight());
    for (auto& frame : m_transferFrames) {
        frame.images.reserve(capacity.images);
        frame.buffers.reserve(capacity.buffers);
    }
    m_imageAcquireBarriers.reserve(capacity.images);
    m_bufferAcquireBarriers.reserve(capacity.buffers);
}

const FrameViewNames& FrameOrchestrator::getViewNames(
        uint32_t viewSlot, uint32_t viewCount, bool useXR, bool sharedTarget) const {
    return m_viewNames.get(viewSlot, viewCount, useXR, sharedTarget);
}

void FrameOrchestrator::recordGlobalPasses(const vk::FrameContext& fc, const pbr::Atmosphere& /*activeAtmosphere*/) {
    // Acquire scene-adoption uploads released by AsyncUploader. Explicit
    // graphics imports have their own preceding phase and distinct resources.
    // Drain both resource kinds atomically so
    // one upload batch becomes one coherent frame-boundary transaction.
    auto& transferFrame = m_transferFrames.at(fc.frameIndex);
    if (transferFrame.quarantined) {
        throw std::logic_error("Transfer acquire slot has an uncertain submission");
    }
    // The selected slot's fence has completed. Other slots retain their owners.
    transferFrame.images.clear();
    transferFrame.buffers.clear();
    if (m_dependencies.transferAcquires->drain(transferFrame.images, transferFrame.buffers)) {
        // Register before any subsequent graph/binding/eye operation can fail.
        // Callback rejection itself must also return the lease intact.
        bool registered = false;
        try {
            registered = m_dependencies.frameLoop->enqueueSubmitCommit({
                .handler = &resolveTransferAcquires,
                .context = this,
                .payload = fc.frameIndex,
            });
        } catch (...) {
            m_dependencies.transferAcquires->resolve(false, transferFrame.images,
                                                     transferFrame.buffers);
            throw;
        }
        if (!registered) {
            m_dependencies.transferAcquires->resolve(false, transferFrame.images,
                                                     transferFrame.buffers);
            throw std::runtime_error("Transfer acquire exceeded FrameLoop submit commit budget");
        }
    }

    m_imageAcquireBarriers.clear();
    m_bufferAcquireBarriers.clear();

    const auto& families = m_dependencies.context->device().queueFamilies();
    if (families.transfer != families.graphics) {
        for (const auto& acquire : transferFrame.images) {
            const auto& image = acquire.image;

            VkImageMemoryBarrier2 barrier{};
            barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            barrier.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
            barrier.srcAccessMask = VK_ACCESS_2_NONE;
            barrier.dstStageMask = acquire.dstStageMask;
            barrier.dstAccessMask = acquire.dstAccessMask;
            barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            barrier.srcQueueFamilyIndex = families.transfer;
            barrier.dstQueueFamilyIndex = families.graphics;
            barrier.image = image->handle();
            barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            barrier.subresourceRange.baseMipLevel = 0;
            barrier.subresourceRange.levelCount = image->mipLevels();
            barrier.subresourceRange.baseArrayLayer = image->baseArrayLayer();
            barrier.subresourceRange.layerCount = image->arrayLayers();
            // Queue-family acquire operations have no source access scope on
            // this queue; the matching release lives in AsyncUploader. The
            // destination scope is the first real consumer of adopted textures.
            m_imageAcquireBarriers.push_back(barrier);
        }

        for (const auto& acquire : transferFrame.buffers) {

            m_bufferAcquireBarriers.push_back(
                bufferAcquireBarrier(acquire, families.transfer, families.graphics));
        }
    }

    if (!m_imageAcquireBarriers.empty() || !m_bufferAcquireBarriers.empty()) {
        m_graph->addPass("AsyncAcquire")
            .execute([this](VkCommandBuffer cmd) {
                // One synchronization2 dependency covers the drained upload
                // batch, but each resource keeps its narrow first-consumer stage.
                // This is both easier to audit and avoids an unnecessary global
                // ALL_GRAPHICS destination dependency.
                VkDependencyInfo dependency{};
                dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
                dependency.bufferMemoryBarrierCount =
                    static_cast<std::uint32_t>(m_bufferAcquireBarriers.size());
                dependency.pBufferMemoryBarriers = m_bufferAcquireBarriers.data();
                dependency.imageMemoryBarrierCount =
                    static_cast<std::uint32_t>(m_imageAcquireBarriers.size());
                dependency.pImageMemoryBarriers = m_imageAcquireBarriers.data();
                vkCmdPipelineBarrier2(cmd, &dependency);
            })
            .build();
    }

    // Disabled tiers retain an IBL stub for valid descriptors, but have no
    // bake work. Do not insert an otherwise empty graph node every frame.
    if (m_dependencies.iblPass && m_dependencies.environmentIblPlan->tickBake) {
        const auto resources = m_dependencies.iblPass->registerResources(*m_graph);
        m_dependencies.iblPass->registerUploadPass(*m_graph, resources);
    }
}

void FrameOrchestrator::resolveTransferAcquires(
        void* context, std::uint64_t frameSlot, bool submitted) noexcept {
    auto& owner = *static_cast<FrameOrchestrator*>(context);
    auto& frame = owner.m_transferFrames[frameSlot];
    if (!submitted && owner.m_dependencies.frameLoop->queueSubmissionAttempted()) {
        // Queue acceptance is unknown. Keep the owners and their capacity
        // charge in place until checked teardown or device-lost destruction.
        frame.quarantined = true;
        return;
    }
    owner.m_dependencies.transferAcquires->resolve(submitted, frame.images, frame.buffers);
}
    
// Shadows are frame-global work. Engine calls this exactly once after the frame
// draw index is frozen and before per-view pass registration begins. Keeping
// that ownership outside recordEyePasses prevents stereo view identity from
// becoming an accidental once-per-frame scheduling primitive.
void FrameOrchestrator::recordShadowPasses(const vk::FrameContext& fc, const FrameRenderPlan& plan, VkDescriptorSet viewSet, std::span<const Drawable::Item> drawItems, const FrameDrawIndex& drawIndex) {
    // Shadow resources are registered before ShadowPass receives the frame;
    // validate the borrowed storage before that graph mutation.
    if (!drawIndex.referencesItems(drawItems)) {
        throw std::invalid_argument("FrameOrchestrator: draw index and frame items differ");
    }
    auto* shadowPass = m_dependencies.shadowPass;
    // Prepare owned image layouts even when raster is unnecessary: mesh view
    // descriptors still reference those images, including on first empty use.
    // The same effective plan decision controls raster and mesh sampling.
    if (shadowPass) {
        shadowPass->registerResources(*m_graph, fc.frameIndex);

        // ShadowPass owns raster target/pipeline selection; MeshPass owns the
        // mesh ABI and command-state replay. Crossing that boundary once per
        // preclassified bucket retains one local binding cache for that bucket.
        // No owning callback is copied into every cascade/atlas closure.
        const ShadowPass::DrawBucketSource shadowDrawSource{
            .meshPass = m_dependencies.meshPass,
            .materials = m_dependencies.materials,
            .items = drawItems,
        };
        shadowPass->registerPasses(*m_graph, fc, viewSet, drawIndex,
                                   plan.shadowsEnabled,
                                   shadowDrawSource);
    }
}

FrameOrchestrator::FogVolumeObservation FrameOrchestrator::recordEyePasses(const vk::FrameContext& fc,
                                        const FrameViewContext& view,
                                        const FrameRenderPlan& plan,
                                        std::span<const Drawable::Item> drawItems,
                                        const FrameDrawIndex& drawIndex) {
    if (m_dependencies.presentationPath != PresentationPath::HdrComposite) {
        throw std::logic_error("Direct scheduler cannot record composite eye passes");
    }
    auto* scenePass = m_dependencies.scenePass;
    auto* postPipeline = m_dependencies.postPipeline;
    auto* shadowPass = m_dependencies.shadowPass;
    const VkExtent2D sceneExtent = view.sceneTargets.extent;
    // Each eye owns a complete offscreen image. SBS offsets belong only to
    // final composition; drawing half an offscreen image then sampling UV 0..1
    // would stretch its empty half into the displayed eye.
    const auto fogVolume = scenePass->registerPasses(*m_graph, fc, view, plan, shadowPass, postPipeline,
                              drawItems, drawIndex, sceneExtent, VkOffset2D{0, 0});

    if (m_dependencies.declareSceneObservation) {
        m_dependencies.declareSceneObservation(
            m_dependencies.sceneObservationContext, *m_graph, view);
    }
    postPipeline->registerViewPasses(*m_graph, fc, view);
    return fogVolume;
}

void FrameOrchestrator::recordPresentationPasses(const vk::FrameContext& fc,
        std::span<const FrameViewContext> views, const FrameRenderPlan& plan) {
    if (m_dependencies.presentationPath != PresentationPath::HdrComposite) {
        throw std::logic_error("Direct scheduler cannot record composite presentation passes");
    }
    auto* postPipeline = m_dependencies.postPipeline;
    // Admit the bounded family and metering before traversing targets or
    // recording a graph marker. The exposure owner keeps the policy in one place.
    postPipeline->validateExposureGraphFamily(*m_graph, fc, views);
    // Admit every composition generation, native and graph inputs, and settings
    // slot before graph declarations or invalidating prepared-view snapshots.
    postPipeline->validateCompositionGraphFamily(*m_graph, fc, views, plan.writeNormalGBuffer);
    // Admit every target before declaring exposure or either eye. A bad later
    // view must not leave an earlier target registered in the frame graph.
    const vk::ResourceState targetEntryState{
        VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
        0, VK_IMAGE_ASPECT_COLOR_BIT};
    std::array<bool, PresentationResourceKey::kMaxViews> firstTarget{};
    for (std::size_t i = 0; i < views.size(); ++i) {
        const auto& view = views[i];
        if (!view.names || view.names->nameTarget.empty() ||
            view.targetImage == VK_NULL_HANDLE || view.targetImageView == VK_NULL_HANDLE) {
            throw std::invalid_argument("FrameOrchestrator: missing presentation target");
        }
        firstTarget[i] = true;
        for (std::size_t j = 0; j < i; ++j) {
            const bool sameImage = views[j].targetImage == view.targetImage;
            const bool sameName = views[j].names->nameTarget == view.names->nameTarget;
            // The graph tracks images, while rendering binds views. Distinct
            // images cannot share one view; one image may have several views.
            if (sameImage != sameName ||
                (!sameImage && views[j].targetImageView == view.targetImageView) ||
                views[j].useXR != view.useXR) {
                throw std::invalid_argument("FrameOrchestrator: inconsistent family target identity");
            }
            if (sameImage) firstTarget[i] = false;
        }
        if (firstTarget[i]) {
            // A valid family tuple can still conflict with an existing graph
            // binding. Admit it without publishing any presentation work.
            (void)m_graph->validateImageRegistration(
                view.names->nameTarget, view.targetImage,
                VK_IMAGE_ASPECT_COLOR_BIT, targetEntryState);
        }
    }
    // Complete fallible settings/resource preparation before publishing any
    // presentation work. A resource/write failure invalidates the whole family.
    postPipeline->prepareCompositionFamily(fc, views);
    // Lazy intermediates now exist. Admit their pending registrations against
    // the graph and the complete output family before any presentation marker.
    postPipeline->validatePreparedCompositionGraphFamily(*m_graph, fc, views);

    // Mark completion of all per-eye scene and optional temporal passes
    // before declaring the shared auto-exposure reduction pass.
    m_graph->markStageBoundary(
        static_cast<std::uint32_t>(vk::GpuStageMarker::SceneAndViewPostEnd));

    // Validate the bounded family before declaring any native target writes.
    // Exposure reduction belongs to this boundary, never to the last eye's
    // producer callback. Both eyes then consume one completed metering sample.
    postPipeline->registerExposurePasses(*m_graph, fc, views);
    m_graph->markStageBoundary(
        static_cast<std::uint32_t>(vk::GpuStageMarker::ExposureEnd));

    for (std::size_t i = 0; i < views.size(); ++i) {
        const auto& view = views[i];
        if (firstTarget[i]) {
            m_graph->registerImage(view.names->nameTarget, view.targetImage,
                VK_IMAGE_ASPECT_COLOR_BIT, targetEntryState);
        }
    }

    for (const auto& view : views) {
        // [EDUCATIONAL: Fused Presentation Composition + HUD Overlay]
        // Pass `m_dependencies.textPass` directly into `registerComposition` so
        // the fullscreen tonemap/FXAA draw and the instanced glyph HUD draw
        // execute inside a single `vkCmdBeginRendering` scope on `nameTarget`.
        // This avoids registering a separate `TextOverlay` RenderGraph pass and
        // eliminates a full-resolution `VK_ATTACHMENT_LOAD_OP_LOAD` tile reload
        // per eye on mobile TBDR GPUs.
        postPipeline->registerComposition(*m_graph, fc, view, plan.writeNormalGBuffer,
                                          m_dependencies.textPass);
    }

    recordFinalTransitions(views);
    m_graph->markStageBoundary(
        static_cast<std::uint32_t>(vk::GpuStageMarker::CompositionAndHudEnd));
}

void FrameOrchestrator::recordDirectFamily(
        const vk::FrameContext& fc, std::span<const FrameViewContext> views,
        const FrameRenderPlan& plan, std::span<const Drawable::Item> items,
        const FrameDrawIndex& drawIndex, std::uint32_t* guideRecordedViewMask) {
    if (m_dependencies.presentationPath != PresentationPath::DirectForward) {
        throw std::logic_error("Composite scheduler cannot record a direct family");
    }
    m_dependencies.scenePass->registerDirectFamily(
        *m_graph, fc, views, plan, m_dependencies.textPass, items, drawIndex,
        guideRecordedViewMask);
    m_graph->markStageBoundary(
        static_cast<std::uint32_t>(vk::GpuStageMarker::SceneAndViewPostEnd));
    recordFinalTransitions(views);
    m_graph->markStageBoundary(
        static_cast<std::uint32_t>(vk::GpuStageMarker::CompositionAndHudEnd));
}

void FrameOrchestrator::recordFinalTransitions(std::span<const FrameViewContext> views) {
    // Presentation transport is exclusive at the FrameLoop boundary. An XR
    // compositor frame therefore has no hidden desktop mirror image here; that
    // avoids coupling Quest image capabilities to an unrelated WSI feature.
    // Release each physical target after all composition/overlay writes. SBS
    // viewports share a WSI image and require only one final transition.
    for (std::size_t i = 0; i < views.size(); ++i) {
        const auto& view = views[i];
        bool alreadyTransitioned = false;
        for (std::size_t j = 0; j < i; ++j) {
            alreadyTransitioned |= views[j].targetImage == view.targetImage;
        }
        if (alreadyTransitioned) continue;
        const VkImageLayout releaseLayout = view.useXR
            ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL
            : VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        m_graph->addPass(view.names->nameFinalTransition)
            .read(view.names->nameTarget, releaseLayout,
                  VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, 0,
                  VK_IMAGE_ASPECT_COLOR_BIT)
            .execute([](VkCommandBuffer) {}).build();
    }
}

} // namespace mgfx
