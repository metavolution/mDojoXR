#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

#include "persistence/CareerProfile.h"
#include "training/TrainingFocus.h"

// Contract for TrainingFocus (src/training/TrainingFocus.h): the pure planner
// that turns the career's carried lastFocus into a session-opening directive +
// a mode-tunable emphasis knob-set. Pins:
//   - a first-ever (zero-session) career yields a warm-up plan with nothing
//     emphasised;
//   - each carried focus raises exactly its own pillar's knob and no other;
//   - the plan is fault-tolerant of an out-of-range persisted focus byte
//     (SessionGrade::Focus is append-only) -- it falls back to Balanced;
//   - every title fits its fixed POD capacity, NUL-terminated and non-empty
//     (charter: no silent truncation);
//   - sessionNumber is the run about to START (persisted count + 1);
//   - the planner is pure/deterministic.

namespace {

using mdojo::CareerProfile;
using mdojo::FocusPlan;
using mdojo::MovementSummary;
using mdojo::kFocusTitleCap;
using mdojo::formatFocusProgressBanner;
using mdojo::planTrainingFocus;
using mdojo::SessionGrade;

bool fail(const char* msg) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    return false;
}

CareerProfile careerWith(uint32_t sessionsPlayed, SessionGrade::Focus lastFocus,
                         uint8_t bestStars) {
    CareerProfile c;
    c.sessionsPlayed   = sessionsPlayed;
    c.lastFocus        = static_cast<uint8_t>(lastFocus);
    c.focusEstablished = sessionsPlayed > 0;
    c.focusIntensity01 = sessionsPlayed > 0 && lastFocus != SessionGrade::Focus::Balanced
        ? 1.0f
        : 0.0f;
    c.movementDerivationRevision = sessionsPlayed > 0
        ? mdojo::kMovementDerivationRevision
        : 0;
    c.bestSessionStars = bestStars;
    return c;
}

int raisedKnobCount(const mdojo::FocusEmphasis& e) {
    int n = 0;
    if (e.reach > 0.0f) ++n;
    if (e.symmetry > 0.0f) ++n;
    if (e.smoothness > 0.0f) ++n;
    return n;
}

bool titleIsWellFormed(const FocusPlan& p) {
    std::size_t len = 0;
    while (len < kFocusTitleCap && p.title[len] != '\0') ++len;
    if (len == 0) return fail("plan title is empty");
    if (len >= kFocusTitleCap) return fail("plan title is not NUL-terminated within capacity");
    if (std::strncmp(p.title, "FOCUS", 5) != 0) return fail("plan title should read as a FOCUS banner");
    return true;
}

bool checkFirstSessionIsWarmUp() {
    const FocusPlan p = planTrainingFocus(careerWith(0, SessionGrade::Focus::Balanced, 0));
    if (!p.warmUp) return fail("a zero-session career should plan a warm-up");
    if (p.state != mdojo::FocusPlanState::WarmUp) return fail("first session should expose warm-up policy state");
    if (p.hasConfirmedFocus) return fail("warm-up must not claim a confirmed focus");
    if (p.focus != SessionGrade::Focus::Balanced) return fail("warm-up focus should be Balanced");
    if (raisedKnobCount(p.emphasis) != 0) return fail("warm-up must emphasise nothing (no verdict yet)");
    if (p.sessionNumber != 1) return fail("the first run about to start is session #1");
    if (p.directive.empty()) return fail("warm-up should still carry a directive");
    if (!titleIsWellFormed(p)) return false;
    return true;
}

bool checkPlayedButUnassessedCareerStaysBaseline() {
    CareerProfile c;
    c.sessionsPlayed = 3;
    c.bestSessionStars = 0;
    c.focusEstablished = false;
    const FocusPlan p = planTrainingFocus(c);
    if (p.warmUp) return fail("a later unassessed session is baseline, not first-session warm-up");
    if (p.hasConfirmedFocus) return fail("unassessed career must not invent a confirmed focus");
    if (p.focus != SessionGrade::Focus::Balanced || raisedKnobCount(p.emphasis) != 0) {
        return fail("unassessed career should apply neutral tuning");
    }
    if (std::strcmp(p.title, "FOCUS: BASELINE") != 0) {
        return fail("unassessed played career should expose a baseline title");
    }
    if (p.state != mdojo::FocusPlanState::Baseline) {
        return fail("unassessed played career should expose baseline policy state");
    }
    return true;
}

