#pragma once

// FlowGuideMode — a movement-wellness "flow" session: the project vision's
// yoga/qi-gong/posture/meditation pillar (docu/project-vision.txt, Project
// Identity), which until now existed only as MovementCoverage's passive
// coaching nudges layered under combat. This is the first *active* wellness
// GameSystem: no drones, no damage, no failure state — the player
// deliberately guides the saber tip through a calm, repeating breath-paced
// sequence of reach stations (centre -> overhead -> centre -> low guard ->
// centre -> wide left -> centre -> wide right -> repeat), each one keyed to
// the exact reach-envelope bands MovementCoverage already watches passively,
// so the two systems describe the same regions from two angles (guided vs.
// passive) instead of inventing a second vocabulary.
//
// Deliberately reuses existing universal components rather than adding new
// render/gameplay surface:
//   - Target + its existing hit-flash render path double as the "next
//     station" marker (DojoGameplayDraw::drawGameplayTarget already knows
//     how to draw one — zero new render code).
//   - SaberController still derives the blade so players keep the same
//     saber-in-hand feel; the blade *tip* is what touches a station.
//   - ComboMeter becomes the "flow streak": station touches extend it, and a
//     slow, hesitant pace naturally lets the chain lapse — the meter reads as
//     continuity of motion, not a penalty.
//   - MovementCoverage keeps running unmodified underneath — and this mode is
//     the consumer FlowQuality's live accessor was built for: measured swing
//     smoothness paces the session (see kJerkySettleSeconds below). Analytics
//     suggests, this mode decides; FlowQuality itself is never written to.
//
// gameplay-layer only (glm + the shared components). Deterministic: given the
// same tracking, the same station index / cycle count follow (no RNG, no wall
// clock). That is a local property; replay is motion review, not a historical
// outcome guarantee.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cmath>
#include <limits>
#include <span>
#include <utility>

#include <glm/glm.hpp>

#include "gameplay/ComboMeter.h"
#include "gameplay/GameSystem.h"
#include "gameplay/SaberController.h"
#include "gameplay/Target.h"
#include "movement/FlowQuality.h"
#include "movement/HandStep.h"
#include "movement/MovementCoverage.h"
#include "tracking/TrackingFrame.h"
#include "tracking/BodyPosture.h"
#include "tracking/TrackingPoseMath.h"

namespace mdojo {

class FlowGuideMode : public GameSystem {
public:
    // Descriptive completed-step feedback, never a second hold policy. Both
    // hosts receive its instruction through HudModel and its typed state
    // through FlowProgressModel. The public alias preserves existing callers.
    using HoldGuidance = FlowHoldGuidance;

    static constexpr float kBladeRadius  = SaberController::kBladeRadius;
    static constexpr float kMaxHealth    = 100.0f;
    static constexpr float kMaxEnergy    = SaberController::kMaxEnergy;
    static constexpr float kFlashSeconds = 0.25f;
    // Station touch radius: gentler than the combat practice target (0.12 m)
    // — this mode never punishes an imprecise reach.
    static constexpr float kStationRadius = 0.16f;
    // Breath-pause pacing — the wellness rules leg over measured flow. When
    // the session's smoothness average (past FlowQuality's honesty gate,
    // kMinVerdictSeconds) sits below the same threshold the coaching layer
    // uses (MovementCoverage::kJerkySmoothnessThreshold), each station touch
    // inserts one deliberate pause of this length before the next touch can
    // register: jerky movers are paced down toward slow continuous arcs.
    // Smooth movers flow through unthrottled, and below the verdict gate the
    // mode behaves exactly as it did before this pacing existed — an early
    // session is never throttled on a verdict-from-nothing.
    static constexpr float kJerkySettleSeconds = 2.0f;
    // Stillness hold — the meditation/posture leg of the wellness pillar,
    // the counterpart to the reach cycle's motion: after every completed
    // breath cycle the guide asks for one deliberate hold — saber tip
    // resting at the Centre station, hand quiet — before the next cycle
    // begins. "Quiet" is FlowQuality's own kStillSpeedMps, so a hold the
    // guide accepts is exactly what the analytics score as stillness.
    // Breaking the hold (moving, or drifting off the station) restarts it —
    // that IS the exercise — but a tracking dropout only pauses it, and a
    // teleport-sized step re-anchors without judgement (a glitch is not the
    // player fidgeting): the shared HandStepTracker guards supply exactly
    // that pause-don't-penalise behavior. Symmetry-focused sessions use the
    // same hold for both hands, with the off-hand in its shared raised posture.
    static constexpr float kHoldSeconds = 3.0f;
    // One calm expand/settle cycle for the station marker. The phase is
    // gameplay-owned only as a read-only exercise cue; it never changes touch
    // timing, hold acceptance, or the recorder's canonical tracking truth.
    static constexpr float kBreathCycleSeconds = 4.0f;
    // Smoothness focus asks for deliberately slower, more legible arcs. The
    // visual/HUD cycle therefore lengthens with the same bounded carry-over
    // signal that already opens the settle pause; neutral sessions retain the
    // authored four-second rhythm.
    static constexpr float kBreathCycleFocusGain = 0.5f;

