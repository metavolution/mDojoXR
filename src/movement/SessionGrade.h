#pragma once

// SessionGrade — the capstone synthesis of the movement-truth pillars into one
// actionable verdict.
//
// The vision's serious-game loop exists to "expose movement gaps, asymmetries,
// and underused ranges of motion -> turn those gaps into actionable training
// prompts". Each session already measures three such pillars; this turns them
// into a single answer a player actually wants at the end of a run:
//
//   * reach coverage   — how much of the trainable reach envelope was used
//   * hand symmetry     — how even left/right observed movement rate was
//   * swing smoothness  — how continuous (non-jerky) the motion was
//
// Each becomes a 0..1 sub-score; their mean is the overall score, quantised to
// a 0..5 star tier; and the single weakest *assessed* pillar is named as the
// focus for next session — the gap, made actionable.
//
// This is DERIVED analytics, not stored truth: it is a pure function of a
// MovementSummary (movement/MovementCoverage.h), so it adds no schema field and
// never distorts persistence (charter §8/§9 one-way flow: analytics -> derived
// -> presentation). A pillar is only assessed when its underlying measure is
// trustworthy — smoothness needs the same >=5 s motion gate the runtime applies
// before it writes a verdict; symmetry needs enough movement plus meaningful
// observation of both hands for the asymmetry index to mean anything. Header-only and dependency-
// light so the runtime end-screen, the review tool, and a contract test all
// read the exact same grade. Reach, symmetry, and smoothness are all excluded
// until their owning analytics has enough evidence; missing observation is not
// interpreted as poor human performance. The thresholds are mirrored in
// tools/report_session.py (session_grade) — keep the two in lockstep.

#include <algorithm>
#include <cstdint>

#include "movement/FlowQuality.h"
#include "movement/MovementCoverage.h"

namespace mdojo {

struct SessionGrade {
    // The weakest assessed pillar — the dimension to train next.
    //
    // PERSISTENCE CONTRACT (append-only): the raw enum value is written to
    // career.json as `lastFocus` (persistence/CareerProfile.h) and mapped back
    // by index in tools/progress_report.py's FOCUS_LABELS. Like AchievementId,
    // it is therefore APPEND-ONLY — only add new members at the end and never
    // reorder or remove one, or old career files (and the Python label table)
    // would silently mismap. Readers must stay tolerant of an out-of-range
    // value (sessionFocusLabel already returns "balanced" for one).
    enum class Focus : uint8_t {
        Balanced,        // every assessed pillar is already strong
        ReachCoverage,   // underused reach envelope
        Symmetry,        // one-sided observed hand movement
        Smoothness,      // jerky, non-continuous motion
    };

    float   score01           = 0.0f;   // overall, mean of the assessed pillars
    uint8_t stars             = 0;      // 0..5 tier quantised from score01
    Focus   focus             = Focus::Balanced;
    // Per-pillar sub-scores in [0,1]; an unassessed pillar reports -1.
    float   reachScore01      = -1.0f;
    float   symmetryScore01   = -1.0f;
    float   smoothnessScore01 = -1.0f;
    uint8_t assessedPillars   = 0;      // how many pillars backed the score (0..3)
};

// A star value is fully representative only after every independent movement
// pillar supplied trustworthy evidence.  Keep this derived from the existing
// count: it is presentation/review guidance, not a fourth persistence fact.
inline constexpr uint8_t kSessionGradePillarCount = 3;

[[nodiscard]] inline bool sessionGradeComplete(const SessionGrade& grade) noexcept {
    return grade.assessedPillars == kSessionGradePillarCount;
}

[[nodiscard]] inline const char* sessionGradeAssessmentName(const SessionGrade& grade) noexcept {
    if (grade.assessedPillars == 0) return "unassessed";
    return sessionGradeComplete(grade) ? "complete" : "provisional";
}

// A pillar at or above this counts as "strong" and is not named as a focus.
inline constexpr float kSessionStrongPillar01 = 0.80f;
// Compatibility/reference constant mirrored by review tooling. The actual
// symmetry evidence decision is owned by MovementCoverage because only it
// knows the per-hand/bilateral observation exposure; total travel alone cannot
// distinguish asymmetric movement from asymmetric controller visibility.
inline constexpr float kSessionMinTravelM = MovementCoverage::kMinTravelForAsymmetryM;

// One-word focus label, mirrored in tools/report_session.py.
inline const char* sessionFocusLabel(SessionGrade::Focus f) {
    switch (f) {
        case SessionGrade::Focus::Balanced:      return "balanced";
        case SessionGrade::Focus::ReachCoverage: return "reach coverage";
        case SessionGrade::Focus::Symmetry:      return "hand symmetry";
        case SessionGrade::Focus::Smoothness:    return "swing smoothness";
    }
    return "balanced";
}

inline SessionGrade gradeSession(const MovementSummary& s) {
    SessionGrade g;
    const auto clamp01 = [](float x) { return std::clamp(x, 0.0f, 1.0f); };

    float sum   = 0.0f;
    float worst = 2.0f;  // above any clamped pillar score
    SessionGrade::Focus worstFocus = SessionGrade::Focus::Balanced;
    uint8_t n = 0;

    const auto assess = [&](float rawScore, SessionGrade::Focus focus, float& outScore) {
        outScore = clamp01(rawScore);
        sum += outScore;
        ++n;
        if (outScore < worst) {
            worst = outScore;
            worstFocus = focus;
        }
    };

    // Reach: a low covered fraction is only a movement verdict after the reach
    // analytics observed enough head + saber time. Before that, dead cells are
    // primarily an observation-duration fact, not evidence of underused ROM.
    if (s.reachEvidenceSufficient) {
        assess(s.reachEnvelopeCoverage01, SessionGrade::Focus::ReachCoverage,
               g.reachScore01);
    }

    // Symmetry: MovementCoverage owns the evidence decision because it saw
    // controller visibility/exposure as well as travel. A zero asymmetry
    // index is not meaningful when one hand was barely observed.
    if (s.handSymmetryEvidenceSufficient) {
        assess(1.0f - s.travelAsymmetryIndex, SessionGrade::Focus::Symmetry,
               g.symmetryScore01);
    }

    // Smoothness: consume the analytics owner's explicit evidence verdict so
    // persistence/review cannot reinterpret a structural zero as poor motion.
    if (s.flowEvidenceSufficient) {
        assess(s.flowSmoothness01, SessionGrade::Focus::Smoothness,
               g.smoothnessScore01);
    }

    g.assessedPillars = n;
    if (n == 0) {
        // No evidence means no verdict. Keep the numerical defaults benign and
        // the semantic focus neutral; career merge preserves the prior focus
        // rather than turning missing tracking into a new training directive.
        g.score01 = 0.0f;
        g.stars = 0;
        g.focus = SessionGrade::Focus::Balanced;
        return g;
    }

    g.score01 = sum / static_cast<float>(n);
    // Focus is the weakest pillar, unless every assessed pillar already clears
    // the "strong" bar (a genuinely balanced result over the evidence present).
    g.focus = (worst >= kSessionStrongPillar01) ? SessionGrade::Focus::Balanced : worstFocus;
    // Stars: 0..5, evenly quantised from the overall score (round-to-nearest).
    g.stars = static_cast<uint8_t>(clamp01(g.score01) * 5.0f + 0.5f);
    if (g.stars > 5) g.stars = 5;
    return g;
}

}  // namespace mdojo
