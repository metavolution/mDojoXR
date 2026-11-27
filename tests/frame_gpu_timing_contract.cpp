// Cross-boundary contract: accepted submissions survive slot reuse, delayed
// GPU observations never borrow the current CPU disposition or quality label.
#include "app/FrameStats.h"
#include "mgfx/pbr/Tonemap.h"

#include <cstdio>
#include <cstdlib>
#include <limits>

namespace {
void expect(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        std::exit(1);
    }
}
bool near(double a, double b) { return std::fabs(a - b) < 1e-12; }
mgfx::vk::GpuTimingIdentity identity(std::uint64_t submission,
                                    std::uint64_t renderer = 1) {
    return {.workload = {renderer, 3, 1, 900, 600}, .submission = submission,
            .presentation = 2, .slot = 0, .width = 1200, .height = 800};
}
}

int main() {
    using namespace mgfx::vk;
    const GpuTimestampCapabilities caps{32, 1.0};
    {
        // Native queue serial and the logical timing sequence are independent.
        // A slot copies the accepted identity even if readback is unavailable.
        GpuTimingSlot slot;
        auto first = identity(7);
        first.nativeSubmissionSerial = 41;
        expect(slot.accept(first), "native serial accepted");
        first.nativeSubmissionSerial = 42;
        auto rejected = identity(8);
        rejected.nativeSubmissionSerial = 50;
        expect(!slot.accept(rejected), "pending native serial overwritten");
        const auto retired = slot.retire(false, 0, 0, caps);
        expect(retired.retired && !retired.available && retired.identity.submission == 7 &&
                   retired.identity.nativeSubmissionSerial == 41,
               "retirement lost or relabeled accepted native serial");
        expect(!slot.retire(true, 0, 1, caps).retired, "native serial retired twice");
        expect(slot.accept(rejected), "native serial slot reuse");
        const auto next = slot.retire(true, 0, 100, caps);
        expect(next.retired && next.available && next.identity.submission == 8 &&
                   next.identity.nativeSubmissionSerial == 50,
               "native serial confused with logical submission");
        expect(identity(9).nativeSubmissionSerial == 0, "legacy missing serial not unknown");
    }
    {
        // Keep evidence validation in step with the stable shader/preset IDs.
        static_assert(mgfx::pbr::kTonemapCurveCount == 9);
        static_assert(static_cast<int>(mgfx::pbr::TonemapCurve::AGX_Full) == 8);
        GpuImageFormation image{true, 1.0f, 0, GpuImageDomain::DirectFragment, 1.0f / 255.0f};
        for (std::uint32_t curve = 0; curve < mgfx::pbr::kTonemapCurveCount; ++curve) {
            image.tonemapCurve = curve;
            expect(image.valid(), "supported image formation curve rejected");
        }
        auto accepted = identity(1);
        accepted.workload.imageFormation = image;
        GpuTimingSlot slot;
        expect(slot.accept(accepted), "AGX Full image formation slot acceptance");
        accepted.workload.imageFormation.tonemapCurve = 0;
        const auto retired = slot.retire(true, 0, 100, caps);
        expect(retired.identity.workload.imageFormation.valid() &&
                   retired.identity.workload.imageFormation.tonemapCurve == 8,
               "retired image formation lost its accepted curve");
        image.tonemapCurve = mgfx::pbr::kTonemapCurveCount;
        expect(!image.valid(), "unknown image formation curve accepted");
        image.tonemapCurve = UINT32_MAX;
        expect(!image.valid(), "out-of-range image formation curve accepted");
        image.tonemapCurve = 8;
        image.known = false;
        expect(!image.valid(), "unknown image formation became known");
        image.known = true;
        for (float bad : {-1.0f, std::numeric_limits<float>::infinity(),
                          -std::numeric_limits<float>::infinity(),
                          std::numeric_limits<float>::quiet_NaN()}) {
            image.exposureScale = bad;
            expect(!image.valid(), "invalid image formation exposure accepted");
            image.exposureScale = 1.0f;
            image.ditherCodeAmplitude = bad;
            expect(!image.valid(), "invalid image formation dither accepted");
        }
        image.ditherCodeAmplitude = 0.0f;
        image.domain = GpuImageDomain::Unknown;
        expect(!image.valid(), "unknown image formation domain accepted");
        image.domain = static_cast<GpuImageDomain>(255);
        expect(!image.valid(), "invalid image formation domain accepted");
        image.domain = GpuImageDomain::QuestLeanComposite;
        expect(image.valid(), "zero-dither AGX Full composite rejected");
        image.ditherCodeAmplitude = 1.0f / 255.0f;
        expect(!image.valid(), "composite dither accepted");
    }
    {
        GpuTimingSlot selections;
        GpuFramePassSelection raster{true, true, true, true, true, true};
        const GpuFramePassSelection layout{true, true, false, false, false, false};
        expect(!selections.accept(identity(0), 0, {true, 1}, raster) &&
                   !selections.retire(true, 0, 1, caps).retired,
               "unaccepted selection produced a receipt");
        expect(selections.accept(identity(1), 0, {true, 1}, raster), "selection accept");
        raster.hasShadowCasters = false;
        expect(!selections.accept(identity(2), 0, {true, 1}, layout),
               "pending selection overwritten");
        const auto first = selections.retire(false, 0, 0, caps);
        expect(first.retired && !first.available && first.passSelection.valid() &&
                   first.passSelection.hasShadowCasters && first.passSelection.shadowRasterEnabled &&
                   first.passSelection.translucentEnabled && first.passSelection.hasGenericCullingDraws,
               "unavailable timestamps lost or relabeled accepted selections");
        expect(selections.accept(identity(2), 0, {true, 1}, layout), "layout selection reuse");
        const auto second = selections.retire(true, 0, 100, caps);
        expect(second.available && second.passSelection.valid() &&
                   second.passSelection.shadowImagesOwned && !second.passSelection.shadowRasterEnabled &&
                   !second.passSelection.hasShadowCasters && !second.passSelection.translucentEnabled &&
                   !second.passSelection.hasGenericCullingDraws && first.passSelection.hasShadowCasters &&
                   first.identity.workload == second.identity.workload,
               "slot reuse changed prior selection or made selections a workload axis");
        expect(!selections.retire(true, 0, 1, caps).passSelection.known,
               "selection retired twice");
        for (const auto invalidSelection : {
                 GpuFramePassSelection{},
                 GpuFramePassSelection{true, false, true, true, true, true},
                 GpuFramePassSelection{false, true, true, true, true, true}}) {
            expect(selections.accept(identity(3), 0, {true, 1}, invalidSelection),
                   "invalid optional selection rejected the underlying receipt");
            const auto retired = selections.retire(true, 0, 100, caps);
            expect(retired.available && !retired.passSelection.known &&
                       !retired.passSelection.shadowImagesOwned && !retired.passSelection.hasShadowCasters &&
                       !retired.passSelection.shadowRasterEnabled && !retired.passSelection.translucentEnabled &&
                       !retired.passSelection.hasGenericCullingDraws,
                   "invalid selection retained partial known facts");
        }
        expect(selections.accept(identity(4)), "legacy selection omission rejected");
        expect(!selections.retire(true, 0, 100, caps).passSelection.known,
               "omitted selection inherited the prior slot");
    }
    {
        auto accepted = identity(1);
        accepted.workload.renderRecipe = {
            .known = true,
            .presentation = {.path = mgfx::PresentationPath::DirectForward, .samples = 2,
                             .requestedPath = mgfx::PresentationPath::DirectForward,
                             .requestedSamples = 2},
            .sceneColorFormat = 43, .sceneDepthFormat = 126, .outputColorFormat = 43,
        };
        GpuTimingSlot recipeSlot;
        expect(recipeSlot.accept(accepted, kDirectGpuStageMarkersMask, {true, 1}),
               "direct recipe acceptance");
        expect(recipeSlot.allStageMarkersRecorded(), "direct requires an inactive exposure query");
        accepted.workload.renderRecipe.presentation.samples = 4;
        expect(!recipeSlot.accept(accepted), "pending recipe overwritten");
        auto retired = recipeSlot.retire(true, 100, 1100, caps);
        expect(retired.identity.workload.renderRecipe.presentation.samples == 2 &&
                   retired.identity.workload.renderRecipe.direct(), "retirement borrowed current recipe");
        const std::uint64_t directTicks[4] = {200, 900, UINT64_MAX, 1000};
        GpuTimingSlot::populateStages(retired, 100, directTicks, caps);
        expect(retired.stages.available && near(retired.stages.shadowAndGlobalSeconds, 100e-9) &&
                   near(retired.stages.sceneAndViewPostSeconds, 700e-9) &&
                   retired.stages.exposureSeconds == 0 &&
                   near(retired.stages.compositionAndHudSeconds, 100e-9),
               "direct stages read inactive exposure or mislabeled intervals");
        GpuTimingSlot::populateBloom(retired, 0, 200, 300, caps);
        expect(retired.bloom.availableMask == 0, "inactive direct bloom became measured work");
        const std::uint64_t beyondFrame[4] = {200, 900, 0, 1200};
        auto invalid = retired; invalid.stages = {};
        GpuTimingSlot::populateStages(invalid, 100, beyondFrame, caps);
        expect(!invalid.stages.available, "stage outside whole frame accepted");
        expect(recipeSlot.accept(accepted, kDirectGpuStageMarkersMask), "direct slot reuse");
        const auto missing = recipeSlot.retire(false, 0, 0, caps);
        expect(!missing.available && missing.identity.workload.renderRecipe.presentation.samples == 4 &&
                   retired.identity.workload.renderRecipe.presentation.samples == 2,
               "unavailable retirement lost recipe or relabeled previous copy");
        mdojo::RetiredGpuTimingStats recipes;
        recipes.observe(retired, 1); recipes.observe(missing, 1);
        expect(recipes.seriesCount() == 2, "different samples merged under one renderer/extent");
    }
    {
        GpuTimingSlot coverageSlot;
        expect(!GpuRenderCoverage{}.complete(1) && !GpuRenderCoverage{true, 0}.complete(0),
               "unknown or empty coverage became complete");
        expect(coverageSlot.accept(identity(1), 0, {true, 1}), "coverage accept");
        expect(!coverageSlot.accept(identity(2), 0, {true, 0}), "pending coverage overwritten");
        const auto first = coverageSlot.retire(false, 0, 0, caps);
        expect(first.retired && !first.available && first.renderCoverage.complete(1),
               "missing timestamps lost independent render coverage");
        expect(coverageSlot.accept(identity(2), 0, {true, 0}), "empty accept");
        const auto empty = coverageSlot.retire(true, 0, 1, caps);
        expect(empty.available && empty.renderCoverage.known && empty.renderCoverage.views == 0 &&
                   !empty.renderCoverage.complete(1) && first.renderCoverage.complete(1),
               "slot reuse relabeled retired view coverage");
        expect(coverageSlot.accept(identity(3)), "generic recorder accept");
        expect(!coverageSlot.retire(true, 0, 1, caps).renderCoverage.known,
               "generic recorder inherited old coverage");
    }
    {
        GpuTimingSlot guideSlot;
        const GpuGuideDrawRecording both{true, 2, 3};
        expect(!guideSlot.accept(identity(0), 0, {}, {}, both), "zero identity accepted guide");
        expect(!guideSlot.retire(false, 0, 0, caps).retired, "rejected guide produced receipt");
        expect(guideSlot.accept(identity(1), 0, {}, {}, both), "guide accept failed");
        expect(!guideSlot.accept(identity(2), 0, {}, {}, {true, 2, 1}), "pending guide overwritten");
        const auto first = guideSlot.retire(false, 0, 0, caps);
        expect(first.retired && !first.available && first.identity.submission == 1 &&
               first.guideDrawRecording.valid() && first.guideDrawRecording.recordedViewMask == 3,
               "unavailable timestamp lost guide or submission identity");
        for (const auto observation : {GpuGuideDrawRecording{true, 1, 0},
                                       GpuGuideDrawRecording{true, 1, 1},
                                       GpuGuideDrawRecording{true, 2, 1},
                                       GpuGuideDrawRecording{true, 2, 2},
                                       GpuGuideDrawRecording{true, 2, 3}}) {
            expect(guideSlot.accept(identity(2), 0, {}, {}, observation), "valid guide rejected");
            const auto result = guideSlot.retire(true, 0, 1, caps);
            expect(result.guideDrawRecording.valid() &&
                   result.guideDrawRecording.viewCount == observation.viewCount &&
                   result.guideDrawRecording.recordedViewMask == observation.recordedViewMask,
                   "guide mask changed on retirement");
        }
        for (const auto observation : {GpuGuideDrawRecording{}, GpuGuideDrawRecording{true, 0, 0},
                                       GpuGuideDrawRecording{true, 3, 0},
                                       GpuGuideDrawRecording{true, 1, 2},
                                       GpuGuideDrawRecording{true, 2, 4}}) {
            expect(guideSlot.accept(identity(3), 0, {}, {}, observation), "invalid optional guide rejected receipt");
            expect(!guideSlot.retire(true, 0, 1, caps).guideDrawRecording.known,
                   "invalid guide became known zero or leaked previous mask");
        }
        expect(guideSlot.accept(identity(4)), "guide omission rejected");
        expect(!guideSlot.retire(true, 0, 1, caps).guideDrawRecording.known &&
               !guideSlot.retire(true, 0, 1, caps).retired, "guide leaked or retired twice");
    }
    expect(caps.supported(), "valid queue clock rejected");
    expect(!GpuTimestampCapabilities{0, 1}.supported(), "unsupported queue accepted");
    expect(!GpuTimestampCapabilities{65, 1}.supported(), "invalid bit count accepted");
    expect(!GpuTimestampCapabilities{32, 0}.supported(), "zero period accepted");
    expect(!GpuTimestampCapabilities{32, -1}.supported(), "negative period accepted");
    expect(!GpuTimestampCapabilities{32, std::numeric_limits<double>::infinity()}.supported(),
           "infinite period accepted");
    expect(!GpuTimestampCapabilities{32, std::numeric_limits<double>::quiet_NaN()}.supported(),
           "NaN period accepted");

    static_assert(kGpuStageMarkerCount == 4 && kGpuQueriesPerSlot == 10);
    static_assert(bloomBoundary(0, false) == 4 && bloomBoundary(1, true) == 7);
    GpuTimingSlot optional;
    expect(optional.accept(identity(7), kAllGpuStageMarkersMask | (3u << 4)), "optional accept");
    expect(optional.allStageMarkersRecorded(), "optional markers invalidate coarse stages");
    auto bloomSample = optional.retire(true, 0, 1000, caps);
    GpuTimingSlot::populateBloom(bloomSample, 0, 0xfffffff0u, 16, caps);
    expect(bloomSample.bloom.complete(1) && !bloomSample.bloom.complete(2), "partial stereo coverage");
    expect(near(bloomSample.bloom.seconds[0], 32e-9), "bloom wrap arithmetic");
    GpuTimingSlot::populateBloom(bloomSample, 1, 10, 10, caps);
    expect(bloomSample.bloom.complete(2), "measured zero is unavailable");
    expect(!bloomSample.bloom.complete(0) && !bloomSample.bloom.complete(3), "unsupported view count");
    expect(!optional.retire(true, 0, 1, caps).available, "optional slot retired twice");

    GpuTimingSlot slot;
    expect(!slot.retire(true, 0, 100, caps).retired, "unsubmitted frame produced evidence");
    expect(!slot.accept(identity(0)), "zero submission identity accepted");
    expect(slot.accept(identity(1)), "first accepted submission rejected");
    expect(!slot.accept(identity(2)), "in-flight identity overwritten");
    // Nonzero unused upper bits must not contaminate a narrower queue clock.
    const auto wrapped = slot.retire(true, 0x1fffffff0ULL, 0x200000020ULL, caps);
    expect(wrapped.retired && wrapped.available && near(wrapped.seconds, 48e-9),
           "32-bit clock wrap or period conversion incorrect");
    expect(wrapped.identity.submission == 1 && wrapped.identity.workload.renderer == 1 &&
           wrapped.identity.workload.sceneWidth == 900 &&
           wrapped.identity.workload.sceneHeight == 600,
           "retirement relabeled prior work");
    expect(!slot.pending() && !slot.retire(true, 0, 100, caps).retired,
           "retired query was emitted twice");

    expect(slot.accept(identity(2, 4)), "retired slot could not be reused");
    const auto unavailable = slot.retire(false, 1, 1, caps);
    expect(unavailable.retired && !unavailable.available && !slot.pending(),
           "unavailable query masqueraded as zero duration or remained pending");
    expect(slot.accept(identity(3)), "reuse after unavailable query failed");
    const auto wide = slot.retire(true, UINT64_MAX - 4, 5, {64, 2.0});
    expect(wide.available && near(wide.seconds, 20e-9), "64-bit wrap is not shift-safe");
    expect(slot.accept(identity(4)), "next accepted submission rejected");
    const auto invalid = slot.retire(true, 0, UINT64_MAX, {64, 1e308});
    expect(invalid.retired && !invalid.available, "overflow conversion accepted");
    expect(slot.accept(identity(5)), "zero-duration sample preparation rejected");
    expect(slot.retire(true, 10, 10, caps).available,
           "valid same-tick markers treated as missing evidence");

    // Retirement is a different fact from this attempt's CPU/submission state.
    mdojo::FrameAttemptTimingStats attempts;
    FrameTimingSample current{};
    current.attempted = true;
    current.outcomeKnown = true;
    current.outcome = FrameOutcome::SkippedImageUnavailable;
    current.gpuTimingStatus = GpuTimingStatus::Ready;
    current.retiredGpu = wrapped;
    attempts.observe(current, 10); // CPU clocks off; current frame skipped
    expect(attempts.gpu().seriesCount() == 1 &&
           attempts.gpu().series(0).durations.frames() == 1,
           "valid delayed GPU sample was gated by current skipped CPU attempt");
    attempts.observe(current, 10);
    expect(attempts.gpu().series(0).durations.frames() == 1,
           "copied receipt double-counted a GPU submission");
    current.retiredGpu = unavailable;
    attempts.observe(current, 10);
    expect(attempts.gpu().seriesCount() == 2 &&
           attempts.gpu().series(1).durations.frames() == 0 &&
           attempts.gpu().series(1).unavailable == 1,
           "unavailable observation counted as a measured frame");
    current.retiredGpu = wrapped;
    attempts.observe(current, 11); // new device can reuse the native identities
    expect(attempts.gpu().seriesCount() == 3, "device reconstruction merged workloads");
    current.retiredGpu.identity.workload.qualityTier = 0;
    attempts.observe(current, 11);
    expect(attempts.gpu().seriesCount() == 4, "new quality merged with preceding High");
    current.retiredGpu.identity.presentation = 3;
    attempts.observe(current, 11);
    expect(attempts.gpu().seriesCount() == 5, "presentation replacement merged workloads");
    current.retiredGpu.identity.width = 1600;
    attempts.observe(current, 11);
    expect(attempts.gpu().seriesCount() == 6, "extent changes merged workloads");
    // Frame slots are storage cadence, not independent performance workloads.
    current.retiredGpu.identity.slot = 1;
    current.retiredGpu.identity.submission = 2;
    attempts.observe(current, 11);
    expect(attempts.gpu().seriesCount() == 6 &&
           attempts.gpu().series(5).durations.frames() == 2,
           "rotating frame slots split comparable workload observations");
    for (std::uint64_t renderer = 20; renderer < 25; ++renderer) {
        current.retiredGpu.identity.workload.renderer = renderer;
        attempts.observe(current, 11);
    }
    expect(attempts.gpu().seriesCount() == mdojo::RetiredGpuTimingStats::kMaxSeries &&
           attempts.gpu().dropped() == 3,
           "series demand grew or silently merged after bounded capacity");
    mdojo::RetiredGpuTimingStats sceneSizes;
    sceneSizes.observe(wrapped, 10);
    auto smallerScene = wrapped;
    smallerScene.identity.workload.sceneWidth = 600;
    smallerScene.identity.workload.sceneHeight = 400;
    sceneSizes.observe(smallerScene, 10);
    expect(sceneSizes.seriesCount() == 2,
           "different scene extents merged at identical output extent");
    mdojo::RetiredGpuTimingStats views;
    views.observe(wrapped, 10);
    auto stereo = wrapped;
    stereo.identity.workload.views = 2;
    views.observe(stereo, 10);
    expect(views.seriesCount() == 2, "mono and stereo costs merged into one workload");

    // 4-stage pass-family GPU timestamp attribution contract.
    {
        GpuTimingSlot stageSlot;
        expect(stageSlot.accept(identity(10), kAllGpuStageMarkersMask),
               "stage-enabled submission rejected");
        expect(stageSlot.allStageMarkersRecorded(),
               "all-stages mask did not report complete stage markers");
        auto retiredStages = stageSlot.retire(true, 0x1fffffff0ULL, 0x200000030ULL, caps);
        expect(retiredStages.retired && retiredStages.available &&
               !retiredStages.stages.available,
               "retire() before populateStages() unexpectedly claimed stages");
        const std::array<std::uint64_t, kGpuStageMarkerCount> stageTicks = {
            0x1fffffff8ULL, // +8 ticks
            0x200000008ULL, // +16 ticks across 32-bit wrap
            0x200000010ULL, // +8 ticks
            0x200000028ULL, // +24 ticks
        };
        GpuTimingSlot::populateStages(retiredStages, 0x1fffffff0ULL, stageTicks.data(), caps);
        expect(retiredStages.stages.available &&
               near(retiredStages.stages.shadowAndGlobalSeconds, 8e-9) &&
               near(retiredStages.stages.sceneAndViewPostSeconds, 16e-9) &&
               near(retiredStages.stages.exposureSeconds, 8e-9) &&
               near(retiredStages.stages.compositionAndHudSeconds, 24e-9),
               "32-bit wrapped 4-stage timestamp attribution failed");

        // Partial stage mask must not report complete stage markers.
        GpuTimingSlot partialSlot;
        expect(partialSlot.accept(identity(11), 0x3u) &&
               !partialSlot.allStageMarkersRecorded(),
               "incomplete stage mask was treated as complete");
    }

    std::puts("frame_gpu_timing_contract: OK");
}
