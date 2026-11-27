#pragma once

// App/session policy and observed outcomes retained beside a run. This is review
// provenance, not gameplay or raw tracking truth; persistence only serializes it.

#include <cstdint>
#include <array>
#include "gameplay/SaberContactPolicy.h"
#include "gameplay/PlayerTurnPolicy.h"
#include "gameplay/BasicTrainingPolicy.h"
#include "gameplay/SaberImpactPolicy.h"
#include "gameplay/combat/MeleeSpherePolicy.h"
#include "gameplay/combat/AttackScheduleState.h"

#include "session/SessionInterpretation.h"
#include "session/SessionTermination.h"
#include "tracking/ReplayRecordingIdentity.h"

namespace mdojo {

// Review-only copy, independent of app exception/native-resource types. Tags
// describe observed failures; they never choose session termination or policy.
struct SessionFailureEvidence {
    char stage[32] = "none";
    char resultKind[16] = "none";
    int32_t result = 0;
    uint32_t nativeStage = 0;
    std::array<char, 256> message{};
    std::array<char, 128> detail{};
    bool textTruncated = false;
};

struct SessionRunContext {
    SessionFailureEvidence firstOperationalFailure{};
    // Durable semantic claim for this execution. Replay means today's rules
    // reinterpret historical canonical evidence; it never claims to reproduce
    // the historical derived result.
    SessionInterpretationKind interpretationKind =
        SessionInterpretationKind::OriginatingEvaluation;
    uint32_t gameplayDerivationRevision = 0;
    char combatAttackSchedule[24] = "fair-pressure-v1";
    char saberContactMode[16] = "minimal";
    float saberContactBladeRadiusM = saberContactRadius(SaberContactMode::MinimalForgiveness);
    float playerTurnMaxDegreesPerSecond = kPlayerTurnMaxDegreesPerSecond;
    char saberImpactResponse[24] = "moving-surface-v1";
    float saberRestitution = SaberImpactPolicy::kRestitution;
    float saberBoltMassKg = SaberImpactPolicy::kBoltMassKg;
    char saberImpactSmoothing[8] = "off";
    char saberReturnAim[8] = "none";
    bool saberFriendlyReturnImmune = SaberImpactPolicy::kFriendlyReturnImmune;
    char meleeContactModel[24] = "sphere-toi-v1";
    float meleeBodyRadiusM = MeleeSpherePolicy::kBodyRadiusM;
    float meleeHeadReachRadiusM = MeleeSpherePolicy::kHeadReachRadiusM;
    // Resolved initial policy only; actual changes are combat-summary blocks.
    BasicTrainingPolicy basicTrainingInitial{};
    // Resolved run-wide permission; concrete collision/cut rule is per-exercise
    // and retained with every executed Basic training block.
    BasicResearchPolicy basicResearchPolicy = BasicResearchPolicy::Disabled;
    ReplayRecordingIdentity replayIdentity{};
    char selectedMode[16] = "basic";
    char objective[16] = "none";
    uint32_t objectiveGoal = 0;
    char campaignStartLevel[16] = "none";
    char carriedFocus[16] = "balanced";
    char focusPolicyState[16] = "baseline";
    bool focusWarmUp = false;
    // Semantic revision of the movement derivation algorithms used by this
    // run. This is review provenance only; analytics remain code-owned.
    uint32_t movementDerivationRevision = 0;
    // Run-level acquisition provenance is descriptive only. Per-frame
    // BodyCalibration remains the authority for which denominator applied.
    bool guidedReachCalibrationEnabled = false;
    // Review-only acquisition summary. These values describe how the live
    // denominator entered the run; per-frame BodyCalibration remains truth.
    float liveReachReferenceStartupM = 0.0f;
    float liveReachReferenceFinalM = 0.0f;
    uint32_t guidedReachCalibrationAttempts = 0;
    uint32_t guidedReachCalibrationCommits = 0;
    uint32_t guidedReachCalibrationInterruptions = 0;
    float guidedReachCalibrationLastReferenceM = 0.0f;
    float tuningReachEmphasis = 0.0f;
    float tuningSymmetryEmphasis = 0.0f;
    float tuningSmoothnessEmphasis = 0.0f;
    uint32_t sourceTimeLimitSeconds = 0;
    bool mockControllerDropout = false;
    bool mockHeadsetDropout = false;
    char recordingPolicy[16] = "disabled";
    char recordingState[16] = "disabled";
    // Raw recorder count and completed domain-step count are intentionally
    // separate. A host failure may capture one canonical frame before rules
    // complete its evaluation, so treating either as the other would make
    // review provenance misleading.
    uint64_t recordedTrackingFrames = 0;
    uint32_t completedSessionSteps = 0;
    // Derived only from accepted frame provenance. A mixed source does not
    // invalidate raw capture, but it makes cross-source movement aggregates
    // unsuitable for interpretation as one physically continuous source.
    uint32_t trackingSourceTransitions = 0;
    bool trackingSourceMixed = false;
    // Narrow eligibility provenance for the career source-continuity gate.
    // "eligible" means the run used one accepted source; "mixed-source"
    // means its raw evidence remains reviewable but may not advance career
    // progression. Other eligibility gates (incomplete or uncommitted
    // outcome) remain SessionOutcome-owned and are intentionally not claimed
    // by this source-specific field.
    char careerSourceEligibility[16] = "eligible";
    double sourceElapsedSeconds = 0.0;
    double rulesElapsedSeconds = 0.0;
    double skippedSourceSeconds = 0.0;
    uint32_t presentationSubmittedFrames = 0;
    uint32_t presentationConfirmedFrames = 0;
    uint32_t presentationSubmittedRecreatedFrames = 0;
    uint32_t presentationSkippedZeroExtentFrames = 0;
    uint32_t presentationSkippedSwapchainRecreatedFrames = 0;
    // Renderer preparation failed before command recording; this remains
    // presentation provenance and never changes tracking or gameplay truth.
    uint32_t presentationSkippedRenderTargetRebuildFrames = 0;
    uint32_t presentationSkippedImageUnavailableFrames = 0;
    uint32_t presentationSubmittedRecreationDeferredFrames = 0;
    uint32_t presentationSurfaceReplacementRequiredFrames = 0;
    uint32_t presentationDeviceReconstructionRequiredFrames = 0;
    // Counted by the host only when a canonical session step ran without a
    // live presentation island. This is not a renderer outcome.
    uint32_t presentationSuspendedHostSteps = 0;
    // Explicit post-run presentation-island teardown evidence. A failure here
    // may make the process exit non-zero, but the already-resolved session
    // termination reason remains authoritative for durable session semantics.
    char presentationRetirementStatus[16] = "not-required";
    int32_t presentationRetirementResult = 0;
    // App-owned terminal state for an explicitly requested screenshot. This
    // explains missing optional presentation evidence without making a
    // screenshot outcome authoritative for tracking, rules, or recording.
    char screenshotEvidenceStatus[32] = "not-requested";
    // Stable app-owned explanation for the status (for example unsupported
    // readback format or an unsubmitted target step). It is review provenance,
    // never an input to gameplay, tracking, or recorder authority.
    char screenshotEvidenceDetail[40] = "not-requested";
    SessionTerminationReason terminationReason = SessionTerminationReason::WindowClosed;
    char requestedDesktopQuality[16] = "default";
    char effectiveDesktopQuality[16] = "standard";
    // Public Profile x Detail control-plane provenance. Unlike the legacy
    // fields above, these describe the final requested/effective live state
    // after any bounded in-session quality transitions.
    char requestedGraphicsProfile[12] = "mobile";
    char requestedGraphicsDetail[8] = "low";
    char effectiveGraphicsProfile[12] = "mobile";
    char effectiveGraphicsDetail[8] = "low";
    uint64_t graphicsQualityRequestSerial = 0;
    uint64_t graphicsQualityGeneration = 1;
    uint32_t graphicsQualityAppliedTransitions = 0;
    uint32_t graphicsQualityRejectedRequests = 0;
    uint32_t graphicsQualitySupersededRequests = 0;
    // Terminal effective presentation identity for the quarantined mesh-ambient
    // diagnostic. It is resolved against the final effective graphics generation;
    // "stable" remains the normal production path.
    char meshAmbientProbe[16] = "stable";
    char sceneRoomAsset[24] = "unknown";
    char sceneSaberAsset[24] = "unknown";
    // Compact evidence of the adopted asset's surface inputs. This documents
    // content detail for review; it does not claim final pixel quality or
    // become a renderer/material-policy input.
    char sceneRoomSurfaceDetail[24] = "not-available";
    char sceneSaberSurfaceDetail[24] = "not-available";
    // Deterministic selected-path tokens join a runtime scene receipt to a
    // preflight report without storing arbitrary local filesystem paths.
    char sceneRoomSourcePathFingerprint[17] = "not-selected";
    char sceneSaberSourcePathFingerprint[17] = "not-selected";
    // Stable fallback causes for tools/review. Free-form loader diagnostics
    // remain transient startup evidence and are intentionally not copied here.
    char sceneRoomAssetFailureCode[24] = "none";
    char sceneSaberAssetFailureCode[24] = "none";
};

}  // namespace mdojo
