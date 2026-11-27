#pragma once

// Pure composition half of the standalone Quest HUD.
//
// Completed session/tracking truth is converted into at most three immutable
// text-line values here. The draw adapter owns only mGFX submission and color
// realization. Keeping the priority/format policy out of QuestHudDraw prevents
// renderer mechanics from becoming a second drill/combat/tracking authority.
//
// This remains intentionally Quest-specific. Desktop has different operator /
// diagnostic presentation needs and should not be forced through a shared HUD
// abstraction merely because both hosts display text.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdint>
#include <string_view>

#include "render/DojoHud.h"
#include "render/QuestExerciseControlView.h"
#include "render/FlowProgressText.h"
#include "render/MovementCoachingPolicy.h"
#include "render/MixedDrillGuidance.h"
#include "render/ReachExplorationText.h"
#include "render/QuestThreatAttention.h"
#include "render/TrackingResumeView.h"
#include "session/SessionReadView.h"
#include "tracking/TrackingFrame.h"

namespace mdojo {

enum class QuestHudTone : std::uint8_t {
    Primary,
    Stats,
    StatsDamaged,
    StatsCritical,
    Health,
    Energy,
    EnergyEmpty,
    RecordingWarning,
    TrackingWarning,
    Recovery,
    EnergyWarning,
    Success,
    Threat,
    Charge,
    ReturnShot,
    ResearchExercise,
    ExerciseSelection,
    MeleeRev,
    MeleeDash,
    MeleeStopped,
    ArcadeCut,
    ReachPhase,
    DefensePhase,
    MixedPhase,
    MovementPrompt,
    FocusReach,
    FocusSymmetry,
    FocusSmoothness,
    ControlHint,
};

struct QuestHudLine {
    std::array<char, 128> text{};
    float x = 34.0f;
    float y = 42.0f;
    float size = 30.0f;
    QuestHudTone tone = QuestHudTone::Primary;
};

struct QuestHudComposition {
    static constexpr std::size_t kMaxLines = 3;

    std::array<QuestHudLine, kMaxLines> lines{};
    std::size_t lineCount = 0;