bool checkOutdatedDerivationRecalibrates() {
    CareerProfile c = careerWith(5, SessionGrade::Focus::ReachCoverage, 3);
    c.movementDerivationRevision = mdojo::kMovementDerivationRevision + 1;
    const FocusPlan p = planTrainingFocus(c);
    if (p.state != mdojo::FocusPlanState::Recalibrate) {
        return fail("an incompatible movement derivation should enter recalibration");
    }
    if (p.warmUp || p.hasConfirmedFocus || p.focus != SessionGrade::Focus::Balanced ||
        raisedKnobCount(p.emphasis) != 0) {
        return fail("recalibration must be a neutral, non-confirmed policy state");
    }
    if (std::strcmp(p.title, "FOCUS: RECALIBRATE") != 0) {
        return fail("recalibration should expose its policy state to the HUD");
    }
    return true;
}

bool checkEachFocusRaisesOnlyItsPillar() {
    const FocusPlan reach = planTrainingFocus(careerWith(3, SessionGrade::Focus::ReachCoverage, 2));
    if (reach.warmUp) return fail("a played career is not a warm-up");
    if (reach.state != mdojo::FocusPlanState::Confirmed || !reach.hasConfirmedFocus) {
        return fail("compatible evidence-backed focus should plan as confirmed");
    }
    if (reach.focus != SessionGrade::Focus::ReachCoverage) return fail("reach carry-over lost its focus");
    if (!(reach.emphasis.reach > 0.0f)) return fail("reach focus must raise the reach knob");
    if (raisedKnobCount(reach.emphasis) != 1) return fail("reach focus must raise exactly one knob");
    if (!titleIsWellFormed(reach)) return false;

    const FocusPlan sym = planTrainingFocus(careerWith(3, SessionGrade::Focus::Symmetry, 2));
    if (sym.focus != SessionGrade::Focus::Symmetry) return fail("symmetry carry-over lost its focus");
    if (!(sym.emphasis.symmetry > 0.0f)) return fail("symmetry focus must raise the symmetry knob");
    if (raisedKnobCount(sym.emphasis) != 1) return fail("symmetry focus must raise exactly one knob");

    const FocusPlan smo = planTrainingFocus(careerWith(3, SessionGrade::Focus::Smoothness, 2));
    if (smo.focus != SessionGrade::Focus::Smoothness) return fail("smoothness carry-over lost its focus");
    if (!(smo.emphasis.smoothness > 0.0f)) return fail("smoothness focus must raise the smoothness knob");
    if (raisedKnobCount(smo.emphasis) != 1) return fail("smoothness focus must raise exactly one knob");

    const FocusPlan bal = planTrainingFocus(careerWith(9, SessionGrade::Focus::Balanced, 5));
    if (bal.focus != SessionGrade::Focus::Balanced) return fail("balanced carry-over lost its focus");
    if (raisedKnobCount(bal.emphasis) != 0) return fail("a balanced session emphasises no single pillar");
    if (!titleIsWellFormed(bal)) return false;
    return true;
}

bool checkFocusStrengthScalesAdaptiveBias() {
    CareerProfile c = careerWith(3, SessionGrade::Focus::ReachCoverage, 2);
    c.focusIntensity01 = 0.35f;
    const FocusPlan p = planTrainingFocus(c);
    if (p.state != mdojo::FocusPlanState::Confirmed ||
        std::fabs(p.strength01 - 0.35f) > 1.0e-5f ||
        std::fabs(p.emphasis.reach - 0.35f) > 1.0e-5f ||
        raisedKnobCount(p.emphasis) != 1) {
        return fail("confirmed focus should project its bounded evidence-backed intensity");
    }
    return true;
}

bool checkOutOfRangeFocusFallsBackToBalanced() {
    // A career byte outside the append-only enum (e.g. a newer build's focus
    // read by an older one) must not crash or mis-emphasise -- fall back to
    // Balanced, exactly as sessionFocusLabel() does.
    CareerProfile c = careerWith(4, SessionGrade::Focus::Balanced, 3);
    c.lastFocus = 200;  // deliberately out of range
    const FocusPlan p = planTrainingFocus(c);
    if (p.focus != SessionGrade::Focus::Balanced) return fail("out-of-range focus should fall back to Balanced");
    if (raisedKnobCount(p.emphasis) != 0) return fail("an unrecognised focus must emphasise nothing");
    if (p.warmUp) return fail("a played career is never a warm-up, even with a bad focus byte");
    if (!titleIsWellFormed(p)) return false;
    return true;
}

bool checkSessionNumberIsNextRun() {
    const FocusPlan p = planTrainingFocus(careerWith(7, SessionGrade::Focus::ReachCoverage, 4));
    if (p.sessionNumber != 8) return fail("sessionNumber should be the persisted count + 1");
    return true;
}

