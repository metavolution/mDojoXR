#pragma once

// QuestAutomatedCompletion — Standalone Quest diagnostic launch admission and
// terminal `completed.json` evidence verification/publication.
//
// ─── ARCHITECTURAL & EDUCATIONAL OVERVIEW ──────────────────────────────────
// Separating diagnostic/benchmark launch gates and terminal evidence binding
// from `QuestApp::run` keeps `QuestApp` focused on its canonical three-phase
// composition-root role (`Prepare -> Execute -> Finalize`), symmetrical with
// `DojoApp::run` on Desktop.
//
// Terminal evidence publication executes ONLY after durable session
// finalization completes, verifying that:
//   1. The measured GPU profile window (`GfxProfileWindow`) and series finished.
//   2. Asynchronous screenshot capture succeeded after the measured window.
//   3. The captured `PresentationCaptureStamp` matches the adopted scene's
//      cryptographic output/animation digests and active `qualityGeneration`.
//   4. Quest 3 display refresh qualification matches any explicit or room-policy
//      refresh request (e.g. 90 Hz on `room03s2` or explicit `xrRefreshHz`),
//      while leaving unrequested default refresh runs free of phantom requirements.
// ───────────────────────────────────────────────────────────────────────────

#include <cstdint>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "app/AppOptions.h"
#include "app/GfxRecordedInputsJson.h"
#include "app/Proc2BRoomPolicy.h"
#include "app/QuestApp.h"
#include "app/QuestAutomationIdentity.h"
#include "app/QuestPresentationRuntime.h"
#include "app/QuestRoomSelection.h"
#include "app/Room01sVisualIdentityJson.h"
#include "app/Room03aSelection.h"
#include "app/Room03b2FactsJson.h"
#include "app/Room03b2Selection.h"
#include "app/Room03bSelection.h"
#include "app/Room04a1FactsJson.h"
#include "app/SceneAssetSelection.h"
#include "app/SceneWorkloadIdentityJson.h"
#include "app/SessionExecution.h"
#include "app/SessionRunResult.h"
#include "app/SessionRuntime.h"
#include "app/XRDisplayRefreshJson.h"
#include "assets/AssetContentDigest.h"
#include "mgfx/vk/Common.h"
#include "persistence/SidecarFile.h"
#include "render/ScreenshotWriter.h"

