// Contract: app/ScreenshotCapture.h — device-free outcome handoff from the
// FrameLoop-owned readback lifecycle into app-owned screenshot evidence.

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "app/ScreenshotCapture.h"
#include "app/ScreenshotReviewBinding.h"
#include "mgfx/vk/CaptureLifecycle.h"

namespace {

bool fail(const char* message) {
    std::fprintf(stderr, "FAIL: %s\n", message);
    return false;
}

std::string readBytes(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
}

mdojo::PresentationCaptureStamp captureStamp() {
    return {
        .graphicsProfile = mdojo::GraphicsProfile::Desktop,
        .graphicsDetail = mdojo::GraphicsDetail::Low,
        .qualityGeneration = 1,
        .stylePublicationSha256 = std::string(64, 'b'),
        .publishedStyleCount = 1,
        .verifiedStyleTextureCacheBytes = 1024,
        .environmentIblId = {},
        .environmentIblSha256 = {},
        .hexGlow = true,
        .ledBars = true,
        .starfield = true,
        .starCount = 256,
        .nebulaCount = 2,
        .room01sVisualRecipe = {},
        .captureRenderInputs = {},
    };
}

bool admit(mgfx::vk::CaptureLifecycle& lifecycle, mdojo::ScreenshotEvidence& evidence,
           const std::string& path) {
    const auto admission = lifecycle.request([&evidence, path](const mgfx::vk::CaptureOutcome& outcome) {
        mdojo::completeScreenshotCapture(evidence, outcome, path);
    });
    evidence.markAdmission(admission == mgfx::vk::CaptureAdmission::Accepted,
                           captureStamp());
    return admission == mgfx::vk::CaptureAdmission::Accepted;
}

bool checkCapturedAnimationTime(const std::filesystem::path& outDir) {
    auto stamp = captureStamp();
    stamp.room03aAnimationSha256 = std::string(64, 'a');
    for (auto time : {std::optional<float>{}, std::optional<float>{-1.f},
            std::optional<float>{std::numeric_limits<float>::infinity()},
            std::optional<float>{std::numeric_limits<float>::quiet_NaN()}}) {
        if (mdojo::prepareCapturePresentationSample(stamp, 17, time) || stamp.presentationSample)
            return fail("invalid or missing animation time admitted");
    }
    if (mdojo::prepareCapturePresentationSample(stamp, 0, 0.f))
        return fail("zero completed step admitted");
    const float renderedTime = static_cast<float>(16.0 / 72.0);
    if (!mdojo::prepareCapturePresentationSample(stamp, 17, renderedTime) || !stamp.valid())
        return fail("valid render time rejected");
    const auto path = (outDir / "animation.ppm").string();
    const std::uint8_t pixels[] = {20, 30, 40, 255};
    mgfx::vk::CaptureLifecycle lifecycle(1);
    mdojo::ScreenshotEvidence evidence(17);
    const auto admission = lifecycle.request([&](const mgfx::vk::CaptureOutcome& outcome) {
        mdojo::completeScreenshotCapture(evidence, outcome, path);
    });
    evidence.markAdmission(admission == mgfx::vk::CaptureAdmission::Accepted, stamp);
    // A later session step/generation cannot relabel the delayed callback.
    stamp.presentationSample->seconds = 999.f;
    stamp.room03aAnimationSha256 = std::string(64, 'c');
    if (!lifecycle.beginRecording(0, {1, 1, VK_FORMAT_R8G8B8A8_UNORM, nullptr}))
        return fail("animation capture recording failed");
    lifecycle.markSubmitted(0);
    lifecycle.complete(0, pixels);
    const auto bound = mdojo::bindPublishedScreenshotEvidence(evidence, path, 17, true);
    if (!bound || !mdojo::presentationEvidenceIsValid(*bound))
        return fail("animation capture lost its presentation evidence");
    const auto json = nlohmann::json::parse(mdojo::presentationEvidenceJson(*bound, 1, 20));
    const auto& sample = json.at("room03aAnimationCapture");
    if (sample.at("completedStep") != 17 || sample.at("presentationTimeSeconds") != double(renderedTime) ||
        sample.at("animationSha256") != std::string(64, 'a') ||
        sample.at("clock") != "source-elapsed-render-f32-v1")
        return fail("capture serialized completion-time state or lost float precision");
    auto relabeled = *bound;
    relabeled.requestedFrame = 18;
    if (mdojo::presentationEvidenceIsValid(relabeled)) return fail("capture step relabeling admitted");
    relabeled = *bound;relabeled.presentationSample.reset();
    if (mdojo::presentationEvidenceIsValid(relabeled)) return fail("missing Room03a sample admitted");
    return true;
}

bool checkRoom03mDelayedCapture(const std::filesystem::path& outDir) {
    auto stamp = captureStamp();
    stamp.room03mCapture = mdojo::Room03mCaptureIdentity{
        std::string(64, 'd'), std::string(64, 'e'), 24, 12., std::nullopt};
    // The sample is the source float passed to draw, including its rounding.
    constexpr float renderedTime = 1.25f;
    if (!mdojo::prepareCapturePresentationSample(stamp, 17, renderedTime) ||
        !stamp.valid() || *stamp.room03mCapture->frameIndex != 15)
        return fail("Room03m capture did not latch its rendered frame");
    const auto path = (outDir / "room03m-delayed.ppm").string();
    const std::uint8_t pixels[] = {20, 30, 40, 255};
    mgfx::vk::CaptureLifecycle lifecycle(1);
    mdojo::ScreenshotEvidence evidence(17);
    const auto admission = lifecycle.request([&](const mgfx::vk::CaptureOutcome& outcome) {
        mdojo::completeScreenshotCapture(evidence, outcome, path);
    });
    evidence.markAdmission(admission == mgfx::vk::CaptureAdmission::Accepted, stamp);
    if (!lifecycle.beginRecording(0, {1, 1, VK_FORMAT_R8G8B8A8_UNORM, nullptr}))
        return fail("Room03m delayed capture recording failed");
    lifecycle.markSubmitted(0);
    // Simulate a later frame and generation before asynchronous completion.
    stamp.room03mCapture->outputSha256 = std::string(64, 'f');
    stamp.room03mCapture->animationSha256 = std::string(64, 'a');
    if (!mdojo::prepareCapturePresentationSample(stamp, 18, 2.f))
        return fail("Room03m later frame fixture failed");
    lifecycle.complete(0, pixels);
    const auto bound = mdojo::bindPublishedScreenshotEvidence(evidence, path, 17, true);
    if (!bound || !mdojo::presentationEvidenceIsValid(*bound))
        return fail("Room03m completed capture lost its frame identity");
    const auto json = nlohmann::json::parse(mdojo::presentationEvidenceJson(*bound, 1, 20));
    const auto& sample = json.at("room03mAnimationCapture");
    if (sample.at("clock") != "source-elapsed-render-f32-v1" ||
        sample.at("completedStep") != 17 || sample.at("presentationTimeSeconds") != double(renderedTime) ||
        sample.at("frameIndex") != 15 || sample.at("codeFrameCount") != 24 ||
        sample.at("framesPerSecond") != 12. || sample.at("outputSha256") != std::string(64, 'd') ||
        sample.at("animationSha256") != std::string(64, 'e'))
        return fail("Room03m capture was relabeled by a later frame or generation");
    auto tampered = *bound;
    tampered.room03mCapture->frameIndex = 0;
    if (mdojo::presentationEvidenceIsValid(tampered))
        return fail("Room03m capture admitted a frame inconsistent with its sampled time");
    return true;
}

bool checkExactStepAdmission() {
    constexpr auto maxCount = std::numeric_limits<std::uint32_t>::max();
    constexpr auto maxTarget = std::numeric_limits<int>::max();
    struct Case { int target; std::uint32_t before; bool eligible; };
    const Case cases[] = {
        {0, 0, false}, {-1, 0, false}, {std::numeric_limits<int>::min(), maxCount, false},
        {1, 0, true}, {1, 1, false}, {2, 0, false}, {2, 1, true},
        {5, 3, false}, {5, 4, true}, {5, 5, false},
        {maxTarget, static_cast<std::uint32_t>(maxTarget - 1), true},
        {maxTarget, static_cast<std::uint32_t>(maxTarget), false},
        {maxTarget, maxCount, false}, {1, maxCount, false}, {1, maxCount - 1, false},
    };
    for (const auto& test : cases) {
        const mdojo::ScreenshotEvidence evidence(test.target);
        if (mdojo::screenshotCaptureRequestEligible(evidence, test.target, test.before) != test.eligible)
            return fail("exact-step eligibility overflowed, narrowed or selected another step");
    }
    return true;
}

bool checkTimedSelectionAndBinding(const std::filesystem::path& outDir) {
    using Status = mdojo::ScreenshotEvidenceStatus;
    mdojo::ScreenshotEvidence pending(0,true);
    if (!pending.requested() || pending.status()!=Status::PendingTarget || pending.targetFrame()!=0 ||
        pending.selectTargetFrame(0) || pending.selectTargetFrame(std::numeric_limits<std::uint32_t>::max()))
        return fail("invalid timed target admission");
    pending.markAdmission(true,captureStamp());
    if (pending.status()!=Status::PendingTarget || pending.captureStamp())
        return fail("pending target admitted a capture");
    if (!pending.selectTargetFrame(17) || pending.targetFrame()!=17 ||
        pending.status()!=Status::Scheduled || pending.selectTargetFrame(18))
        return fail("timed target did not latch exactly once");
    auto stamp=captureStamp();stamp.room03aAnimationSha256=std::string(64,'a');
    if (!mdojo::prepareCapturePresentationSample(stamp,17,1.f))
        return fail("timed sample setup failed");
    const auto path=(outDir/"timed-selected.ppm").string();
    const std::uint8_t pixels[]={20,30,40,255};
    pending.markAdmission(true,std::move(stamp));
    mdojo::completeScreenshotCapture(pending,{
        mgfx::vk::CaptureStatus::Completed,true,{1,1,VK_FORMAT_R8G8B8A8_UNORM,pixels}},path);
    const auto bound=mdojo::bindPublishedScreenshotEvidence(pending,path,pending.targetFrame(),true);
    if (!bound || bound->requestedFrame!=17 || !mdojo::presentationEvidenceIsValid(*bound))
        return fail("timed capture lost selected recording-bound frame");
    mdojo::ScreenshotEvidence never(0,true);never.markNotReached();
    if (never.status()!=Status::NotReached || never.selectTargetFrame(1))
        return fail("unselected timed request was not terminal");
    mdojo::ScreenshotEvidence fixed(17);
    if (fixed.targetFrame()!=17 || fixed.selectTargetFrame(18))
        return fail("fixed screenshot target changed");
    return true;
}

bool checkQuestAdmissionDecisions() {
    using Status = mdojo::ScreenshotEvidenceStatus;
    constexpr auto maxTarget = std::numeric_limits<int>::max();
    for (const int target : {0, -1, 1, maxTarget}) {
        for (const std::uint32_t completed : {0u, 1u, 2u,
                static_cast<std::uint32_t>(maxTarget), std::numeric_limits<std::uint32_t>::max()}) {
            for (const bool render : {false, true}) {
                for (const bool window : {false, true}) {
                    for (const bool series : {false, true}) {
                        mdojo::ScreenshotEvidence evidence(target);
                        const bool ready = mdojo::prepareQuestScreenshotCapture(
                            evidence, target, completed, render, window, series);
                        const bool reached = target > 0 && completed == static_cast<std::uint32_t>(target);
                        const bool expectedReady = reached && render && window && series;
                        const Status expectedStatus = target <= 0 ? Status::NotRequested :
                            !reached ? Status::Scheduled : !render ? Status::TargetFrameSkipped :
                            !window || !series ? Status::AdmissionRejected : Status::Scheduled;
                        const char* detail = expectedStatus == Status::NotRequested ? "not-requested" :
                            expectedStatus == Status::TargetFrameSkipped ? "target-frame-not-submitted" :
                            expectedStatus == Status::AdmissionRejected ? "profile-window-not-ready" : "scheduled";
                        if (ready != expectedReady || evidence.status() != expectedStatus ||
                            std::string(evidence.detailName()) != detail || evidence.captureStamp())
                            return fail("Quest target/render/window/series admission or precedence changed");
                        if (ready) {
                            // Native admission closes the existing one-shot state.
                            evidence.markAdmission(true, captureStamp());
                            if (mdojo::prepareQuestScreenshotCapture(
                                    evidence, target, completed, true, true, true) ||
                                !evidence.awaitingCompletion())
                                return fail("admitted Quest target attempted another request");
                        } else if (reached) {
                            evidence.markNotReached();
                            evidence.markRetirementFailure();
                            evidence.markAdmission(true, captureStamp());
                            if (mdojo::prepareQuestScreenshotCapture(
                                    evidence, target, completed, true, true, true) ||
                                evidence.status() != expectedStatus ||
                                std::string(evidence.detailName()) != detail || evidence.captureStamp())
                                return fail("reached rejected/skipped target revived or lost its reason");
                        }
                    }
                }
            }
        }
    }
    return true;
}

bool checkOutcomeCancellation(const std::filesystem::path& outDir) {
    using namespace mgfx::vk;
    struct Outcome { FrameOutcome value; bool submitted; };
    const Outcome outcomes[] = {
        {FrameOutcome::SkippedZeroExtent, false},
        {FrameOutcome::SkippedSwapchainRecreated, false},
        {FrameOutcome::SkippedRenderTargetRebuildFailed, false},
        {FrameOutcome::SkippedImageUnavailable, false},
        {FrameOutcome::SurfaceReplacementRequired, false},
        {FrameOutcome::DeviceReconstructionRequired, false},
        {FrameOutcome::SkippedPresentationUnavailable, false},
        {FrameOutcome::SubmittedPresented, true},
        {FrameOutcome::SubmittedSwapchainRecreated, true},
        {FrameOutcome::SubmittedSwapchainRecreationDeferred, true},
        {FrameOutcome::SubmittedPresentationSkipped, true},
    };
    const std::uint8_t pixels[] = {0x11, 0x22, 0x33, 0xff};
    for (const auto& outcome : outcomes) {
        CaptureLifecycle lifecycle(1);
        mdojo::ScreenshotEvidence evidence(1);
        const auto path = (outDir / ("outcome-" + std::to_string(static_cast<int>(outcome.value)) + ".ppm")).string();
        if (!mdojo::prepareQuestScreenshotCapture(evidence, 1, 1, true, true, true) ||
            !admit(lifecycle, evidence, path)) return fail("ready target did not admit a capture");
        if (mdojo::screenshotCaptureRequestEligible(evidence, 1, 0) ||
            mdojo::screenshotCaptureRequiresCancellation(evidence, false, outcome.value) ||
            mdojo::screenshotCaptureRequiresCancellation(evidence, true, outcome.value) != !outcome.submitted)
            return fail("capture cancellation confused submitted, unsubmitted or nontarget steps");
        if (!outcome.submitted) {
            // The real cancellation callback must observe the terminal reason.
            evidence.markTargetFrameSkipped();
            lifecycle.stop();
            mdojo::completeScreenshotCapture(evidence,
                {CaptureStatus::Completed, true, {1, 1, VK_FORMAT_R8G8B8A8_UNORM, pixels}}, path);
            evidence.markNotReached();
            if (lifecycle.queued() || lifecycle.beginRecording(0, {}) ||
                evidence.status() != mdojo::ScreenshotEvidenceStatus::TargetFrameSkipped ||
                std::filesystem::exists(path) || std::filesystem::exists(path + ".tmp"))
                return fail("skipped capture drifted to a later frame or published late pixels");
        } else {
            if (!lifecycle.beginRecording(0, {1, 1, VK_FORMAT_R8G8B8A8_UNORM, nullptr}))
                return fail("submitted target lost its queued callback");
            lifecycle.markSubmitted(0);
            if (lifecycle.finishAfterRetirement([] { return VK_SUCCESS; },
                    [&](std::size_t) { return pixels; }) != VK_SUCCESS ||
                !evidence.succeeded() || !std::filesystem::exists(path))
                return fail("submitted capture was cancelled or lost retired publication");
        }
    }
    return true;
}

bool checkCompletedPublication(const std::filesystem::path& outDir) {
    const std::string path = (outDir / "completed.ppm").string();
    const std::uint8_t pixels[] = {0x11, 0x22, 0x33, 0xff};
    mgfx::vk::CaptureLifecycle lifecycle(1);
    mdojo::ScreenshotEvidence evidence(1);
    if (!admit(lifecycle, evidence, path) ||
        !lifecycle.beginRecording(0, {1, 1, VK_FORMAT_R8G8B8A8_UNORM, nullptr})) {
        return fail("completed capture was not admitted/recorded");
    }
    lifecycle.markSubmitted(0);
    if (lifecycle.finishAfterRetirement(
            [] { return VK_SUCCESS; },
            [&](std::size_t) -> const std::uint8_t* { return pixels; }) != VK_SUCCESS) {
        return fail("completed capture retirement failed");
    }
    if (!evidence.succeeded() || !std::filesystem::exists(path)) {
        return fail("completed capture did not publish evidence");
    }
    const auto bound = mdojo::bindPublishedScreenshotEvidence(evidence, path, 1, true);
    if (!bound || !mdojo::presentationEvidenceIsValid(*bound)) {
        return fail("published capture did not bind to recording-eligible evidence");
    }
    const auto ineligible = mdojo::bindPublishedScreenshotEvidence(evidence, path, 1, false);
    if (ineligible || !evidence.succeeded()) {
        return fail("recording-ineligible capture produced or damaged sidecar evidence");
    }
    // A duplicate completed callback carries valid, different pixels. Check the
    // real file, not just state: markPublication alone would ignore a late write.
    const std::string published = readBytes(path);
    const std::uint8_t changedPixels[] = {0xff, 0xee, 0xdd, 0xff};
    mdojo::completeScreenshotCapture(evidence, {
        mgfx::vk::CaptureStatus::Completed, true,
        {1, 1, VK_FORMAT_R8G8B8A8_UNORM, changedPixels}}, path);
    const auto rebound = mdojo::bindPublishedScreenshotEvidence(evidence, path, 1, true);
    return !published.empty() && published == readBytes(path) &&
                   !std::filesystem::exists(path + ".tmp") && rebound &&
                   rebound->imageFnv1a64 == bound->imageFnv1a64 &&
                   rebound->imageBytes == bound->imageBytes
               ? true
               : fail("duplicate completion rewrote published pixels or recording-bound evidence");
}

bool checkFailedReadback(const std::filesystem::path& outDir) {
    mgfx::vk::CaptureLifecycle lifecycle(1);
    mdojo::ScreenshotEvidence evidence(1);
    if (!admit(lifecycle, evidence, (outDir / "failed.ppm").string()) ||
        !lifecycle.beginRecording(0, {1, 1, VK_FORMAT_R8G8B8A8_UNORM, nullptr})) {
        return fail("failed capture was not admitted/recorded");
    }
    lifecycle.markSubmitted(0);
    lifecycle.complete(0, nullptr);
    return evidence.status() == mdojo::ScreenshotEvidenceStatus::ReadbackFailed &&
                   std::string(evidence.detailName()) == "readback-failed"
               ? true
               : fail("failed readback did not become app evidence failure");
}

bool checkCancelledTargetStep(const std::filesystem::path& outDir) {
    mgfx::vk::CaptureLifecycle lifecycle(1);
    mdojo::ScreenshotEvidence evidence(3);
    if (!admit(lifecycle, evidence, (outDir / "cancelled.ppm").string())) {
        return fail("target capture was not admitted");
    }
    if (!mdojo::screenshotCaptureRequiresCancellation(
            evidence, true, mgfx::vk::FrameOutcome::SkippedZeroExtent)) {
        return fail("unsubmitted target step did not require capture cancellation");
    }
    evidence.markTargetFrameSkipped();
    lifecycle.stop();
    if (evidence.status() != mdojo::ScreenshotEvidenceStatus::TargetFrameSkipped ||
        std::string(evidence.detailName()) != "target-frame-not-submitted") {
        return fail("cancelled target step overwrote its exact-step evidence status");
    }
    return !mdojo::screenshotCaptureRequiresCancellation(
               evidence, true, mgfx::vk::FrameOutcome::SubmittedPresented)
               ? true
               : fail("submitted or terminal target step still requested cancellation");
}

bool checkReadbackIssueDetail() {
    struct Case { mgfx::vk::CaptureReadbackIssue issue; const char* detail; };
    for (const auto test : {Case{mgfx::vk::CaptureReadbackIssue::UnsupportedFormat, "unsupported-format"},
                            Case{mgfx::vk::CaptureReadbackIssue::AllocationFailed, "allocation-failed"}}) {
        mdojo::ScreenshotEvidence evidence(1);
        evidence.markAdmission(true, captureStamp());
        mdojo::completeScreenshotCapture(evidence, {
            mgfx::vk::CaptureStatus::Failed, false, {}, test.issue}, "unused.ppm");
        if (evidence.status() != mdojo::ScreenshotEvidenceStatus::ReadbackFailed ||
            std::string(evidence.detailName()) != test.detail || evidence.publicationReceipt())
            return fail("readback issue did not preserve a stable diagnostic detail");
    }
    return true;
}

bool checkUnsubmittedCompletion(const std::filesystem::path& outDir) {
    const auto path = (outDir / "unsubmitted-completion.ppm").string();
    const std::uint8_t pixels[] = {0x11, 0x22, 0x33, 0xff};
    mdojo::ScreenshotEvidence evidence(1);
    evidence.markAdmission(true, captureStamp());
    mdojo::completeScreenshotCapture(evidence, {
        mgfx::vk::CaptureStatus::Completed, false,
        {1, 1, VK_FORMAT_R8G8B8A8_UNORM, pixels}}, path);
    return evidence.status() == mdojo::ScreenshotEvidenceStatus::ReadbackFailed &&
                   std::string(evidence.detailName()) == "unsubmitted-capture" &&
                   !std::filesystem::exists(path) && !evidence.publicationReceipt() &&
                   evidence.captureStamp() && !evidence.captureStamp()->captureRenderInputs
               ? true : fail("unsubmitted completion published screenshot evidence");
}

bool checkBindingFailure(const std::filesystem::path& outDir) {
    mdojo::ScreenshotEvidence evidence(1);
    evidence.markAdmission(true, captureStamp());
    evidence.markPublication(true);
    const auto bound = mdojo::bindPublishedScreenshotEvidence(
        evidence, (outDir / "missing.ppm").string(), 1, true);
    return !bound && evidence.status() == mdojo::ScreenshotEvidenceStatus::BindingFailed
               ? true
               : fail("missing published image did not reject sidecar binding");
}

bool checkCompletedExtentBinding(const std::filesystem::path& outDir) {
    using Status = mdojo::ScreenshotEvidenceStatus;
    const std::uint8_t pixels[24] = {0x91, 0x82, 0x73, 0xff};
    struct Case { std::uint32_t width, height; bool accepted; };
    unsigned index = 0;
    for (const auto test : {Case{2, 1, true}, Case{1, 2, false},
                            Case{3, 1, false}, Case{2, 2, false}}) {
        const auto path = (outDir / ("extent-binding-" + std::to_string(index++) + ".ppm")).string();
        mdojo::ScreenshotEvidence evidence(1);
        evidence.markAdmission(true, captureStamp());
        mdojo::completeScreenshotCapture(evidence, {
            mgfx::vk::CaptureStatus::Completed, true,
            {2, 1, VK_FORMAT_R8G8B8A8_UNORM, pixels}}, path);
        if (!evidence.succeeded() || evidence.publishedWidth() != 2 || evidence.publishedHeight() != 1)
            return fail("extent binding fixture did not retain completed readback dimensions");
        if (!mdojo::writeScreenshotPpm(path, test.width, test.height, pixels, false))
            return fail("could not write replacement image fixture");
        const auto contents = readBytes(path);
        if (mdojo::bindPublishedScreenshotEvidence(evidence, path, 1, false) || !evidence.succeeded())
            return fail("recording-ineligible image was bound or reclassified");
        const auto bound = mdojo::bindPublishedScreenshotEvidence(evidence, path, 1, true);
        if (bool(bound) != test.accepted || (bound && !mdojo::presentationEvidenceIsValid(*bound)))
            return fail("binding accepted an image whose dimensions differ from the completed capture");
        if (evidence.status() != (test.accepted ? Status::Published : Status::BindingFailed) ||
            evidence.publishedWidth() != 2 || evidence.publishedHeight() != 1 ||
            contents != readBytes(path) || std::filesystem::exists(path + ".tmp"))
            return fail("binding changed published files, completed extent or terminal status");
        if (!test.accepted) {
            if (!mdojo::writeScreenshotPpm(path, 2, 1, pixels, false) ||
                mdojo::bindPublishedScreenshotEvidence(evidence, path, 1, true) ||
                evidence.status() != Status::BindingFailed)
                return fail("a repaired file reopened terminal binding failure");
        }
    }
    const auto path = (outDir / "unknown-completed-extent.ppm").string();
    if (!mdojo::writeScreenshotPpm(path, 2, 1, pixels, false)) return fail("unknown extent fixture failed");
    mdojo::ScreenshotEvidence unknown(1);
    unknown.markAdmission(true, captureStamp());
    unknown.markPublication(true);
    return !mdojo::bindPublishedScreenshotEvidence(unknown, path, 1, true) &&
                   unknown.status() == Status::BindingFailed
               ? true : fail("unknown completed extent authorized recording-bound image evidence");
}

bool checkRecordedExtentBinding(const std::filesystem::path& outDir) {
    for (bool matching : {true, false}) {
        mdojo::CapturedRenderInputs inputs;
        inputs.width = matching ? 2u : 1u;
        inputs.height = matching ? 1u : 2u;
        auto& workload = inputs.workload;
        workload.renderer = 1;
        workload.views = 2;
        workload.sceneWidth = 2;
        workload.sceneHeight = 1;
        workload.renderRecipe.known = true;
        workload.imageFormation = {true, 1.0f, 6, mgfx::vk::GpuImageDomain::QuestLeanComposite};
        workload.syntheticView.known = true;
        workload.syntheticView.generator = mgfx::vk::kXRDiagnosticViewRecipe;
        for (auto& eye : workload.syntheticView.eyes) {
            eye.fov = workload.syntheticView.generator.fov;
            eye.nearM = 0.1f;
            eye.farM = 100.0f;
            eye.matrix[0] = 1.0f;
            eye.matrix[5] = -1.0f;
            eye.matrix[11] = -1.0f;
        }
        if (!inputs.valid()) return fail("invalid recorded-input extent fixture");
        workload.imageFormation.tonemapCurve = mgfx::pbr::kTonemapCurveCount;
        if (inputs.valid()) return fail("unknown recorded-input tone curve accepted");
        workload.imageFormation.tonemapCurve = 6;
        const auto path = (outDir / (matching ? "recorded-matching.ppm" : "recorded-mismatch.ppm")).string();
        const std::uint8_t pixels[8] = {0x91, 0x82, 0x73, 0xff};
        mdojo::ScreenshotEvidence evidence(1);
        evidence.markAdmission(true, captureStamp());
        evidence.bindCompletedRenderInputs(inputs);
        mdojo::completeScreenshotCapture(evidence, {
            mgfx::vk::CaptureStatus::Completed, true,
            {2, 1, VK_FORMAT_R8G8B8A8_UNORM, pixels}}, path);
        const auto contents = readBytes(path);
        const auto bound = mdojo::bindPublishedScreenshotEvidence(evidence, path, 1, true);
        if (bool(bound) != matching || (bound && !mdojo::presentationEvidenceIsValid(*bound)))
            return fail("binding returned evidence inconsistent with recorded-input dimensions");
        if (contents != readBytes(path) || evidence.captureStamp() == nullptr ||
            !evidence.captureStamp()->captureRenderInputs ||
            evidence.captureStamp()->captureRenderInputs->width != inputs.width ||
            evidence.status() != (matching ? mdojo::ScreenshotEvidenceStatus::Published
                                          : mdojo::ScreenshotEvidenceStatus::BindingFailed))
            return fail("recorded-input binding altered pixels, retained facts or terminal state");
    }
    return true;
}

bool checkRecordedViewBinding(const std::filesystem::path& outDir) {
    mdojo::CapturedRenderInputs inputs;
    inputs.width=inputs.height=1;
    auto& w=inputs.workload;
    w.renderer=1;w.views=1;w.sceneWidth=w.sceneHeight=1;
    w.renderRecipe.known=true;
    w.renderRecipe.outputColorFormat=VK_FORMAT_R8G8B8A8_UNORM;
    auto& v=inputs.viewInputs;
    v.known=true;v.viewCount=1;v.rendererSeconds=2.5f;
    v.keyRadiance={2.f,1.f,.5f};v.packedFill={121.f,14.f};
    if(!inputs.valid())return fail("recorded view fixture rejected");
    const auto encoded=mdojo::capturedRenderInputsJson(inputs);
    if(encoded.at("viewInputs").at("schema")!="recorded-packed-view-inputs-v1" ||
       encoded.at("viewInputs").at("keyRadiance")[0]!=2.f)
        return fail("recorded view encoding lost packed values");
    auto changed=inputs;changed.viewInputs.keyRadiance[0]=3.f;
    if(mdojo::capturedRenderInputsJson(changed)==encoded)
        return fail("different packed lighting aliases the same record");
    changed=inputs;changed.viewInputs.viewCount=2;
    if(changed.valid())return fail("foreign view family accepted");
    changed=inputs;changed.viewInputs.known=false;
    if(mdojo::capturedRenderInputsJson(changed).contains("viewInputs"))
        return fail("unknown packed values fabricated into evidence");
    const std::uint8_t pixels[]{20,30,40,255};
    for(bool valid:{true,false}) {
        mdojo::ScreenshotEvidence evidence(1);
        evidence.markAdmission(true,captureStamp());
        mgfx::vk::CaptureOutcome outcome;
        outcome.status=mgfx::vk::CaptureStatus::Completed;outcome.submitted=true;
        outcome.image={1,1,VK_FORMAT_R8G8B8A8_UNORM,pixels};outcome.workload=w;
        outcome.viewInputs=v;
        if(!valid)outcome.viewInputs.keyRadiance[1]=std::numeric_limits<float>::infinity();
        const auto path=(outDir/(valid?"view-inputs.ppm":"invalid-view-inputs.ppm")).string();
        mdojo::completeScreenshotCapture(evidence,outcome,path);
        if(valid) {
            if(!evidence.succeeded() || !evidence.captureStamp()->captureRenderInputs ||
               evidence.captureStamp()->captureRenderInputs->viewInputs!=v)
                return fail("completed packed values were not bound to screenshot");
        } else if(evidence.status()!=mdojo::ScreenshotEvidenceStatus::ReadbackFailed ||
                  std::filesystem::exists(path))return fail("invalid known packed values published");
    }
    return true;
}

bool checkPublishedByteIdentity(const std::filesystem::path& outDir) {
    using Status = mdojo::ScreenshotEvidenceStatus;
    const std::uint8_t pixels[] = {0x91, 0x82, 0x73, 0xff};
    for (unsigned scenario = 0; scenario < 4; ++scenario) {
        const auto path = (outDir / ("byte-identity-" + std::to_string(scenario) + ".ppm")).string();
        mdojo::ScreenshotEvidence evidence(1);
        evidence.markAdmission(true, captureStamp());
        mdojo::completeScreenshotCapture(evidence, {
            mgfx::vk::CaptureStatus::Completed, true,
            {1, 1, VK_FORMAT_R8G8B8A8_UNORM, pixels}}, path);
        if (!evidence.succeeded()) return fail("byte identity fixture did not publish");
        if (evidence.publicationReceipt() == nullptr || !evidence.publicationReceipt()->valid())
            return fail("completed capture did not retain the writer's publication receipt");
        const auto receipt = *evidence.publicationReceipt();
        const auto original = readBytes(path);
        auto replacement = original;
        if (scenario == 1) replacement.back() ^= 1; // Same-size RGB replacement.
        if (scenario == 2) replacement[2] = ' ';   // Valid alternate PPM header.
        if (scenario == 3) {
            // Alpha is not encoded in PPM: only a byte change in the output
            // image, not a change in the borrowed RGBA input, breaks identity.
            const std::uint8_t changedAlpha[] = {0x91, 0x82, 0x73, 0x00};
            if (!mdojo::writeScreenshotPpm(path, 1, 1, changedAlpha, false))
                return fail("alpha-only replacement fixture failed");
        } else {
            std::ofstream output(path, std::ios::binary | std::ios::trunc);
            output.write(replacement.data(), static_cast<std::streamsize>(replacement.size()));
            output.close();
            if (!output) return fail("byte replacement fixture failed");
        }
        mdojo::PresentationEvidence independentlyRead;
        if (!mdojo::describePublishedPresentationImage(path, 1, independentlyRead) ||
            independentlyRead.imageWidth != 1 || independentlyRead.imageHeight != 1 ||
            independentlyRead.imageBytes != original.size())
            return fail("replacement must remain a valid same-extent, same-size image");
        const bool expected = scenario == 0 || scenario == 3;
        const auto beforeBinding = readBytes(path);
        const auto bound = mdojo::bindPublishedScreenshotEvidence(evidence, path, 1, true);
        if (bool(bound) != expected)
            return fail("same-size screenshot replacement escaped publication byte identity");
        if (readBytes(path) != beforeBinding || evidence.status() !=
                (expected ? Status::Published : Status::BindingFailed) ||
            evidence.publicationReceipt() == nullptr || *evidence.publicationReceipt() != receipt)
            return fail("byte identity validation changed image bytes or terminal state");
        if (!expected) {
            const std::uint8_t latePixels[] = {0xff, 0xee, 0xdd, 0xff};
            mdojo::completeScreenshotCapture(evidence, {
                mgfx::vk::CaptureStatus::Completed, true,
                {1, 1, VK_FORMAT_R8G8B8A8_UNORM, latePixels}}, path);
            if (readBytes(path) != beforeBinding || *evidence.publicationReceipt() != receipt)
                return fail("late completion replaced the terminal image or retained byte identity");
            std::ofstream restore(path, std::ios::binary | std::ios::trunc);
            restore.write(original.data(), static_cast<std::streamsize>(original.size()));
            restore.close();
            if (!restore || mdojo::bindPublishedScreenshotEvidence(evidence, path, 1, true) ||
                evidence.status() != Status::BindingFailed)
                return fail("restoring original bytes reopened terminal binding failure");
        }
    }
    const auto path = (outDir / "unreceipted.ppm").string();
    if (!mdojo::writeScreenshotPpm(path, 1, 1, pixels, false))
        return fail("unreceipted publication fixture failed");
    mdojo::ScreenshotEvidence unknown(1);
    unknown.markAdmission(true, captureStamp());
    unknown.markPublication(true, 1, 1);
    return !mdojo::bindPublishedScreenshotEvidence(unknown, path, 1, true) &&
                   unknown.status() == Status::BindingFailed
               ? true : fail("finalization invented publication identity from current file bytes");
}

bool checkBoundedPpmHeader(const std::filesystem::path& outDir) {
    for (std::size_t headerSize : {64u, 65u, 4096u}) {
        const auto path = (outDir / ("ppm-header-" + std::to_string(headerSize) + ".ppm")).string();
        std::string header = "P6\n1 1\n255\n";
        header.insert(3, headerSize - header.size(), ' ');
        std::ofstream image(path, std::ios::binary);
        image << header << "rgb";
        image.close();
        if (!image) return fail("could not create bounded PPM header fixture");
        mdojo::PresentationEvidence described;
        described.requestedFrame = 77;
        described.imageBytes = 99;
        const bool accepted = mdojo::describePublishedPresentationImage(path, 1, described);
        if (accepted != (headerSize == 64))
            return fail("image description did not enforce its bounded capture-header envelope");
        if (!accepted && (described.requestedFrame != 77 || described.imageBytes != 99))
            return fail("rejected image header partially published evidence");
    }
    return true;
}

bool checkImageDescriptionBudget(const std::filesystem::path& outDir) {
    const auto path = (outDir / "image-budget.ppm").string();
    const std::uint8_t pixels[] = {0x91, 0x82, 0x73, 0xff};
    mdojo::ScreenshotPublicationReceipt receipt;
    if (!mdojo::writeScreenshotPpm(path, 1, 1, pixels, false, &receipt))
        return fail("could not publish byte-budget fixture");
    for (const auto budget : {uint64_t{0}, receipt.imageBytes - 1,
                              receipt.imageBytes, receipt.imageBytes + 1}) {
        mdojo::PresentationEvidence described;
        described.requestedFrame = 77;
        described.imageBytes = 99;
        const bool accepted = mdojo::describePublishedPresentationImage(path, 1, described, budget);
        if (accepted != (budget >= receipt.imageBytes))
            return fail("image byte-budget equality or rejection boundary is wrong");
        if (accepted && (described.imageBytes != receipt.imageBytes ||
                         described.imageFnv1a64 != receipt.imageFnv1a64))
            return fail("bounded description changed the published image identity");
        if (!accepted && (described.requestedFrame != 77 || described.imageBytes != 99))
            return fail("byte-budget rejection partially published image evidence");
    }
    // A structurally sized sparse replacement must be rejected from its size,
    // before its much larger payload is scanned against the original receipt.
    const auto largePath = outDir / "large-replacement.ppm";
    const std::string header = "P6\n1024 1024\n255\n";
    {
        std::ofstream image(largePath, std::ios::binary);
        image << header;
        image.close();
        if (!image) return fail("sparse replacement header failed");
    }
    const auto largeBytes = header.size() + uint64_t{1024} * 1024 * 3;
    std::filesystem::resize_file(largePath, largeBytes);
    mdojo::PresentationEvidence rejected;
    rejected.requestedFrame = 77;
    if (mdojo::describePublishedPresentationImage(largePath.string(), 1, rejected, receipt.imageBytes) ||
        rejected.requestedFrame != 77 || std::filesystem::file_size(largePath) != largeBytes)
        return fail("oversized replacement escaped the retained byte budget or changed files");

    for (const auto& body : {std::string("P6\n1 1\n255\nrg"), std::string("P6\n1 1\n255\nrgbx")}) {
        const auto malformed = (outDir / "wrong-payload-size.ppm").string();
        std::ofstream image(malformed, std::ios::binary | std::ios::trunc);
        image << body;
        image.close();
        if (!image || mdojo::describePublishedPresentationImage(malformed, 1, rejected, 64))
            return fail("bounded description admitted truncated or appended payload bytes");
    }
    return true;
}

bool checkIgnoredCompletionHasNoFilesystemEffects(const std::filesystem::path& outDir) {
    using Status = mdojo::ScreenshotEvidenceStatus;
    const std::uint8_t pixels[] = {0x91, 0x82, 0x73, 0xff};
    const mgfx::vk::CaptureOutcome completed{
        mgfx::vk::CaptureStatus::Completed, true,
        {1, 1, VK_FORMAT_R8G8B8A8_UNORM, pixels}};
    unsigned index = 0;
    for (const auto status : {Status::NotRequested, Status::Scheduled,
                             Status::AdmissionRejected, Status::ReadbackFailed,
                             Status::Cancelled, Status::PublicationFailed,
                             Status::BindingFailed, Status::Published,
                             Status::NotReached, Status::TargetFrameSkipped}) {
        mdojo::ScreenshotEvidence evidence(status == Status::NotRequested ? 0 : 5);
        switch (status) {
            case Status::NotRequested:
            case Status::Scheduled: break;
            case Status::NotReached: evidence.markNotReached(); break;
            case Status::TargetFrameSkipped: evidence.markTargetFrameSkipped(); break;
            case Status::AdmissionRejected:
                evidence.markAdmission(false, captureStamp(), "admission-closed");
                break;
            default:
                evidence.markAdmission(true, captureStamp());
                if (status == Status::ReadbackFailed || status == Status::Cancelled)
                    evidence.markReadbackFailure(status == Status::Cancelled, "unsupported-format");
                else {
                    evidence.markPublication(status != Status::PublicationFailed);
                    if (status == Status::BindingFailed) evidence.markBindingFailure();
                }
                break;
        }
        if (evidence.status() != status) return fail("invalid ignored-completion fixture");
        if (mdojo::screenshotCaptureRequestEligible(evidence, 5, 4) != (status == Status::Scheduled) ||
            mdojo::prepareQuestScreenshotCapture(evidence, 5, 5, true, true, true) !=
                (status == Status::Scheduled) || evidence.status() != status)
            return fail("one-shot request guard reopened terminal screenshot evidence");
        const std::string detail = evidence.detailName();
        const bool hadStamp = evidence.captureStamp() != nullptr;
        const auto stem = outDir / ("ignored-" + std::to_string(index++));
        const std::string missing = stem.string() + "-missing.ppm";
        const std::string existing = stem.string() + "-existing.ppm";
        {
            std::ofstream image(existing, std::ios::binary);
            std::ofstream temporary(existing + ".tmp", std::ios::binary);
            image << "existing image sentinel";
            temporary << "existing temporary sentinel";
            if (!image || !temporary) return fail("could not create sentinel fixtures");
        }
        mdojo::completeScreenshotCapture(evidence, completed, missing);
        mdojo::completeScreenshotCapture(evidence, completed, existing);
        if (std::filesystem::exists(missing) || std::filesystem::exists(missing + ".tmp") ||
            readBytes(existing) != "existing image sentinel" ||
            readBytes(existing + ".tmp") != "existing temporary sentinel" ||
            evidence.status() != status || detail != evidence.detailName() ||
            (evidence.captureStamp() != nullptr) != hadStamp) {
            return fail("ignored completion created/replaced a file or changed terminal evidence");
        }
    }
    return true;
}

bool checkOffThreadPublicationAndPixelDecoupling(const std::filesystem::path& outDir) {
    constexpr std::uint32_t width = 4;
    constexpr std::uint32_t height = 3;
    std::vector<std::uint8_t> pixels(width * height * 4);
    for (std::size_t i = 0; i < pixels.size(); ++i) {
        pixels[i] = static_cast<std::uint8_t>((i * 37 + 11) & 0xff);
    }

    // RGBA test: sync vs async off-thread with pixel buffer zeroed out immediately.
    mdojo::ScreenshotEvidence syncEvidence(1);
    syncEvidence.markAdmission(true, captureStamp());
    const auto syncPath = (outDir / "offthread-sync.ppm").string();
    mdojo::completeScreenshotCapture(
        syncEvidence,
        {mgfx::vk::CaptureStatus::Completed, true, {width, height, VK_FORMAT_R8G8B8A8_UNORM, pixels.data()}},
        syncPath);
    if (!syncEvidence.succeeded() || !syncEvidence.publicationReceipt()) {
        return fail("sync reference capture failed");
    }

    mdojo::ScreenshotEvidence asyncEvidence(1);
    asyncEvidence.markAdmission(true, captureStamp());
    const auto asyncPath = (outDir / "offthread-async.ppm").string();
    std::vector<std::uint8_t> asyncPixels = pixels;
    mdojo::completeScreenshotCaptureAsync(
        asyncEvidence,
        {mgfx::vk::CaptureStatus::Completed, true, {width, height, VK_FORMAT_R8G8B8A8_UNORM, asyncPixels.data()}},
        asyncPath);

    // Caller can free/mutate its pixel buffer immediately without corrupting output.
    std::fill(asyncPixels.begin(), asyncPixels.end(), 0x55);

    if (!asyncEvidence.awaitingCompletion()) {
        return fail("async capture did not remain awaiting-completion while in flight");
    }

    // Poll until ready
    bool polled = false;
    for (int i = 0; i < 200; ++i) {
        if (asyncEvidence.pollAsyncPublication()) {
            polled = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    if (!polled) {
        asyncEvidence.settleAsyncPublication();
    }

    if (!asyncEvidence.succeeded() || !asyncEvidence.publicationReceipt()) {
        return fail("async capture failed or missing receipt");
    }
    if (asyncEvidence.hasPendingAsyncPublication()) {
        return fail("async publication still reported pending after settle");
    }
    if (readBytes(asyncPath) != readBytes(syncPath)) {
        return fail("async PPM output does not match sync PPM output byte-for-byte");
    }
    if (*asyncEvidence.publicationReceipt() != *syncEvidence.publicationReceipt()) {
        return fail("async receipt does not match sync publication receipt");
    }
    if (asyncEvidence.publishedWidth() != width || asyncEvidence.publishedHeight() != height) {
        return fail("async published dimensions do not match");
    }

    // BGRA test: verify swapRB conversion off-thread and settleAsyncPublication.
    mdojo::ScreenshotEvidence bgraSync(2);
    bgraSync.markAdmission(true, captureStamp());
    const auto bgraSyncPath = (outDir / "offthread-bgra-sync.ppm").string();
    mdojo::completeScreenshotCapture(
        bgraSync,
        {mgfx::vk::CaptureStatus::Completed, true, {width, height, VK_FORMAT_B8G8R8A8_SRGB, pixels.data()}},
        bgraSyncPath);
    if (!bgraSync.succeeded() || !bgraSync.publicationReceipt()) {
        return fail("bgra sync capture failed");
    }

    mdojo::ScreenshotEvidence bgraAsync(2);
    bgraAsync.markAdmission(true, captureStamp());
    const auto bgraAsyncPath = (outDir / "offthread-bgra-async.ppm").string();
    std::vector<std::uint8_t> bgraAsyncPixels = pixels;
    mdojo::completeScreenshotCaptureAsync(
        bgraAsync,
        {mgfx::vk::CaptureStatus::Completed, true, {width, height, VK_FORMAT_B8G8R8A8_SRGB, bgraAsyncPixels.data()}},
        bgraAsyncPath);
    std::fill(bgraAsyncPixels.begin(), bgraAsyncPixels.end(), 0xaa);

    bgraAsync.settleAsyncPublication();
    if (!bgraAsync.succeeded() || !bgraAsync.publicationReceipt()) {
        return fail("bgra async settle failed");
    }
    if (readBytes(bgraAsyncPath) != readBytes(bgraSyncPath)) {
        return fail("bgra async PPM output does not match sync output");
    }
    if (*bgraAsync.publicationReceipt() != *bgraSync.publicationReceipt()) {
        return fail("bgra async receipt mismatch");
    }

    return true;
}

bool checkAsyncPublicationLifetimeAndCopySemantics(const std::filesystem::path& outDir) {
    // 1. Scope-destruction safety without explicit settle
    {
        const std::uint8_t px[4] = {1, 2, 3, 255};
        const auto path = (outDir / "scoped-destroy.ppm").string();
        {
            mdojo::ScreenshotEvidence scoped(1);
            scoped.markAdmission(true, captureStamp());
            mdojo::completeScreenshotCaptureAsync(
                scoped,
                {mgfx::vk::CaptureStatus::Completed, true, {1, 1, VK_FORMAT_R8G8B8A8_UNORM, px}},
                path);
            // scoped destructs here with active async publication in flight
        }
        if (!std::filesystem::exists(path)) {
            return fail("scoped destruction did not wait for async publication to settle on disk");
        }
    }

    // 2. Copy semantics: copying evidence shares worker state, settle on copy settles original
    {
        const std::uint8_t px[4] = {10, 20, 30, 255};
        const auto path = (outDir / "copy-settle.ppm").string();
        mdojo::ScreenshotEvidence original(1);
        original.markAdmission(true, captureStamp());
        mdojo::completeScreenshotCaptureAsync(
            original,
            {mgfx::vk::CaptureStatus::Completed, true, {1, 1, VK_FORMAT_R8G8B8A8_UNORM, px}},
            path);

        mdojo::ScreenshotEvidence copy = original;
        copy.settleAsyncPublication();
        if (!copy.succeeded() || !copy.publicationReceipt()) {
            return fail("copy settle failed to produce published evidence");
        }
        original.settleAsyncPublication();
        if (!original.succeeded() || !original.publicationReceipt()) {
            return fail("original settle after copy settle failed");
        }
        if (*original.publicationReceipt() != *copy.publicationReceipt()) {
            return fail("copy and original publication receipts disagree");
        }
    }

    // 3. Terminal guards while async publication is in flight
    // markReadbackFailure settles and preserves publication
    {
        const std::uint8_t px[4] = {4, 5, 6, 255};
        const auto path = (outDir / "guard-readback-fail.ppm").string();
        mdojo::ScreenshotEvidence evidence(1);
        evidence.markAdmission(true, captureStamp());
        mdojo::completeScreenshotCaptureAsync(
            evidence,
            {mgfx::vk::CaptureStatus::Completed, true, {1, 1, VK_FORMAT_R8G8B8A8_UNORM, px}},
            path);
        evidence.markReadbackFailure(false, "late-readback-failure");
        if (!evidence.succeeded() || evidence.status() != mdojo::ScreenshotEvidenceStatus::Published) {
            return fail("markReadbackFailure overwrote in-flight async publication");
        }
    }

    // markRetirementFailure settles and preserves publication
    {
        const std::uint8_t px[4] = {7, 8, 9, 255};
        const auto path = (outDir / "guard-retirement-fail.ppm").string();
        mdojo::ScreenshotEvidence evidence(1);
        evidence.markAdmission(true, captureStamp());
        mdojo::completeScreenshotCaptureAsync(
            evidence,
            {mgfx::vk::CaptureStatus::Completed, true, {1, 1, VK_FORMAT_R8G8B8A8_UNORM, px}},
            path);
        evidence.markRetirementFailure();
        if (!evidence.succeeded() || evidence.status() != mdojo::ScreenshotEvidenceStatus::Published) {
            return fail("markRetirementFailure overwrote in-flight async publication");
        }
    }

    // markTargetFrameSkipped settles and preserves publication
    {
        const std::uint8_t px[4] = {11, 12, 13, 255};
        const auto path = (outDir / "guard-skipped.ppm").string();
        mdojo::ScreenshotEvidence evidence(1);
        evidence.markAdmission(true, captureStamp());
        mdojo::completeScreenshotCaptureAsync(
            evidence,
            {mgfx::vk::CaptureStatus::Completed, true, {1, 1, VK_FORMAT_R8G8B8A8_UNORM, px}},
            path);
        evidence.markTargetFrameSkipped();
        if (!evidence.succeeded() || evidence.status() != mdojo::ScreenshotEvidenceStatus::Published) {
            return fail("markTargetFrameSkipped overwrote in-flight async publication");
        }
    }

    return true;
}

bool checkAsyncValidationFailures(const std::filesystem::path& outDir) {
    const std::uint8_t px[4] = {1, 2, 3, 255};

    // Unsubmitted capture failure
    {
        const auto path = (outDir / "async-unsubmitted.ppm").string();
        mdojo::ScreenshotEvidence evidence(1);
        evidence.markAdmission(true, captureStamp());
        mdojo::completeScreenshotCaptureAsync(
            evidence,
            {mgfx::vk::CaptureStatus::Completed, false, {1, 1, VK_FORMAT_R8G8B8A8_UNORM, px}},
            path);
        if (evidence.status() != mdojo::ScreenshotEvidenceStatus::ReadbackFailed ||
            std::string(evidence.detailName()) != "unsubmitted-capture" ||
            evidence.hasPendingAsyncPublication() ||
            std::filesystem::exists(path)) {
            return fail("async unsubmitted outcome did not fail synchronously without spawning work");
        }
    }

    // Cancelled capture failure
    {
        const auto path = (outDir / "async-cancelled.ppm").string();
        mdojo::ScreenshotEvidence evidence(1);
        evidence.markAdmission(true, captureStamp());
        mdojo::completeScreenshotCaptureAsync(
            evidence,
            {mgfx::vk::CaptureStatus::Cancelled, false, {1, 1, VK_FORMAT_R8G8B8A8_UNORM, px}},
            path);
        if (evidence.status() != mdojo::ScreenshotEvidenceStatus::Cancelled ||
            std::string(evidence.detailName()) != "cancelled" ||
            evidence.hasPendingAsyncPublication() ||
            std::filesystem::exists(path)) {
            return fail("async cancelled outcome did not fail synchronously without spawning work");
        }
    }

    // Zero extent failure
    {
        const auto path = (outDir / "async-zero-extent.ppm").string();
        mdojo::ScreenshotEvidence evidence(1);
        evidence.markAdmission(true, captureStamp());
        mdojo::completeScreenshotCaptureAsync(
            evidence,
            {mgfx::vk::CaptureStatus::Completed, true, {0, 0, VK_FORMAT_R8G8B8A8_UNORM, nullptr}},
            path);
        if (evidence.status() != mdojo::ScreenshotEvidenceStatus::PublicationFailed ||
            std::string(evidence.detailName()) != "publication-failed" ||
            evidence.hasPendingAsyncPublication() ||
            std::filesystem::exists(path)) {
            return fail("async zero-extent outcome did not fail synchronously");
        }
    }

    // Null pixels with non-zero extent
    {
        const auto path = (outDir / "async-null-pixels.ppm").string();
        mdojo::ScreenshotEvidence evidence(1);
        evidence.markAdmission(true, captureStamp());
        mdojo::completeScreenshotCaptureAsync(
            evidence,
            {mgfx::vk::CaptureStatus::Completed, true, {2, 2, VK_FORMAT_R8G8B8A8_UNORM, nullptr}},
            path);
        if (evidence.status() != mdojo::ScreenshotEvidenceStatus::PublicationFailed ||
            std::string(evidence.detailName()) != "publication-failed" ||
            evidence.hasPendingAsyncPublication() ||
            std::filesystem::exists(path)) {
            return fail("async null-pixels outcome did not fail synchronously");
        }
    }

    // Non-awaiting completion (Scheduled state)
    {
        const auto path = (outDir / "async-non-awaiting.ppm").string();
        mdojo::ScreenshotEvidence evidence(1);
        mdojo::completeScreenshotCaptureAsync(
            evidence,
            {mgfx::vk::CaptureStatus::Completed, true, {1, 1, VK_FORMAT_R8G8B8A8_UNORM, px}},
            path);
        if (evidence.status() != mdojo::ScreenshotEvidenceStatus::Scheduled ||
            evidence.hasPendingAsyncPublication() ||
            std::filesystem::exists(path)) {
            return fail("async non-awaiting evidence admitted a completion");
        }
    }

    return true;
}

}  // namespace

int main(int argc, char** argv) {
    const std::filesystem::path outDir =
        argc > 1 ? std::filesystem::path(argv[1])
                 : std::filesystem::temp_directory_path() / "mdojo_screenshot_capture_contract";
    std::filesystem::remove_all(outDir);
    std::filesystem::create_directories(outDir);

    if (!checkCapturedAnimationTime(outDir)) return 1;
    if (!checkRoom03mDelayedCapture(outDir)) return 1;
    if (!checkExactStepAdmission()) return 1;
    if (!checkTimedSelectionAndBinding(outDir)) return 1;
    if (!checkQuestAdmissionDecisions()) return 1;
    if (!checkOutcomeCancellation(outDir)) return 1;
    if (!checkCompletedPublication(outDir)) return 1;
    if (!checkFailedReadback(outDir)) return 1;
    if (!checkCancelledTargetStep(outDir)) return 1;
    if (!checkBindingFailure(outDir)) return 1;
    if (!checkCompletedExtentBinding(outDir)) return 1;
    if (!checkUnsubmittedCompletion(outDir)) return 1;
    if (!checkRecordedExtentBinding(outDir)) return 1;
    if (!checkRecordedViewBinding(outDir)) return 1;
    if (!checkPublishedByteIdentity(outDir)) return 1;
    if (!checkBoundedPpmHeader(outDir)) return 1;
    if (!checkImageDescriptionBudget(outDir)) return 1;
    if (!checkReadbackIssueDetail()) return 1;
    if (!checkIgnoredCompletionHasNoFilesystemEffects(outDir)) return 1;
    if (!checkOffThreadPublicationAndPixelDecoupling(outDir)) return 1;
    if (!checkAsyncPublicationLifetimeAndCopySemantics(outDir)) return 1;
    if (!checkAsyncValidationFailures(outDir)) return 1;
    std::puts("screenshot_capture_contract: OK (bounded review, publication identity, off-thread publishing, 160 admission cases)");
    return 0;
}
