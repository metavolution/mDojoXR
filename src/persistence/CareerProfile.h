#pragma once

// Career profile — a small, cross-session progression aggregate. Distinct
// from the three per-run sidecars (CombatSummaryWriter.h / MovementSummaryWriter.h /
// AchievementsWriter.h): those each capture *this run*; this captures *every
// run*, closing the vision's core loop's last named beat literally --
// "...presentation and feedback -> session report, replay, and progression
// persistence" -- with an artifact that actually accumulates across sessions
// instead of resetting each run.
//
// Pure data + pure merge function here (testable headless, no file IO);
// CareerProfileWriter.h owns the JSON read/write side, the same split as
// SessionAchievements.h / AchievementsWriter.h.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>

#include "gameplay/GameSystem.h"
#include "movement/MovementCoverage.h"
#include "movement/MovementDerivationProvenance.h"
#include "movement/SessionGrade.h"
#include "persistence/SessionAchievements.h"

namespace mdojo {

struct CareerProfile {
    uint32_t sessionsPlayed       = 0;
    double   totalPlaySeconds     = 0.0;
    uint32_t totalDeflectionsEver = 0;
    uint32_t totalDronesDestroyed = 0;
    uint32_t totalOffHandBlocks   = 0;
    uint32_t bestComboEver        = 0;
    uint32_t totalPromptsEver     = 0;  // movement nudges across every session (lower is better over time)
    // Semantic epoch for movement-derived career state below. Combat totals,
    // achievement history, prompt event totals, and session counts remain
    // lifetime facts; movement bests/focus are only comparable inside one
    // derivation epoch. 0 means legacy/unknown.
    uint32_t movementDerivationRevision = 0;
    // Movement / wellness progression -- the ranges of motion the whole project
    // exists to grow, now accumulated across a career the same way combat bests
    // are (vision: "expose ... underused ranges of motion" over time). Each best
    // is the highest that pillar's SessionGrade sub-score has ever reached; a
    // pillar an idle run could not assess never lowers a hard-won best (see the
    // merge). totalHoldsCompleted mirrors the combat totals for the wellness
    // pillar's own progression metric.
    float    bestReachCoverage01  = 0.0f;   // best reach-envelope coverage ever
    float    bestHandSymmetry01   = 0.0f;   // best (1 - observed-movement asymmetry) ever
    float    bestFlowSmoothness01 = 0.0f;   // best gated swing smoothness ever
    // Best fully assessed SessionGrade star tier ever (0..5). A provisional
    // evidence-backed grade remains useful for its assessed pillar best(s) and
    // next-focus cue, but cannot displace a three-pillar career achievement.
    uint8_t  bestSessionStars     = 0;
    uint32_t totalHoldsCompleted  = 0;      // wellness stillness holds accumulated
    // Active cross-session training focus (SessionGrade::Focus as uint8;
    // 0 = Balanced). The first evidence-backed run seeds it directly. Later
    // changes require kFocusSwitchConfirmationRuns consecutive assessed runs
    // naming the same alternative, so one noisy-but-valid session cannot make
    // the next-session directive oscillate. Untouched by replay runs.
    uint8_t  lastFocus            = 0;
    // `sessionsPlayed` is not evidence that a movement focus exists: a run
    // may finish cleanly while every movement pillar remains under-observed.
    // Keep that distinction explicit so the first *actual* verdict seeds the
    // training thread immediately instead of being mistaken for a focus
    // switch away from the default Balanced byte.
    bool     focusEstablished     = false;
    // Strength of the currently confirmed training thread in [0,1]. This is
    // not another movement measurement: it is a compact adaptive-policy
    // projection of the most recent trustworthy score for the active pillar
    // (1 - score). It lets a mild gap produce a mild bias while preserving
    // the same focus identity/hysteresis. Balanced is always 0.
    float    focusIntensity01     = 0.0f;
    // Pending alternative focus and the number of consecutive eligible runs
    // supporting it. `focusCandidateStreak == 0` means no pending switch; the
    // candidate byte is then ignored (and kept at Balanced for clean JSON).
    uint8_t  focusCandidate       = 0;
    uint8_t  focusCandidateStreak = 0;
    // Bitmask over AchievementId -- "ever unlocked" across a career, distinct
    // from a single run's AchievementSet (which only knows about this run).
    uint32_t achievementsEverMask = 0;
};

// Cross-session hysteresis is deliberately tiny: one session raises a
// candidate, a second consecutive evidence-backed session confirms the switch.
// This stabilizes adaptation without burying a real repeated weakness under a
// long moving average.
inline constexpr uint8_t kFocusSwitchConfirmationRuns = 2;

// A different weakest pillar must be meaningfully worse than the currently
// trained pillar before it can become a switch candidate. This is deliberately
// small: it damps near-tie noise without hiding a repeated real movement gap.
inline constexpr float kFocusSwitchMargin01 = 0.08f;

[[nodiscard]] constexpr bool isKnownSessionFocusByte(uint8_t value) noexcept {
    return value <= static_cast<uint8_t>(SessionGrade::Focus::Smoothness);
}

[[nodiscard]] constexpr uint8_t normalizedSessionFocusByte(uint8_t value) noexcept {
    return isKnownSessionFocusByte(value)
        ? value
        : static_cast<uint8_t>(SessionGrade::Focus::Balanced);
}

[[nodiscard]] inline float sessionGradeScoreForFocus(
    const SessionGrade& grade, SessionGrade::Focus focus) noexcept {
    switch (focus) {
        case SessionGrade::Focus::ReachCoverage: return grade.reachScore01;
        case SessionGrade::Focus::Symmetry: return grade.symmetryScore01;
        case SessionGrade::Focus::Smoothness: return grade.smoothnessScore01;
        case SessionGrade::Focus::Balanced: return -1.0f;
    }
    return -1.0f;
}

[[nodiscard]] inline float focusIntensityForScore(float score01) noexcept {
    return score01 < 0.0f ? 0.0f : 1.0f - std::clamp(score01, 0.0f, 1.0f);
}

// A cross-session switch is stronger evidence than a per-run weakest-pillar
// label. Balanced transitions require a complete grade; focused->focused
// transitions require both pillars to have been observed in the same run and
// the candidate to be worse by a small margin. `comparable=false` means the
// run simply cannot adjudicate this switch and therefore should not break an
// already pending candidate streak.
struct FocusSwitchEvidence {
    bool comparable = false;
    bool supportsSwitch = false;
};

[[nodiscard]] inline FocusSwitchEvidence assessFocusSwitchEvidence(
    const SessionGrade& grade, SessionGrade::Focus active,
    SessionGrade::Focus observed) noexcept {
    if (active == observed) return {.comparable = true, .supportsSwitch = false};

    if (active == SessionGrade::Focus::Balanced ||
        observed == SessionGrade::Focus::Balanced) {
        const bool complete = sessionGradeComplete(grade);
        return {.comparable = complete, .supportsSwitch = complete};
    }

    const float activeScore = sessionGradeScoreForFocus(grade, active);
    const float observedScore = sessionGradeScoreForFocus(grade, observed);
    if (activeScore < 0.0f || observedScore < 0.0f) return {};
    return {
        .comparable = true,
        .supportsSwitch = observedScore + kFocusSwitchMargin01 <= activeScore,
    };
}

inline uint32_t achievementBit(AchievementId id) {
    // See AchievementId's append-only contract (SessionAchievements.h) --
    // this reinterprets the enum's raw value as a bit position, so it must
    // never exceed the 32-bit mask width below. Update the reference id
    // below to whichever is newest whenever AchievementId gains an entry.
    static_assert(static_cast<uint8_t>(AchievementId::Guardian) < 32,
                  "AchievementId has grown past 32 entries; achievementsEverMask "
                  "(uint32_t) can no longer represent one bit per id");
    return 1u << static_cast<uint8_t>(id);
}

// Career counters are durable, monotonic facts. Saturation preserves the
// truthful lower bound at uint32_t max instead of wrapping an extreme long-run
// profile back to a small, misleading value.
[[nodiscard]] constexpr uint32_t saturatingCareerAdd(uint32_t prior,
                                                      uint32_t increment) noexcept {
    constexpr uint32_t kMax = std::numeric_limits<uint32_t>::max();
    return increment > kMax - prior ? kMax : prior + increment;
}

struct CareerMergeResult {
    CareerProfile profile;
    bool          newBestCombo = false;  // this run set a new career-best combo
    bool          newBestGrade = false;  // this run set a new complete career-best star tier
    // Achievement bits earned for the first time in a whole career by this
    // run (this run's bits minus everything already in the prior mask).
    // Result-only, like newBestCombo: never persisted, so career.json's
    // schema is untouched.
    uint32_t      firstUnlockedMask = 0;
};

// Pure, deterministic: folds one run's summaries into a prior career profile.
// Never mutates its inputs -- the caller decides where `prior` came from (a
// freshly-loaded file, or a default-constructed CareerProfile on a first
// run / after a corrupt file, both of which look identical to this
// function).
inline CareerMergeResult mergeSessionIntoCareer(const CareerProfile& prior,
                                                const SessionSummary& combat,
                                                const MovementSummary& movement,
                                                const AchievementSet& unlockedThisRun) {
    CareerMergeResult result;
    CareerProfile& out = result.profile;

    out.sessionsPlayed       = saturatingCareerAdd(prior.sessionsPlayed, 1);
    out.totalPlaySeconds     = prior.totalPlaySeconds + combat.durationSeconds;
    out.totalDeflectionsEver = saturatingCareerAdd(prior.totalDeflectionsEver, combat.deflections);
    out.totalDronesDestroyed = saturatingCareerAdd(prior.totalDronesDestroyed, combat.dronesDestroyed);
    out.totalOffHandBlocks   = saturatingCareerAdd(prior.totalOffHandBlocks, combat.offHandBlocks);
    out.totalPromptsEver     = prior.totalPromptsEver;
    out.totalPromptsEver     = saturatingCareerAdd(out.totalPromptsEver, movement.overheadPrompts);
    out.totalPromptsEver     = saturatingCareerAdd(out.totalPromptsEver, movement.lowGuardPrompts);
    out.totalPromptsEver     = saturatingCareerAdd(out.totalPromptsEver, movement.sidewaysPrompts);
    out.totalPromptsEver     = saturatingCareerAdd(out.totalPromptsEver, movement.crossBodyPrompts);
    out.totalPromptsEver     = saturatingCareerAdd(out.totalPromptsEver, movement.offHandPrompts);
    out.totalPromptsEver     = saturatingCareerAdd(out.totalPromptsEver, movement.handSymmetryPrompts);
    out.totalPromptsEver     = saturatingCareerAdd(out.totalPromptsEver, movement.jerkyPrompts);

    out.bestComboEver = prior.bestComboEver;
    if (combat.bestCombo > prior.bestComboEver) {
        out.bestComboEver = combat.bestCombo;
        result.newBestCombo = true;
    }

    out.totalHoldsCompleted = saturatingCareerAdd(prior.totalHoldsCompleted, combat.holdsCompleted);

    // Movement pillars: grade this run through the one shared scorer
    // (movement/SessionGrade.h) so career bests use the exact same thresholds
    // as the live grade and the report tool. Carry each prior best forward,
    // then raise only a pillar this run actually ASSESSED -- owner-provided
    // evidence gates prevent missing controller observation from becoming a
    // flattering symmetry score; an unassessed pillar reports a negative
    // sub-score (< any stored best), so a static or
    // too-short session is fault-tolerantly skipped and can never deflate a
    // hard-won best.
    const SessionGrade grade = gradeSession(movement);
    const bool hasMovementEvidence = grade.assessedPillars > 0;
    const bool sameMovementDerivation =
        prior.movementDerivationRevision == kMovementDerivationRevision;
    const bool startCurrentMovementCohort =
        hasMovementEvidence && !sameMovementDerivation;

    // Do not destroy legacy movement progression merely because a completed
    // session was under-observed. The first evidence-backed run under the
    // current derivation revision starts a fresh comparable movement cohort;
    // lifetime combat/achievement counters above remain untouched.
    out.movementDerivationRevision = startCurrentMovementCohort
        ? kMovementDerivationRevision
        : prior.movementDerivationRevision;
    out.bestReachCoverage01  = startCurrentMovementCohort ? 0.0f : prior.bestReachCoverage01;
    out.bestHandSymmetry01   = startCurrentMovementCohort ? 0.0f : prior.bestHandSymmetry01;
    out.bestFlowSmoothness01 = startCurrentMovementCohort ? 0.0f : prior.bestFlowSmoothness01;
    if (grade.reachScore01      > out.bestReachCoverage01)  out.bestReachCoverage01  = grade.reachScore01;
    if (grade.symmetryScore01   > out.bestHandSymmetry01)   out.bestHandSymmetry01   = grade.symmetryScore01;
    if (grade.smoothnessScore01 > out.bestFlowSmoothness01) out.bestFlowSmoothness01 = grade.smoothnessScore01;

    out.bestSessionStars = startCurrentMovementCohort ? 0 : prior.bestSessionStars;
    // Aggregate stars are a cross-session achievement, so require complete
    // evidence. Individual assessed-pillar bests above still progress from a
    // shorter run; this only prevents a flattering partial aggregate from
    // outranking a fully observed movement session.
    if (sessionGradeComplete(grade) && grade.stars > out.bestSessionStars) {
        out.bestSessionStars = grade.stars;
        result.newBestGrade  = true;
    }

    // Cross-session training focus is deliberately more stable than the
    // per-run grade. Missing evidence preserves the existing state. The first
    // evidence-backed run seeds the thread directly; after that, a different
    // focus must be observed on consecutive eligible runs before it replaces
    // the active directive. A provisional "Balanced" result may mean only one
    // observed pillar was strong, so clearing an existing focus to Balanced
    // requires a complete three-pillar grade.
    // Preserve unknown future enum bytes opaquely until this runtime has an
    // evidence-backed reason to replace them. Planning already falls back to
    // Balanced for unknown active values, but persistence should not erase a
    // newer runtime's state merely by loading and rewriting the profile.
    out.lastFocus = startCurrentMovementCohort
        ? static_cast<uint8_t>(SessionGrade::Focus::Balanced)
        : prior.lastFocus;
    out.focusEstablished = startCurrentMovementCohort ? false : prior.focusEstablished;
    out.focusIntensity01 = startCurrentMovementCohort ? 0.0f : prior.focusIntensity01;
    out.focusCandidate = startCurrentMovementCohort
        ? static_cast<uint8_t>(SessionGrade::Focus::Balanced)
        : prior.focusCandidate;
    out.focusCandidateStreak = startCurrentMovementCohort ? 0 : prior.focusCandidateStreak;
    const uint8_t priorActiveFocus = startCurrentMovementCohort
        ? static_cast<uint8_t>(SessionGrade::Focus::Balanced)
        : prior.lastFocus;
    const bool priorFocusEstablished = startCurrentMovementCohort
        ? false
        : prior.focusEstablished;
    const uint8_t activeFocus = normalizedSessionFocusByte(priorActiveFocus);

    // Even when this run is not eligible to *change* the active focus, fresh
    // evidence about that active pillar can update how strongly the next run
    // should train it. This keeps hysteresis on identity while allowing the
    // adaptive bias to soften as the player improves. Missing evidence leaves
    // the previous intensity untouched.
    if (priorFocusEstablished && isKnownSessionFocusByte(priorActiveFocus)) {
        const auto active = static_cast<SessionGrade::Focus>(activeFocus);
        if (active == SessionGrade::Focus::Balanced) {
            out.focusIntensity01 = 0.0f;
        } else {
            const float activeScore = sessionGradeScoreForFocus(grade, active);
            if (activeScore >= 0.0f) {
                out.focusIntensity01 = focusIntensityForScore(activeScore);
            }
        }
    }

    const bool focusVerdictEligible = grade.assessedPillars > 0 &&
        (grade.focus != SessionGrade::Focus::Balanced || sessionGradeComplete(grade));
    if (focusVerdictEligible) {
        const uint8_t observedFocus = static_cast<uint8_t>(grade.focus);
        if (!priorFocusEstablished) {
            out.lastFocus = observedFocus;
            out.focusEstablished = true;
            out.focusIntensity01 = grade.focus == SessionGrade::Focus::Balanced
                ? 0.0f
                : focusIntensityForScore(sessionGradeScoreForFocus(grade, grade.focus));
            out.focusCandidate = static_cast<uint8_t>(SessionGrade::Focus::Balanced);
            out.focusCandidateStreak = 0;
        } else if (!isKnownSessionFocusByte(priorActiveFocus)) {
            // Preserve a newer runtime's unknown active focus. An older build
            // can review the profile but must not reinterpret and overwrite a
            // semantic value it does not understand.
        } else if (observedFocus == activeFocus) {
            // The current training thread was independently supported again.
            // Any competing one-run candidate loses its continuity.
            out.focusCandidate = static_cast<uint8_t>(SessionGrade::Focus::Balanced);
            out.focusCandidateStreak = 0;
        } else {
            const auto switchEvidence = assessFocusSwitchEvidence(
                grade, static_cast<SessionGrade::Focus>(activeFocus), grade.focus);
            if (switchEvidence.supportsSwitch) {
                const bool continuesCandidate = out.focusCandidateStreak > 0 &&
                    isKnownSessionFocusByte(out.focusCandidate) &&
                    out.focusCandidate == observedFocus;
                const uint8_t nextStreak = continuesCandidate
                    ? static_cast<uint8_t>(std::min<unsigned>(
                          static_cast<unsigned>(out.focusCandidateStreak) + 1u, 255u))
                    : 1u;
                if (nextStreak >= kFocusSwitchConfirmationRuns) {
                    out.lastFocus = observedFocus;
                    out.focusIntensity01 = grade.focus == SessionGrade::Focus::Balanced
                        ? 0.0f
                        : focusIntensityForScore(
                              sessionGradeScoreForFocus(grade, grade.focus));
                    out.focusCandidate = static_cast<uint8_t>(SessionGrade::Focus::Balanced);
                    out.focusCandidateStreak = 0;
                } else {
                    out.focusCandidate = observedFocus;
                    out.focusCandidateStreak = nextStreak;
                }
            } else if (switchEvidence.comparable) {
                // This run actually observed both sides of the proposed
                // transition but did not support a meaningful difference.
                // A confirmation streak is consecutive evidence, so an
                // ambiguous/contradicting comparable run breaks it.
                out.focusCandidate = static_cast<uint8_t>(SessionGrade::Focus::Balanced);
                out.focusCandidateStreak = 0;
            }
        }
    }

    out.achievementsEverMask = prior.achievementsEverMask;
    for (std::size_t i = 0; i < unlockedThisRun.count; ++i) {
        out.achievementsEverMask |= achievementBit(unlockedThisRun.ids[i]);
    }
    result.firstUnlockedMask = out.achievementsEverMask & ~prior.achievementsEverMask;

    return result;
}

}  // namespace mdojo