    // `0` retains the open-ended research-flow behavior. A positive goal is
    // an authored curriculum endpoint: it is counted in complete cycles, not
    // mere station touches, so every final stillness hold remains part of the
    // movement exercise rather than being cut off at the last reach.
    explicit FlowGuideMode(uint32_t completionCycleGoal = 0)
        : m_completionCycleGoal(completionCycleGoal) {}

    // ── Cross-session focus response (gameplay/GameSystem.h SessionTuning) ────
    // The wellness session is the vision's designated movement trainer, so it
    // leans its OWN gentle mechanics toward the pillar the last session graded
    // weakest — never adding a failure state, only shaping emphasis:
    //   * reach      → ask for a fuller stretch into the extremity stations (a
    //                  slightly tighter touch radius on the non-Centre marks);
    //   * smoothness → open the session ALREADY breath-paced for deliberate
    //                  arcs, and lengthen each breath (the same settle mechanic
    //                  as kJerkySettleSeconds, seeded proactively rather than
    //                  only reacting to a live jerky verdict).
    //   * symmetry   → extremity stations become a gentle two-hand posture:
    //                  the tracked off-hand joins the existing engagement band
    //                  before a touch completes. Centre remains a rest point.
    // Every gain multiplies an emphasis that defaults to 0, so a neutral
    // session — the norm — behaves exactly as before.
    static constexpr float kReachRadiusTighten    = 0.35f;  // extremity shrink at full reach focus
    static constexpr float kMinStationRadius       = 0.10f;  // never tighter than this (still generous)
    static constexpr float kProactiveSettleSeconds = 0.8f;   // baseline breath opened by a smoothness focus
    static constexpr float kSettleEmphasisGain     = 0.5f;   // extra reactive-breath length at full focus
    static constexpr float kSymmetrySupportThreshold = 0.5f; // fractional tuning below this stays non-gating

    // Head-relative offsets for each station, chosen to land past
    // MovementCoverage's own reach-envelope thresholds (kOverheadBandM,
    // kLowBandM, kWideLateralM) so completing a station is, by construction,
    // also a fresh sweep through the region MovementCoverage watches.
    static glm::vec3 stationOffset(FlowStation s) {
        switch (s) {
            case FlowStation::Centre:    return glm::vec3( 0.00f, -0.25f, -0.35f);
            case FlowStation::Overhead:  return glm::vec3( 0.00f, +0.20f, -0.30f);
            case FlowStation::Low:       return glm::vec3( 0.00f, -0.45f, -0.30f);
            case FlowStation::WideLeft:  return glm::vec3(-0.40f, -0.25f, -0.30f);
            case FlowStation::WideRight: return glm::vec3(+0.40f, -0.25f, -0.30f);
        }
        return glm::vec3(0.0f);
    }

