#include "mgfx/RenderTelemetry.h"
#include "mgfx/SceneExtentPolicy.h"
#include "mgfx/SceneTargetLifecycle.h"

#include <array>
#include <cassert>
#include <span>

namespace mgfx {
// The extracted functions use only these attachment facts of FrameViewContext.
struct FrameViewContext {
    VkExtent2D extent{};
    struct {
        VkExtent2D extent{};
        VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
        VkSampleCountFlagBits translucentSamples = VK_SAMPLE_COUNT_1_BIT;
    } sceneTargets{};
};
#include "helpers.inc"
}

int main() {
    using namespace mgfx;
    PresentationSurfaceState surface{.generation = 7, .extent = {1921, 1080}};
    SceneTargetShape shape{.viewCount = 2, .viewExtents = {{{1921, 1080}, {1921, 1080}}}};
    SceneTargetLifecycle targets;
    targets.initialize(1.0f, shape, 3, surface);
    std::array<FrameViewContext, 2> views{{
        {{960, 1080}, {{1921, 1080}}}, {{961, 1080}, {{1900, 1000}}},
    }};
    auto mono = snapshotRenderSubmission(surface, targets, 3, true, {views.data(), 1});
    assert(mono.viewCount == 1 && mono.desktop && mono.swapchainGeneration == 7);
    assert(mono.outputExtents[0].width == 960 && mono.sceneExtents[0].width == 1921);
    assert(mono.outputExtents[1].width == 0 && mono.submissionSerial == 0);
    assert(mono.sceneSamples[0] == 1 && mono.sceneSamples[1] == 0);
    assert(mono.translucentSamples[0] == 1 && mono.translucentSamples[1] == 0);
    views[1].sceneTargets.samples = VK_SAMPLE_COUNT_4_BIT;
    auto stereo = snapshotRenderSubmission(surface, targets, 3, true, views);
    assert(stereo.viewCount == 2 && stereo.outputExtents[1].width == 961);
    assert(stereo.sceneExtents[1].width == 1900);
    assert(stereo.sceneSamples[0] == 1 && stereo.sceneSamples[1] == 4);
    assert(stereo.translucentSamples[0] == 1 && stereo.translucentSamples[1] == 1);
    // A later target recipe cannot change an already frozen submission.
    views[1].sceneTargets.translucentSamples = VK_SAMPLE_COUNT_4_BIT;
    assert(stereo.translucentSamples[1] == 1);
    auto xr = snapshotRenderSubmission(surface, targets, 3, false, views);
    assert(!xr.desktop && xr.viewCount == 2 && xr.sceneExtents[1].height == 1000);

    assert(targets.requestRenderScale(0.5f));
    auto requested = shape;
    for (auto& extent : requested.viewExtents) extent = resolveSceneExtent(surface.extent, 0.5f);
    targets.blockRequest(surface, requested);
    auto retained = snapshotRenderSubmission(surface, targets, 3, true, views);
    assert(retained.usesRetainedGeneration && retained.targetGeneration == 3);
    auto otherSurface = surface;
    otherSurface.generation++;
    assert(!snapshotRenderSubmission(otherSurface, targets, 3, true, views).usesRetainedGeneration);
    assert(targets.requestRenderScale(0.75f));
    assert(!snapshotRenderSubmission(surface, targets, 3, true, views).usesRetainedGeneration);

    RenderFrameSubmissionObservation published{};
    publishRenderSubmission(published, retained, true, 41);
    surface.extent = {800, 600}; // A later recreation cannot change the accepted snapshot.
    assert(published.submissionSerial == 41 && published.surfaceExtent.width == 1921);
    publishRenderSubmission(published, xr, false, 0); // Rejection or skipped recording.
    assert(published.submissionSerial == 41 && published.desktop);
    publishRenderSubmission(published, xr, true, 42); // Acceptance precedes any present fault.
    assert(published.submissionSerial == 42 && !published.desktop);
    assert(published.displayCore.targetGeneration == 0 && published.outputEncodings[0].targetGeneration == 0);
    auto invalid = snapshotRenderSubmission(surface, targets, 3, false, {});
    publishRenderSubmission(published, invalid, true, 43);
    assert(published.submissionSerial == 0 && published.viewCount == 0);
    views[0].sceneTargets.extent = {};
    assert(snapshotRenderSubmission(surface, targets, 3, true, views).viewCount == 0);
}