namespace mdojo {

inline void validateQuestDiagnosticLaunchOptions(const AppOptions& options) {
    if (options.questAutomatedTest &&
        !isQuestAutomationRunToken(options.questAutomationRunToken)) {
        throw std::runtime_error("Quest diagnostic launch token is missing or invalid");
    }
    if (options.questLiveFrameTrace &&
        (options.questAutomatedTest || !options.enableXR ||
         options.questFrameTrace ||
         !isQuestAutomationRunToken(options.questAutomationRunToken))) {
        throw std::invalid_argument(
            "live frame trace requires live XR and a valid isolated run token");
    }
    const bool proceduralRoomSelected = isProceduralRoomRoute(options.roomAsset);
    if (options.questDiagnosticView != QuestDiagnosticView::Legacy &&
        (!options.questAutomatedTest ||
         (options.roomAsset != procedural::kRoom02s2Uri && !proceduralRoomSelected) ||
         (questDiagnosticSpatialView(options.questDiagnosticView) &&
          !proceduralRoomSelected))) {
        throw std::invalid_argument(
            "fixed views require automated Room02s2/Room03a/Room03B/Room03m/Room03x/"
            "Room03x2/Room03s2/Room04x1/Room03B2; spatial views require Room03a/"
            "Room03B/Room03m/Room03x/Room03x2/Room03s2/Room04x1/Room03B2");
    }
    if (options.questAutomatedTest &&
        isMultiWindowQuestAutomatedRoom(options.roomAsset) &&
        options.questProfileWindows != 1 &&
        options.questProfileWindows != 2 &&
        options.questProfileWindows != 5) {
        throw std::invalid_argument(
            "Room03B/Room03x/Room03x2/Room03s2/Room04x1/Room03B2 automated runs "
            "require 1, 2, or 5 profile windows");
    }
    if (options.questFrameTrace &&
        (!options.questAutomatedTest ||
         (options.roomAsset != procedural::kRoom02s2Uri && !proceduralRoomSelected) ||
         options.questProfileWindows > (proceduralRoomSelected ? 5u : 2u))) {
        throw std::invalid_argument(
            "frame trace requires bounded automated Room02s2/Room03a/Room03B/Room03m/"
            "Room03x/Room03x2/Room03s2/Room04x1/Room03B2");
    }
}

namespace detail {

[[nodiscard]] inline bool hasExclusiveSceneAdoption(
    const SceneAdoptionFacts& adoption) noexcept {
    const unsigned count =
        unsigned(bool(adoption.room03a)) + unsigned(bool(adoption.room03m)) +
        unsigned(bool(adoption.room03x)) + unsigned(bool(adoption.room03x2)) +
        unsigned(bool(adoption.room03s2)) + unsigned(bool(adoption.room04x1)) +
        unsigned(bool(adoption.room04a1)) + unsigned(bool(adoption.room03b)) +
        unsigned(bool(adoption.room03b2)) + unsigned(bool(adoption.room02s));
    return count == 1 && !adoption.forestRecipe;
}

template <typename FactsOptMember,
          typename StampDigestMember,
          auto ResolveUriFn,
          auto FactsValidFn>
[[nodiscard]] inline bool verifyStaticProc2ACapture(
    const SceneWorkloadIdentity& sceneIdentity,
    const PresentationCaptureStamp* captureStamp,
    std::uint64_t expectedQualityGeneration,
    std::string_view workloadId,
    std::string_view expectedCanonicalUri,
    FactsOptMember adoptionFactsMember,
    StampDigestMember stampDigestMember) {
    if (sceneIdentity.room != workloadId) {
        return !captureStamp || (captureStamp->*stampDigestMember).empty();
    }
    if (!captureStamp || !captureStamp->valid() || !sceneIdentity.adoption) {
        return false;
    }
    const auto& adoption = *sceneIdentity.adoption;
    const auto& optFacts = adoption.*adoptionFactsMember;
    if (!optFacts || !hasExclusiveSceneAdoption(adoption) || !adoption.roomAdopted ||
        adoption.effectiveRoom != workloadId || !adoption.requestedProceduralUri) {
        return false;
    }
    if (ResolveUriFn(*adoption.requestedProceduralUri) != expectedCanonicalUri) {
        return false;
    }
    return FactsValidFn(*optFacts) &&
           captureStamp->qualityGeneration == expectedQualityGeneration &&
           (captureStamp->*stampDigestMember) == optFacts->outputSha256;
}

}  // namespace detail

inline void publishQuestAutomatedCompletion(
    const AppOptions& options,
    const SessionRuntime& session,
    const SessionRunResult& runResult,
    const QuestPresentationRuntime& presentation,
    OperationalFailureStage stage,
    QuestRunReport& report) {
    const auto snapshot = session.finalSnapshot();
    const bool success =
        report.exitStatus == 0 &&
        runResult.gfxProfileTerminalReportAttempted &&
        runResult.gfxProfileReportPublished &&
        runResult.gfxProfile.status() == GfxProfileStatus::Complete &&
        runResult.gfxProfile.durations().frames() == GfxProfileWindow::kMeasurement &&
        runResult.screenshotEvidence.succeeded() &&
        runResult.automationCaptureAfterProfileWindow &&
        (!runResult.gfxProfileSeries.enabled() ||
         runResult.gfxProfileSeries.complete()) &&
        session.completedSteps() ==
            static_cast<std::uint32_t>(
                questProfileSteps(options.questProfileWindows));

    // Terminal IO after the measured window: the native receipt binds its own
    // published capture before host collection can reseal it.
    const auto* captureStamp = runResult.screenshotEvidence.captureStamp();
    const bool visualMatch =
        !runResult.gfxProfileMetadata.room01sVisualRecipe ||
        (captureStamp &&
         captureStamp->room01sVisualRecipe ==
             runResult.gfxProfileMetadata.room01sVisualRecipe);
    const auto* inputs = captureStamp && captureStamp->captureRenderInputs
        ? &*captureStamp->captureRenderInputs
        : nullptr;
    const auto& profiled = runResult.gfxProfile.identity();
    const bool inputMatch = inputs && inputs->valid() &&
        inputs->workload == profiled.workload &&
        inputs->width == profiled.width && inputs->height == profiled.height;

    const auto captureByteBudget = screenshotPpmByteBudget(
        runResult.screenshotEvidence.publishedWidth(),
        runResult.screenshotEvidence.publishedHeight());

    const auto& sceneIdentity = runResult.gfxProfileMetadata.sceneIdentity;
    const std::uint64_t expectedQualityGen =
        runResult.gfxProfileMetadata.qualityGeneration;
    const auto expectedStep = static_cast<std::uint32_t>(options.screenshotFrame);

    const bool room03a = sceneIdentity.room == "room03a";
    const bool animationMatch = !room03a ||
        (captureStamp && captureStamp->presentationSample &&
         captureStamp->presentationSample->valid() &&
         captureStamp->presentationSample->completedStep == expectedStep &&
         sceneIdentity.adoption && sceneIdentity.adoption->room03a &&
         captureStamp->room03aAnimationSha256 ==
             sceneIdentity.adoption->room03a->animationSha256);

    const bool room03m = sceneIdentity.room == "room03m";
    const bool room03mMatch = !room03m
        ? (!captureStamp || !captureStamp->room03mCapture)
        : [&] {
              if (!captureStamp || !captureStamp->valid() ||
                  !captureStamp->presentationSample ||
                  !captureStamp->presentationSample->valid() ||
                  captureStamp->presentationSample->completedStep != expectedStep ||
                  !captureStamp->room03mCapture ||
                  !captureStamp->room03mCapture->frameIndex ||
                  !sceneIdentity.adoption || !sceneIdentity.adoption->room03m ||
                  !sceneIdentity.adoption->roomAdopted ||
                  sceneIdentity.adoption->effectiveRoom != "room03m" ||
                  !sceneIdentity.adoption->requestedProceduralUri) {
                  return false;
              }
              const auto selected = lookupRoom03mSelection(
                  *sceneIdentity.adoption->requestedProceduralUri);
              if (!selected ||
                  selected->canonicalUri != sceneIdentity.adoption->room03m->uri) {
                  return false;
              }
              const auto& facts = *sceneIdentity.adoption->room03m;
              return room03mFactsValid(facts) &&
                     captureStamp->room03mCapture->outputSha256 == facts.outputSha256 &&
                     captureStamp->room03mCapture->animationSha256 ==
                         facts.animationSha256 &&
                     captureStamp->room03mCapture->codeFrameCount ==
                         facts.codeFrameCount &&
                     captureStamp->room03mCapture->framesPerSecond ==
                         facts.framesPerSecond;
          }();

    const bool room03x = sceneIdentity.room == "room03x";
    const bool room03xMatch = detail::verifyStaticProc2ACapture<
        decltype(&SceneAdoptionFacts::room03x),
        decltype(&PresentationCaptureStamp::room03xOutputSha256),
        &resolveRoom03x,
        &room03xFactsValid>(
        sceneIdentity, captureStamp, expectedQualityGen, "room03x", kRoom03xUri,
        &SceneAdoptionFacts::room03x,
        &PresentationCaptureStamp::room03xOutputSha256);

    const bool room03x2 = sceneIdentity.room == "room03x2";
    const bool room03x2Match = detail::verifyStaticProc2ACapture<
        decltype(&SceneAdoptionFacts::room03x2),
        decltype(&PresentationCaptureStamp::room03x2OutputSha256),
        &resolveRoom03x2,
        &room03x2FactsValid>(
        sceneIdentity, captureStamp, expectedQualityGen, "room03x2", kRoom03x2Uri,
        &SceneAdoptionFacts::room03x2,
        &PresentationCaptureStamp::room03x2OutputSha256);

    const bool room04a1 = sceneIdentity.room == "room04a1";
    const bool room04a1Match = detail::verifyStaticProc2ACapture<
        decltype(&SceneAdoptionFacts::room04a1),
        decltype(&PresentationCaptureStamp::room04a1OutputSha256),
        &resolveRoom04a1,
        &room04a1FactsValid>(
        sceneIdentity, captureStamp, expectedQualityGen, "room04a1", kRoom04a1Uri,
        &SceneAdoptionFacts::room04a1,
        &PresentationCaptureStamp::room04a1OutputSha256);

    const bool room03s2 = sceneIdentity.room == "room03s2";
    const bool room03s2Match = detail::verifyStaticProc2ACapture<
        decltype(&SceneAdoptionFacts::room03s2),
        decltype(&PresentationCaptureStamp::room03s2OutputSha256),
        &resolveRoom03s2,
        &room03s2FactsValid>(
        sceneIdentity, captureStamp, expectedQualityGen, "room03s2", kRoom03s2Uri,
        &SceneAdoptionFacts::room03s2,
        &PresentationCaptureStamp::room03s2OutputSha256);

    const bool room04x1 = sceneIdentity.room == "room04x1";
    const bool room04x1Match = !room04x1
        ? (!captureStamp || !captureStamp->room04x1Capture)
        : (captureStamp && captureStamp->valid() &&
           captureStamp->presentationSample &&
           captureStamp->presentationSample->completedStep == expectedStep &&
           captureStamp->room04x1Capture &&
           captureStamp->room04x1Capture->offsets &&
           sceneIdentity.adoption && sceneIdentity.adoption->room04x1 &&
           detail::hasExclusiveSceneAdoption(*sceneIdentity.adoption) &&
           sceneIdentity.adoption->roomAdopted &&
           sceneIdentity.adoption->effectiveRoom == "room04x1" &&
           sceneIdentity.adoption->requestedProceduralUri &&
           resolveRoom04x1(*sceneIdentity.adoption->requestedProceduralUri) ==
               kRoom04x1Uri &&
           room04x1FactsValid(*sceneIdentity.adoption->room04x1) &&
           captureStamp->qualityGeneration == expectedQualityGen &&
           captureStamp->room04x1Capture->outputSha256 ==
               sceneIdentity.adoption->room04x1->outputSha256 &&
           captureStamp->room04x1Capture->animationSha256 ==
               sceneIdentity.adoption->room04x1->animationSha256);

    const bool room03b = sceneIdentity.room == "room03b";
    const bool room03bMatch = !room03b
        ? (!captureStamp || !captureStamp->room03bCapture)
        : (captureStamp && captureStamp->presentationSample &&
           captureStamp->presentationSample->completedStep == expectedStep &&
           captureStamp->room03bCapture &&
           captureStamp->room03bCapture->hasRenderedTime() &&
           sceneIdentity.adoption && sceneIdentity.adoption->room03b &&
           room03bCaptureMatchesAdoption(
               *captureStamp, *sceneIdentity.adoption, expectedQualityGen) &&
           sceneIdentity.adoption->requestedProceduralUri &&
           findProceduralRoomRoute(options.roomAsset) &&
           findProceduralRoomRoute(options.roomAsset)->resolveUri(options.roomAsset) ==
               *sceneIdentity.adoption->requestedProceduralUri);

    const bool successorSelected = isProcedural2BModernRoomUri(options.roomAsset);
    const bool room03b2 = findProc2BModernRoomById(sceneIdentity.room) != nullptr;
    const bool room03b2Match = !room03b2
        ? (!captureStamp || !captureStamp->room03b2Capture)
        : (captureStamp && captureStamp->valid() &&
           captureStamp->presentationSample &&
           captureStamp->presentationSample->valid() &&
           captureStamp->presentationSample->completedStep == expectedStep &&
           captureStamp->room03b2Capture &&
           captureStamp->room03b2Capture->hasRenderedTime() &&
           sceneIdentity.adoption && sceneIdentity.adoption->room03b2 &&
           sceneIdentity.adoption->roomAdopted &&
           sceneIdentity.adoption->effectiveRoom == sceneIdentity.room &&
           sceneIdentity.adoption->requestedProceduralUri &&
           *sceneIdentity.adoption->requestedProceduralUri ==
               sceneIdentity.adoption->room03b2->requestedUri &&
           findProceduralRoomRoute(options.roomAsset) &&
           findProceduralRoomRoute(options.roomAsset)->resolveUri(options.roomAsset) ==
               sceneIdentity.adoption->room03b2->requestedUri &&
           room03b2FactsValid(*sceneIdentity.adoption->room03b2) &&
           room03b2RecipeMatches(
               *sceneIdentity.adoption->room03b2,
               *sceneIdentity.adoption->requestedProceduralUri) &&
           captureStamp->qualityGeneration == expectedQualityGen &&
           captureStamp->room03b2Capture->outputSha256 ==
               sceneIdentity.adoption->room03b2->outputSha256 &&
           captureStamp->room03b2Capture->effectiveUri ==
               sceneIdentity.adoption->room03b2->uri);

    const float expectedRefreshHz =
        resolveQuestEffectiveRequestedRefreshHz(presentation.recipe());
    const auto& refresh = runResult.gfxProfileMetadata.xrDisplayRefresh;
    const bool refreshMatch = expectedRefreshHz == 0.0f
        ? !refresh.has_value()
        : (refresh && xrDisplayRefreshQualified(*refresh, expectedRefreshHz));

    const bool boundSuccess =
        success && visualMatch && animationMatch && room03mMatch && room03xMatch &&
        room03x2Match && room04a1Match && room03s2Match && room04x1Match &&
        room03bMatch && room03b2Match && refreshMatch &&
        (room03b2 == successorSelected) && captureByteBudget.has_value() && inputMatch;
    if (!boundSuccess) {
        // Keep failed admission before receipt encoding/publication can fail
        // for an independent reason. Durable finalization is already complete.
        report.failOperation(
            stage,
            "Quest automated completion requirements not met",
            "quest-completion-admission");
    }

    const std::string captureSha = boundSuccess
        ? assetSha256Hex(options.screenshotPath, *captureByteBudget)
        : "";
    nlohmann::json receipt{
        {"schema", "mdojoxr.questAutomatedTest.v3"},
        {"success", boundSuccess},
        {"scene", sceneWorkloadIdentityJson(sceneIdentity)},
        {"runToken", options.questAutomationRunToken},
        {"outputDirectory",
         questAutomationRelativeDirectory(options.questAutomationRunToken)},
        {"captureSha256", captureSha},
        {"input", "synthetic-mock-saber"},
        {"views", "synthetic-stereo-64mm"},
        {"scope", "device-render-only-no-human-controller-or-display-claim"},
        {"steps", session.completedSteps()},
        {"sourceStepHz", 72},
        {"profileWindows", options.questProfileWindows},
        {"score", snapshot.combat.score},
        {"capture", runResult.screenshotEvidence.statusName()},
        {"captureAfterProfileWindow", runResult.automationCaptureAfterProfileWindow},
        {"profile", gfxProfileStatusName(runResult.gfxProfile.status())}};

    if (options.questFrameTrace) {
        receipt["frameTraceSchema"] = "mdojoxr.questFrameTrace.v1";
    }
    if (options.questDiagnosticView != QuestDiagnosticView::Legacy) {
        receipt["diagnosticView"] = {
            {"schema", "mdojoxr.questDiagnosticView.v1"},
            {"case", questDiagnosticViewName(options.questDiagnosticView)}};
    }
    if (mgfx::vk::frameTimingDiagnosticsEnabled()) {
        const auto statsJson = [](const FrameStats& stats) -> nlohmann::json {
            if (stats.frames() == 0) return nullptr;
            return {
                {"samples", stats.frames()},
                {"averageMs", stats.averageMs()},
                {"p95Ms", stats.percentileMs(95)},
                {"maxMs", stats.maxMs()}};
        };
        nlohmann::json phases = nlohmann::json::object();
        for (std::size_t i = 0; i < mgfx::vk::kFrameCpuPhaseCount; ++i) {
            const auto phase = static_cast<mgfx::vk::FrameCpuPhase>(i);
            phases[mgfx::vk::frameCpuPhaseName(phase)] =
                statsJson(runResult.submittedFramePhaseStats.phase(phase));
        }
        receipt["cpuTiming"] = {
            {"schema", "quest-cpu-run-timing-v1"},
            {"scope", "whole-run-including-startup-and-capture-inclusive-phases"},
            {"submittedAttempt",
             statsJson(runResult.frameAttemptTimingStats.total(
                 FrameAttemptCpuCategory::Submitted))},
            {"hostXrFrameBegin",
             statsJson(runResult.frameAttemptTimingStats.hostOperation(
                 HostPresentationOperation::XrFrameBegin))},
            {"phases", std::move(phases)}};
        const auto counts = presentation.meshDrawCommandCounts();
        if (counts.known) {
            receipt["meshDrawCommands"] = {
                {"schema", "mesh-recorded-command-counts-v1"},
                {"scope",
                 "current-renderer-generation-including-shadow-and-eye-passes"},
                {"qualityGeneration", presentation.qualityGeneration()},
                {"directCalls", counts.directCalls},
                {"indirectCalls", counts.indirectCalls},
                {"indirectPackets", counts.indirectPackets},
                {"limits",
                 "recorded CPU commands; excludes sky/text/post; not accepted "
                 "submission or GPU execution"}};
        }
    }
    if (runResult.gfxProfileMetadata.room01sRenderRecipe) {
        receipt["room01sRenderRecipe"] = room01sRenderRecipeName(
            *runResult.gfxProfileMetadata.room01sRenderRecipe);
    }
    if (captureStamp && captureStamp->room01sVisualRecipe) {
        receipt["room01sVisualRecipe"] =
            room01sVisualStampJson(*captureStamp->room01sVisualRecipe);
    }
    if (room03a && animationMatch) {
        receipt["room03aAnimationCapture"] = room03aAnimationCaptureJson(
            *captureStamp->presentationSample, captureStamp->room03aAnimationSha256);
    }
    if (room03m && room03mMatch) {
        receipt["room03mAnimationCapture"] = room03mAnimationCaptureJson(
            *captureStamp->presentationSample, *captureStamp->room03mCapture);
    }
    if (room03x && room03xMatch) {
        receipt["room03xCapture"] = {
            {"schema", "mdojoxr.room03x.capture.v1"},
            {"outputSha256", captureStamp->room03xOutputSha256}};
    }
    if (room03x2 && room03x2Match) {
        receipt["room03x2Capture"] = {
            {"schema", "mdojoxr.room03x2.capture.v1"},
            {"outputSha256", captureStamp->room03x2OutputSha256}};
    }
    if (room04a1 && room04a1Match) {
        receipt["room04a1Capture"] = {
            {"schema", "mdojoxr.room04a1.capture.v1"},
            {"outputSha256", captureStamp->room04a1OutputSha256}};
    }
    if (room03s2 && room03s2Match) {
        receipt["room03s2Capture"] = {
            {"schema", "mdojoxr.room03s2.capture.v1"},
            {"outputSha256", captureStamp->room03s2OutputSha256}};
    }
    if (room04x1 && room04x1Match) {
        receipt["room04x1AnimationCapture"] = room04x1AnimationCaptureJson(
            *captureStamp->presentationSample, *captureStamp->room04x1Capture);
    }
    if (room03b && room03bMatch) {
        receipt["room03bCapture"] = room03bCaptureJson(
            *captureStamp->presentationSample,
            *captureStamp->room03bCapture,
            captureStamp->qualityGeneration);
    }
    if (room03b2 && room03b2Match) {
        receipt["room03b2Capture"] = room03b2CaptureJson(
            *captureStamp->presentationSample,
            *captureStamp->room03b2Capture,
            captureStamp->qualityGeneration);
    }
    if (refresh && refresh->requestedHz != 0.0f) {
        receipt["xrDisplayRefresh"] = xrDisplayRefreshJson(*refresh);
    }
    if (inputs && inputs->valid()) {
        receipt["captureRenderInputs"] = capturedRenderInputsJson(*inputs);
    }
    if (runResult.gfxProfileMetadata.xrFixedFoveation) {
        const auto& foveation = *runResult.gfxProfileMetadata.xrFixedFoveation;
        receipt["xrFixedFoveation"] = {
            {"backend",
             mgfx::vk::fragmentDensityBackendName(
                 runResult.gfxProfileMetadata.xrFragmentDensityBackend)},
            {"requestedLevel",
             mgfx::vk::xrFixedFoveationLevelName(foveation.requested.level)},
            {"appliedLevel",
             mgfx::vk::xrFixedFoveationLevelName(foveation.appliedLevel)},
            {"subsampledViews",
             ((foveation.requestedColorImageFlags &
               VK_IMAGE_CREATE_SUBSAMPLED_BIT_EXT) != 0)},
            {"densityMapFormat",
             static_cast<std::int32_t>(foveation.requested.mapFormat)},
        };
    }
    if (!writeSidecarText(
            options.sessionDir + "/completed.json", receipt.dump() + "\n")) {
        report.failOperation(
            stage,
            "Quest automated completion receipt publication failed",
            "quest-completion-publication");
    }
}

}  // namespace mdojo