    static const char* stationLabel(FlowStation s) {
        return flowStationLabel(s);
    }

    // The target already pulses on this same normalized phase. Give a paced
    // player a compact, explicit instruction that agrees with that visual
    // cue, without making breath direction a gameplay condition.
    static const char* breathInstruction(float phase01) {
        const float phase = std::clamp(phase01, 0.0f, 1.0f);
        return phase < 0.5f ? "INHALE" : "EXHALE";
    }

    // One full breath cycle: extend, return to centre, extend, return... — a
    // qi-gong-style pattern rather than a bare round-robin of the four reach
    // directions, and it always ends on WideRight so the wrap back to index 0
    // (Centre) both starts the next cycle and completes this one.
    static constexpr std::array<FlowStation, 8> kSequence = {
        FlowStation::Centre, FlowStation::Overhead,
        FlowStation::Centre, FlowStation::Low,
        FlowStation::Centre, FlowStation::WideLeft,
        FlowStation::Centre, FlowStation::WideRight,
    };

    // ── GameSystem seam (substrate reads + movementSummary come from the
    //    base; only flow-session policy is answered here) ──────────────────
    const Target*       practiceTarget() const override { return &m_target; }
    std::span<const PresentationCue> presentationCues() const override {
        return std::span<const PresentationCue>(m_presentationCues).first(m_presentationCueCount);
    }
    float                targetFlash01() const override {
        return m_hitFlash > 0.0f ? m_hitFlash / kFlashSeconds : 0.0f;
    }
    float targetGuidancePhase01() const override { return m_breathPhase01; }

    FlowProgressModel flowProgress() const override {
        FlowProgressModel out;
        out.available = true;
        out.complete = runComplete();
        out.holding = m_inHold;
        out.bilateralHold = bilateralHoldRequired();
        out.completedCycles = m_holdsCompleted;
        out.cycleGoal = m_completionCycleGoal;
        out.cycleIndex = out.complete ||
            m_holdsCompleted == std::numeric_limits<uint32_t>::max()
            ? m_holdsCompleted : m_holdsCompleted + 1;
        out.stationCount = static_cast<uint32_t>(kSequence.size());
        out.stationNumber = m_inHold || out.complete
            ? out.stationCount : static_cast<uint32_t>(m_stationIndex + 1);
        out.nextIsHold = !m_inHold && !out.complete && m_stationIndex + 1 == kSequence.size();
        out.finalHold = m_inHold && !out.complete && m_completionCycleGoal > 0 &&
            m_holdsCompleted >= m_completionCycleGoal - 1;
        out.waitingForOffHand = m_waitingForOffHand;
        out.holdGuidance = m_holdGuidance;
        out.nextStation = m_inHold || out.complete
            ? FlowStation::Centre : kSequence[(m_stationIndex + 1) % kSequence.size()];
        out.holdProgress01 = out.complete ? 1.0f
            : std::clamp(m_holdProgress / kHoldSeconds, 0.0f, 1.0f);
        return out;
    }

    HudModel hud() const override {
        HudModel h;
        h.health    = kMaxHealth;
        h.maxHealth = kMaxHealth;
        h.energy    = m_saber.energy();
        h.maxEnergy = kMaxEnergy;
        h.score     = m_touches;
        h.combo     = m_flow.value();
        h.bestCombo = m_flow.best();
        if (runComplete()) {
            std::snprintf(h.levelLabel, sizeof(h.levelLabel), "FLOW COMPLETE");
        } else if (m_inHold) {
            writeHoldInstruction(h);
        } else if (m_waitingForOffHand) {
            std::snprintf(h.levelLabel, sizeof(h.levelLabel), "FLOW: RAISE OFFHAND");
        } else if (m_settleRemaining > 0.0f) {
            // The longest station label still fits this fixed POD field while
            // making the existing target-pulse phase useful as a calm cue.
            std::snprintf(h.levelLabel, sizeof(h.levelLabel), "FLOW: %s > %s",
                          breathInstruction(m_breathPhase01),
                          stationLabel(kSequence[m_stationIndex]));
        } else {
            std::snprintf(h.levelLabel, sizeof(h.levelLabel), "FLOW: %s",
                          stationLabel(kSequence[m_stationIndex]));
        }
        if (!runComplete())
            std::snprintf(h.movementPrompt, sizeof(h.movementPrompt), "%s",
                          movementPromptText(m_movement.activePrompt()));
        return h;
    }

