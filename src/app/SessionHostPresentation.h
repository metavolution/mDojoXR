#pragma once

// ============================================================================
// [EDUCATIONAL: Post-Step Presentation Projection & Shared Host Service Spine]
// ----------------------------------------------------------------------------
// Architectural Invariant:
//   Once `admitHostStep()` commits an authoritative `CompletedStep`, both
//   Desktop (GLFW/WSI) and Quest (Android/OpenXR) execute the same shared
//   host-presentation lifecycle while keeping their native window/compositor
//   event loops explicit:
//     0. `serviceHostGraphicsQuality`: Coalesce pending `GraphicsQualityControl`
//        intent inside a `HostPresentationTimingScope(QualityReplacement)`,
//        notify `GfxProfileWindow::workloadChanged()` when the effective GPU
//        recipe changes, refresh `sceneAssets`, and log standardized status.
//     1. `prepareDojoFramePresentation`: Project the frozen `CompletedStep`
//        into transient visual/audio histories (`SaberTrail`, `GameplayImpactFx`,
//        `PresentationFeedback`, `SpatialCoachingIntent`) without mutating
//        session truth.
//     2. `formatHostHudBanners` & `applyDojoPresentationSlice`: Format the
//        shared training-focus and session-progress banners and emit the shared
//        Dojo gameplay draw list (`drawDojoGameplay`) inside the active
//        renderer frame callback before platform-specific 2D/3D HUD composition.
//     3. `noteAcceptedStep`: Record frame-submission outcome, cadence intervals,
//        CPU/GPU phase timing, and bounded `GfxProfileWindow` samples—or record
//        presentation suspension (`observePresentationSuspension` +
//        `gfxProfile.interrupt()`) when no frame receipt was produced.
//     4. `reportHostTermination` & `routePresentationStepFailure`: After
//        durable run termination has had first refusal on ending the session
//        cleanly, emit canonical termination diagnostics or map any presentation
//        recovery admission/reconstruction fault into `SessionRunResult::failHost`.
// ============================================================================

#include <cstdio>
#include <cstdint>
#include <optional>
#include <string_view>

#include "app/FrameStats.h"
#include "app/GfxProfileReport.h"
#include "app/GraphicsQualityControl.h"
#include "app/OperationalFailure.h"
#include "app/PresentationFrameReceipt.h"
#include "app/PresentationOutcomeSummary.h"
#include "app/RunObjective.h"
#include "app/RunStepClock.h"
#include "app/RunTermination.h"
#include "app/SessionExecution.h"
#include "app/SessionPresentationState.h"
#include "app/SessionRunResult.h"
#include "audio/AudioEngine.h"
#include "mgfx/Drawable.h"
#include "render/DojoGameplayDraw.h"
#include "training/SanctuaryFocusHarmony.h"
#include "training/TrainingFocus.h"

