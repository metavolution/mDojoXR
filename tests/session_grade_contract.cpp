#include <cmath>
#include <cstdio>
#include <string>

#include "movement/SessionGrade.h"

// Contract for SessionGrade (movement/SessionGrade.h): the movement-truth
// pillars synthesise into one 0..1 score + a 0..5 star tier, and the weakest
// *assessed* pillar becomes the named focus. Pure function of a MovementSummary,
// so every case is a hand-built summary — no simulation, fully deterministic.

namespace {

using mdojo::gradeSession;
using mdojo::MovementSummary;
using mdojo::SessionGrade;

bool fail(const char* msg) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    return false;
}

// A fully-assessed, well-rounded session: strong reach, even hands, smooth arcs.
MovementSummary strongSummary() {
    MovementSummary s;
    s.reachEnvelopeCoverage01 = 0.90f;
    s.reachTrackedSeconds = mdojo::ReachCoverage::kWarmupSeconds;
    s.reachEvidenceSufficient = true;
    s.rightHandTravelM = 20.0f;
    s.leftHandTravelM  = 19.0f;   // ~2.6% asymmetry -> symmetry ~0.97
    s.handSymmetryEvidenceSufficient = true;
    s.travelAsymmetryIndex = std::fabs(20.0f - 19.0f) / (20.0f + 19.0f);
    s.flowSampleSeconds = 30.0f;  // past the verdict gate
    s.flowEvidenceSufficient = true;
    s.flowSmoothness01  = 0.92f;
    return s;
}

bool checkStrongSessionIsHighAndBalanced() {
    const SessionGrade g = gradeSession(strongSummary());
    if (g.assessedPillars != 3) return fail("a full session should assess all three pillars");
    if (g.score01 < 0.80f) return fail("a strong session should score high");
    if (g.stars < 4) return fail("a strong session should earn 4-5 stars");
    if (g.focus != SessionGrade::Focus::Balanced) {
        return fail("every pillar strong -> focus should be Balanced");
    }
    if (!mdojo::sessionGradeComplete(g) ||
        std::string(mdojo::sessionGradeAssessmentName(g)) != "complete") {
        return fail("three assessed pillars should report a complete grade");
    }
    return true;
}

bool checkWeakestPillarBecomesFocus() {
    // Poor reach, everything else strong -> focus ReachCoverage.
    MovementSummary reachGap = strongSummary();
    reachGap.reachEnvelopeCoverage01 = 0.30f;
    if (gradeSession(reachGap).focus != SessionGrade::Focus::ReachCoverage) {
        return fail("low reach coverage should be named the focus");
    }

    // One-sided travel -> focus Symmetry.
    MovementSummary lopsided = strongSummary();
    lopsided.rightHandTravelM = 30.0f;
    lopsided.leftHandTravelM  = 3.0f;
    lopsided.travelAsymmetryIndex = std::fabs(30.0f - 3.0f) / (30.0f + 3.0f);  // ~0.82
    if (gradeSession(lopsided).focus != SessionGrade::Focus::Symmetry) {
        return fail("one-sided hand travel should be named the focus");
    }

    // Jerky motion past the gate -> focus Smoothness.
    MovementSummary jerky = strongSummary();
    jerky.flowSmoothness01 = 0.20f;
    if (gradeSession(jerky).focus != SessionGrade::Focus::Smoothness) {
        return fail("jerky motion should be named the focus");
    }
    return true;
}

bool checkUnassessedPillarsAreExcluded() {
    // Reach was observed long enough, but almost no two-hand travel and too
    // little motion exist for the other verdicts -> only reach is assessed.
    MovementSummary idle;
    idle.reachEnvelopeCoverage01 = 0.50f;
    idle.reachTrackedSeconds = mdojo::ReachCoverage::kWarmupSeconds;
    idle.reachEvidenceSufficient = true;
    idle.rightHandTravelM = 0.4f;
    idle.leftHandTravelM  = 0.3f;   // below the symmetry travel gate
    idle.flowSampleSeconds = 1.0f;  // below the verdict gate
    idle.flowEvidenceSufficient = false;
    idle.flowSmoothness01  = 0.99f; // must NOT count (untrusted)

    const SessionGrade g = gradeSession(idle);
    if (g.assessedPillars != 1) return fail("idle session should assess reach only");
    if (g.symmetryScore01 != -1.0f) return fail("unassessed symmetry must report -1");
    if (g.smoothnessScore01 != -1.0f) return fail("unassessed smoothness must report -1");
    if (std::fabs(g.score01 - 0.50f) > 1e-4f) {
        return fail("score should be the lone assessed pillar, not diluted by absent ones");
    }
    // Reach 0.50 is the only (and weakest) pillar, below the strong bar.
    if (g.focus != SessionGrade::Focus::ReachCoverage) {
        return fail("the sole assessed pillar below the strong bar should be the focus");
    }
    if (mdojo::sessionGradeComplete(g) ||
        std::string(mdojo::sessionGradeAssessmentName(g)) != "provisional") {
        return fail("partial evidence must report a provisional grade");
    }
    return true;
}

bool checkScoreIsMonotonicInReach() {
    MovementSummary lo = strongSummary();
    lo.reachEnvelopeCoverage01 = 0.40f;
    MovementSummary hi = strongSummary();
    hi.reachEnvelopeCoverage01 = 0.85f;
    if (!(gradeSession(hi).score01 > gradeSession(lo).score01)) {
        return fail("more reach coverage (others fixed) must not lower the score");
    }
    return true;
}

bool checkStarBounds() {
    MovementSummary zero;  // all default: no trustworthy movement evidence
    const SessionGrade g0 = gradeSession(zero);
    if (g0.stars != 0) return fail("an empty session should be 0 stars");
    if (g0.assessedPillars != 0) return fail("an empty session must remain unassessed");
    if (g0.focus != SessionGrade::Focus::Balanced) return fail("no evidence must not invent a focus");
    if (std::string(mdojo::sessionGradeAssessmentName(g0)) != "unassessed") {
        return fail("no evidence should report an unassessed grade");
    }

    SessionGrade gTop = gradeSession(strongSummary());
    if (gTop.stars > 5) return fail("stars must never exceed 5");

    // Label mapping is total.
    if (std::string(mdojo::sessionFocusLabel(SessionGrade::Focus::Symmetry)) != "hand symmetry") {
        return fail("focus label mapping is wrong");
    }
    return true;
}

}  // namespace

int main() {
    bool ok = true;
    ok = checkStrongSessionIsHighAndBalanced() && ok;
    ok = checkWeakestPillarBecomesFocus() && ok;
    ok = checkUnassessedPillarsAreExcluded() && ok;
    ok = checkScoreIsMonotonicInReach() && ok;
    ok = checkStarBounds() && ok;
    if (!ok) return 1;
    std::printf("session grade contract ok\n");
    return 0;
}