    SessionSummary summary() const override {
        SessionSummary s;
        std::snprintf(s.mode, sizeof(s.mode), "wellness");
        std::snprintf(s.stage, sizeof(s.stage), "flow");
        s.score         = m_touches;
        s.bestCombo     = m_flow.best();
        s.hullRemaining = kMaxHealth;
        s.defeated      = false;              // wellness mode has no failure state
        s.stagesCleared = m_cyclesCompleted;   // full breath cycles completed
        s.holdsCompleted = m_holdsCompleted;   // stillness holds honoured
        return s;
    }

    bool runComplete() const override {
        // A completed hold is the last phase of a completed cycle. Testing
        // m_holdsCompleted avoids declaring the curriculum done in the frame
        // that merely enters its final stillness exercise.
        return m_completionCycleGoal > 0 && m_holdsCompleted >= m_completionCycleGoal;
    }

    // ── Concrete accessors for contract tests ────────────────────────────
    FlowStation currentStation() const { return kSequence[m_stationIndex]; }
    uint32_t    touches() const { return m_touches; }
    uint32_t    cyclesCompleted() const { return m_cyclesCompleted; }
    bool        settling() const { return m_settleRemaining > 0.0f; }
    bool        holding() const { return m_inHold; }
    uint32_t    holdsCompleted() const { return m_holdsCompleted; }
    float       holdProgressSeconds() const { return m_holdProgress; }
    HoldGuidance holdGuidance() const noexcept { return m_holdGuidance; }
    uint32_t    completionCycleGoal() const { return m_completionCycleGoal; }
    float       breathCycleSeconds() const { return effectiveBreathCycleSeconds(); }

private:
    // A stick turn changes world-space hand coordinates, not physical motion.
    // Preserve earned stillness and let this step re-anchor both hands; using
    // their old-world positions would manufacture a fidget or teleport.
    void onPlayerWorldChanged() override {
        invalidateHoldSteps();
        m_navigationRemapped = true;
    }

    // A source hand-off is equivalent to the dropout boundary already handled
    // in tick(): preserve the exercise, but never judge the first pose from a
    // new source as a continuation of the preceding stillness sample.
    void onKinematicContinuityBreak() override { invalidateHoldSteps(); }

