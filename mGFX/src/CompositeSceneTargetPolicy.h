#pragma once

#include "mgfx/FrameRenderTypes.h"

namespace mgfx {

// Common value-only admission for the Composite scene snapshot. This does
// not establish native image ownership, generation identity, formats, extent,
// graph names or dispatch readiness; those remain with each consuming owner.
// HZB observes conservative early depth, separately from post surface depth.
// Four-sample refraction requires its distinct completed-opaque interval.
// Post surface depth, normals and velocity still need their own recipes.
[[nodiscard]] inline bool compositeSceneTargetsPresent(
        const FrameSceneTargets& targets, PresentationResourceKey expected,
        const FrameRenderPlan& plan) noexcept {
    const bool singleSample = targets.samples == VK_SAMPLE_COUNT_1_BIT;
    const bool expectedDepthAbsent = targets.expectedPreviousDepth.image == VK_NULL_HANDLE &&
                                     targets.expectedPreviousDepth.view == VK_NULL_HANDLE;
    const bool qualifiedTemporal = temporalDepthHistoryEnabled(targets.temporalDepthHistoryMode);
    const bool temporalTopology = validTemporalDepthHistoryMode(targets.temporalDepthHistoryMode) &&
        (!qualifiedTemporal || (singleSample && plan.writeNormalGBuffer &&
                                plan.writeVelocityBuffer && targets.postReadsDepth)) &&
        (separateTemporalExpectedDepth(targets.temporalDepthHistoryMode)
            ? (targets.expectedPreviousDepth.valid() &&
               targets.expectedPreviousDepth.image != targets.color.image &&
               targets.expectedPreviousDepth.image != targets.depth.image &&
               targets.expectedPreviousDepth.image != targets.normal.image &&
               targets.expectedPreviousDepth.image != targets.velocity.image)
            : expectedDepthAbsent);
    const bool mixed = targets.samples == VK_SAMPLE_COUNT_4_BIT &&
                       targets.translucentSamples == VK_SAMPLE_COUNT_1_BIT;
    const bool translucentTopology = targets.translucentDepth.valid() &&
        (mixed
            ? (targets.depthFormat == VK_FORMAT_D32_SFLOAT &&
               targets.translucentDepth.image != targets.depth.image &&
               targets.translucentDepth.view != targets.depth.view &&
               targets.translucentDepth.image != targets.hzbDepth.image &&
               targets.translucentDepth.view != targets.hzbDepth.view &&
               targets.translucentDepth.image != targets.opaqueDepth.image &&
               targets.translucentDepth.view != targets.opaqueDepth.view &&
               targets.translucentDepth.image != targets.color.image &&
               targets.translucentDepth.image != targets.colorResolve.image &&
               targets.translucentDepth.image != targets.opaqueCopy.image)
            : (targets.translucentSamples == targets.samples &&
               targets.translucentDepth.image == targets.depth.image &&
               targets.translucentDepth.view == targets.depth.view));
    const bool hasHzbDepth = targets.hzbDepth.valid();
    const bool hzbAbsent = targets.hzbDepth.image == VK_NULL_HANDLE &&
                           targets.hzbDepth.view == VK_NULL_HANDLE;
    const auto capture = resolveOpaqueSceneCaptureLayout(targets.opaqueCaptureMode,
        targets.extent.width, targets.extent.height);
    const bool capturePresent = targets.opaqueCopy.valid() && capture.valid() &&
        targets.opaqueCopyExtent.width == capture.width &&
        targets.opaqueCopyExtent.height == capture.height &&
        targets.opaqueCopyMipLevels == capture.mipLevels;
    const bool opticalAbsent = targets.opaqueDepth.image == VK_NULL_HANDLE &&
                               targets.opaqueDepth.view == VK_NULL_HANDLE;
    const bool opticalPresent = targets.opaqueDepth.valid();
    const bool opticalTopology = singleSample
        ? (targets.opaqueDepthEncoding == OpaqueDepthEncoding::Scalar &&
           ((opticalAbsent && !plan.refractionEnabled) ||
            (opticalPresent && targets.opaqueDepth.image == targets.depth.image &&
             targets.opaqueDepth.view == targets.depth.view)))
        : ((opticalAbsent && !plan.refractionEnabled &&
            targets.opaqueDepthEncoding == OpaqueDepthEncoding::Scalar) ||
           (opticalPresent && targets.opaqueDepthEncoding == OpaqueDepthEncoding::SampleInterval &&
            targets.depthFormat == VK_FORMAT_D32_SFLOAT &&
            targets.opaqueDepth.image != targets.depth.image &&
            targets.opaqueDepth.view != targets.depth.view &&
            targets.opaqueDepth.image != targets.hzbDepth.image &&
            targets.opaqueDepth.view != targets.hzbDepth.view &&
            targets.opaqueDepth.image != targets.opaqueCopy.image &&
            targets.opaqueDepth.view != targets.opaqueCopy.view &&
            targets.opaqueDepth.image != targets.color.image &&
            targets.opaqueDepth.view != targets.color.view &&
            targets.opaqueDepth.image != targets.colorResolve.image &&
            targets.opaqueDepth.view != targets.colorResolve.view));
    const bool hzbTopology = singleSample
        ? (hzbAbsent || (hasHzbDepth && targets.hzbDepth.image == targets.depth.image &&
                           targets.hzbDepth.view == targets.depth.view))
        : (hzbAbsent || (hasHzbDepth && targets.depthFormat == VK_FORMAT_D32_SFLOAT &&
                           targets.hzbDepth.image != targets.depth.image &&
                           targets.hzbDepth.view != targets.depth.view));
    return temporalTopology && translucentTopology && hzbTopology && opticalTopology && (!plan.hasGenericCullingDraws || hasHzbDepth) &&
           targets.key.frameSlot == expected.frameSlot &&
           targets.key.viewSlot == expected.viewSlot &&
           ((targets.samples == VK_SAMPLE_COUNT_1_BIT &&
             targets.colorResolve.image == VK_NULL_HANDLE &&
             targets.colorResolve.view == VK_NULL_HANDLE) ||
            (targets.samples == VK_SAMPLE_COUNT_4_BIT &&
             targets.colorResolve.valid() && targets.color.valid() &&
             targets.color.image != targets.colorResolve.image &&
             targets.color.view != targets.colorResolve.view &&
             !plan.writeNormalGBuffer && !plan.writeVelocityBuffer &&
             !plan.postNeedsDepth &&
             !targets.postReadsDepth)) &&
           targets.color.valid() && targets.depth.valid() &&
           (!plan.refractionEnabled || (capturePresent && opticalPresent)) &&
           (!plan.writeVelocityBuffer || plan.writeNormalGBuffer) &&
           (!plan.writeNormalGBuffer || targets.normal.valid()) &&
           (!plan.writeVelocityBuffer || targets.velocity.valid());
}

} // namespace mgfx
