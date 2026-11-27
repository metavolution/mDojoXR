#pragma once

// Pure composition half of the desktop HUD. It turns read-only session,
// tracking, and app presentation facts into a bounded layout plus the exact
// one-shot notice-admission facts their owners need. Rendering remains in
// DojoHudDraw.h, keeping this policy headless and contract-testable.

#include <cstdint>

#include "render/DojoHud.h"
#include "render/FlowProgressText.h"
#include "render/MixedDrillGuidance.h"
#include "render/ReachExplorationText.h"

namespace mdojo {

struct HudFramebufferExtent {
    uint32_t width = 0;
    uint32_t height = 0;
};

// The desktop preview's normal path should show the scene, not permanently
// occupy it with operator provenance. Detailed composition remains available
// for review/diagnostic callers; recovery notices are never detail-dependent.
enum class DojoHudDetail : uint8_t {
    CompactPreview,
    Operator,
};

struct DojoHudCompositionInput {
    const HudModel&      model;
    const TrackingFrame& tracking;
    HudFramebufferExtent framebufferExtent{};
    const char*          trainingFocusTitle = nullptr;
    const BasicTrainingModel* basicTraining = nullptr;
    const char*          achievementBanner = nullptr;
    const char*          sessionProgress = nullptr;
    const char*          sceneAssetStatus = nullptr;
    const char*          meshAmbientProbe = nullptr;
    uint32_t             trackingSourceTransitions = 0;
    float                reachFocusConfidence = 0.0f;
    const ReachFocusHint* reachFocus = nullptr;
    GuidedReachCalibrationState guidedReachCalibration{};
    MovementPromptId      movementPrompt = MovementPromptId::None;
    DojoHudDetail         detail = DojoHudDetail::Operator;
    bool                 sceneAssetFallback = false;
    bool                 reachFocusHintValid = false;
    bool                 recordingFailed = false;
    bool                 trackingSourceTransition = false;
    bool                 trackingRecovery = false;
    bool                 presentationRecovery = false;
    bool                 replayPresentation = false;
    const ReachExplorationModel* reachExploration = nullptr;
    const char*          basicFinalCreditHint = nullptr;
    const FlowProgressModel* flowProgress = nullptr;
    const BasicDrillModel* basicDrill = nullptr;
};

// Admission is intentionally not called "rendered": it means the line made
// the fixed layout and will be submitted by the draw adapter, while the frame
// outcome remains the renderer's separate submission authority.
struct DojoHudNoticeAdmission {
    bool trackingTransition = false;
    bool trackingRecovery = false;
    bool presentationRecovery = false;
};

struct DojoHudComposition {
    HudLayout              layout;
    DojoHudNoticeAdmission noticeAdmission;
};

[[nodiscard]] inline DojoHudComposition composeDojoHud(
    const DojoHudCompositionInput& input) {
    DojoHudComposition composition;
    const float fbWidth = static_cast<float>(input.framebufferExtent.width);
    const float fbHeight = static_cast<float>(input.framebufferExtent.height);
    composition.layout = buildDojoHud(input.model, fbWidth, fbHeight);
    if (input.basicTraining != nullptr && input.basicTraining->available &&
        input.basicTraining->policy.exercise != BasicExercise::Deflection &&
        fbWidth > 2.0f * hud::kMarginPx) {
        // Opt-in research truth from the completed step; no host-local mode
        // estimation and no permanent extra line for normal Deflection.
        if (HudLine* line = composition.layout.add()) {
            std::snprintf(line->text, sizeof(line->text),
                          "RESEARCH %s B%u  MODEL CUTS %u",
                          input.basicTraining->policy.exercise == BasicExercise::Melee
                              ? "MELEE" : "MIXED",
                          input.basicTraining->blockIndex,
                          input.basicTraining->modeledCutKillsInBlock);
            line->anchorPx = {hud::kMarginPx,
                              hud::kMarginPx + 3.0f * hud::kLineGapPx};
            line->pxSize = hud::fitTextPx(line->text, hud::kTextPx,
                                          fbWidth - 2.0f * hud::kMarginPx);
            line->color = {0.42f, 0.94f, 0.95f, 1.0f};
        }
    }

    const bool operatorDetail = input.detail == DojoHudDetail::Operator;
    const bool trackingNeedsAttention =
        trackingHudHealthForFrame(input.tracking) != TrackingHudHealth::Ready ||
        input.recordingFailed;
    if (operatorDetail || trackingNeedsAttention) {
        appendTrackingStatus(composition.layout, input.tracking,
                             trackingHudSourceForFrame(input.tracking, input.replayPresentation),
                             fbWidth, fbHeight, input.recordingFailed);
    }
    if (operatorDetail) {
        appendTrackingSourceContinuity(composition.layout, input.trackingSourceTransitions,
                                       fbWidth, fbHeight);
        appendReachMapCalibration(composition.layout, input.reachFocusHintValid,
                                  input.reachFocusConfidence, fbWidth, fbHeight);
        if (input.reachFocus != nullptr) {
            appendReachFocusGuidance(composition.layout, *input.reachFocus,
                                     input.movementPrompt, input.tracking, fbWidth, fbHeight);
        }
    }
    // Explicit body-reach acquisition is actionable operator/player feedback,
    // not verbose provenance. Keep it visible in the compact desktop preview
    // whenever the protocol was enabled.
    appendGuidedReachCalibration(composition.layout, input.guidedReachCalibration,
                                 fbWidth, fbHeight);
    appendWorldInteractionPause(composition.layout, input.tracking, fbWidth, fbHeight);
    composition.noticeAdmission.trackingTransition = appendTrackingTransitionBanner(
        composition.layout, input.trackingSourceTransition, fbWidth, fbHeight);
    composition.noticeAdmission.trackingRecovery = appendTrackingRecoveryBanner(
        composition.layout, input.trackingRecovery, fbWidth, fbHeight);
    composition.noticeAdmission.presentationRecovery = appendPresentationRecoveryBanner(
        composition.layout, input.presentationRecovery, fbWidth, fbHeight);
    if (operatorDetail) {
        appendTrainingFocusBanner(composition.layout, input.trainingFocusTitle,
                                  input.replayPresentation, input.model.levelLabel[0] != '\0',
                                  fbWidth);
        appendAchievementBanner(composition.layout, input.achievementBanner, fbWidth);
        appendSceneAssetStatus(composition.layout, input.sceneAssetStatus,
                               input.sceneAssetFallback, fbWidth);
        // Session progress and ambient probes are operator provenance. Keep
        // their priority order when the fixed normal-line budget is saturated.
        appendSessionProgress(composition.layout, input.sessionProgress);
        appendMeshAmbientProbeStatus(composition.layout, input.meshAmbientProbe, fbWidth);
    }
    // Exercise navigation stays available in the compact preview. Suppress
    // optional guidance while tracking, recording or recovery needs attention.
    if (input.flowProgress != nullptr && input.flowProgress->available &&
        fbWidth > 2.0f * hud::kMarginPx && fbHeight > 6.0f * hud::kLineGapPx &&
        !trackingNeedsAttention &&
        (input.movementPrompt == MovementPromptId::None || input.flowProgress->complete ||
         flowNeedsCurrentGuidance(*input.flowProgress)) &&
        !input.trackingSourceTransition && !input.trackingRecovery && !input.presentationRecovery &&
        input.guidedReachCalibration.phase == GuidedReachCalibrationPhase::Disabled) {
        char text[64];
        const float y = hud::kMarginPx + 3.0f * hud::kLineGapPx + 12.0f;
        if (formatFlowProgress(*input.flowProgress, text, sizeof(text)))
            (void)appendCenteredHudLine(composition.layout, text, fbWidth, y,
                input.flowProgress->complete ? hud::kAchievementColor : hud::kFocusColor,
                hud::fitTextPx(text, 24.0f, fbWidth - 2.0f * hud::kMarginPx));
        if (formatFlowGuidance(*input.flowProgress, text, sizeof(text)))
            (void)appendCenteredHudLine(composition.layout, text, fbWidth, y + hud::kLineGapPx,
                hud::kFocusColor,
                hud::fitTextPx(text, 22.0f, fbWidth - 2.0f * hud::kMarginPx));
    }
    // Admit optional observation feedback last. The normal-line budget cannot
    // consume the three reserved recovery slots. Suppress it while another
    // immediate instruction or warning needs the player's attention.
    if ((input.reachExploration != nullptr || input.basicFinalCreditHint != nullptr) &&
        fbWidth > 2.0f * hud::kMarginPx &&
        !trackingNeedsAttention &&
        input.movementPrompt == MovementPromptId::None &&
        !input.trackingSourceTransition && !input.trackingRecovery &&
        !input.presentationRecovery &&
        input.guidedReachCalibration.phase == GuidedReachCalibrationPhase::Disabled &&
        !(input.model.maxHealth > 0.0f && input.model.health <= 0.25f * input.model.maxHealth) &&
        !(input.model.maxEnergy > 0.0f && input.model.energy <= 0.15f * input.model.maxEnergy)) {
        char text[64];
        const bool allowMixedGuidance = !input.basicTraining ||
            mixedDrillGuidanceAllowed(*input.basicTraining);
        const char* mixedHint = allowMixedGuidance && input.basicDrill
            ? mixedDrillRemainingGoal(*input.basicDrill) : nullptr;
        const char* hint = input.basicFinalCreditHint ? input.basicFinalCreditHint : mixedHint;
        const bool showHint = hint != nullptr;
        const bool hasText = showHint
            ? std::snprintf(text, sizeof(text), "%s%s",
                            input.replayPresentation ? "REPLAY " : "", hint) > 0
            : input.reachExploration && formatReachExploration(
                *input.reachExploration, text, sizeof(text), input.replayPresentation);
        if (hasText)
            (void)appendCenteredHudLine(composition.layout, text, fbWidth, fbHeight * 0.40f,
                                       !showHint && input.reachExploration->complete()
                                           ? hud::kAchievementColor : hud::kFocusColor,
                                       hud::fitTextPx(text, 24.0f,
                                                      fbWidth - 2.0f * hud::kMarginPx));
    }
    return composition;
}

}  // namespace mdojo