    // Flow-session rules; the substrate has already advanced when the base
    // calls this — see GameSystem::update()'s frame contract.
    void tick(double /*appTime*/, float dt, const TrackingFrame& tracking) override {
        // Cues describe only this completed rule step. SessionReadView borrows
        // them until the next update; audio converts them to value requests.
        m_presentationCueCount = 0;
        const bool navigationRemapped = std::exchange(m_navigationRemapped, false);
        m_holdGuidance = HoldGuidance::None;
        const bool worldTracked = worldInteractionTracked(tracking);
        if (worldTracked) {
            const float visualDt = std::clamp(dt, 0.0f, FlowQuality::kMaxFrameDt);
            m_breathPhase01 = std::fmod(
                m_breathPhase01 + visualDt / effectiveBreathCycleSeconds(), 1.0f);
        }
        if (m_hitFlash > 0.0f) m_hitFlash -= dt;
        if (worldTracked && m_settleRemaining > 0.0f) m_settleRemaining -= dt;

        // Keep the last trustworthy marker in view during a head dropout;
        // moving it to recorder fallback coordinates would make the exercise
        // jump and could manufacture a station touch on recovery.
        if (tracking.headsetTracked != 0) {
            // GameSystem already mapped this pose into the player world.
            // Use the same level facing frame as movement coverage, so a turn
            // cannot send a lateral/forward training station behind the body.
            m_target.position = BodyPosture::headRelativePosition(
                tracking.headsetPose, stationOffset(kSequence[m_stationIndex]));
        }
        m_target.alive    = true;

        // A station touch or stillness hold is world-anchored training
        // progress. Pause it cleanly while the headset pose is unavailable,
        // and reset only local hand-step continuity so recovery cannot invent
        // a movement step. The existing saber/off-hand checks still own their
        // respective controller requirements.
        if (!worldTracked) {
            m_waitingForOffHand = false;
            if (m_inHold) m_holdGuidance = HoldGuidance::HeadLost;
            invalidateHoldSteps();
            return;
        }

        if (m_inHold) {
            updateHold(dt, tracking, navigationRemapped);
            return;
        }
        invalidateHoldSteps();  // hold-speed continuity only spans a hold

        const FlowStation station = kSequence[m_stationIndex];
        const bool requiresOffHand = symmetrySupportRequired(station);
        const bool offHandReady = !requiresOffHand || offHandEngaged(tracking);
        m_waitingForOffHand = requiresOffHand && !offHandReady;

        if (m_settleRemaining <= 0.0f && offHandReady && m_saber.valid() &&
            segmentPointDistance(m_saber.segment(), m_target.position) <=
                effectiveStationRadius(station) + kBladeRadius) {
            ++m_touches;
            m_hitFlash = kFlashSeconds;
            emitCue(CueId::WellnessStationReached);
            m_flow.extend();
            if (++m_stationIndex >= kSequence.size()) {
                m_stationIndex = 0;
                ++m_cyclesCompleted;
                // Cycle complete: ask for the stillness hold before the next
                // one. Index 0 is Centre, so the hold marker is already the
                // station the player just returned to.
                m_inHold       = true;
                m_holdProgress = 0.0f;
                m_holdGuidance = HoldGuidance::Acquiring;
            }
            // Measured-flow pacing (see kJerkySettleSeconds). A smoothness-
            // focused carry-over opens the session ALREADY breath-paced (the
            // proactive term); a live jerky verdict — never the absence of one
            // — earns the full, emphasis-lengthened breath. Neutral tuning
            // zeroes the proactive term and leaves the reactive path at its
            // original length, so a no-carry session paces exactly as before.
            float settle = kProactiveSettleSeconds * tuning().smoothnessEmphasis;
            const FlowQuality& flow = m_movement.flow();
            if (flow.evidenceSufficient() &&
                flow.smoothness01() < MovementCoverage::kJerkySmoothnessThreshold) {
                settle = std::max(settle, effectiveSettleSeconds());
            }
            if (!m_inHold && settle > 0.0f) {
                m_settleRemaining = settle;
                // The station chime confirms the completed reach; this paired
                // cue starts the next deliberate pause without making breath
                // direction a gameplay condition.
                emitBreathCue();
            }
        }
    }