    template <class... Args>
    void append(float y, float size, QuestHudTone tone,
                const char* format, Args... args) noexcept {
        if (lineCount >= lines.size()) return;
        QuestHudLine& line = lines[lineCount++];
        line.y = y;
        line.size = size;
        line.tone = tone;
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wformat-security"
#pragma clang diagnostic ignored "-Wformat-nonliteral"
#endif
        std::snprintf(line.text.data(), line.text.size(), format, args...);
#if defined(__clang__)
#pragma clang diagnostic pop
#endif
    }
};

namespace detail {

inline QuestHudTone questHudStatsTone(const HudModel& hud) noexcept {
    if (hud.playerHitFlash01 > 0.0f) return QuestHudTone::StatsDamaged;
    if (hud.maxHealth > 0.0f && hud.health / hud.maxHealth <= 0.25f) {
        return QuestHudTone::StatsCritical;
    }
    return QuestHudTone::Stats;
}

inline void appendQuestHudPrimary(QuestHudComposition& composition,
                                  const SessionReadView& session) noexcept {
    const HudModel& hud = session.hudModel();
    if (session.flowProgress.available) {
        if (session.flowProgress.complete)
            composition.append(42.0f, 27.0f, QuestHudTone::Success, "FLOW COMPLETE");
        else
            composition.append(42.0f, 27.0f, QuestHudTone::Primary, "%.*s",
                               static_cast<int>(sizeof(hud.levelLabel)), hud.levelLabel);
        char text[64];
        if (formatFlowProgress(session.flowProgress, text, sizeof(text)))
            composition.append(80.0f, 24.0f, QuestHudTone::Stats, "%s", text);
        return;
    }
    if (session.basicTraining.available && session.basicTraining.meleeAvailable) {
        // Research capability may execute a Deflection block with LEGACY
        // contact; never label that block as an arcade-model cutting exercise.
        // The normal, research-disabled Deflection HUD remains unchanged.
        const BasicExercise exercise = session.basicTraining.policy.exercise;
        composition.append(42.0f, 29.0f, QuestHudTone::ResearchExercise,
                           "RESEARCH %s B%u  %s",
                           exercise == BasicExercise::Melee ? "MELEE"
                               : exercise == BasicExercise::Mixed ? "MIXED" : "DEFLECTION",
                           session.basicTraining.blockIndex,
                           exercise == BasicExercise::Deflection ? "LEGACY" : "ARCADE MODEL");
        composition.append(80.0f, 24.0f, questHudStatsTone(hud),
                           "SCORE %u  MODEL CUTS %u  HP %.0f  EN %.0f",
                           hud.score, session.basicTraining.modeledCutKillsInBlock,
                           static_cast<double>(hud.health),
                           static_cast<double>(hud.energy));
        return;
    }
    if (session.basicDrill.available) {
        switch (session.basicDrill.phase) {
            case BasicDrillPhase::Reach:
                composition.append(42.0f, 30.0f, QuestHudTone::Primary,
                                   "DRILL %u   REACH %u/%u",
                                   session.basicDrill.drillIndex,
                                   session.basicDrill.targetHits,
                                   session.basicDrill.targetHitGoal);
                break;
            case BasicDrillPhase::Defense:
                composition.append(42.0f, 30.0f, QuestHudTone::Primary,
                                   "DRILL %u   DEFEND %u/%u",
                                   session.basicDrill.drillIndex,
                                   session.basicDrill.defenses,
                                   session.basicDrill.defenseGoal);
                break;
            case BasicDrillPhase::Mixed:
                composition.append(42.0f, 30.0f, QuestHudTone::Primary,
                                   "DRILL %u   MIX T%u/%u D%u/%u",
                                   session.basicDrill.drillIndex,
                                   session.basicDrill.targetHits,
                                   session.basicDrill.targetHitGoal,
                                   session.basicDrill.defenses,
                                   session.basicDrill.defenseGoal);
                break;
        }
        composition.append(80.0f, 25.0f,
                           questHudStatsTone(hud),
                           "SCORE %u   COMBO %u   HP %.0f   EN %.0f",
                           hud.score, hud.combo,
                           static_cast<double>(hud.health),
                           static_cast<double>(hud.energy));
        return;
    }

    if (session.practiceRound.available) {
        composition.append(42.0f, 30.0f, QuestHudTone::Primary,
                           "ROUND %u   TARGET %u/%u",
                           session.practiceRound.roundIndex,
                           session.practiceRound.targetHits,
                           session.practiceRound.targetHitGoal);
        composition.append(80.0f, 25.0f,
                           questHudStatsTone(hud),
                           "SCORE %u   COMBO %u   HP %.0f   EN %.0f",
                           hud.score, hud.combo,
                           static_cast<double>(hud.health),
                           static_cast<double>(hud.energy));
        return;
    }

    // Non-Basic modes already publish their exercise/stage instruction in the
    // shared HUD model. Keep that authoritative text visible on the headset,
    // with one stats row and the existing final warning/feedback slot.
    const bool hasInstruction = hud.levelLabel[0] != '\0';
    if (hasInstruction) {
        composition.append(42.0f, 27.0f, QuestHudTone::Primary, "%.*s",
                           static_cast<int>(sizeof(hud.levelLabel)), hud.levelLabel);
    }
    composition.append(hasInstruction ? 80.0f : 42.0f, hasInstruction ? 25.0f : 30.0f,
                       questHudStatsTone(hud),
                       "SCORE %u   COMBO %u   HP %.0f   EN %.0f",
                       hud.score, hud.combo,
                       static_cast<double>(hud.health),
                       static_cast<double>(hud.energy));
}

// Returns true only when an urgent warning claims the status line. Keeping
// this stage separate prevents new routine feedback from bypassing warnings.
[[nodiscard]] inline bool appendQuestHudWarning(
    QuestHudComposition& composition,
    const SessionReadView& session,
    const TrackingFrame& tracking,
    bool recordingFailed,
    const QuestThreatAttentionView& attention) noexcept {
    constexpr float kStatusY = 118.0f;

    // This priority order is headset presentation policy only. Every branch
    // describes already-completed truth; none may gate gameplay or mutate the
    // curriculum/combat/tracking owners that produced it.
    if (recordingFailed) {
        composition.append(kStatusY, 25.0f, QuestHudTone::RecordingWarning,
                           "RECORDING FAILED");
        return true;
    }
    if (tracking.headsetTracked == 0) {
        composition.append(kStatusY, 23.0f, QuestHudTone::TrackingWarning,
                           "HEAD TRACKING LOST - HOLD STILL");
        return true;
    }
    if (tracking.rightControllerTracked == 0) {
        if (session.basicPlayer.available && session.basicPlayer.interactionPaused) {
            composition.append(kStatusY, 23.0f, QuestHudTone::TrackingWarning,
                               "RIGHT CONTROLLER LOST - PLAY PAUSED");
        } else {
            composition.append(kStatusY, 25.0f, QuestHudTone::TrackingWarning,
                               "RIGHT CONTROLLER LOST");
        }
        return true;
    }
    if (session.basicPlayer.available && session.basicPlayer.recovering) {
        composition.append(kStatusY, 27.0f, QuestHudTone::Recovery,
                           "RECOVERING  %.1fs   FALLS %u",
                           static_cast<double>(session.basicPlayer.recoverySecondsRemaining),
                           session.basicPlayer.defeats);
        return true;
    }
    if (session.basicTraining.available &&
        session.basicTraining.policy.exercise != BasicExercise::Deflection &&
        session.combat.available) {
        // Research exercises add specific threat text; ordinary Deflection
        // warnings below retain the same priority over drill/control feedback.
        // The same third line remains reserved for tracking/recording/recovery.
        if (session.combat.dashingBuzzsaws > 0 ||
            session.combat.incomingBolts > 0) {
            // A count says a threat is active, not which of two attacks needs
            // nearer-term attention. This strictly read-side, head-conditioned
            // projection ranks HUD emphasis, never the combat outcome. Missing
            // head/velocity information retains the older broad warnings.
            const QuestMixedThreatReadability threat = attention.supplied
                ? attention.assessment : assessQuestMixedThreats(session.combat, tracking);
            if (session.combat.dashingBuzzsaws > 0 &&
                session.combat.incomingBolts > 0) {
                const QuestMixedThreatPriority priority = attention.supplied
                    ? attention.priority : chooseQuestMixedThreatPriority(threat);
                switch (priority) {
                    case QuestMixedThreatPriority::BoltFirst:
                        composition.append(kStatusY, 25.0f, QuestHudTone::Threat,
                                           "BOLT NEAR - BUZZSAW DASH ACTIVE");
                        return true;
                    case QuestMixedThreatPriority::DashFirst:
                        composition.append(kStatusY, 25.0f, QuestHudTone::MeleeDash,
                                           "BUZZSAW CLOSE - %u BOLT(S) ACTIVE",
                                           session.combat.incomingBolts);
                        return true;
                    case QuestMixedThreatPriority::BothNear:
                        composition.append(kStatusY, 25.0f, QuestHudTone::MeleeDash,
                                           "BOLT + BUZZSAW CLOSE - DEFEND");
                        return true;
                    case QuestMixedThreatPriority::BroadWarning:
                        composition.append(kStatusY, 25.0f, QuestHudTone::MeleeDash,
                                           "BUZZSAW DASH + %u INCOMING BOLT(S)",
                                           session.combat.incomingBolts);
                        return true;
                }
            }
            if (session.combat.dashingBuzzsaws > 0) {
                composition.append(kStatusY, 26.0f, QuestHudTone::MeleeDash,
                    threat.dashNear ? "BUZZSAW CLOSE - MOVE OR INTERCEPT"
                                    : "BUZZSAW DASH - MOVE OR INTERCEPT");
                return true;
            }
            if (session.combat.incomingBolts > 0) {
                if (threat.boltNear) {
                    composition.append(kStatusY, 26.0f, QuestHudTone::Threat,
                                       "BOLT NEAR - DEFLECT NOW");
                } else {
                    composition.append(kStatusY, 26.0f, QuestHudTone::Threat,
                                       "DEFLECT %u INCOMING",
                                       session.combat.incomingBolts);
                }
                return true;
            }
        }
        if (session.combat.revvingBuzzsaws > 0) {
            if (session.combat.chargingMarksmen > 0) {
                composition.append(kStatusY, 25.0f, QuestHudTone::MeleeRev,
                                   "BUZZSAW REV + MARKSMAN CHARGING");
            } else {
                composition.append(kStatusY, 25.0f, QuestHudTone::MeleeRev,
                                   "BUZZSAW REVVING - PREPARE");
            }
            return true;
        }
        if (session.combat.chargingMarksmen > 0) {
            composition.append(kStatusY, 25.0f, QuestHudTone::Charge,
                               "MARKSMAN CHARGING - PREPARE TO DEFLECT");
            return true;
        }
    }
    // Default Basic and research Deflection must not hide an active attack
    // behind a curriculum milestone, exercise receipt, or positive return.
    if (session.combat.available && session.combat.incomingBolts > 0) {
        composition.append(kStatusY, 26.0f, QuestHudTone::Threat,
                           "DEFLECT  %u INCOMING",
                           session.combat.incomingBolts);
        return true;
    }
    if (session.combat.available && session.combat.chargingMarksmen > 0) {
        composition.append(kStatusY, 25.0f, QuestHudTone::Charge,
                           "MARKSMAN CHARGING");
        return true;
    }
    const HudModel& hud = session.hudModel();
    if (hud.maxEnergy > 0.0f && hud.energy / hud.maxEnergy <= 0.15f) {
        composition.append(kStatusY, 24.0f, QuestHudTone::EnergyWarning,
                           "GUARD ENERGY LOW  %.0f%%",
                           static_cast<double>(100.0f * hud.energy / hud.maxEnergy));
        return true;
    }
    return false;
}

inline void appendQuestHudFeedback(
    QuestHudComposition& composition,
    const SessionReadView& session,
    const TrackingFrame& tracking,
    const QuestExerciseSwitchView& exerciseControl,
    const TrackingResumeView& trackingResume) noexcept {
    constexpr float kStatusY = 118.0f;

    // The warning stage already ran. Completed Flow has no next movement task,
    // even if analytics still retains a prompt from its last observed interval.
    if (session.flowProgress.available && session.flowProgress.complete) return;

    // These acknowledge completed contacts; they are not urgent warnings.
    if (session.basicTraining.available &&
        session.basicTraining.policy.exercise != BasicExercise::Deflection &&
        session.combat.available) {
        if (session.combat.modeledArcadeCutFlashes > 0) {
            composition.append(kStatusY, 26.0f, QuestHudTone::ArcadeCut,
                               "ARCADE MODEL CUT CONFIRMED");
            return;
        }
        if (session.combat.ungradedMeleeStops > 0) {
            composition.append(kStatusY, 25.0f, QuestHudTone::MeleeStopped,
                               "INTERCEPTED - NO CUT");
            return;
        }
    }
    // Live exercise-selection feedback is host presentation, not a new game
    // policy. Actual threats and recording/tracking/recovery/energy warnings
    // above retain priority over a control notice or held-button progress hint.
    if (exerciseControl.enabled && exerciseControl.notice) {
        const char* target = basicExerciseName(exerciseControl.requested);
        switch (exerciseControl.request) {
            case BasicTrainingRequest::Queued:
                composition.append(kStatusY, 23.0f, QuestHudTone::ExerciseSelection,
                                   "EXERCISE QUEUED: %s", target);
                return;
            case BasicTrainingRequest::Committed:
                composition.append(kStatusY, 23.0f, QuestHudTone::ExerciseSelection,
                                   "EXERCISE ACTIVE: %s", target);
                return;
            case BasicTrainingRequest::HistoryFull:
                composition.append(kStatusY, 23.0f, QuestHudTone::ExerciseSelection,
                                   "EXERCISE HISTORY FULL (8 BLOCKS)");
                return;
            case BasicTrainingRequest::Busy:
                composition.append(kStatusY, 23.0f, QuestHudTone::ExerciseSelection,
                                   "EXERCISE CHANGE STILL PENDING");
                return;
            case BasicTrainingRequest::InvalidPolicy:
            case BasicTrainingRequest::Unavailable:
            case BasicTrainingRequest::NotBasic:
                composition.append(kStatusY, 23.0f, QuestHudTone::ExerciseSelection,
                                   "EXERCISE CHANGE UNAVAILABLE");
                return;
            case BasicTrainingRequest::Unchanged:
                composition.append(kStatusY, 23.0f, QuestHudTone::ExerciseSelection,
                                   "EXERCISE ALREADY ACTIVE: %s", target);
                return;
            case BasicTrainingRequest::None: break;
        }
    }
    if (exerciseControl.enabled && exerciseControl.holding) {
        const BasicExercise next =
            nextQuestResearchExercise(session.basicTraining.policy.exercise);
        composition.append(kStatusY, 23.0f, QuestHudTone::ExerciseSelection,
                           "HOLD RIGHT A %u%%  -> %s",
                           exerciseControl.holdProgressPercent(),
                           basicExerciseName(next));
        return;
    }
    if (session.basicDrill.available &&
        session.basicDrill.completionFlash01 > 0.0f &&
        session.basicDrill.completedDrills > 0) {
        composition.append(kStatusY, 27.0f, QuestHudTone::Success,
                           "DRILL %u COMPLETE",
                           session.basicDrill.completedDrills);
        return;
    }
    if (!session.basicDrill.available && session.practiceRound.available &&
        session.practiceRound.completionFlash01 > 0.0f &&
        session.practiceRound.completedRounds > 0) {
        composition.append(kStatusY, 27.0f, QuestHudTone::Success,
                           "ROUND %u COMPLETE",
                           session.practiceRound.completedRounds);
        return;
    }
    if (session.combat.available && session.combat.returningBolts > 0) {
        composition.append(kStatusY, 24.0f, QuestHudTone::ReturnShot,
                           "RETURN SHOT");
        return;
    }
    // Bounded shared presentation state, below urgent completed warnings and
    // above ordinary coaching. Recheck current readiness to reject stale views.
    if (trackingResume.visible && session.basicPlayer.available && session.saberValid &&
        !session.basicPlayer.interactionPaused && !session.basicPlayer.recovering &&
        !session.runComplete &&
        tracking.sourceKind == static_cast<uint8_t>(TrackingSourceKind::LiveXR)) {
        composition.append(kStatusY, 23.0f, QuestHudTone::Success,
                           "TRACKING READY - RESUME GENTLY");
        return;
    }
    if (session.basicDrill.available && session.basicDrill.phaseFlash01 > 0.0f) {
        switch (session.basicDrill.phase) {
            case BasicDrillPhase::Reach:
                composition.append(kStatusY, 26.0f, QuestHudTone::ReachPhase,
                                   "REACH PHASE");
                return;
            case BasicDrillPhase::Defense:
                composition.append(kStatusY, 26.0f, QuestHudTone::DefensePhase,
                                   "DEFENSE PHASE");
                return;
            case BasicDrillPhase::Mixed:
                composition.append(kStatusY, 26.0f, QuestHudTone::MixedPhase,
                                   "MIXED PHASE");
                return;
        }
    }

    // The mode knows why this exercise is blocked. Keep its current correction
    // ahead of generic analytics coaching, below the existing urgent warnings.
    if (flowNeedsCurrentGuidance(session.flowProgress)) {
        char text[64];
        if (formatFlowGuidance(session.flowProgress, text, sizeof(text)))
            composition.append(kStatusY, 22.0f, QuestHudTone::MovementPrompt, "%s", text);
        return;
    }
    // Tracking can be present even when the completed gameplay view has no
    // valid saber. Avoid inviting Basic actions until that domain fact recovers;
    // warning and exercise/phase notices above retain their existing priority.
    if (session.basicPlayer.available && session.basicDrill.available &&
        !session.flowProgress.available && movementCoachingAllowed(session) &&
        !session.saberValid &&
        !(session.basicTraining.available && session.basicTraining.meleeAvailable)) {
        composition.append(kStatusY, 22.0f, QuestHudTone::ControlHint,
                           "SABER UNAVAILABLE");
        return;
    }
    const MovementPromptId coachingPrompt = movementCoachingPrompt(session);
    // A stale off-hand prompt or carried symmetry focus must not ask a Basic
    // player to use an unavailable controller. This is presentation-only:
    // saber deflections remain valid and the domain still owns tracking and
    // curriculum state. Research and Flow keep their own exercise guidance.
    const bool basicLeftGuardUnavailable = session.basicPlayer.available &&
        session.basicDrill.available && session.combat.available && session.saberValid &&
        !session.flowProgress.available &&
        !(session.basicTraining.available && session.basicTraining.meleeAvailable) &&
        movementCoachingAllowed(session) && tracking.headsetTracked &&
        tracking.rightControllerTracked && !tracking.leftControllerTracked;
    constexpr const char* kLeftGuardFallback = "LEFT UNTRACKED - DEFLECT WITH SABER";
    if (basicLeftGuardUnavailable &&
        (coachingPrompt == MovementPromptId::OffHandPassive ||
         coachingPrompt == MovementPromptId::HandAsymmetry)) {
        composition.append(kStatusY, 22.0f, QuestHudTone::ControlHint,
                           "%s", kLeftGuardFallback);
        return;
    }
    if (coachingPrompt != MovementPromptId::None) {
        // Immediate live coaching is more actionable than carried focus text,
        // but remains below recording/tracking failures, combat threats, and a
        // just-entered drill phase in the headset attention budget.
        composition.append(kStatusY, 22.0f, QuestHudTone::MovementPrompt,
                           "%s", movementPromptText(coachingPrompt));
        return;
    }

    if (session.flowProgress.available) {
        char text[64];
        if (formatFlowGuidance(session.flowProgress, text, sizeof(text)))
            composition.append(kStatusY, 22.0f, QuestHudTone::ControlHint, "%s", text);
        return;
    }
    // Quiet/terminal states cannot fall through to a generic invitation to
    // swing or raise a guard after their analytics prompt was suppressed.
    if (!movementCoachingAllowed(session)) return;

    if (session.basicDrill.available &&
        session.basicDrill.focusStrength01 > 0.0f) {
        // Cross-session focus is resolved before gameplay. The HUD explains
        // that bounded bias only when it matches the current phase and no live
        // corrective prompt currently owns the coaching slot.
        switch (session.basicDrill.focus) {
            case BasicDrillFocus::Reach:
                if (session.basicDrill.phase != BasicDrillPhase::Defense) {
                    composition.append(kStatusY, 22.0f, QuestHudTone::FocusReach,
                                       "FOCUS: COLD REACH ZONES");
                    return;
                }
                break;
            case BasicDrillFocus::Symmetry:
                if (session.basicDrill.phase != BasicDrillPhase::Reach) {
                    composition.append(kStatusY, 22.0f, QuestHudTone::FocusSymmetry,
                                       "%s", basicLeftGuardUnavailable
                                           ? kLeftGuardFallback : "FOCUS: OFF-HAND BLOCKS");
                    return;
                }
                break;
            case BasicDrillFocus::Smoothness:
                if (session.basicDrill.phase != BasicDrillPhase::Defense) {
                    composition.append(kStatusY, 22.0f, QuestHudTone::FocusSmoothness,
                                       "FOCUS: SMOOTH ARCS");
                    return;
                }
                break;
            case BasicDrillFocus::None:
                break;
        }
    }

    if (exerciseControl.enabled) {
        const BasicExercise next =
            nextQuestResearchExercise(session.basicTraining.policy.exercise);
        composition.append(kStatusY, 22.0f, QuestHudTone::ControlHint,
                           "HOLD RIGHT A 1.1S FOR %s", basicExerciseName(next));
        return;
    }
    const BasicQuietGuidance quietGuidance = resolveBasicQuietGuidance(session);
    if (const char* hint = quietGuidance.finalCreditHint) {
        const auto tone = session.basicDrill.phase == BasicDrillPhase::Defense
            ? QuestHudTone::DefensePhase : QuestHudTone::ReachPhase;
        composition.append(kStatusY, 22.0f, tone, "%s", hint);
        return;
    }
    // In Mixed, one curriculum goal can finish before the other. Explain the
    // remaining work only in the quiet status slot; the counters remain owned
    // by the drill and do not change target or defense mechanics.
    if (mixedDrillGuidanceAllowed(session.basicTraining)) {
        if (const char* hint = mixedDrillRemainingGoal(session.basicDrill)) {
            const auto remaining = mixedDrillRemainingObjective(session.basicDrill);
            const auto tone = remaining == MixedDrillObjective::Defense ? QuestHudTone::DefensePhase
                : remaining == MixedDrillObjective::Reach ? QuestHudTone::ReachPhase
                                                         : QuestHudTone::MixedPhase;
            composition.append(kStatusY, 22.0f, tone, "%s", hint);
            return;
        }
    }
    if (const auto* exploration = quietGuidance.exploration) {
        char text[64];
        if (formatReachExploration(*exploration, text, sizeof(text))) {
            composition.append(kStatusY, 22.0f,
                               exploration->complete() ? QuestHudTone::Success
                                                       : QuestHudTone::FocusReach,
                               "%s", text);
            return;
        }
    }
    composition.append(kStatusY, 22.0f, QuestHudTone::ControlHint,
                       "%s", basicLeftGuardUnavailable ? kLeftGuardFallback
                           : "SWING RIGHT SABER   RAISE LEFT TO BLOCK");
}

// A deliberate exercise change must remain visible when an active research
// threat legitimately owns the third line. Mirror a SMALL, explicitly labeled
// control receipt into the research header instead of stealing the warning,
// expanding the three-line HUD, or retaining a stale combat message.
//
// Recording/tracking/recovery warnings never qualify: they must keep their
// established safety priority, and a controller hold cannot be admitted while
// its required live tracking provenance is unavailable.
[[nodiscard]] inline bool questHudCombatOwnsStatus(QuestHudTone tone) noexcept {
    switch (tone) {
        case QuestHudTone::Threat:
        case QuestHudTone::Charge:
        case QuestHudTone::MeleeRev:
        case QuestHudTone::MeleeDash:
        case QuestHudTone::MeleeStopped:
        case QuestHudTone::ArcadeCut:
            return true;
        default:
            return false;
    }
}

inline void retainQuestResearchControlInHeader(
    QuestHudComposition& composition,
    const SessionReadView& session,
    const TrackingFrame& tracking,
    const QuestExerciseSwitchView& control) noexcept {
    if (composition.lineCount != QuestHudComposition::kMaxLines ||
        !questHudCombatOwnsStatus(composition.lines[2].tone) ||
        !control.enabled || (!control.notice && !control.holding) ||
        tracking.headsetTracked == 0 || tracking.rightControllerTracked == 0 ||
        !session.basicTraining.available || !session.basicTraining.meleeAvailable ||
        composition.lines[0].tone != QuestHudTone::ResearchExercise) return;

    QuestHudLine& header = composition.lines[0];
    const BasicExercise current = session.basicTraining.policy.exercise;
    const char* model = current == BasicExercise::Deflection ? "LEGACY" : "ARCADE";
    const char* exercise = current == BasicExercise::Melee ? "MELEE"
        : current == BasicExercise::Mixed ? "MIXED" : "DEFLECTION";
    const unsigned block = session.basicTraining.blockIndex;
    const char* target = control.requested == BasicExercise::Melee ? "MELEE"
        : control.requested == BasicExercise::Mixed ? "MIXED" : "DEFLECTION";

    if (control.notice) {
        switch (control.request) {
            case BasicTrainingRequest::Queued:
                std::snprintf(header.text.data(), header.text.size(),
                              "RESEARCH %s B%u %s | QUEUED %s",
                              exercise, block, model, target);
                return;
            case BasicTrainingRequest::Committed:
                std::snprintf(header.text.data(), header.text.size(),
                              "RESEARCH %s B%u %s | ACTIVE %s",
                              exercise, block, model, target);
                return;
            case BasicTrainingRequest::HistoryFull:
                std::snprintf(header.text.data(), header.text.size(),
                              "RESEARCH %s B%u %s | HISTORY FULL",
                              exercise, block, model);
                return;
            case BasicTrainingRequest::Busy:
                std::snprintf(header.text.data(), header.text.size(),
                              "RESEARCH %s B%u %s | SWITCH PENDING",
                              exercise, block, model);
                return;
            case BasicTrainingRequest::Unchanged:
                std::snprintf(header.text.data(), header.text.size(),
                              "RESEARCH %s B%u %s | ALREADY %s",
                              exercise, block, model, target);
                return;
            case BasicTrainingRequest::InvalidPolicy:
            case BasicTrainingRequest::Unavailable:
            case BasicTrainingRequest::NotBasic:
                std::snprintf(header.text.data(), header.text.size(),
                              "RESEARCH %s B%u %s | CHANGE UNAVAILABLE",
                              exercise, block, model);
                return;
            case BasicTrainingRequest::None:
                break;
        }
    }
    if (control.holding) {
        std::snprintf(header.text.data(), header.text.size(),
                      "RESEARCH %s B%u %s | A %u%% TO %s",
                      exercise, block, model, control.holdProgressPercent(),
                      nextQuestResearchExercise(current) == BasicExercise::Melee ? "MELEE"
                          : nextQuestResearchExercise(current) == BasicExercise::Mixed
                              ? "MIXED" : "DEFLECTION");
    }
}

// The host supplies already-formatted operator progress. Keep app policy out
// of this read-only adapter, and preserve both the stats row and urgent status
// row. Append only a complete suffix: truncation must never obscure the mode
// instruction or a research-control receipt already admitted to the header.
inline void retainQuestRunProgressInHeader(
    QuestHudComposition& composition, std::string_view progress) noexcept {
    if (progress.empty() || composition.lineCount == 0) return;

    QuestHudLine& header = composition.lines[0];
    const auto end = std::find(header.text.begin(), header.text.end(), '\0');
    const std::size_t length = static_cast<std::size_t>(end - header.text.begin());
    constexpr std::size_t kSeparatorLength = 3; // " | "
    const std::size_t remaining = header.text.size() - length;
    if (remaining <= kSeparatorLength ||
        progress.size() >= remaining - kSeparatorLength) return;

    std::snprintf(header.text.data() + length, remaining, " | %.*s",
                  static_cast<int>(progress.size()), progress.data());
    header.size = std::min(header.size, 25.0f);
}

}  // namespace detail

// Normal headset play keeps only the two essential values. The full
// operator composition remains available to diagnostics and other consumers.
[[nodiscard]] inline QuestHudComposition composeQuestMinimalHud(
    const SessionReadView& session) noexcept {
    QuestHudComposition composition;
    const HudModel& model = session.hudModel();
    char bar[hud::kBarSlots + 4];
    hud::barInto(bar, sizeof(bar), hud::barFraction(model.health, model.maxHealth));
    const auto healthTone = detail::questHudStatsTone(model);
    composition.append(42.0f, 30.0f,
                       healthTone == QuestHudTone::Stats ? QuestHudTone::Health : healthTone,
                       "<HP> %s %3.0f", bar, static_cast<double>(model.health));
    hud::barInto(bar, sizeof(bar), hud::barFraction(model.energy, model.maxEnergy));
    composition.append(82.0f, 30.0f,
                       model.energy > 0.0f ? QuestHudTone::Energy : QuestHudTone::EnergyEmpty,
                       "<EN> %s %3.0f", bar, static_cast<double>(model.energy));
    return composition;
}

[[nodiscard]] inline QuestHudComposition composeQuestHud(
    const SessionReadView& session,
    const TrackingFrame& tracking,
    bool recordingFailed,
    const QuestExerciseSwitchView& exerciseControl = {},
    const QuestThreatAttentionView& attention = {},
    const TrackingResumeView& trackingResume = {},
    std::string_view sessionProgress = {}) noexcept {
    QuestHudComposition composition;
    detail::appendQuestHudPrimary(composition, session);
    // One explicit priority boundary: routine feedback cannot hide an urgent
    // warning. Both stages consume completed read values, never game authority.
    if (!detail::appendQuestHudWarning(
            composition, session, tracking, recordingFailed, attention)) {
        detail::appendQuestHudFeedback(
            composition, session, tracking, exerciseControl, trackingResume);
    }
    detail::retainQuestResearchControlInHeader(
        composition, session, tracking, exerciseControl);
    detail::retainQuestRunProgressInHeader(composition, sessionProgress);
    return composition;
}

}  // namespace mdojo
