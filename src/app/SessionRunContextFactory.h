#pragma once

// Deterministic app-to-review projection. This factory gathers already
// resolved policy and observed terminal facts into durable context without
// letting review provenance become an authority for tracking, rules, or render.

#include <cstdint>
#include <cstdio>

#include "app/AmbientProbe.h"
#include "app/GraphicsQualityPolicy.h"
#include "app/GraphicsQualityControl.h"
#include "app/PresentationOutcomeSummary.h"
#include "app/PresentationRetirement.h"
#include "app/OperationalFailure.h"
#include "app/SimulationClock.h"
#include "gameplay/GameplayDerivationProvenance.h"
#include "movement/MovementDerivationProvenance.h"
#include "app/SessionRunPlan.h"
#include "gameplay/immortal/ImmortalLevelPolicy.h"
#include "render/DojoSceneAssetStatus.h"
#include "session/SessionRunContext.h"
#include "session/TrackingSourceContinuity.h"
#include "tracking/GuidedReachCalibration.h"
#include "tracking/TrackingLaunchFacts.h"
#include "tracking/RecordingFinalization.h"

namespace mdojo {

struct SessionRunContextInput {
    const SessionRunPlan& plan;
    const TrackingLaunchFacts& trackingLaunch;
    GuidedReachCalibrationSummary guidedReachCalibration{};
    SessionTerminationReason terminationReason;
    const DojoSceneAssetStatus& sceneAssets;
    const GraphicsQualityResolution& quality;
    const GraphicsQualityControlSnapshot* graphicsQuality = nullptr;
    const SimulationClock::Snapshot& timing;
    const PresentationOutcomeSummary& presentation;
    PresentationRetirementReceipt presentationRetirement{};
    const OperationalFailure* firstOperationalFailure = nullptr;
    AmbientProbe effectiveMeshAmbientProbe = AmbientProbe::Stable;
    const char* screenshotEvidenceStatus;
    const char* screenshotEvidenceDetail;
    RecordingFinalizationStatus recordingFinalization;
    uint64_t recordedTrackingFrames;
    uint32_t completedSessionSteps;
    const TrackingSourceContinuity& sourceContinuity;
};

// Recording policy is selected at launch; this maps the terminal recorder
// receipt to review vocabulary. An optional writer that never started is
// unavailable, not a failed active stream.
inline const char* sessionRecordingState(RecordingPolicy policy,
                                         RecordingFinalizationStatus finalization) {
    if (!recordingEnabled(policy)) return "disabled";
    switch (finalization) {
        case RecordingFinalizationStatus::Completed: return "completed";
        case RecordingFinalizationStatus::Failed: return "failed";
        case RecordingFinalizationStatus::NotAttempted: return "unavailable";
    }
    return "unavailable";
}

inline SessionRunContext makeSessionRunContext(const SessionRunContextInput& in) {
    SessionRunContext context;
    if (in.firstOperationalFailure != nullptr && in.firstOperationalFailure->present()) {
        const auto& failure = *in.firstOperationalFailure;
        auto& evidence = context.firstOperationalFailure;
        std::snprintf(evidence.stage, sizeof(evidence.stage), "%s",
                      operationalFailureStageName(failure.stage));
        std::snprintf(evidence.resultKind, sizeof(evidence.resultKind), "%s",
                      operationalResultKindName(failure.resultKind));
        evidence.result = failure.result;
        evidence.nativeStage = failure.nativeStage;
        evidence.message = failure.message;
        evidence.detail = failure.detail;
        evidence.textTruncated = failure.textTruncated;
    }
    const GraphicsQualityControlSnapshot graphicsQuality = in.graphicsQuality != nullptr
        ? *in.graphicsQuality
        : makeGraphicsQualityControlSnapshot(in.quality.graphics);
    context.interpretationKind = in.plan.interpretationKind;
    context.gameplayDerivationRevision = kGameplayDerivationRevision;
    std::snprintf(context.combatAttackSchedule, sizeof(context.combatAttackSchedule), "%s",
                  kAttackSchedulePolicyName);
    context.basicResearchPolicy = in.plan.mode == GameMode::Basic &&
        validBasicResearchPolicy(in.plan.gameSystem.basicResearchPolicy)
        ? in.plan.gameSystem.basicResearchPolicy : BasicResearchPolicy::Disabled;
    context.basicTrainingInitial = resolveBasicTrainingPolicy(in.plan.gameSystem.basicTraining,
                                                              context.basicResearchPolicy);
    // This is a run-level capability declaration, not a claim that all attacks
    // used one contact model. Actual per-block rules live in combat.json.
    std::snprintf(context.meleeContactModel, sizeof(context.meleeContactModel), "%s",
                  context.basicResearchPolicy == BasicResearchPolicy::ExactArcadeColorV1
                      ? "per-exercise-v1" : MeleeSpherePolicy::kName);
    context.meleeBodyRadiusM = MeleeSpherePolicy::kBodyRadiusM;
    context.meleeHeadReachRadiusM = MeleeSpherePolicy::kHeadReachRadiusM;
    std::snprintf(context.saberContactMode, sizeof(context.saberContactMode), "%s",
                  saberContactModeName(in.plan.gameSystem.saberContactMode));
    context.saberContactBladeRadiusM = saberContactRadius(in.plan.gameSystem.saberContactMode);
    context.playerTurnMaxDegreesPerSecond = kPlayerTurnMaxDegreesPerSecond;
    std::snprintf(context.saberImpactResponse, sizeof(context.saberImpactResponse), "%s",
                  SaberImpactPolicy::kName);
    context.saberRestitution = SaberImpactPolicy::kRestitution;
    context.saberBoltMassKg = SaberImpactPolicy::kBoltMassKg;
    context.saberFriendlyReturnImmune = SaberImpactPolicy::kFriendlyReturnImmune;
    context.replayIdentity = in.plan.replayIdentity;
    context.sourceTimeLimitSeconds = static_cast<uint32_t>(in.plan.termination.sessionSeconds);
    std::snprintf(context.recordingPolicy, sizeof(context.recordingPolicy), "%s",
                  recordingPolicyName(in.plan.recordingPolicy));
    std::snprintf(context.recordingState, sizeof(context.recordingState), "%s",
                  sessionRecordingState(in.plan.recordingPolicy, in.recordingFinalization));
    context.recordedTrackingFrames =
        in.recordingFinalization == RecordingFinalizationStatus::Completed
            ? in.recordedTrackingFrames : 0;
    context.completedSessionSteps = in.completedSessionSteps;
    context.trackingSourceTransitions = in.sourceContinuity.transitions();
    context.trackingSourceMixed = in.sourceContinuity.mixed();
    std::snprintf(context.careerSourceEligibility, sizeof(context.careerSourceEligibility), "%s",
                  context.trackingSourceMixed ? "mixed-source" : "eligible");
    context.sourceElapsedSeconds = in.timing.sourceElapsedSeconds;
    context.rulesElapsedSeconds = in.timing.rulesElapsedSeconds;
    context.skippedSourceSeconds = in.timing.skippedSourceSeconds;
    in.presentation.applyTo(context);
    std::snprintf(context.presentationRetirementStatus,
                  sizeof(context.presentationRetirementStatus), "%s",
                  presentationRetirementStatusName(in.presentationRetirement.status));
    context.presentationRetirementResult = in.presentationRetirement.nativeResult;
    std::snprintf(context.screenshotEvidenceStatus,
                  sizeof(context.screenshotEvidenceStatus), "%s",
                  in.screenshotEvidenceStatus != nullptr ? in.screenshotEvidenceStatus : "unknown");
    std::snprintf(context.screenshotEvidenceDetail,
                  sizeof(context.screenshotEvidenceDetail), "%s",
                  in.screenshotEvidenceDetail != nullptr ? in.screenshotEvidenceDetail : "unknown");
    context.terminationReason = in.terminationReason;
    switch (in.plan.mode) {
        case GameMode::Basic:
            std::snprintf(context.selectedMode, sizeof(context.selectedMode), "basic");
            break;
        case GameMode::MetaImmortal:
            std::snprintf(context.selectedMode, sizeof(context.selectedMode), "campaign");
            break;
        case GameMode::Wellness:
            std::snprintf(context.selectedMode, sizeof(context.selectedMode), "wellness");
            break;
    }
    if (in.plan.objective.active()) {
        std::snprintf(context.objective, sizeof(context.objective), "%s",
                      in.plan.objective.contextName());
        context.objectiveGoal = in.plan.objective.goal;
    }
    if (in.plan.mode == GameMode::MetaImmortal) {
        std::snprintf(context.campaignStartLevel, sizeof(context.campaignStartLevel), "%s",
                      immortalLevelContextName(in.plan.gameSystem.immortalLevel));
    }
    std::snprintf(context.carriedFocus, sizeof(context.carriedFocus), "%s",
                  trainingFocusContextName(in.plan.focusPlan.focus));
    std::snprintf(context.focusPolicyState, sizeof(context.focusPolicyState), "%s",
                  trainingFocusPlanStateName(in.plan.focusPlan.state));
    context.focusWarmUp = in.plan.focusPlan.warmUp;
    context.movementDerivationRevision = kMovementDerivationRevision;
    context.guidedReachCalibrationEnabled = in.trackingLaunch.guidedReachCalibrationEnabled;
    context.liveReachReferenceStartupM = in.trackingLaunch.liveReachReferenceStartupM;
    context.liveReachReferenceFinalM = in.guidedReachCalibration.lastReferenceM > 0.0f
        ? in.guidedReachCalibration.lastReferenceM
        : in.trackingLaunch.liveReachReferenceStartupM;
    context.guidedReachCalibrationAttempts = in.guidedReachCalibration.attempts;
    context.guidedReachCalibrationCommits = in.guidedReachCalibration.commits;
    context.guidedReachCalibrationInterruptions = in.guidedReachCalibration.interruptions;
    context.guidedReachCalibrationLastReferenceM = in.guidedReachCalibration.lastReferenceM;
    // These are resolved values supplied to the game factory, never an
    // inference from persistence. Replay remains review-only motion input.
    context.tuningReachEmphasis = in.plan.gameSystem.tuning.reachEmphasis;
    context.tuningSymmetryEmphasis = in.plan.gameSystem.tuning.symmetryEmphasis;
    context.tuningSmoothnessEmphasis = in.plan.gameSystem.tuning.smoothnessEmphasis;
    context.mockControllerDropout = in.trackingLaunch.mockControllerDropout;
    context.mockHeadsetDropout = in.trackingLaunch.mockHeadsetDropout;
    std::snprintf(context.sceneRoomAsset, sizeof(context.sceneRoomAsset), "%s",
                  dojoRoomAssetStateName(in.sceneAssets.room));
    std::snprintf(context.sceneSaberAsset, sizeof(context.sceneSaberAsset), "%s",
                  dojoSaberAssetStateName(in.sceneAssets.saber));
    std::snprintf(context.sceneRoomSurfaceDetail,
                  sizeof(context.sceneRoomSurfaceDetail), "%s",
                  dojoSceneSurfaceDetailName(in.sceneAssets.roomSurfaceDetailAvailable,
                                             in.sceneAssets.roomSurfaceDetail));
    std::snprintf(context.sceneSaberSurfaceDetail,
                  sizeof(context.sceneSaberSurfaceDetail), "%s",
                  dojoSceneSurfaceDetailName(in.sceneAssets.saberSurfaceDetailAvailable,
                                             in.sceneAssets.saberSurfaceDetail));
    (void)formatDojoSceneAssetSourcePathFingerprint(
        in.sceneAssets.roomSourcePathSelected,
        in.sceneAssets.roomSourcePathFingerprint,
        context.sceneRoomSourcePathFingerprint,
        sizeof(context.sceneRoomSourcePathFingerprint));
    (void)formatDojoSceneAssetSourcePathFingerprint(
        in.sceneAssets.saberSourcePathSelected,
        in.sceneAssets.saberSourcePathFingerprint,
        context.sceneSaberSourcePathFingerprint,
        sizeof(context.sceneSaberSourcePathFingerprint));
    std::snprintf(context.sceneRoomAssetFailureCode,
                  sizeof(context.sceneRoomAssetFailureCode), "%s",
                  assetFailureCodeName(dojoRoomAssetFailureCode(in.sceneAssets.room)));
    std::snprintf(context.sceneSaberAssetFailureCode,
                  sizeof(context.sceneSaberAssetFailureCode), "%s",
                  assetFailureCodeName(dojoSaberAssetFailureCode(in.sceneAssets.saber)));
    std::snprintf(context.requestedDesktopQuality,
                  sizeof(context.requestedDesktopQuality), "%s", in.quality.requested.data());
    std::snprintf(context.effectiveDesktopQuality,
                  sizeof(context.effectiveDesktopQuality), "%s", in.quality.effective.data());
    std::snprintf(context.requestedGraphicsProfile,
                  sizeof(context.requestedGraphicsProfile), "%.*s",
                  static_cast<int>(graphicsQuality.requested.profileName().size()),
                  graphicsQuality.requested.profileName().data());
    std::snprintf(context.requestedGraphicsDetail,
                  sizeof(context.requestedGraphicsDetail), "%.*s",
                  static_cast<int>(graphicsQuality.requested.detailName().size()),
                  graphicsQuality.requested.detailName().data());
    std::snprintf(context.effectiveGraphicsProfile,
                  sizeof(context.effectiveGraphicsProfile), "%.*s",
                  static_cast<int>(graphicsQuality.effective.profileName().size()),
                  graphicsQuality.effective.profileName().data());
    std::snprintf(context.effectiveGraphicsDetail,
                  sizeof(context.effectiveGraphicsDetail), "%.*s",
                  static_cast<int>(graphicsQuality.effective.detailName().size()),
                  graphicsQuality.effective.detailName().data());
    context.graphicsQualityRequestSerial = graphicsQuality.requestSerial;
    context.graphicsQualityGeneration = graphicsQuality.effectiveGeneration;
    context.graphicsQualityAppliedTransitions = graphicsQuality.appliedTransitions;
    context.graphicsQualityRejectedRequests = graphicsQuality.rejectedRequests;
    context.graphicsQualitySupersededRequests = graphicsQuality.supersededRequests;
    std::snprintf(context.meshAmbientProbe, sizeof(context.meshAmbientProbe), "%s",
                  ambientProbeName(in.effectiveMeshAmbientProbe));
    return context;
}

}  // namespace mdojo