    // One frame of the stillness hold. Progress accrues only while the blade
    // rests on the Centre marker AND the hand moves below FlowQuality's
    // stillness speed. Symmetry focus also requires a quiet raised off-hand.
    // Leaving or fidgeting restarts the hold, while the
    // anchor/dropout/teleport guards (movement/HandStep.h) merely pause it.
    void updateHold(float dt, const TrackingFrame& tracking, bool navigationRemapped) {
        const bool bilateral = bilateralHoldRequired();
        const bool offHandLost = bilateral && tracking.leftControllerTracked == 0;
        m_waitingForOffHand = bilateral && !offHandLost && !offHandEngaged(tracking);
        m_holdGuidance = !m_saber.valid() ? HoldGuidance::SaberLost
            : offHandLost ? HoldGuidance::OffHandLost
            : m_waitingForOffHand ? HoldGuidance::RaiseOffHand
            : navigationRemapped ? HoldGuidance::Turning : HoldGuidance::Acquiring;
        // Same hitch clamp as the analytics layer: one slow frame must not
        // gift a chunk of hold progress (or manufacture a fidget speed).
        dt = dt > FlowQuality::kMaxFrameDt ? FlowQuality::kMaxFrameDt : dt;
        if (dt <= 0.0f) return;

        glm::vec3 step{0.0f};
        const bool rightObserved = m_holdSteps.step(m_saber.valid(),
            posePosition(tracking.rightControllerPose), step);
        glm::vec3 leftStep{0.0f};
        // Observe both streams before returning: a paused hand must not leave
        // the other hand's anchor stale across an otherwise tracked interval.
        const bool leftObserved = !bilateral || m_holdLeftSteps.step(
            tracking.leftControllerTracked != 0,
            posePosition(tracking.leftControllerPose), leftStep);
        if (!bilateral) m_holdLeftSteps.invalidate();
        if (!rightObserved || !leftObserved) {
            return;  // dropout / anchor / teleport: pause, don't penalise
        }

        const bool atCentre =
            segmentPointDistance(m_saber.segment(), m_target.position) <=
                kStationRadius + kBladeRadius;
        const bool saberQuiet = glm::length(step) / dt <= FlowQuality::kStillSpeedMps;
        const bool offHandQuiet = !bilateral ||
            glm::length(leftStep) / dt <= FlowQuality::kStillSpeedMps;
        const bool atRest = atCentre && saberQuiet &&
            (!bilateral || (offHandEngaged(tracking) && offHandQuiet));
        if (!atRest) {  // the hold is broken, not the player: begin again
            m_holdGuidance = m_waitingForOffHand ? HoldGuidance::RaiseOffHand
                : !atCentre ? HoldGuidance::ReturnToCentre
                : !saberQuiet && !offHandQuiet ? HoldGuidance::SteadyBoth
                : !saberQuiet ? HoldGuidance::SteadySaber : HoldGuidance::SteadyOffHand;
            m_holdProgress = 0.0f;
            return;
        }

        m_holdGuidance = HoldGuidance::Holding;
        m_holdProgress += dt;
        if (m_holdProgress >= kHoldSeconds) {
            m_inHold       = false;
            m_holdGuidance = HoldGuidance::None;
            m_holdProgress = 0.0f;
            ++m_holdsCompleted;
            m_hitFlash = kFlashSeconds;
            emitCue(CueId::WellnessHoldComplete);
            m_flow.extend();  // deliberate stillness extends the flow streak too
        }
    }

    void writeHoldInstruction(HudModel& hud) const {
        const char* instruction = nullptr;
        switch (m_holdGuidance) {
            case HoldGuidance::Acquiring:
                std::snprintf(hud.levelLabel, sizeof(hud.levelLabel), "FLOW: HOLD %s - SETTLE",
                              bilateralHoldRequired() ? "BOTH" : "STILL");
                return;
            case HoldGuidance::Turning: instruction = "FLOW: TURNING - HOLD PAUSED"; break;
            case HoldGuidance::HeadLost: instruction = "FLOW: HEAD LOST - HOLD PAUSED"; break;
            case HoldGuidance::SaberLost: instruction = "FLOW: SABER LOST - HOLD PAUSED"; break;
            case HoldGuidance::OffHandLost: instruction = "FLOW: LEFT LOST - HOLD PAUSED"; break;
            case HoldGuidance::RaiseOffHand: instruction = "FLOW: RAISE OFFHAND"; break;
            case HoldGuidance::ReturnToCentre: instruction = "FLOW: RETURN TO CENTRE"; break;
            case HoldGuidance::SteadySaber: instruction = "FLOW: STEADY SABER"; break;
            case HoldGuidance::SteadyOffHand: instruction = "FLOW: STEADY OFFHAND"; break;
            case HoldGuidance::SteadyBoth: instruction = "FLOW: STEADY BOTH HANDS"; break;
            case HoldGuidance::None:
            case HoldGuidance::Holding: break;
        }
        if (instruction) {
            std::snprintf(hud.levelLabel, sizeof(hud.levelLabel), "%s", instruction);
        } else {
            std::snprintf(hud.levelLabel, sizeof(hud.levelLabel), "FLOW: HOLD %s %d%%",
                          bilateralHoldRequired() ? "BOTH" : "STILL",
                          static_cast<int>(100.0f * m_holdProgress / kHoldSeconds));
        }
    }

