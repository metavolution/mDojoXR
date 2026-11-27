#pragma once

#include <cstring>
#include <algorithm>
#include <array>
#include <string_view>

// App-owned run context captured beside a completed session. This is not
// gameplay or raw tracking truth: it records selected policy plus the actual
// presentation/asset outcome, while the recording remains the authority
// for what input actually arrived.
// Its optional `recordingSessionId` is only a link to that authority, never
// an app-policy value or a second source of tracking truth.

#include <string>

#include "gameplay/GameplayDerivationProvenance.h"
#include "gameplay/combat/AttackExposure.h"
#include "movement/MovementDerivationProvenance.h"
#include "persistence/BoundedFormat.h"
#include "persistence/JsonEscape.h"
#include "persistence/SessionArtifactSchemas.h"
#include "persistence/SidecarFile.h"
#include "session/SessionRunContext.h"

namespace mdojo {

inline bool validSessionFailureEvidence(const SessionFailureEvidence& failure) {
    constexpr std::array<std::string_view, 10> stages{
        "none", "android-startup", "presentation-preparation", "session-preparation",
        "session-execution", "xr-frame-preparation", "tracking-capture",
        "presentation-recovery", "presentation-retirement", "session-finalization"};
    constexpr std::array<std::string_view, 4> kinds{"none", "vulkan", "openxr", "recovery-result"};
    if (failure.stage[sizeof(failure.stage) - 1] != '\0' ||
        failure.resultKind[sizeof(failure.resultKind) - 1] != '\0' ||
        failure.message.back() != '\0' || failure.detail.back() != '\0') return false;
    const std::string_view stage(failure.stage), kind(failure.resultKind);
    if (std::find(stages.begin(), stages.end(), stage) == stages.end() ||
        std::find(kinds.begin(), kinds.end(), kind) == kinds.end()) return false;
    if (stage == "none") {
        return kind == "none" && failure.result == 0 && failure.nativeStage == 0 &&
               failure.message.front() == '\0' && failure.detail.front() == '\0' &&
               !failure.textTruncated;
    }
    return (kind != "none" || failure.result == 0) &&
           (kind == "openxr" || failure.nativeStage == 0);
}

inline std::string sessionRunContextJson(const SessionRunContext& context, bool* ok = nullptr,
                                         uint64_t recordingSessionId = 0) {
    const bool reinterpretation =
        context.interpretationKind == SessionInterpretationKind::CurrentRuntimeReinterpretation;
    const bool provenanceValid =
        context.gameplayDerivationRevision == kGameplayDerivationRevision &&
        (context.playerTurnMaxDegreesPerSecond == kPlayerTurnMaxDegreesPerSecond) &&
        std::strncmp(context.combatAttackSchedule, kAttackSchedulePolicyName,
                     sizeof(context.combatAttackSchedule)) == 0 &&
        validBasicResearchPolicy(context.basicResearchPolicy) &&
        // Research is a Basic-only resolved game-system feature. Direct hosts
        // may not stamp another mode with a Basic research contact identity.
        (context.basicResearchPolicy == BasicResearchPolicy::Disabled ||
         std::strncmp(context.selectedMode, "basic", sizeof(context.selectedMode)) == 0) &&
        validBasicTrainingPolicy(context.basicTrainingInitial) &&
        basicExerciseAvailable(context.basicTrainingInitial.exercise,
                               context.basicResearchPolicy) &&
        std::strncmp(context.meleeContactModel,
                     context.basicResearchPolicy == BasicResearchPolicy::ExactArcadeColorV1
                         ? "per-exercise-v1" : MeleeSpherePolicy::kName,
                     sizeof(context.meleeContactModel)) == 0 &&
        context.movementDerivationRevision == kMovementDerivationRevision &&
        (!reinterpretation || context.replayIdentity.valid());
    if (!provenanceValid || !validSessionFailureEvidence(context.firstOperationalFailure)) {
        if (ok) *ok = false;
        return {};
    }
    const auto& failure = context.firstOperationalFailure;
    const std::string failureMessage = jsonEscapeString(failure.message.data(), true);
    const std::string failureDetail = jsonEscapeString(failure.detail.data(), true);
    // Prior document budget + worst-case six-byte escapes + object metadata.
    char buf[7680 + 6 * (255 + 127) + 512];
    const bool fit = formatInto(buf, sizeof(buf),
        "{\n"
        "  \"schema\": \"%s\",\n"
        "  \"recordingSessionId\": %llu,\n"
        "  \"firstOperationalFailure\": {\"stage\": \"%s\", \"resultKind\": \"%s\", "
        "\"result\": %d, \"nativeStage\": %u, \"message\": \"%s\", \"detail\": \"%s\", "
        "\"textTruncated\": %s, \"textEncoding\": \"latin1-bytes\"},\n"
        "  \"interpretationKind\": \"%s\",\n"
        "  \"gameplayDerivationRevision\": %u,\n"
        "  \"gameplayDerivationRevisionName\": \"%s\",\n"
        "  \"combatAttackSchedule\": \"%s\",\n"
        "  \"combatAttackExposure\": \"%s\",\n"
        "  \"saberContactMode\": \"%s\",\n"
        "  \"saberContactBladeRadiusM\": %.6g,\n"
        "  \"playerTurnMaxDegreesPerSecond\": %.6g,\n"
        "  \"saberImpactResponse\": \"%s\",\n"
        "  \"saberRestitution\": %.6g,\n"
        "  \"saberBoltMassKg\": %.6g,\n"
        "  \"saberImpactSmoothing\": \"%s\",\n"
        "  \"saberReturnAim\": \"%s\",\n"
        "  \"saberFriendlyReturnImmune\": %s,\n"
        "  \"meleeContactModel\": \"%s\",\n"
        "  \"meleeBodyRadiusM\": %.6g,\n"
        "  \"meleeHeadReachRadiusM\": %.6g,\n"
        "  \"basicTrainingPolicy\": \"%s\",\n"
        "  \"basicResearchPolicy\": \"%s\",\n"
        "  \"basicInitialExercise\": \"%s\",\n"
        "  \"basicInitialCoverageDegrees\": %u,\n"
        "  \"basicInitialCenterAzimuthDegrees\": %.9g,\n"
        "  \"basicInitialEncounterSeed\": %u,\n"
        "  \"replayRecordingSessionId\": %llu,\n"
        "  \"replayTrackingFormatVersion\": %u,\n"
        "  \"replayPersistedFrameSize\": %u,\n"
        "  \"selectedMode\": \"%s\",\n"
        "  \"objective\": \"%s\",\n"
        "  \"objectiveGoal\": %u,\n"
        "  \"campaignStartLevel\": \"%s\",\n"
        "  \"carriedFocus\": \"%s\",\n"
        "  \"focusPolicyState\": \"%s\",\n"
        "  \"focusWarmUp\": %s,\n"
        "  \"movementDerivationRevision\": %u,\n"
        "  \"movementDerivationRevisionName\": \"%s\",\n"
        "  \"guidedReachCalibrationEnabled\": %s,\n"
        "  \"liveReachReferenceStartupM\": %.6g,\n"
        "  \"liveReachReferenceFinalM\": %.6g,\n"
        "  \"guidedReachCalibrationAttempts\": %u,\n"
        "  \"guidedReachCalibrationCommits\": %u,\n"
        "  \"guidedReachCalibrationInterruptions\": %u,\n"
        "  \"guidedReachCalibrationLastReferenceM\": %.6g,\n"
        "  \"tuningReachEmphasis\": %.6g,\n"
        "  \"tuningSymmetryEmphasis\": %.6g,\n"
        "  \"tuningSmoothnessEmphasis\": %.6g,\n"
        "  \"sourceTimeLimitSeconds\": %u,\n"
        "  \"mockControllerDropout\": %s,\n"
        "  \"mockHeadsetDropout\": %s,\n"
        "  \"recordingPolicy\": \"%s\",\n"
        "  \"recordingState\": \"%s\",\n"
        "  \"recordedTrackingFrames\": %llu,\n"
        "  \"completedSessionSteps\": %u,\n"
        "  \"trackingSourceTransitions\": %u,\n"
        "  \"trackingSourceMixed\": %s,\n"
        "  \"careerSourceEligibility\": \"%s\",\n"
        "  \"sourceElapsedSeconds\": %.9g,\n"
        "  \"rulesElapsedSeconds\": %.9g,\n"
        "  \"skippedSourceSeconds\": %.9g,\n"
        "  \"presentationSubmittedFrames\": %u,\n"
        "  \"presentationConfirmedFrames\": %u,\n"
        "  \"presentationSubmittedRecreatedFrames\": %u,\n"
        "  \"presentationSkippedZeroExtentFrames\": %u,\n"
        "  \"presentationSkippedSwapchainRecreatedFrames\": %u,\n"
        "  \"presentationSkippedRenderTargetRebuildFrames\": %u,\n"
        "  \"presentationSkippedImageUnavailableFrames\": %u,\n"
        "  \"presentationSubmittedRecreationDeferredFrames\": %u,\n"
        "  \"presentationSurfaceReplacementRequiredFrames\": %u,\n"
        "  \"presentationDeviceReconstructionRequiredFrames\": %u,\n"
        "  \"presentationSuspendedHostSteps\": %u,\n"
        "  \"presentationRetirementStatus\": \"%s\",\n"
        "  \"presentationRetirementResult\": %d,\n"
        "  \"screenshotEvidenceStatus\": \"%s\",\n"
        "  \"screenshotEvidenceDetail\": \"%s\",\n"
        "  \"terminationReason\": \"%s\",\n"
        "  \"requestedDesktopQuality\": \"%s\",\n"
        "  \"effectiveDesktopQuality\": \"%s\",\n"
        "  \"requestedGraphicsProfile\": \"%s\",\n"
        "  \"requestedGraphicsDetail\": \"%s\",\n"
        "  \"effectiveGraphicsProfile\": \"%s\",\n"
        "  \"effectiveGraphicsDetail\": \"%s\",\n"
        "  \"graphicsQualityRequestSerial\": %llu,\n"
        "  \"graphicsQualityGeneration\": %llu,\n"
        "  \"graphicsQualityAppliedTransitions\": %u,\n"
        "  \"graphicsQualityRejectedRequests\": %u,\n"
        "  \"graphicsQualitySupersededRequests\": %u,\n"
        "  \"meshAmbientProbe\": \"%s\",\n"
        "  \"sceneRoomAsset\": \"%s\",\n"
        "  \"sceneSaberAsset\": \"%s\",\n"
        "  \"sceneRoomSurfaceDetail\": \"%s\",\n"
        "  \"sceneSaberSurfaceDetail\": \"%s\",\n"
        "  \"sceneRoomSourcePathFingerprint\": \"%s\",\n"
        "  \"sceneSaberSourcePathFingerprint\": \"%s\",\n"
        "  \"sceneRoomAssetFailureCode\": \"%s\",\n"
        "  \"sceneSaberAssetFailureCode\": \"%s\"\n"
        "}\n",
        kSessionRunContextSchema,
        static_cast<unsigned long long>(recordingSessionId),
        failure.stage, failure.resultKind, static_cast<int>(failure.result),
        static_cast<unsigned>(failure.nativeStage), failureMessage.c_str(), failureDetail.c_str(),
        failure.textTruncated ? "true" : "false",
        sessionInterpretationKindName(context.interpretationKind),
        context.gameplayDerivationRevision,
        kGameplayDerivationRevisionName,
        kAttackSchedulePolicyName,
        kAttackExposurePolicyName,
        context.saberContactMode, context.saberContactBladeRadiusM,
        context.playerTurnMaxDegreesPerSecond,
        context.saberImpactResponse, context.saberRestitution, context.saberBoltMassKg,
        context.saberImpactSmoothing, context.saberReturnAim,
        context.saberFriendlyReturnImmune ? "true" : "false",
        context.meleeContactModel, context.meleeBodyRadiusM, context.meleeHeadReachRadiusM,
        kBasicTrainingPolicyName, basicResearchPolicyName(context.basicResearchPolicy),
        basicExerciseName(context.basicTrainingInitial.exercise),
        static_cast<unsigned>(context.basicTrainingInitial.coverage),
        static_cast<double>(context.basicTrainingInitial.centerAzimuthDegrees),
        context.basicTrainingInitial.encounterSeed,
        static_cast<unsigned long long>(context.replayIdentity.sessionId),
        context.replayIdentity.trackingFormatVersion,
        context.replayIdentity.persistedFrameSize,
        context.selectedMode, context.objective, context.objectiveGoal,
        context.campaignStartLevel, context.carriedFocus,
        context.focusPolicyState,
        context.focusWarmUp ? "true" : "false",
        context.movementDerivationRevision,
        kMovementDerivationRevisionName,
        context.guidedReachCalibrationEnabled ? "true" : "false",
        context.liveReachReferenceStartupM,
        context.liveReachReferenceFinalM,
        context.guidedReachCalibrationAttempts,
        context.guidedReachCalibrationCommits,
        context.guidedReachCalibrationInterruptions,
        context.guidedReachCalibrationLastReferenceM,
        context.tuningReachEmphasis, context.tuningSymmetryEmphasis,
        context.tuningSmoothnessEmphasis,
        context.sourceTimeLimitSeconds,
        context.mockControllerDropout ? "true" : "false",
        context.mockHeadsetDropout ? "true" : "false",
        context.recordingPolicy, context.recordingState,
        static_cast<unsigned long long>(context.recordedTrackingFrames),
        context.completedSessionSteps,
        context.trackingSourceTransitions,
        context.trackingSourceMixed ? "true" : "false",
        context.careerSourceEligibility,
        context.sourceElapsedSeconds,
        context.rulesElapsedSeconds, context.skippedSourceSeconds,
        context.presentationSubmittedFrames, context.presentationConfirmedFrames,
        context.presentationSubmittedRecreatedFrames,
        context.presentationSkippedZeroExtentFrames,
        context.presentationSkippedSwapchainRecreatedFrames,
        context.presentationSkippedRenderTargetRebuildFrames,
        context.presentationSkippedImageUnavailableFrames,
        context.presentationSubmittedRecreationDeferredFrames,
        context.presentationSurfaceReplacementRequiredFrames,
        context.presentationDeviceReconstructionRequiredFrames,
        context.presentationSuspendedHostSteps,
        context.presentationRetirementStatus,
        context.presentationRetirementResult,
        context.screenshotEvidenceStatus,
        context.screenshotEvidenceDetail,
        sessionTerminationReasonName(context.terminationReason),
        context.requestedDesktopQuality, context.effectiveDesktopQuality,
        context.requestedGraphicsProfile, context.requestedGraphicsDetail,
        context.effectiveGraphicsProfile, context.effectiveGraphicsDetail,
        static_cast<unsigned long long>(context.graphicsQualityRequestSerial),
        static_cast<unsigned long long>(context.graphicsQualityGeneration),
        context.graphicsQualityAppliedTransitions,
        context.graphicsQualityRejectedRequests,
        context.graphicsQualitySupersededRequests,
        context.meshAmbientProbe,
        context.sceneRoomAsset, context.sceneSaberAsset,
        context.sceneRoomSurfaceDetail, context.sceneSaberSurfaceDetail,
        context.sceneRoomSourcePathFingerprint,
        context.sceneSaberSourcePathFingerprint,
        context.sceneRoomAssetFailureCode,
        context.sceneSaberAssetFailureCode);
    if (ok) *ok = fit;
    return std::string(buf);
}

inline bool writeSessionRunContext(const std::string& path, const SessionRunContext& context,
                                   uint64_t recordingSessionId = 0) {
    bool fit = true;
    const std::string json = sessionRunContextJson(context, &fit, recordingSessionId);
    return fit && writeSidecarText(path, json);
}

}  // namespace mdojo