bool checkDeterministic() {
    const CareerProfile c = careerWith(5, SessionGrade::Focus::Smoothness, 3);
    const FocusPlan a = planTrainingFocus(c);
    const FocusPlan b = planTrainingFocus(c);
    if (a.focus != b.focus) return fail("planner focus is non-deterministic");
    if (std::strcmp(a.title, b.title) != 0) return fail("planner title is non-deterministic");
    if (a.directive != b.directive) return fail("planner directive is non-deterministic");
    if (a.emphasis.smoothness != b.emphasis.smoothness) return fail("planner emphasis is non-deterministic");
    return true;
}

bool checkLiveFocusProgressBanner() {
    char banner[64] = {};
    MovementSummary movement;

    const FocusPlan reach = planTrainingFocus(careerWith(2, SessionGrade::Focus::ReachCoverage, 1));
    movement.reachTrackedSeconds = mdojo::ReachCoverage::kWarmupSeconds * 0.5f;
    if (!formatFocusProgressBanner(reach, movement, banner, sizeof(banner)) ||
        std::strcmp(banner, "FOCUS: REACH SAMPLE 50%") != 0) {
        return fail("reach focus banner should sample before its evidence gate");
    }
    movement.reachTrackedSeconds = mdojo::ReachCoverage::kWarmupSeconds;
    movement.reachEvidenceSufficient = true;
    movement.reachEnvelopeCoverage01 = 0.42f;
    if (!formatFocusProgressBanner(reach, movement, banner, sizeof(banner)) ||
        std::strcmp(banner, "FOCUS: REACH 42%") != 0) {
        return fail("reach focus banner should expose coverage after enough observation");
    }

    const FocusPlan symmetry = planTrainingFocus(careerWith(2, SessionGrade::Focus::Symmetry, 1));
    movement = {};
    movement.rightHandTravelM = 0.80f;
    movement.leftHandTravelM  = 0.20f;
    movement.rightHandTrackedSeconds = mdojo::MovementCoverage::kMinTrackedSecondsPerHandForAsymmetry;
    movement.leftHandTrackedSeconds = mdojo::MovementCoverage::kMinTrackedSecondsPerHandForAsymmetry;
    movement.bilateralHandTrackedSeconds = mdojo::MovementCoverage::kMinBilateralTrackedSecondsForAsymmetry;
    if (!formatFocusProgressBanner(symmetry, movement, banner, sizeof(banner)) ||
        std::strcmp(banner, "FOCUS: SYMMETRY SAMPLE 50%") != 0) {
        return fail("symmetry banner should show sampling before travel evidence is sufficient");
    }
    movement.rightHandTravelM = 1.25f;
    movement.leftHandTravelM  = 0.75f;
    movement.handSymmetryEvidenceSufficient = true;
    movement.travelAsymmetryIndex = 0.25f;
    if (!formatFocusProgressBanner(symmetry, movement, banner, sizeof(banner)) ||
        std::strcmp(banner, "FOCUS: SYMMETRY 75%") != 0) {
        return fail("symmetry banner should expose a verdict only after sufficient travel");
    }

    const FocusPlan smoothness = planTrainingFocus(careerWith(2, SessionGrade::Focus::Smoothness, 1));
    movement = {};
    movement.flowSampleSeconds = 2.5f;
    if (!formatFocusProgressBanner(smoothness, movement, banner, sizeof(banner)) ||
        std::strcmp(banner, "FOCUS: SMOOTHNESS SAMPLE 50%") != 0) {
        return fail("smoothness banner should show sampling before its verdict gate");
    }
    movement.flowSampleSeconds = mdojo::FlowQuality::kMinVerdictSeconds;
    movement.flowEvidenceSufficient = true;
    movement.flowSmoothness01 = 0.80f;
    if (!formatFocusProgressBanner(smoothness, movement, banner, sizeof(banner)) ||
        std::strcmp(banner, "FOCUS: SMOOTHNESS 80%") != 0) {
        return fail("smoothness banner should expose its measured quality after sampling");
    }
    return true;
}

}  // namespace

int main() {
    bool ok = true;
    ok = checkFirstSessionIsWarmUp() && ok;
    ok = checkPlayedButUnassessedCareerStaysBaseline() && ok;
    ok = checkOutdatedDerivationRecalibrates() && ok;
    ok = checkEachFocusRaisesOnlyItsPillar() && ok;
    ok = checkFocusStrengthScalesAdaptiveBias() && ok;
    ok = checkOutOfRangeFocusFallsBackToBalanced() && ok;
    ok = checkSessionNumberIsNextRun() && ok;
    ok = checkDeterministic() && ok;
    ok = checkLiveFocusProgressBanner() && ok;
    if (!ok) return 1;
    std::printf("training focus contract ok\n");
    return 0;
}