    void invalidateHoldSteps() noexcept {
        m_holdSteps.invalidate();
        m_holdLeftSteps.invalidate();
    }

    // This uses the same admitted per-session focus and posture vocabulary as
    // the reach stations. It changes mode-owned exercise timing, not analytics.
    bool bilateralHoldRequired() const noexcept {
        return tuning().symmetryEmphasis >= kSymmetrySupportThreshold;
    }

    void emitCue(CueId id) {
        if (m_presentationCueCount < m_presentationCues.size()) {
            m_presentationCues[m_presentationCueCount++] = {id, m_target.position};
        }
    }

    void emitBreathCue() {
        emitCue(m_breathPhase01 < 0.5f ? CueId::WellnessBreathInhale
                                       : CueId::WellnessBreathExhale);
    }

    // Station touch radius, tightened for the extremity stations when the
    // carried focus is reach — the Centre rest point always stays gentle. This
    // is never a failure (wellness has no fail state); it just asks for the
    // full stretch into the cold zone the last session under-trained. Neutral
    // reach emphasis returns kStationRadius unchanged.
    float effectiveStationRadius(FlowStation s) const {
        if (s == FlowStation::Centre) return kStationRadius;
        const float r = kStationRadius * (1.0f - kReachRadiusTighten * tuning().reachEmphasis);
        return r < kMinStationRadius ? kMinStationRadius : r;
    }

    // Symmetry focus asks for the off-hand only while the blade reaches away
    // from Centre. The gesture itself is shared with combat, keeping one body
    // vocabulary across modes instead of creating a wellness-only threshold.
    bool symmetrySupportRequired(FlowStation s) const {
        return s != FlowStation::Centre &&
            tuning().symmetryEmphasis >= kSymmetrySupportThreshold;
    }

    // Reactive breath length, lengthened when the carried focus is smoothness
    // (kJerkySettleSeconds at neutral emphasis).
    float effectiveSettleSeconds() const {
        return kJerkySettleSeconds * (1.0f + kSettleEmphasisGain * tuning().smoothnessEmphasis);
    }

    float effectiveBreathCycleSeconds() const {
        const float focus = std::clamp(tuning().smoothnessEmphasis, 0.0f, 1.0f);
        return kBreathCycleSeconds * (1.0f + kBreathCycleFocusGain * focus);
    }

    // Shared members (m_saber/m_flow/m_movement) live in GameSystem. Wellness
    // has no arena and owns only flow-session state here.
    Target                  m_target{stationOffset(FlowStation::Centre)};
    // A paced touch emits its completion plus one directional breath cue.
    // Keep the frame-scoped presentation boundary bounded and allocation-free.
    std::array<PresentationCue, 2> m_presentationCues{};
    std::size_t             m_presentationCueCount = 0;

    std::size_t m_stationIndex    = 0;
    uint32_t    m_touches         = 0;
    uint32_t    m_cyclesCompleted = 0;
    float       m_hitFlash        = 0.0f;
    float       m_breathPhase01   = 0.0f;
    float       m_settleRemaining = 0.0f;
    bool        m_waitingForOffHand = false;

    bool            m_inHold         = false;
    float           m_holdProgress   = 0.0f;
    uint32_t        m_holdsCompleted = 0;
    HandStepTracker m_holdSteps;
    HandStepTracker m_holdLeftSteps;
    HoldGuidance    m_holdGuidance = HoldGuidance::None;
    bool            m_navigationRemapped = false;
    uint32_t        m_completionCycleGoal = 0;
};

}  // namespace mdojo
