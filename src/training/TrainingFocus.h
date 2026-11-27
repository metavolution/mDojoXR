#pragma once

// TrainingFocus — turns the career's stable carried-over training thread into
// a concrete, session-opening directive.
//
// The vision's loop ends in "progression persistence". SessionGrade already
// distils each run into a weakest-pillar Focus, while CareerProfile applies a
// small confirmation hysteresis before changing its active `lastFocus`. That
// stable cross-session thread is then carried into the next run. Until the
// training planner was added, the thread was only
// *reported* at startup ("carry-over focus: reach coverage"). This plans it:
// each carried focus becomes
//
//   (a) a fixed-width, HUD-ready title (e.g. "FOCUS: REACH"),
//   (b) a coaching directive the session opens on, and
//   (c) a normalised per-pillar emphasis knob-set a mode can scale its adaptive
//       mechanic by. The knob magnitude comes from the latest trustworthy
//       deficit for the confirmed focus, so a mild weakness does not receive
//       the same rules bias as a severe one.
//
// Pure and deterministic: a function of the CareerProfile alone -- no IO, no
// RNG, no renderer/gameplay dependency (one-way flow: derived analytics ->
// presentation/rules intent). Header-only. The emphasis knobs are the stable
// extension point: a mode opts in when it chooses to (e.g. scaling its
// reach-warp strength by emphasis.reach), so wiring a mode to the carried focus
// never has to reopen this file. At most one knob is ever raised -- the carried
// focus -- so a consumer reads a single bounded scalar without branching.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>

#include "movement/MovementCoverage.h"
#include "movement/MovementDerivationProvenance.h"
#include "movement/SessionGrade.h"
#include "training/FocusPlan.h"
#include "persistence/BoundedFormat.h"
#include "persistence/CareerProfile.h"

