// A direct eye has one raster scope. All borrowed views are admitted before
// graph declaration; native acquisition/release and final layouts stay outside.
#include "ScenePass.h"
#include "MeshPass.h"
#include "SkyPass.h"
#include "TextPass.h"
#include "vk/RenderGraph.h"
#include "mgfx/pbr/CullUniformPacker.h"

#include <stdexcept>

namespace mgfx {
namespace {
bool empty(FrameImageTarget target) noexcept {
    return target.image == VK_NULL_HANDLE && target.view == VK_NULL_HANDLE;
}
}

void ScenePass::validateDirectViewFamily(
        const vk::FrameContext& fc,
        std::span<const FrameViewContext> views, const FrameRenderPlan& plan,
        const TextPass* text, std::span<const Drawable::Item> items,
        const FrameDrawIndex& drawIndex) const {
    const RasterPipelineAttachments scope{
        m_colorFormat, m_depthFormat, m_samples, m_fragmentDensityMap, m_viewMask};
    const bool multiviewStereo = m_viewMask == 0x3u;
    if (!m_directOutput || temporalDepthHistoryEnabled(m_temporalDepthHistoryMode) ||
        !m_skyPass || views.empty() ||
        views.size() > PresentationResourceKey::kMaxViews || fc.frameIndex >= m_framesInFlight ||
        (multiviewStereo && views.size() != 2u) ||
        plan.hasGenericCullingDraws || plan.writeNormalGBuffer || plan.refractionEnabled ||
        plan.proceduralPayload.descriptorSet != VK_NULL_HANDLE ||
        plan.environmentVolumePayload.descriptorSet != VK_NULL_HANDLE ||
        m_meshPass->pipelineAttachments() != scope || !m_meshPass->directOutput() ||
        m_skyPass->config().fragmentDensityMap != m_fragmentDensityMap ||
        m_skyPass->config().viewMask != m_viewMask ||
        (text && text->pipelineAttachments() != scope)) {
        throw std::invalid_argument("ScenePass: incomplete direct family/recipe");
    }
    // Buckets contain indices into one borrowed frame, not arbitrary items of
    // the same length, and guide buckets require an admitted guide pipeline.
    validateSceneDrawSubmission(items, drawIndex, &plan);
    const bool msaa = m_samples != VK_SAMPLE_COUNT_1_BIT;
    for (std::size_t i = 0; i < views.size(); ++i) {
        const auto& view = views[i];
        const auto& targets = view.sceneTargets;
        const VkImageView expectedOutputView =
            multiviewStereo ? view.stereoArrayTargetImageView : view.targetImageView;
        if (!view.names || view.names->nameTarget.empty() || view.names->nameDepth.empty() ||
            view.names->nameDirectColor.empty() || view.names->nameDirectScene.empty() ||
            (m_fragmentDensityMap && view.names->nameDensityMap.empty()) ||
            view.viewSet == VK_NULL_HANDLE || view.viewCount != views.size() || view.eyeIndex != i ||
            view.resourceViewSlot >= PresentationResourceKey::kMaxViews ||
            (!view.useXR && views.size() != 1) || view.useXR != views[0].useXR ||
            (multiviewStereo && (!view.useXR || expectedOutputView == VK_NULL_HANDLE ||
                                 view.offset.x != 0 || view.offset.y != 0)) ||
            view.targetImage == VK_NULL_HANDLE || view.targetImageView == VK_NULL_HANDLE ||
            !matchesSceneTargetGeneration(
                targets, {fc.frameIndex, view.resourceViewSlot}, view.extent, view.offset) ||
            (targets.densityMap.image == VK_NULL_HANDLE) !=
                (targets.densityMap.view == VK_NULL_HANDLE) ||
            (view.densityMap.image == VK_NULL_HANDLE) !=
                (view.densityMap.view == VK_NULL_HANDLE) ||
            targets.densityMap.valid() != m_fragmentDensityMap ||
            view.densityMap.image != targets.densityMap.image ||
            view.densityMap.view != targets.densityMap.view ||
            (m_fragmentDensityMap && !view.useXR) ||
            targets.postReadsDepth || targets.temporalDepthHistoryMode != TemporalDepthHistoryMode::Disabled ||
            !empty(targets.expectedPreviousDepth) || !empty(targets.normal) || !empty(targets.velocity) || !empty(targets.opaqueCopy) ||
            targets.color.image == targets.depth.image || targets.color.view == targets.depth.view ||
            view.targetImage == targets.depth.image || expectedOutputView == targets.depth.view ||
            (m_fragmentDensityMap &&
             (targets.densityMap.image == targets.color.image ||
              targets.densityMap.view == targets.color.view ||
              targets.densityMap.image == targets.depth.image ||
              targets.densityMap.view == targets.depth.view ||
              targets.densityMap.image == view.targetImage ||
              targets.densityMap.view == expectedOutputView ||
              targets.densityMap.view == view.targetImageView)) ||
            view.names->nameTarget == view.names->nameDepth ||
            view.names->nameTarget == view.names->nameDirectColor ||
            view.names->nameDepth == view.names->nameDirectColor ||
            (m_fragmentDensityMap &&
             (view.names->nameDensityMap == view.names->nameTarget ||
              view.names->nameDensityMap == view.names->nameDepth ||
              view.names->nameDensityMap == view.names->nameDirectColor))) {
            throw std::invalid_argument("ScenePass: incompatible direct view snapshot");
        }
        if (msaa ? (!targets.colorResolve.valid() ||
                    targets.colorResolve.image != view.targetImage || targets.colorResolve.view != expectedOutputView ||
                    targets.color.image == view.targetImage || targets.color.view == expectedOutputView)
                 : (!empty(targets.colorResolve) || targets.color.image != view.targetImage ||
                    targets.color.view != expectedOutputView)) {
            throw std::invalid_argument("ScenePass: incompatible direct resolve target");
        }
        if (multiviewStereo && i > 0) {
            const auto& primary = views[0];
            if (view.resourceViewSlot == primary.resourceViewSlot ||
                view.names->nameDirectScene == primary.names->nameDirectScene ||
                view.targetImage != primary.targetImage ||
                view.stereoArrayTargetImageView != primary.stereoArrayTargetImageView ||
                view.extent.width != primary.extent.width ||
                view.extent.height != primary.extent.height ||
                targets.color.image != primary.sceneTargets.color.image ||
                targets.color.view != primary.sceneTargets.color.view ||
                targets.depth.image != primary.sceneTargets.depth.image ||
                targets.depth.view != primary.sceneTargets.depth.view ||
                targets.colorResolve.image != primary.sceneTargets.colorResolve.image ||
                targets.colorResolve.view != primary.sceneTargets.colorResolve.view ||
                (m_fragmentDensityMap &&
                 (targets.densityMap.image != primary.sceneTargets.densityMap.image ||
                  targets.densityMap.view != primary.sceneTargets.densityMap.view))) {
                throw std::invalid_argument("ScenePass: incompatible multiview stereo targets");
            }
            continue;
        }
        for (std::size_t j = 0; j < i; ++j) {
            const auto& prior = views[j];
            if (view.resourceViewSlot == prior.resourceViewSlot ||
                view.names->nameDirectScene == prior.names->nameDirectScene) {
                throw std::invalid_argument("ScenePass: duplicate direct resource view");
            }
            // No independent eye may alias another eye's output or app-owned
            // attachment, even under a different logical graph name/view handle.
            const FrameImageTarget current[]{targets.color, targets.depth,
                {view.targetImage, view.targetImageView}, targets.densityMap};
            const FrameImageTarget previous[]{prior.sceneTargets.color, prior.sceneTargets.depth,
                {prior.targetImage, prior.targetImageView}, prior.sceneTargets.densityMap};
            const std::size_t targetCount = m_fragmentDensityMap ? 4u : 3u;
            for (std::size_t aIdx = 0; aIdx < targetCount; ++aIdx) {
                for (std::size_t bIdx = 0; bIdx < targetCount; ++bIdx) {
                    const auto a = current[aIdx];
                    const auto b = previous[bIdx];
                    if (a.image == b.image || a.view == b.view)
                        throw std::invalid_argument("ScenePass: aliased direct eye attachments");
                }
            }
            const std::string* names[]{
                &view.names->nameDirectColor, &view.names->nameDepth,
                &view.names->nameTarget, &view.names->nameDensityMap};
            const std::string* priorNames[]{
                &prior.names->nameDirectColor, &prior.names->nameDepth,
                &prior.names->nameTarget, &prior.names->nameDensityMap};
            for (std::size_t aIdx = 0; aIdx < targetCount; ++aIdx) {
                for (std::size_t bIdx = 0; bIdx < targetCount; ++bIdx) {
                    if (*names[aIdx] == *priorNames[bIdx])
                        throw std::invalid_argument("ScenePass: aliased direct graph names");
                }
            }
        }
    }
}

void ScenePass::registerDirectFamily(
        vk::RenderGraph& graph, const vk::FrameContext& fc,
        std::span<const FrameViewContext> views, const FrameRenderPlan& plan,
        const TextPass* text, std::span<const Drawable::Item> items,
        const FrameDrawIndex& drawIndex, std::uint32_t* guideRecordedViewMask) {
    validateDirectViewFamily(fc, views, plan, text, items, drawIndex);
    const bool msaa = m_samples != VK_SAMPLE_COUNT_1_BIT;
    if (m_viewMask == 0x3u) {
        const auto& view0 = views[0];
        const auto& view1 = views[1];
        const auto& targets = view0.sceneTargets;
        graph.registerImage(view0.names->nameTarget, view0.targetImage, VK_IMAGE_ASPECT_COLOR_BIT,
            {VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0, VK_IMAGE_ASPECT_COLOR_BIT});
        if (msaa) graph.registerImage(view0.names->nameDirectColor, targets.color.image, VK_IMAGE_ASPECT_COLOR_BIT,
            {VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0, VK_IMAGE_ASPECT_COLOR_BIT});
        graph.registerImage(view0.names->nameDepth, targets.depth.image, VK_IMAGE_ASPECT_DEPTH_BIT,
            {VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0, VK_IMAGE_ASPECT_DEPTH_BIT});
        if (m_fragmentDensityMap) {
            graph.registerImage(
                view0.names->nameDensityMap, targets.densityMap.image, VK_IMAGE_ASPECT_COLOR_BIT,
                {VK_IMAGE_LAYOUT_FRAGMENT_DENSITY_MAP_OPTIMAL_EXT,
                 VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0, VK_IMAGE_ASPECT_COLOR_BIT});
        }
        auto pass = graph.addPass(view0.names->nameDirectScene);
        pass.write(view0.names->nameTarget, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                   VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT |
                       (msaa ? 0 : VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT),
                   VK_IMAGE_ASPECT_COLOR_BIT);
        if (msaa) pass.write(view0.names->nameDirectColor, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
        pass.write(view0.names->nameDepth, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
            VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
            VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
            VK_IMAGE_ASPECT_DEPTH_BIT);
        if (m_fragmentDensityMap) {
            pass.read(view0.names->nameDensityMap,
                      VK_IMAGE_LAYOUT_FRAGMENT_DENSITY_MAP_OPTIMAL_EXT,
                      VK_PIPELINE_STAGE_2_FRAGMENT_DENSITY_PROCESS_BIT_EXT,
                      VK_ACCESS_2_FRAGMENT_DENSITY_MAP_READ_BIT_EXT,
                      VK_IMAGE_ASPECT_COLOR_BIT);
        }
        const auto* frameView0 = &view0;
        const auto* frameView1 = &view1;
        const auto* framePlan = &plan;
        const auto* frameIndex = &drawIndex;
        pass.execute([this, frameView0, frameView1, framePlan, frameIndex, text, items, msaa, guideRecordedViewMask, slot = fc.frameIndex](VkCommandBuffer cmd) {
            const auto& v0 = *frameView0;
            const auto& v1 = *frameView1;
            VkRenderingAttachmentInfo color{};
            color.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            color.imageView = v0.sceneTargets.color.view;
            color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            color.storeOp = msaa ? VK_ATTACHMENT_STORE_OP_DONT_CARE : VK_ATTACHMENT_STORE_OP_STORE;
            if (msaa) {
                color.resolveMode = VK_RESOLVE_MODE_AVERAGE_BIT;
                color.resolveImageView = v0.sceneTargets.colorResolve.view;
                color.resolveImageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            }
            VkRenderingAttachmentInfo depth{};
            depth.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            depth.imageView = v0.sceneTargets.depth.view;
            depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
            depth.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            depth.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
            depth.clearValue.depthStencil = {1.0f, 0};
            VkRenderingFragmentDensityMapAttachmentInfoEXT densityAttachment{};
            densityAttachment.sType =
                VK_STRUCTURE_TYPE_RENDERING_FRAGMENT_DENSITY_MAP_ATTACHMENT_INFO_EXT;
            densityAttachment.imageView = v0.sceneTargets.densityMap.view;
            densityAttachment.imageLayout = VK_IMAGE_LAYOUT_FRAGMENT_DENSITY_MAP_OPTIMAL_EXT;
            VkRenderingInfo rendering{};
            rendering.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
            if (v0.sceneTargets.densityMap.valid()) {
                rendering.pNext = &densityAttachment;
            }
            rendering.renderArea.extent = v0.extent;
            rendering.layerCount = 1;
            rendering.viewMask = 0x3u;
            rendering.colorAttachmentCount = 1;
            rendering.pColorAttachments = &color;
            rendering.pDepthAttachment = &depth;
            math::vec4 planes0[pbr::kNumFrustumClipPlanes]{};
            math::vec4 planes1[pbr::kNumFrustumClipPlanes]{};
            if (!v0.frustumPlanesValid) pbr::extractFrustumClipPlanes(v0.viewProj, planes0);
            if (!v1.frustumPlanesValid) pbr::extractFrustumClipPlanes(v1.viewProj, planes1);
            const auto* frustum0 = v0.frustumPlanesValid ? v0.frustumPlanes : planes0;
            const auto* frustum1 = v1.frustumPlanesValid ? v1.frustumPlanes : planes1;
            vkCmdBeginRendering(cmd, &rendering);
            vk::Pipeline::setViewportAndScissor(cmd, v0.extent, v0.offset);
            recordFusedSceneScope(cmd, v0, items, *frameIndex, *framePlan, v0.extent, v0.offset,
                                  framePlan->translucentEnabled, false, frustum0, VK_NULL_HANDLE, 0,
                                  OpaqueDrawPhase::Early, false, guideRecordedViewMask, frustum1);
            if (text && text->hasGlyphs(slot))
                text->recordMultiviewStereoCommands(cmd, slot, v0.extent, v0.offset, v1.extent, v1.offset);
            vkCmdEndRendering(cmd);
        }).build();
        return;
    }

    // Admission is complete. CLEAR/DONT_CARE attachments need no previous
    // contents when their retired frame slot is reused; output is fully defined.
    for (const auto& view : views) {
        const auto& targets = view.sceneTargets;
        graph.registerImage(view.names->nameTarget, view.targetImage, VK_IMAGE_ASPECT_COLOR_BIT,
            {VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0, VK_IMAGE_ASPECT_COLOR_BIT});
        if (msaa) graph.registerImage(view.names->nameDirectColor, targets.color.image, VK_IMAGE_ASPECT_COLOR_BIT,
            {VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0, VK_IMAGE_ASPECT_COLOR_BIT});
        graph.registerImage(view.names->nameDepth, targets.depth.image, VK_IMAGE_ASPECT_DEPTH_BIT,
            {VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0, VK_IMAGE_ASPECT_DEPTH_BIT});
        if (m_fragmentDensityMap) {
            graph.registerImage(
                view.names->nameDensityMap, targets.densityMap.image, VK_IMAGE_ASPECT_COLOR_BIT,
                {VK_IMAGE_LAYOUT_FRAGMENT_DENSITY_MAP_OPTIMAL_EXT,
                 VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0, VK_IMAGE_ASPECT_COLOR_BIT});
        }
        auto pass = graph.addPass(view.names->nameDirectScene);
        pass.write(view.names->nameTarget, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                   VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT |
                       (msaa ? 0 : VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT),
                   VK_IMAGE_ASPECT_COLOR_BIT);
        if (msaa) pass.write(view.names->nameDirectColor, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
        pass.write(view.names->nameDepth, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
            VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
            VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
            VK_IMAGE_ASPECT_DEPTH_BIT);
        if (m_fragmentDensityMap) {
            pass.read(view.names->nameDensityMap,
                      VK_IMAGE_LAYOUT_FRAGMENT_DENSITY_MAP_OPTIMAL_EXT,
                      VK_PIPELINE_STAGE_2_FRAGMENT_DENSITY_PROCESS_BIT_EXT,
                      VK_ACCESS_2_FRAGMENT_DENSITY_MAP_READ_BIT_EXT,
                      VK_IMAGE_ASPECT_COLOR_BIT);
        }
        const auto* frameView = &view;
        const auto* framePlan = &plan;
        const auto* frameIndex = &drawIndex;
        pass.execute([this, frameView, framePlan, frameIndex, text, items, msaa, guideRecordedViewMask, slot = fc.frameIndex](VkCommandBuffer cmd) {
            const auto& v = *frameView;
            VkRenderingAttachmentInfo color{};
            color.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            color.imageView = v.sceneTargets.color.view;
            color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            color.storeOp = msaa ? VK_ATTACHMENT_STORE_OP_DONT_CARE : VK_ATTACHMENT_STORE_OP_STORE;
            if (msaa) {
                color.resolveMode = VK_RESOLVE_MODE_AVERAGE_BIT;
                color.resolveImageView = v.sceneTargets.colorResolve.view;
                color.resolveImageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            }
            VkRenderingAttachmentInfo depth{};
            depth.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            depth.imageView = v.sceneTargets.depth.view;
            depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
            depth.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            depth.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
            depth.clearValue.depthStencil = {1.0f, 0};
            VkRenderingFragmentDensityMapAttachmentInfoEXT densityAttachment{};
            densityAttachment.sType =
                VK_STRUCTURE_TYPE_RENDERING_FRAGMENT_DENSITY_MAP_ATTACHMENT_INFO_EXT;
            densityAttachment.imageView = v.sceneTargets.densityMap.view;
            densityAttachment.imageLayout = VK_IMAGE_LAYOUT_FRAGMENT_DENSITY_MAP_OPTIMAL_EXT;
            VkRenderingInfo rendering{};
            rendering.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
            if (v.sceneTargets.densityMap.valid()) {
                rendering.pNext = &densityAttachment;
            }
            rendering.renderArea.extent = v.extent;
            rendering.layerCount = 1;
            rendering.colorAttachmentCount = 1;
            rendering.pColorAttachments = &color;
            rendering.pDepthAttachment = &depth;
            math::vec4 planes[pbr::kNumFrustumClipPlanes]{};
            if (!v.frustumPlanesValid) pbr::extractFrustumClipPlanes(v.viewProj, planes);
            const auto* frustum = v.frustumPlanesValid ? v.frustumPlanes : planes;
            vkCmdBeginRendering(cmd, &rendering);
            // Every admitted stage uses this eye's exact rectangle and dynamic
            // viewport/scissor pipelines. Establish it even for sky-only work;
            // stage pipeline changes need no duplicate rectangle commands.
            vk::Pipeline::setViewportAndScissor(cmd, v.extent, v.offset);
            // SkyPass shares MeshPass::sharedPipelineLayout() (set 0 + set 1 +
            // 112B push constants), so a single DrawBindingState survives across
            // Opaque -> Sky -> Translucent inside this eye's rendering scope.
            recordFusedSceneScope(cmd, v, items, *frameIndex, *framePlan, v.extent, v.offset,
                                  framePlan->translucentEnabled, false, frustum, VK_NULL_HANDLE, 0,
                                  OpaqueDrawPhase::Early, false, guideRecordedViewMask);
            if (text && text->hasGlyphs(slot))
                text->recordCommands(cmd, slot, v.extent, v.offset, true, v.eyeIndex, !v.useXR);
            vkCmdEndRendering(cmd);
        }).build();
    }
}

} // namespace mgfx