namespace mdojo {

enum class PresentationStepFailure : std::uint8_t {
    None,
    InvalidHostState,
    MissingRecoveryContext,
    RecoveryAdmissionFailed,
    RecoveryNotScheduled,
    ReconstructionFailed,
};

struct HostHudBanners {
    char focusBanner[64] = {};
    char sessionProgress[64] = {};
};

template <typename PresentationRuntime>
[[nodiscard]] inline std::optional<GraphicsQualityTransitionReceipt>
serviceHostGraphicsQuality(GraphicsQualityControl& graphicsQuality,
                           PresentationRuntime& presentation,
                           SessionRunResult& result,
                           const char* hostPrefix = "") {
    if (!graphicsQuality.hasPending()) {
        return std::nullopt;
    }

    HostPresentationTimingScope qualityTiming(
        result.frameAttemptTimingStats,
        HostPresentationOperation::QualityReplacement);
    const std::optional<GraphicsQualityTransitionReceipt> transition =
        graphicsQuality.service([&](ResolvedGraphicsQuality requested) {
            return presentation.transitionGraphicsQuality(requested);
        });
    qualityTiming.finish();

    if (transition) {
        const std::string_view effectiveName = graphicsSelectionName(
            transition->effective.profile, transition->effective.detail);
        if (transition->status == GraphicsQualityTransitionStatus::Applied) {
            result.gfxProfile.workloadChanged();
            result.sceneAssets = presentation.sceneAssetStatus();
            std::printf(
                "[mdojoxr] %sgraphics applied: %.*s (run generation %llu, "
                "renderer ownership %s, phase %s)\n",
                hostPrefix != nullptr ? hostPrefix : "",
                static_cast<int>(effectiveName.size()), effectiveName.data(),
                static_cast<unsigned long long>(
                    graphicsQuality.snapshot().effectiveGeneration),
                transition->rendererOwnershipChanged ? "changed" : "compatible",
                graphicsQualityTransitionPhaseName(transition->phase));
        } else if (transition->status == GraphicsQualityTransitionStatus::Rejected) {
            std::fprintf(
                stderr,
                "[mdojoxr] %sgraphics request rejected; keeping %.*s (phase %s): %s%s\n",
                hostPrefix != nullptr ? hostPrefix : "",
                static_cast<int>(effectiveName.size()), effectiveName.data(),
                graphicsQualityTransitionPhaseName(transition->phase),
                transition->diagnostic[0] == '\0'
                    ? graphicsQualityTransitionFailureName(transition->failure)
                    : transition->diagnostic.data(),
                transition->diagnosticTruncated ? " [diagnostic truncated]" : "");
        }
    }
    return transition;
}

[[nodiscard]] inline HostHudBanners formatHostHudBanners(
    const FocusPlan& focusPlan,
    const RunObjective& objective,
    int sessionSeconds,
    const SessionSnapshot& liveSession,
    double simulationTimeSeconds) noexcept {
    HostHudBanners banners{};
    if (!formatFocusProgressBanner(focusPlan, liveSession.movement,
                                   banners.focusBanner,
                                   sizeof(banners.focusBanner))) {
        std::snprintf(banners.focusBanner, sizeof(banners.focusBanner), "%s",
                      focusPlan.title);
    }
    const std::uint32_t objectiveProgress = runObjectiveProgress(
        objective, liveSession.combat.score,
        liveSession.combat.holdsCompleted);
    if (!formatRunSessionProgress(sessionSeconds, objective, objectiveProgress,
                                  simulationTimeSeconds,
                                  banners.sessionProgress,
                                  sizeof(banners.sessionProgress))) {
        banners.sessionProgress[0] = '\0';
    }
    return banners;
}

// Host-neutral per-step sanctuary resonance projection over a completed
// `SessionPresentationFrame` and `FocusPlan`. Pure, allocation-free, and
// side-effect-free on durable session or capture state.
[[nodiscard]] inline SanctuaryFrameResonance resolveHostSanctuaryResonance(
    const room03b2::Recipe& baseRecipe,
    const FocusPlan& focusPlan,
    const SessionPresentationFrame& projection) noexcept {
    return resolveSessionSanctuaryResonance(
        baseRecipe, projection.session, projection.snapshot.movement,
        focusPlan, projection.spatialCoaching);
}

[[nodiscard]] inline std::optional<SanctuaryFrameResonance>
resolveHostSanctuaryResonanceForRoom(
    std::string_view roomAssetPath,
    const FocusPlan& focusPlan,
    const SessionPresentationFrame& projection) noexcept {
    return resolveSanctuaryResonanceForRoomUri(
        roomAssetPath, projection.session, projection.snapshot.movement,
        focusPlan, projection.spatialCoaching);
}

inline void reportHostTermination(
    SessionTerminationReason reason,
    const RunTerminationPolicy& policy,
    std::uint32_t completedSteps,
    const SessionSnapshot* liveSession = nullptr,
    bool questHost = false) noexcept {
    switch (reason) {
        case SessionTerminationReason::FrameLimit:
            std::printf("[mdojoxr] max-frames %d reached%s, exiting\n",
                        policy.maxFrames, questHost ? " on Quest" : "");
            break;
        case SessionTerminationReason::SourceTimeLimit:
            std::printf("[mdojoxr] session-seconds %d reached%s, exiting\n",
                        policy.sessionSeconds, questHost ? " on Quest" : "");
            break;
        case SessionTerminationReason::WallTimeLimit:
            std::printf("[mdojoxr] wall-time limit reached%s, exiting\n",
                        questHost ? " on Quest" : "");
            break;
        case SessionTerminationReason::RecordingFailed:
            std::fprintf(
                stderr,
                "[mdojoxr] required recording failed%s, exiting cleanly\n",
                questHost ? " on Quest" : "");
            break;
        case SessionTerminationReason::ReplayComplete:
            if (questHost) {
                std::printf("[mdojoxr] replay completed on Quest after %u frames\n",
                            completedSteps);
            } else {
                std::printf("[mdojoxr] replay-once completed after %u frames\n",
                            completedSteps);
            }
            break;
        case SessionTerminationReason::GameplayComplete:
            if (questHost || liveSession == nullptr) {
                std::printf("[mdojoxr] Quest run completed after %u frames\n",
                            completedSteps);
            } else {
                std::printf("[mdojoxr] run complete (%s) after %u frames\n",
                            liveSession->combat.defeated ? "defeated" : "cleared",
                            completedSteps);
            }
            break;
        case SessionTerminationReason::HostFailure:
        case SessionTerminationReason::WindowClosed:
            break;
    }
}

[[nodiscard]] inline SessionPresentationFrame prepareDojoFramePresentation(
    SessionPresentationState& presentationState,
    const SessionExecution::CompletedStep& runStep,
    audio::AudioEngine& audio) {
    return presentationState.observe(runStep, audio);
}

// The returned frame borrows runStep. Preserve that lifetime requirement at
// this host-facing wrapper as well as on SessionPresentationState::observe.
SessionPresentationFrame prepareDojoFramePresentation(
    SessionPresentationState&, SessionExecution::CompletedStep&&,
    audio::AudioEngine&) = delete;
SessionPresentationFrame prepareDojoFramePresentation(
    SessionPresentationState&, const SessionExecution::CompletedStep&&,
    audio::AudioEngine&) = delete;

inline void applyDojoPresentationSlice(
    mgfx::Drawable& draw,
    const DojoGameplayDrawResources& gameplayDraw,
    const SessionPresentationFrame& projection,
    const SessionPresentationState& presentationState,
    float floorY = kRoom01sTargetAuthoredFloorY) {
    drawDojoGameplay(draw, gameplayDraw, projection.session,
                     projection.spatialCoaching, projection.tracking,
                     presentationState.saberTrail(),
                     presentationState.impactFx(), floorY);
}

inline void noteAcceptedStep(
    const std::optional<FrameReceipt>& receipt,
    bool hasAcceptedCadenceSample,
    double acceptedStepSeconds,
    PresentationOutcomeSummary& presentation,
    SubmittedFrameStats& submittedFrameStats,
    SubmittedFramePhaseStats& submittedFramePhaseStats,
    FrameAttemptTimingStats& frameAttemptTimingStats,
    GfxProfileWindow* gfxProfile = nullptr) {
    if (!receipt.has_value()) {
        presentation.observePresentationSuspension();
        if (gfxProfile != nullptr) {
            gfxProfile->interrupt();
        }
        return;
    }

    const bool submitted = receipt->queueSubmissionAccepted;
    presentation.observe(receipt->outcome, submitted);
    if (hasAcceptedCadenceSample) {
        submittedFrameStats.observe(submitted, acceptedStepSeconds);
    }
    submittedFramePhaseStats.observe(submitted, receipt->timing);
    frameAttemptTimingStats.observe(receipt->timing,
                                    receipt->beginGeneration.device);
    if (gfxProfile != nullptr) {
        gfxProfile->observe(receipt->timing, receipt->beginGeneration.device);
    }
}

inline void noteAcceptedStep(
    const std::optional<FrameReceipt>& receipt,
    const RunStepClockSample& clockSample,
    SessionRunResult& result) {
    noteAcceptedStep(receipt, clockSample.hasPreviousAccepted,
                     clockSample.secondsSincePreviousAccepted,
                     result.presentation, result.submittedFrameStats,
                     result.submittedFramePhaseStats,
                     result.frameAttemptTimingStats, &result.gfxProfile);
}

[[nodiscard]] inline bool routePresentationStepFailure(
    SessionRunResult& result,
    PresentationStepFailure failure,
    const char* detail = nullptr,
    std::int32_t recoveryCode = 0) noexcept {
    switch (failure) {
        case PresentationStepFailure::None:
            return true;
        case PresentationStepFailure::InvalidHostState:
            result.failHost(OperationalFailureStage::SessionExecution,
                            "invalid desktop presentation state");
            return false;
        case PresentationStepFailure::MissingRecoveryContext:
            result.failHost(
                OperationalFailureStage::PresentationRecovery,
                "recovery requires a frame receipt and presentation island");
            return false;
        case PresentationStepFailure::RecoveryAdmissionFailed:
            result.failHost(OperationalFailureStage::PresentationRecovery,
                            "recovery admission failed", detail,
                            OperationalResultKind::RecoveryResult, recoveryCode);
            return false;
        case PresentationStepFailure::RecoveryNotScheduled:
            result.failHost(
                OperationalFailureStage::PresentationRecovery,
                "recovery admission did not schedule reconstruction");
            return false;
        case PresentationStepFailure::ReconstructionFailed:
            result.failHost(OperationalFailureStage::PresentationRecovery,
                            "reconstruction failed", detail,
                            OperationalResultKind::RecoveryResult, recoveryCode);
            return false;
    }
    return false;
}

}  // namespace mdojo
