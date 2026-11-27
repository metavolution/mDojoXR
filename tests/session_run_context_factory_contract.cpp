// Contract: app/SessionRunContextFactory.h — app-resolved terminal facts map
// once into review provenance, without making review an owner of runtime truth.

#include <cstdio>
#include <cstring>
#include <limits>
#include <string>
#include <utility>

#include "app/SessionRunContextFactory.h"
#include "app/SessionRunResult.h"
#include "app/WorldProductFailureDiagnostic.h"
#include "app/ScreenshotCapture.h"
#include "persistence/SessionRunContextWriter.h"
#include "persistence/ReinterpretationBundleWriter.h"

namespace {

bool fail(const char* message) {
    std::fprintf(stderr, "FAIL: %s\n", message);
    return false;
}

mdojo::SessionRunContext buildContext(mdojo::RecordingFinalizationStatus recording,
                                      const char* screenshotStatus,
                                      const char* screenshotDetail,
                                      bool mixedSource,
                                      const mdojo::OperationalFailure* failure = nullptr,
                                      mdojo::SessionTerminationReason termination =
                                          mdojo::SessionTerminationReason::FrameLimit) {
    const mdojo::TrackingLaunchFacts trackingLaunch{
        .startupSource = mdojo::TrackingStartupSource::MockSaber,
        .liveReachReferenceStartupM = 0.72f,
        .guidedReachCalibrationEnabled = false,
        .mockControllerDropout = true,
        .mockHeadsetDropout = false,
    };

    const mdojo::RunObjective objective{
        mixedSource ? mdojo::RunObjectiveKind::WellnessCycles : mdojo::RunObjectiveKind::None,
        mixedSource ? 3u : 0u,
    };
    mdojo::FocusPlan focus;
    focus.focus = mdojo::SessionGrade::Focus::Smoothness;
    focus.state = mdojo::FocusPlanState::Confirmed;
    focus.warmUp = false;
    focus.hasConfirmedFocus = true;
    const mdojo::SessionTuning tuning{0.0f, 0.0f, 1.0f};
    mdojo::SessionRunPlan plan;
    plan.mode = mixedSource ? mdojo::GameMode::Wellness : mdojo::GameMode::Basic;
    plan.objective = objective;
    plan.focusPlan = focus;
    plan.gameSystem.mode = plan.mode;
    plan.gameSystem.tuning = tuning;
    plan.gameSystem.saberContactMode = mixedSource
        ? mdojo::SaberContactMode::BladeOnly : mdojo::SaberContactMode::MinimalForgiveness;
    plan.termination.sessionSeconds = 75;
    plan.recordingPolicy = mdojo::RecordingPolicy::BestEffort;

    const mdojo::DojoSceneAssetStatus assets{
        .room = mdojo::DojoRoomAssetState::MissingFallback,
        .saber = mdojo::DojoSaberAssetState::Adopted,
        .roomSurfaceDetail = mdojo::AssetSurfaceDetail::GeometryOnly,
        .saberSurfaceDetail = mdojo::AssetSurfaceDetail::TextureMapped,
        .roomSurfaceDetailAvailable = false,
        .saberSurfaceDetailAvailable = true,
        .roomSourcePathFingerprint = 0x0123456789abcdefull,
        .saberSourcePathFingerprint = 0xfedcba9876543210ull,
        .roomSourcePathSelected = true,
        .saberSourcePathSelected = true,
    };
    const mdojo::GraphicsQualityResolution quality =
        mixedSource ? mdojo::GraphicsQualityResolution{"high", "high", true}
                    : mdojo::GraphicsQualityResolution{"standard", "standard", true};
    const mdojo::SimulationClock::Snapshot timing{4.0, 3.5, 0.5};
    mdojo::PresentationOutcomeSummary presentation;
    presentation.submittedFrames = 4;
    presentation.confirmedFrames = 3;

    mdojo::TrackingSourceContinuity continuity;
    mdojo::TrackingFrame first;
    first.sourceKind = static_cast<std::uint8_t>(mdojo::TrackingSourceKind::MockSaber);
    (void)continuity.observe(first);
    if (mixedSource) {
        mdojo::TrackingFrame second;
        second.sourceKind = static_cast<std::uint8_t>(mdojo::TrackingSourceKind::Desktop);
        (void)continuity.observe(second);
    }

    return mdojo::makeSessionRunContext({
        .plan = plan,
        .trackingLaunch = trackingLaunch,
        .terminationReason = termination,
        .sceneAssets = assets,
        .quality = quality,
        .timing = timing,
        .presentation = presentation,
        .presentationRetirement = {
            .status = mdojo::PresentationRetirementStatus::Completed,
            .nativeResult = 0,
        },
        .firstOperationalFailure = failure,
        .effectiveMeshAmbientProbe = mixedSource
            ? mdojo::AmbientProbe::EnvironmentIrradiance
            : mdojo::AmbientProbe::Stable,
        .screenshotEvidenceStatus = screenshotStatus,
        .screenshotEvidenceDetail = screenshotDetail,
        .recordingFinalization = recording,
        .recordedTrackingFrames = 9,
        .completedSessionSteps = 8,
        .sourceContinuity = continuity,
    });
}

bool checkCompletedMixedContext() {
    const mdojo::SessionRunContext context = buildContext(
        mdojo::RecordingFinalizationStatus::Completed,
        "target-frame-skipped", "target-frame-not-submitted", true);
    return context.recordedTrackingFrames == 9 && context.completedSessionSteps == 8 &&
                   context.trackingSourceTransitions == 1 && context.trackingSourceMixed &&
                   std::strcmp(context.careerSourceEligibility, "mixed-source") == 0 &&
                   std::strcmp(context.recordingState, "completed") == 0 &&
                   std::strcmp(context.selectedMode, "wellness") == 0 &&
                   std::strcmp(context.objective, "cycles") == 0 && context.objectiveGoal == 3 &&
                   std::strcmp(context.carriedFocus, "smoothness") == 0 &&
                   std::strcmp(context.focusPolicyState, "confirmed") == 0 &&
                   !context.focusWarmUp &&
                   context.movementDerivationRevision == mdojo::kMovementDerivationRevision &&
                   context.tuningReachEmphasis == 0.0f &&
                   context.tuningSymmetryEmphasis == 0.0f &&
                   context.tuningSmoothnessEmphasis == 1.0f &&
                   std::strcmp(context.screenshotEvidenceStatus, "target-frame-skipped") == 0 &&
                   std::strcmp(context.screenshotEvidenceDetail,
                               "target-frame-not-submitted") == 0 &&
                   std::strcmp(context.meshAmbientProbe, "env") == 0 &&
                   std::strcmp(context.sceneRoomAsset, "missing-fallback") == 0 &&
                   std::strcmp(context.sceneSaberAsset, "adopted") == 0 &&
                   std::strcmp(context.sceneRoomSurfaceDetail, "not-available") == 0 &&
                   std::strcmp(context.sceneSaberSurfaceDetail, "texture-mapped") == 0 &&
                   std::strcmp(context.sceneRoomSourcePathFingerprint,
                               "0123456789abcdef") == 0 &&
                   std::strcmp(context.sceneSaberSourcePathFingerprint,
                               "fedcba9876543210") == 0 &&
                   std::strcmp(context.sceneRoomAssetFailureCode, "source-missing") == 0 &&
                   std::strcmp(context.sceneSaberAssetFailureCode, "none") == 0 &&
                   context.presentationSubmittedFrames == 4 &&
                   context.presentationConfirmedFrames == 3 &&
                   std::strcmp(context.presentationRetirementStatus, "completed") == 0 &&
                   context.presentationRetirementResult == 0
               ? true
               : fail("completed mixed-source context lost resolved review facts");
}

bool checkFailedContextFailsClosed() {
    const mdojo::SessionRunContext context = buildContext(
        mdojo::RecordingFinalizationStatus::Failed, nullptr, nullptr, false);
    return context.recordedTrackingFrames == 0 &&
                   std::strcmp(context.recordingState, "failed") == 0 &&
                   std::strcmp(context.careerSourceEligibility, "eligible") == 0 &&
                   std::strcmp(context.selectedMode, "basic") == 0 &&
                   std::strcmp(context.objective, "none") == 0 && context.objectiveGoal == 0 &&
                   std::strcmp(context.screenshotEvidenceStatus, "unknown") == 0 &&
                   std::strcmp(context.screenshotEvidenceDetail, "unknown") == 0 &&
                   std::strcmp(context.meshAmbientProbe, "stable") == 0
               ? true
               : fail("failed recording or non-High ambient context did not fail closed");
}


}  // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::strcmp(argv[1], "--world-failure-json-cases") == 0)
    if (argc == 2 && std::strcmp(argv[1], "--capture-admission-json-cases") == 0) {
        struct Case {
            int target;
            std::uint32_t completed;
            bool render, window, series;
        };
        const Case cases[] = {
            {1, 1, false, false, false}, // No layer takes precedence over profiling.
            {1, 1, true, false, true},
            {1, 1, true, true, false},
            {2, 1, true, true, true}, // A genuinely unreached target stays distinct.
        };
        for (const auto& test : cases) {
            mdojo::ScreenshotEvidence evidence(test.target);
            if (mdojo::prepareQuestScreenshotCapture(evidence, test.target, test.completed,
                    test.render, test.window, test.series)) return 1;
            evidence.markNotReached(); // Existing teardown must preserve reached reasons.
            const auto context = buildContext(mdojo::RecordingFinalizationStatus::Completed,
                evidence.statusName(), evidence.detailName(), false);
            bool ok = false;
            const auto json = mdojo::sessionRunContextJson(context, &ok, 7001);
            if (!ok) return 1;
            for (char c : json) if (c != '\n') std::putchar(c);
            std::putchar('\n');
        }
        return 0;
    }
    if (argc == 2 && std::strcmp(argv[1], "--xr-frame-json-cases") == 0) {
        // Synthetic receipt evidence through the real retained-result/factory/
        // writer chain. No XR call or originating recording is made here.
        for (int i = 0; i < 5; ++i) {
            mdojo::SessionRunResult result(-1);
            result.terminationReason = i == 2 ? mdojo::SessionTerminationReason::ReplayComplete :
                                       i == 3 ? mdojo::SessionTerminationReason::GameplayComplete :
                                                mdojo::SessionTerminationReason::FrameLimit;
            if (i != 0) {
                mgfx::vk::XRFrameReceipt receipt{
                    .disposition = mgfx::vk::XRFrameDisposition::Failed,
                    .failureStage = mgfx::vk::XRFrameStage::EndFrame,
                    .nativeResult = -2,
                };
                result.retainXRFrameFailure(receipt);
                receipt = {};
                result.retainXRFrameFailure(receipt);
            }
            if (i == 4) result.failHost(
                mdojo::OperationalFailureStage::SessionExecution,
                "original submission exception", nullptr,
                mdojo::OperationalResultKind::Vulkan, -4);
            result.publishXRFrameFailure();
            result.publishXRFrameFailure();
            const auto context = buildContext(mdojo::RecordingFinalizationStatus::Completed,
                "not-requested", "not-requested", false,
                &result.firstOperationalFailure, result.terminationReason);
            bool ok = false;
            const auto json = mdojo::sessionRunContextJson(context, &ok, 7001);
            if (!ok) return 1;
            for (char c : json) if (c != '\n') std::putchar(c);
            std::putchar('\n');
        }
        return 0;
    }
    if (argc == 3 && std::strcmp(argv[1], "--bundle-dir") == 0) {
        auto context = buildContext(mdojo::RecordingFinalizationStatus::NotAttempted,
                                    "not-requested", "not-requested", true);
        context.interpretationKind = mdojo::SessionInterpretationKind::CurrentRuntimeReinterpretation;
        context.replayIdentity = {7001, 2, 160};
        mdojo::SessionSummary combat;
        std::snprintf(combat.mode, sizeof(combat.mode), "wellness");
        combat.frames = context.completedSessionSteps;
        mdojo::MovementSummary movement;
        movement.frames = context.completedSessionSteps;
        const auto bundle = mdojo::writeReinterpretationBundle({
            .sessionDir = argv[2], .replayIdentity = context.replayIdentity,
            .combat = combat, .movement = movement, .achievements = {}, .context = context});
        if (!bundle.written) return 1;
        std::puts(bundle.directory.c_str());
        return 0;
    }
    // Actual writer output for the Python reader compatibility contract.
    if (argc == 2 && std::strcmp(argv[1], "--json-cases") == 0) {
        for (int i = 0; i < 5; ++i) {
            mdojo::OperationalFailure failure;
            if (i != 0) failure.record(
                i == 1 ? mdojo::OperationalFailureStage::OpenXRFramePreparation :
                i == 2 ? mdojo::OperationalFailureStage::PresentationRecovery :
                         mdojo::OperationalFailureStage::PresentationRetirement,
                "quote\" slash\\ newline\n tab\t byte\x01 utf8\xc3\xa9 fragment\xc3", "detail",
                i == 1 ? mdojo::OperationalResultKind::OpenXR :
                i == 2 ? mdojo::OperationalResultKind::RecoveryResult : mdojo::OperationalResultKind::Vulkan,
                -7, i == 1 ? 3u : 0u);
            if (i == 4) {
                std::memset(failure.message.data(), 1, failure.message.size() - 1);
                std::memset(failure.detail.data(), 2, failure.detail.size() - 1);
                failure.textTruncated = true;
            }
            const auto context = buildContext(mdojo::RecordingFinalizationStatus::Completed,
                                              "not-requested", "not-requested", true, &failure);
            bool ok = false;
            const auto json = mdojo::sessionRunContextJson(context, &ok, 7001);
            if (!ok) return 1;
            // One complete JSON document per line, preserving encoded bytes.
            for (char c : json) if (c != '\n') std::putchar(c);
            std::putchar('\n');
        }
        return 0;
    }
    const auto strict = buildContext(mdojo::RecordingFinalizationStatus::Completed, "unknown", "", true);
    const auto minimal = buildContext(mdojo::RecordingFinalizationStatus::Completed, "unknown", "", false);
    if (std::strcmp(strict.saberContactMode, "blade-only") != 0 ||
        strict.saberContactBladeRadiusM != 0.012f ||
        std::strcmp(minimal.saberContactMode, "minimal") != 0 ||
        minimal.saberContactBladeRadiusM != 0.020f) {
        fail("resolved contact policy lost in durable context");
        return 1;
    }
    if (strict.playerTurnMaxDegreesPerSecond != 90.f || minimal.playerTurnMaxDegreesPerSecond != 90.f) {
        fail("resolved turn speed lost in durable context"); return 1;
    }
    auto invalidTurn = strict;
    invalidTurn.playerTurnMaxDegreesPerSecond = 0.f;
    bool validTurn = true;
    if (!mdojo::sessionRunContextJson(invalidTurn, &validTurn).empty() || validTurn) {
        fail("invalid turn speed published in durable context"); return 1;
    }
    if (strict.gameplayDerivationRevision != mdojo::kGameplayDerivationRevision ||
        std::strcmp(strict.saberImpactResponse, "moving-surface-v1") != 0 ||
        strict.saberRestitution != 0.95f || strict.saberBoltMassKg != 0.01f ||
        std::strcmp(strict.saberImpactSmoothing, "off") != 0 ||
        std::strcmp(strict.saberReturnAim, "none") != 0 || !strict.saberFriendlyReturnImmune) {
        fail("physical response run policy was not resolved");
        return 1;
    }
    if (std::strcmp(strict.meleeContactModel, "sphere-toi-v1") != 0 ||
        strict.meleeBodyRadiusM != 0.207f || strict.meleeHeadReachRadiusM != 0.28f) {
        fail("melee proxy policy missing from run provenance");
        return 1;
    }
    bool jsonOk = false;
    const auto json = mdojo::sessionRunContextJson(strict, &jsonOk);
    if (!jsonOk || std::strcmp(strict.combatAttackSchedule, mdojo::kAttackSchedulePolicyName) != 0 ||
        json.find("\"combatAttackSchedule\": \"fair-pressure-v1\"") == std::string::npos) {
        fail("fair pressure policy missing from resolved run context");
        return 1;
    }
    auto invalidSchedule = strict;
    std::snprintf(invalidSchedule.combatAttackSchedule, sizeof(invalidSchedule.combatAttackSchedule),
                  "%s", "index-order-v1");
    bool rejectedSchedule = true;
    if (!mdojo::sessionRunContextJson(invalidSchedule, &rejectedSchedule).empty() || rejectedSchedule) {
        fail("unknown schedule policy was published as current provenance");
        return 1;
    }
    if (json.find("\"basicTrainingPolicy\": \"basic-exercise-v2\"") == std::string::npos ||
        json.find("\"basicInitialExercise\": \"deflection\"") == std::string::npos ||
        json.find("\"basicInitialCoverageDegrees\": 0") == std::string::npos ||
        json.find("\"basicInitialEncounterSeed\": 1") == std::string::npos) {
        fail("initial Basic exercise policy missing from context JSON");
        return 1;
    }
    if (json.find("\"meleeContactModel\": \"sphere-toi-v1\"") == std::string::npos ||
        json.find("\"meleeBodyRadiusM\": 0.207") == std::string::npos ||
        json.find("\"meleeHeadReachRadiusM\": 0.28") == std::string::npos) {
        fail("melee policy omitted from context JSON");
        return 1;
    }
    if (json.find("\"saberImpactResponse\": \"moving-surface-v1\"") == std::string::npos ||
        json.find("\"saberRestitution\": 0.95") == std::string::npos ||
        json.find("\"saberFriendlyReturnImmune\": true") == std::string::npos) {
        fail("physical response context formatting lost policy");
        return 1;
    }
    if (!jsonOk || json.find("\"saberContactMode\": \"blade-only\"") == std::string::npos ||
        json.find("\"saberContactBladeRadiusM\": 0.012") == std::string::npos) {
        fail("contact policy omitted from context publication");
        return 1;
    }
    if (json.find("\"playerTurnMaxDegreesPerSecond\": 90") == std::string::npos) {
        fail("turn speed missing from run context JSON"); return 1;
    }
    if (!checkCompletedMixedContext()) return 1;
    if (!checkFailedContextFailsClosed()) return 1;
    mdojo::OperationalFailure failure;
    failure.record(mdojo::OperationalFailureStage::PresentationRecovery, "first", "copied detail",
                   mdojo::OperationalResultKind::RecoveryResult, -4);
    const auto withFailure = buildContext(mdojo::RecordingFinalizationStatus::Completed,
                                         "not-requested", "not-requested", false, &failure);
    failure.message[0] = 'X';
    if (std::strcmp(withFailure.firstOperationalFailure.message.data(), "first") != 0 ||
        withFailure.firstOperationalFailure.result != -4 ||
        withFailure.terminationReason != mdojo::SessionTerminationReason::FrameLimit) {
        fail("failure projection borrowed text or rewrote termination");
        return 1;
    }
    auto invalidFailure = withFailure;
    invalidFailure.firstOperationalFailure.nativeStage = 1;
    bool valid = true;
    if (!mdojo::sessionRunContextJson(invalidFailure, &valid).empty() || valid) {
        fail("non-XR native stage was published");
        return 1;
    }
    std::puts("session_run_context_factory_contract: OK");
    return 0;
}