namespace mdojo {

// Plan the upcoming session's focus from the persisted career. A zero-session
// profile (first-ever run, or an absent/corrupt career.json -- loadCareerProfile
// yields the same) is a warm-up: no verdict exists yet, so nothing is
// emphasised and the directive invites free movement. Otherwise the confirmed
// active lastFocus selects the directive and raises its one emphasis knob to
// the persisted evidence-backed deficit strength. Pending alternative candidates remain persistence/review
// state and do not perturb a session until confirmed.
inline FocusPlan planTrainingFocus(const CareerProfile& career) {
    FocusPlan plan;
    plan.sessionNumber = saturatingCareerAdd(career.sessionsPlayed, 1);

    const bool derivationCompatible =
        career.movementDerivationRevision == kMovementDerivationRevision;
    if (!career.focusEstablished || !derivationCompatible) {
        plan.warmUp = career.sessionsPlayed == 0;
        plan.focus  = SessionGrade::Focus::Balanced;
        if (plan.warmUp) {
            plan.state = FocusPlanState::WarmUp;
            (void)formatInto(plan.title, sizeof(plan.title), "FOCUS: WARM-UP");
            plan.directive =
                "first session -- move freely; your training focus will emerge from "
                "how you move";
        } else if (!derivationCompatible && career.focusEstablished) {
            plan.state = FocusPlanState::Recalibrate;
            (void)formatInto(plan.title, sizeof(plan.title), "FOCUS: RECALIBRATE");
            plan.directive =
                "movement analytics changed -- gather fresh evidence before carrying "
                "forward a training focus";
        } else {
            plan.state = FocusPlanState::Baseline;
            (void)formatInto(plan.title, sizeof(plan.title), "FOCUS: BASELINE");
            plan.directive =
                "no movement verdict yet -- keep moving naturally while enough "
                "evidence accumulates for a stable training focus";
        }
        return plan;
    }

    plan.hasConfirmedFocus = true;
    plan.state = FocusPlanState::Confirmed;
    plan.strength01 = std::clamp(career.focusIntensity01, 0.0f, 1.0f);

    // Tolerant of an out-of-range persisted byte: SessionGrade::Focus is
    // append-only, so an older/newer career file must never trip us -- fall back
    // to Balanced, exactly as sessionFocusLabel() does.
    const auto carried = static_cast<SessionGrade::Focus>(career.lastFocus);
    switch (carried) {
        case SessionGrade::Focus::ReachCoverage:
            plan.focus = carried;
            plan.emphasis.reach = plan.strength01;
            (void)formatInto(plan.title, sizeof(plan.title), "FOCUS: REACH");
            plan.directive =
                "widen your reach -- the least-trained zones will pull targets "
                "toward them; stretch into the cold corners";
            break;
        case SessionGrade::Focus::Symmetry:
            plan.focus = carried;
            plan.emphasis.symmetry = plan.strength01;
            (void)formatInto(plan.title, sizeof(plan.title), "FOCUS: SYMMETRY");
            plan.directive =
                "even out your hands -- bring the off-hand into the work so both "
                "arms share the travel";
            break;
        case SessionGrade::Focus::Smoothness:
            plan.focus = carried;
            plan.emphasis.smoothness = plan.strength01;
            (void)formatInto(plan.title, sizeof(plan.title), "FOCUS: SMOOTHNESS");
            plan.directive =
                "smooth your arcs -- one continuous motion per swing; let the "
                "saber draw the line without jerks";
            break;
        case SessionGrade::Focus::Balanced:
        default:
            plan.focus = SessionGrade::Focus::Balanced;
            plan.strength01 = 0.0f;
            (void)formatInto(plan.title, sizeof(plan.title), "FOCUS: FLOW");
            plan.directive =
                "well-rounded -- no single gap stands out; keep every pillar "
                "sharp and chase a cleaner grade";
            break;
    }
    return plan;
}

// Live, derived evidence for the carried training focus. This is deliberately
// a read of MovementSummary rather than a new gameplay counter: analytics
// remains the authority on what happened, TrainingFocus interprets only the
// one pillar selected by the persisted career, and presentation consumes the
// resulting text. A focus is never allowed to turn missing evidence into a
// verdict: reach, symmetry and smoothness all stay in a visible sampling state
// until their owning analytics' honesty gate is met.
struct FocusProgress {
    float value01    = 0.0f;  // achieved quality once `ready`
    float evidence01 = 0.0f;  // evidence accumulated toward a valid verdict
    bool  ready      = false;
};

inline FocusProgress measureFocusProgress(const FocusPlan& plan,
                                          const MovementSummary& movement) {
    FocusProgress progress;
    switch (plan.focus) {
        case SessionGrade::Focus::ReachCoverage:
            progress.evidence01 = std::clamp(
                movement.reachTrackedSeconds / ReachCoverage::kWarmupSeconds, 0.0f, 1.0f);
            progress.ready = movement.reachEvidenceSufficient;
            if (progress.ready) {
                progress.value01 = std::clamp(movement.reachEnvelopeCoverage01, 0.0f, 1.0f);
            }
            break;
        case SessionGrade::Focus::Symmetry: {
            const float travel = movement.rightHandTravelM + movement.leftHandTravelM;
            const float travelEvidence = std::clamp(
                travel / MovementCoverage::kMinTravelForAsymmetryM, 0.0f, 1.0f);
            const float rightObservation = std::clamp(
                movement.rightHandTrackedSeconds /
                    MovementCoverage::kMinTrackedSecondsPerHandForAsymmetry,
                0.0f, 1.0f);
            const float leftObservation = std::clamp(
                movement.leftHandTrackedSeconds /
                    MovementCoverage::kMinTrackedSecondsPerHandForAsymmetry,
                0.0f, 1.0f);
            const float bilateralObservation = std::clamp(
                movement.bilateralHandTrackedSeconds /
                    MovementCoverage::kMinBilateralTrackedSecondsForAsymmetry,
                0.0f, 1.0f);
            progress.evidence01 = std::min(
                std::min(travelEvidence, rightObservation),
                std::min(leftObservation, bilateralObservation));
            progress.ready = movement.handSymmetryEvidenceSufficient;
            if (progress.ready) {
                progress.value01 = std::clamp(1.0f - movement.travelAsymmetryIndex,
                                              0.0f, 1.0f);
            }
            break;
        }
        case SessionGrade::Focus::Smoothness:
            progress.evidence01 = std::clamp(
                movement.flowSampleSeconds / FlowQuality::kMinVerdictSeconds, 0.0f, 1.0f);
            progress.ready = movement.flowEvidenceSufficient;
            if (progress.ready) {
                progress.value01 = std::clamp(movement.flowSmoothness01, 0.0f, 1.0f);
            }
            break;
        case SessionGrade::Focus::Balanced:
        default:
            break;
    }
    return progress;
}

// Fixed-buffer HUD text for the app-owned training-focus banner. The existing
// renderer only sees a string, preserving its presentation-only boundary; the
// title remains unchanged for warm-up/balanced plans, while focused sessions
// expose either live pillar progress or the honest amount still being sampled.
inline bool formatFocusProgressBanner(const FocusPlan& plan,
                                      const MovementSummary& movement,
                                      char* out, std::size_t outSize) {
    if (out == nullptr || outSize == 0) return false;
    const FocusProgress progress = measureFocusProgress(plan, movement);
    if (plan.focus == SessionGrade::Focus::Balanced) {
        return formatInto(out, outSize, "%s", plan.title);
    }
    if (!progress.ready) {
        return formatInto(out, outSize, "%s SAMPLE %.0f%%", plan.title,
                          static_cast<double>(progress.evidence01 * 100.0f));
    }
    return formatInto(out, outSize, "%s %.0f%%", plan.title,
                      static_cast<double>(progress.value01 * 100.0f));
}

}  // namespace mdojo
