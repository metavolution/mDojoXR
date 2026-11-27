#include "CompositeSceneTargetPolicy.h"
#include <cstdint>

using namespace mgfx;

static FrameImageTarget target(std::uintptr_t i) {
    return {reinterpret_cast<VkImage>(i), reinterpret_cast<VkImageView>(i + 16)};
}

int main() {
    FrameSceneTargets targets{};
    FrameRenderPlan plan{};
    targets.color = target(1);
    targets.depth = target(2);
    targets.translucentDepth = targets.depth;
    if (!compositeSceneTargetsPresent(targets, {}, plan)) return 1;
    targets.samples = VK_SAMPLE_COUNT_4_BIT;
    targets.translucentSamples = VK_SAMPLE_COUNT_4_BIT;
    if (compositeSceneTargetsPresent(targets, {}, plan)) return 2;
    targets.colorResolve = target(3);
    if (!compositeSceneTargetsPresent(targets, {}, plan)) return 3;
    targets.colorResolve = targets.color;
    if (compositeSceneTargetsPresent(targets, {}, plan)) return 4;
    targets.colorResolve = target(3);
    plan.writeNormalGBuffer = true;
    if (compositeSceneTargetsPresent(targets, {}, plan)) return 5;
    plan.writeNormalGBuffer = false;
    plan.refractionEnabled = true;
    if (compositeSceneTargetsPresent(targets, {}, plan)) return 6;
    plan.refractionEnabled = false;
    targets.postReadsDepth = true;
    if (compositeSceneTargetsPresent(targets, {}, plan)) return 7;
    targets.postReadsDepth = false;
    plan.postNeedsDepth = true;
    if (compositeSceneTargetsPresent(targets, {}, plan)) return 8;
    plan.postNeedsDepth = false;
    targets.samples = VK_SAMPLE_COUNT_1_BIT;
    targets.translucentSamples = VK_SAMPLE_COUNT_1_BIT;
    if (compositeSceneTargetsPresent(targets, {}, plan)) return 9;
    targets.colorResolve = {};
    plan.hasGenericCullingDraws = true;
    if (compositeSceneTargetsPresent(targets, {}, plan)) return 10;
    targets.hzbDepth = targets.depth;
    if (!compositeSceneTargetsPresent(targets, {}, plan)) return 11;
    targets.hzbDepth = target(4);
    if (compositeSceneTargetsPresent(targets, {}, plan)) return 12;
    targets.samples = VK_SAMPLE_COUNT_4_BIT;
    targets.translucentSamples = VK_SAMPLE_COUNT_4_BIT;
    targets.colorResolve = target(3);
    targets.depthFormat = VK_FORMAT_D32_SFLOAT;
    if (!compositeSceneTargetsPresent(targets, {}, plan)) return 13;
    targets.hzbDepth = targets.depth;
    if (compositeSceneTargetsPresent(targets, {}, plan)) return 14;
    targets.hzbDepth = target(4);
    targets.depthFormat = VK_FORMAT_D24_UNORM_S8_UINT;
    if (compositeSceneTargetsPresent(targets, {}, plan)) return 15;
    targets.depthFormat = VK_FORMAT_D32_SFLOAT;
    if (compositeSceneTargetsPresent(targets, {0, 1}, plan)) return 16;
    targets.hzbDepth.view = VK_NULL_HANDLE;
    plan.hasGenericCullingDraws = false;
    if (compositeSceneTargetsPresent(targets, {}, plan)) return 17;

    // Refraction reads the committed layout, including odd floor-half extents.
    FrameSceneTargets capture{};
    FrameRenderPlan refractive{};
    capture.color = target(1);
    capture.depth = target(2);
    capture.translucentDepth = capture.depth;
    capture.opaqueDepth = capture.depth;
    capture.extent = {3577, 2013};
    refractive.refractionEnabled = true;
    if (compositeSceneTargetsPresent(capture, {}, refractive)) return 18;
    capture.opaqueCopy = target(5);
    capture.opaqueCaptureMode = OpaqueSceneCaptureMode::HalfResolutionPyramid;
    capture.opaqueCopyExtent = {1788, 1006};
    capture.opaqueCopyMipLevels = 3;
    if (!compositeSceneTargetsPresent(capture, {}, refractive)) return 19;
    capture.opaqueDepth = target(6);
    if (compositeSceneTargetsPresent(capture, {}, refractive)) return 28;
    capture.opaqueDepth = capture.depth;
    capture.opaqueDepthEncoding = OpaqueDepthEncoding::SampleInterval;
    if (compositeSceneTargetsPresent(capture, {}, refractive)) return 29;
    capture.opaqueDepthEncoding = OpaqueDepthEncoding::Scalar;
    capture.opaqueCopyExtent.width++;
    if (compositeSceneTargetsPresent(capture, {}, refractive)) return 20;
    capture.opaqueCopyExtent.width--;
    capture.opaqueCopyMipLevels = 1;
    if (compositeSceneTargetsPresent(capture, {}, refractive)) return 21;
    capture.opaqueCopyMipLevels = 3;
    capture.opaqueCopy.view = VK_NULL_HANDLE;
    if (compositeSceneTargetsPresent(capture, {}, refractive)) return 22;
    capture.opaqueCopy = target(5);
    capture.opaqueCaptureMode = OpaqueSceneCaptureMode::FullResolutionReference;
    if (compositeSceneTargetsPresent(capture, {}, refractive)) return 23;
    capture.opaqueCopyExtent = {3577, 2013};
    if (!compositeSceneTargetsPresent(capture, {}, refractive)) return 24;
    capture.opaqueCaptureMode = static_cast<OpaqueSceneCaptureMode>(255);
    if (compositeSceneTargetsPresent(capture, {}, refractive)) return 25;
    // Inactive capture must not become a demand just because storage is absent.
    refractive.refractionEnabled = false;
    capture.opaqueCopy = {};
    if (!compositeSceneTargetsPresent(capture, {}, refractive)) return 26;
    // A complete 4x capture requires a distinct interval and its encoding.
    refractive.refractionEnabled = true;
    capture.samples = VK_SAMPLE_COUNT_4_BIT;
    capture.translucentSamples = VK_SAMPLE_COUNT_4_BIT;
    capture.depthFormat = VK_FORMAT_D32_SFLOAT;
    capture.colorResolve = target(3);
    capture.opaqueCopy = target(5);
    capture.opaqueCaptureMode = OpaqueSceneCaptureMode::FullResolutionReference;
    if (compositeSceneTargetsPresent(capture, {}, refractive)) return 27;
    capture.opaqueDepth = target(6);
    if (compositeSceneTargetsPresent(capture, {}, refractive)) return 30;
    capture.opaqueDepthEncoding = OpaqueDepthEncoding::SampleInterval;
    if (!compositeSceneTargetsPresent(capture, {}, refractive)) return 31;
    capture.opaqueCopy = {};
    if (compositeSceneTargetsPresent(capture, {}, refractive)) return 32;
    capture.opaqueCopy = target(5);
    capture.opaqueDepth = capture.depth;
    if (compositeSceneTargetsPresent(capture, {}, refractive)) return 33;
    capture.opaqueDepth = target(4);
    capture.hzbDepth = target(4);
    if (compositeSceneTargetsPresent(capture, {}, refractive)) return 34;
    capture.opaqueDepth = target(6);
    if (!compositeSceneTargetsPresent(capture, {}, refractive)) return 35;
    capture.opaqueDepth.view = VK_NULL_HANDLE;
    if (compositeSceneTargetsPresent(capture, {}, refractive)) return 36;
    capture.opaqueDepth = target(6);
    refractive.writeNormalGBuffer = true;
    if (compositeSceneTargetsPresent(capture, {}, refractive)) return 37;
    refractive.writeNormalGBuffer = false;
    capture.postReadsDepth = true;
    if (compositeSceneTargetsPresent(capture, {}, refractive)) return 38;
    capture.postReadsDepth = false;
    refractive.postNeedsDepth = true;
    if (compositeSceneTargetsPresent(capture, {}, refractive)) return 39;
    // Mixed scope must own its distinct completed-opaque MIN target; it is
    // not an alias of early HZB, raster depth, or optical RG interval.
    refractive.postNeedsDepth = false;
    capture.translucentSamples = VK_SAMPLE_COUNT_1_BIT;
    if (compositeSceneTargetsPresent(capture, {}, refractive)) return 40;
    capture.translucentDepth = target(7);
    if (!compositeSceneTargetsPresent(capture, {}, refractive)) return 41;
    for (auto bad : {capture.depth, capture.hzbDepth, capture.opaqueDepth,
                     capture.color, capture.colorResolve, capture.opaqueCopy}) {
        capture.translucentDepth = bad;
        if (compositeSceneTargetsPresent(capture, {}, refractive)) return 42;
    }
    capture.translucentDepth = target(7);
    capture.translucentSamples = VK_SAMPLE_COUNT_2_BIT;
    if (compositeSceneTargetsPresent(capture, {}, refractive)) return 43;
    capture.translucentSamples = VK_SAMPLE_COUNT_4_BIT;
    if (compositeSceneTargetsPresent(capture, {}, refractive)) return 44;
    capture.translucentDepth = capture.depth;
    if (!compositeSceneTargetsPresent(capture, {}, refractive)) return 45;
    return 0;
}
