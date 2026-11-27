#include <cmath>
#include <cstdio>
#include <cstring>

#include <glm/glm.hpp>

#include "gameplay/SimpleDojoMode.h"
#include "movement/MovementCoverage.h"
#include "render/DojoHud.h"
#include "tracking/MockTrackingSource.h"

// Contract for the live movement-coverage coaching layer:
//   - tracking loss suppresses prompts and resets idle timers (no penalty for
//     what the runtime simply couldn't see);
//   - continuously moving through a reach region keeps it "used" and never
//     raises a prompt;
//   - holding the hand in a single unused region past the idle threshold
//     raises the matching prompt, deterministically from dt alone;
//   - a raised prompt reaches the HUD layout end-to-end through HudModel.

namespace {

using mdojo::MovementCoverage;
using mdojo::MovementPromptId;
using mdojo::TrackingFrame;

constexpr float kDt = 1.0f / 60.0f;

bool fail(const char* msg) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    return false;
}

TrackingFrame frame(bool tracked, glm::vec3 head, glm::vec3 hand) {
    TrackingFrame f;
    f.headsetTracked = 1;
    f.headsetPose.position[0] = head.x;
    f.headsetPose.position[1] = head.y;
    f.headsetPose.position[2] = head.z;
    f.headsetPose.orientation[3] = 1.0f;

    f.rightControllerTracked = tracked ? 1 : 0;
    f.rightControllerPose.position[0] = hand.x;
    f.rightControllerPose.position[1] = hand.y;
    f.rightControllerPose.position[2] = hand.z;
    return f;
}

void setHeadYaw(TrackingFrame& f, float yawRadians) {
    f.headsetPose.orientation[0] = 0.0f;
    f.headsetPose.orientation[1] = std::sin(yawRadians * 0.5f);
    f.headsetPose.orientation[2] = 0.0f;
    f.headsetPose.orientation[3] = std::cos(yawRadians * 0.5f);
}

bool checkWidePromptFollowsHeadFacing() {
    const glm::vec3 head(0.0f, 1.7f, 0.0f);
    const float quarterTurn = std::acos(-1.0f) * 0.5f;

    // Keep overhead and low coverage alive while deliberately starving the
    // wide timer to just below its threshold. With a head facing +X, world Z
    // is the player's lateral direction, while world X is forward.
    auto warmWideTimer = [&](MovementCoverage& cov) {
        for (int i = 0; i < 60 * 7 + 48; ++i) {  // 7.8 seconds
            const glm::vec3 hand = (i & 1)
                ? glm::vec3(0.0f, 1.80f, 0.0f)
                : glm::vec3(0.0f, 1.20f, 0.0f);
            TrackingFrame f = frame(true, head, hand);
            setHeadYaw(f, quarterTurn);
            cov.update(kDt, f);
        }
    };

    MovementCoverage lateral;
    warmWideTimer(lateral);
    for (int i = 0; i < 60; ++i) {
        TrackingFrame f = frame(true, head, glm::vec3(0.0f, 1.45f, 0.60f));
        setHeadYaw(f, quarterTurn);
        lateral.update(kDt, f);
        if (lateral.activePrompt() != MovementPromptId::None) {
            return fail("a turned-head lateral reach must reset the wide timer");
        }
    }

    MovementCoverage forward;
    warmWideTimer(forward);
    bool sawWidePrompt = false;
    for (int i = 0; i < 60; ++i) {
        TrackingFrame f = frame(true, head, glm::vec3(0.60f, 1.45f, 0.0f));
        setHeadYaw(f, quarterTurn);
        forward.update(kDt, f);
        sawWidePrompt = sawWidePrompt ||
            forward.activePrompt() == MovementPromptId::ReachSideways;
    }
    if (!sawWidePrompt) {
        return fail("a turned-head forward reach must not satisfy wide coverage");
    }
    return true;
}

bool checkNoPromptWhileMovingThroughAllRegions() {
    MovementCoverage cov;
    const glm::vec3 head(0.0f, 1.7f, 0.0f);
    // Sweep overhead / low / wide every couple of seconds — no region ever
    // goes idle long enough to earn a nudge. Spots sit > kMaxHandStepM apart
    // so the single-frame jump between them is a teleport to the travel AND
    // flow analytics (region coverage is the thing under test here, not
    // motion quality — a 30 m/s "hand" must not read as a jerky swing).
    const glm::vec3 spots[4] = {
        glm::vec3(0.0f, 1.80f, 0.0f),   // overhead (dy = +0.10)
        glm::vec3(0.0f, 1.20f, 0.0f),   // low guard (dy = -0.50)
        glm::vec3(0.60f, 1.65f, 0.0f),  // wide (dx = 0.60)
        glm::vec3(-0.50f, 1.65f, 0.0f),  // cross-body (local.x <= -kCrossBodyBandM)
    };
    for (int i = 0; i < 60 * 30; ++i) {  // 30 s
        const glm::vec3& hand = spots[(i / 90) % 4];  // switch every 1.5 s
        cov.update(kDt, frame(true, head, hand));
        if (cov.activePrompt() != MovementPromptId::None) {
            return fail("a prompt fired despite continuous coverage across all regions");
        }
    }
    return true;
}

bool checkIdleNeutralHoldRaisesAPrompt() {
    MovementCoverage cov;
    const glm::vec3 head(0.0f, 1.7f, 0.0f);
    // Neutral chest-height, centred hand: not overhead, not low, not wide —
    // all three regions starve at once; longest by construction is fine, the
    // point is *some* prompt fires once the idle threshold is crossed.
    const glm::vec3 hand(0.05f, 1.45f, 0.0f);

    bool fired = false;
    for (int i = 0; i < 60 * 12 && !fired; ++i) {  // up to 12 s > kIdleSeconds
        cov.update(kDt, frame(true, head, hand));
        fired = cov.activePrompt() != MovementPromptId::None;
    }
    if (!fired) return fail("no prompt after a sustained idle neutral hold");
    if (std::strlen(mdojo::movementPromptText(cov.activePrompt())) == 0) {
        return fail("active prompt has no coaching text");
    }
    return true;
}

bool checkTrackingLossSuppressesPrompts() {
    MovementCoverage cov;
    const glm::vec3 head(0.0f, 1.7f, 0.0f);
    const glm::vec3 hand(0.05f, 1.45f, 0.0f);  // same idle-inducing pose as above

    for (int i = 0; i < 60 * 12; ++i) {
        cov.update(kDt, frame(false, head, hand));  // hand never tracked
        if (cov.activePrompt() != MovementPromptId::None) {
            return fail("a prompt fired while the controller was untracked");
        }
    }
    return true;
}

bool checkPromptReachesHudLayout() {
    mdojo::SimpleDojoMode game;
    const TrackingFrame f = frame(true, glm::vec3(0.0f, 1.7f, 0.0f),
                                  glm::vec3(0.05f, 1.45f, 0.0f));

    double t = 0.0;
    for (int i = 0; i < 60 * 12; ++i) {  // long enough to cross kIdleSeconds
        t += kDt;
        game.update(t, kDt, kDt, f);
    }

    if (game.hud().movementPrompt[0] == '\0') {
        return fail("HudModel never received a movement prompt from a real game system");
    }

    const mdojo::HudLayout layout = buildDojoHud(game.hud(), 2560.0f, 1440.0f);
    bool sawIt = false;
    for (std::size_t i = 0; i < layout.count; ++i) {
        if (std::strcmp(layout.lines[i].text, game.hud().movementPrompt) == 0) sawIt = true;
    }
    if (!sawIt) return fail("movement prompt text never reached the HUD layout");
    return true;
}

// A left hand at a *permanently fixed* offset from the head — exactly what
// every current tracking source (mock + desktop) actually produces, since no
// gameplay yet drives the off-hand — must not let the off-hand nudge win the
// shared HUD slot forever. It should fire, then step aside (kOffHandDisplay-
// Seconds), rearming for another idle window rather than starving every
// other region for the rest of the session.
bool checkOffHandNudgeRearmsInsteadOfStarvingOtherPrompts() {
    MovementCoverage cov;
    const glm::vec3 head(0.0f, 1.7f, 0.0f);
    // The exact constant offset MockTrackingSource/DesktopTrackingSource use
    // for the left hand today: dy = 0.95 - 1.70 = -0.75, always below
    // kOffHandRaiseBandM (-0.55) — structurally unable to ever self-reset.
    const glm::vec3 leftHand(-0.25f, 0.95f, -0.10f);
    // Right hand cycles through all three reach regions (never idle long
    // enough on its own to cross kIdleSeconds) so the *only* way this test
    // can see MovementPromptId::None again after the first off-hand nudge is
    // if the off-hand timer actually reset — impossible under the pre-fix
    // logic, which could only ever grow once nothing else resets it.
    // Teleport-spaced (> kMaxHandStepM) so flow analytics stay out of the
    // shared slot — this test isolates the off-hand nudge.
    const glm::vec3 spots[4] = {
        glm::vec3(0.0f, 1.80f, 0.0f),
        glm::vec3(0.0f, 1.20f, 0.0f),
        glm::vec3(0.60f, 1.65f, 0.0f),
        glm::vec3(-0.50f, 1.65f, 0.0f),  // cross-body (local.x <= -kCrossBodyBandM)
    };

    bool sawOffHand = false;
    bool sawNoneAgainAfterOffHand = false;
    for (int i = 0; i < 60 * 40; ++i) {  // 40 s: several off-hand idle windows
        TrackingFrame f = frame(true, head, spots[(i / 90) % 4]);
        f.leftControllerTracked = 1;
        f.leftControllerPose.position[0] = leftHand.x;
        f.leftControllerPose.position[1] = leftHand.y;
        f.leftControllerPose.position[2] = leftHand.z;
        cov.update(kDt, f);
        if (cov.activePrompt() == MovementPromptId::OffHandPassive) {
            sawOffHand = true;
        } else if (sawOffHand && cov.activePrompt() == MovementPromptId::None) {
            sawNoneAgainAfterOffHand = true;
        }
    }
    if (!sawOffHand) {
        return fail("off-hand nudge never fired despite a permanently passive left hand");
    }
    if (!sawNoneAgainAfterOffHand) {
        return fail("off-hand nudge starved the HUD slot for the rest of the run — never rearmed");
    }
    return true;
}

// A permanently passive off hand (same fixture as the rearm test above) must
// not nudge forever across a long session: once it has started
// kOffHandMaxOccurrencesPerSession times, it must stop being selected,
// permanently freeing the HUD slot instead of repeating an unactionable cue
// roughly every idle+display window for the whole run.
bool checkOffHandNudgeCapsOccurrencesOverLongSession() {
    MovementCoverage cov;
    const glm::vec3 head(0.0f, 1.7f, 0.0f);
    const glm::vec3 leftHand(-0.25f, 0.95f, -0.10f);  // structurally passive
    const glm::vec3 spots[4] = {  // teleport-spaced, as in the rearm test
        glm::vec3(0.0f, 1.80f, 0.0f),
        glm::vec3(0.0f, 1.20f, 0.0f),
        glm::vec3(0.60f, 1.65f, 0.0f),
        glm::vec3(-0.50f, 1.65f, 0.0f),  // cross-body (local.x <= -kCrossBodyBandM)
    };

    uint32_t offHandStarts = 0;
    MovementPromptId previous = MovementPromptId::None;
    bool sawOffHandAfterCapReached = false;
    for (int i = 0; i < 60 * 300; ++i) {  // 5 minutes: many idle windows
        TrackingFrame f = frame(true, head, spots[(i / 90) % 4]);
        f.leftControllerTracked = 1;
        f.leftControllerPose.position[0] = leftHand.x;
        f.leftControllerPose.position[1] = leftHand.y;
        f.leftControllerPose.position[2] = leftHand.z;
        cov.update(kDt, f);

        const MovementPromptId active = cov.activePrompt();
        if (active == MovementPromptId::OffHandPassive) {
            if (previous != MovementPromptId::OffHandPassive) {
                ++offHandStarts;
                if (offHandStarts > MovementCoverage::kOffHandMaxOccurrencesPerSession) {
                    sawOffHandAfterCapReached = true;
                }
            }
        }
        previous = active;
    }

    if (offHandStarts != MovementCoverage::kOffHandMaxOccurrencesPerSession) {
        return fail("off-hand nudge occurrence count did not match the session cap");
    }
    if (sawOffHandAfterCapReached) {
        return fail("off-hand nudge fired again after reaching its session cap");
    }
    if (cov.summary().offHandPrompts != MovementCoverage::kOffHandMaxOccurrencesPerSession) {
        return fail("summary() offHandPrompts drifted from the live occurrence cap");
    }
    return true;
}

// Like frame(), plus an optionally-tracked left controller for the travel/
// asymmetry checks below.
TrackingFrame frameLR(glm::vec3 head, glm::vec3 right, bool leftTracked, glm::vec3 left) {
    TrackingFrame f = frame(true, head, right);
    f.leftControllerTracked = leftTracked ? 1 : 0;
    f.leftControllerPose.position[0] = left.x;
    f.leftControllerPose.position[1] = left.y;
    f.leftControllerPose.position[2] = left.z;
    return f;
}

bool near(float value, float expected, float tol) {
    return value >= expected - tol && value <= expected + tol;
}

bool checkHandTravelAccumulatesAndIgnoresTeleports() {
    MovementCoverage cov;
    const glm::vec3 head(0.0f, 1.7f, 0.0f);
    // 600 steps of 1 cm along x: 6.00 m of genuine right-hand travel. Sweep
    // direction flips so the hand keeps passing through wide/centre regions.
    glm::vec3 hand(0.0f, 1.45f, 0.0f);
    float step = 0.01f;
    for (int i = 0; i < 600; ++i) {
        cov.update(kDt, frame(true, head, hand));
        if (hand.x > 0.25f || hand.x < -0.25f) step = -step;
        hand.x += step;
    }
    // One teleport (2 m in a single frame): must be skipped, not accumulated.
    hand.x += 2.0f;
    cov.update(kDt, frame(true, head, hand));

    const mdojo::MovementSummary s = cov.summary();
    // First update has no previous sample, so 599 counted steps of 0.01 m.
    if (!near(s.rightHandTravelM, 5.99f, 0.02f)) {
        std::fprintf(stderr, "FAIL: rightHandTravelM=%.3f, expected ~5.99\n", s.rightHandTravelM);
        return false;
    }
    if (s.leftHandTravelM != 0.0f) return fail("untracked left hand accumulated travel");
    // Left hand never tracked: a tracking gap is not an imbalance.
    if (s.travelAsymmetryIndex != 0.0f) {
        return fail("asymmetry index must stay 0 while the off-hand was never tracked");
    }
    return true;
}

bool checkTravelPausesAcrossTrackingGapsPerHand() {
    MovementCoverage cov;
    const glm::vec3 head(0.0f, 1.7f, 0.0f);
    const glm::vec3 a(0.10f, 1.45f, 0.0f);
    const glm::vec3 b(0.14f, 1.45f, 0.0f);  // 4 cm from a -- under the step clamp
    cov.update(kDt, frame(true, head, a));
    cov.update(kDt, frame(false, head, a));            // dropout
    cov.update(kDt, frame(true, head, b));             // re-acquire elsewhere
    const mdojo::MovementSummary s = cov.summary();
    // The a->b jump straddles a dropout: continuity was invalidated, so no
    // travel may be counted even though the step itself is small.
    if (s.rightHandTravelM != 0.0f) {
        return fail("re-acquire after a tracking gap was counted as travel");
    }
    return true;
}

bool checkAsymmetryIndexSeparatesOneSidedFromBalancedMotion() {
    const glm::vec3 head(0.0f, 1.7f, 0.0f);
    const glm::vec3 leftRest(-0.15f, 1.15f, 0.0f);

    // One-sided: right hand sweeps ~6 m, left hand tracked but frozen.
    MovementCoverage oneSided;
    glm::vec3 hand(0.0f, 1.45f, 0.0f);
    float step = 0.01f;
    for (int i = 0; i < 600; ++i) {
        oneSided.update(kDt, frameLR(head, hand, true, leftRest));
        if (hand.x > 0.25f || hand.x < -0.25f) step = -step;
        hand.x += step;
    }
    const mdojo::MovementSummary lopsided = oneSided.summary();
    if (!near(lopsided.travelAsymmetryIndex, 1.0f, 0.01f)) {
        std::fprintf(stderr, "FAIL: one-sided asymmetry=%.3f, expected ~1.0\n",
                     lopsided.travelAsymmetryIndex);
        return false;
    }

    // Balanced: both hands sweep the same path shape -> index ~0.
    MovementCoverage balanced;
    glm::vec3 right(0.0f, 1.45f, 0.0f);
    step = 0.01f;
    for (int i = 0; i < 600; ++i) {
        const glm::vec3 left(-right.x, right.y, right.z);
        balanced.update(kDt, frameLR(head, right, true, left));
        if (right.x > 0.25f || right.x < -0.25f) step = -step;
        right.x += step;
    }
    const mdojo::MovementSummary even = balanced.summary();
    if (!near(even.travelAsymmetryIndex, 0.0f, 0.01f)) {
        std::fprintf(stderr, "FAIL: balanced asymmetry=%.3f, expected ~0.0\n",
                     even.travelAsymmetryIndex);
        return false;
    }

    // Mostly-static: centimetres of combined jitter stay below the
    // meaningful-travel floor, so no verdict is issued at all.
    MovementCoverage still;
    still.update(kDt, frameLR(head, glm::vec3(0.0f, 1.45f, 0.0f), true, leftRest));
    still.update(kDt, frameLR(head, glm::vec3(0.01f, 1.45f, 0.0f), true, leftRest));
    if (still.summary().travelAsymmetryIndex != 0.0f) {
        return fail("a mostly-static session received an asymmetry verdict");
    }
    return true;
}

bool checkSymmetryNormalizesUnequalTrackingExposure() {
    const glm::vec3 head(0.0f, 1.7f, 0.0f);
    MovementCoverage cov;
    glm::vec3 right(0.0f, 1.45f, 0.0f);
    glm::vec3 left(0.0f, 1.45f, 0.0f);
    float rightStep = 0.01f;
    float leftStep = 0.01f;

    // Right is observed for the full 12 s; left appears only for the final
    // 6 s. Both move at the same observed path rate. Raw path totals are
    // therefore about 2:1, but an observability-aware symmetry metric should
    // not reinterpret that dropout as one-sided human movement.
    for (int i = 0; i < 60 * 12; ++i) {
        const bool leftTracked = i >= 60 * 6;
        cov.update(kDt, frameLR(head, right, leftTracked, left));
        if (right.x > 0.25f || right.x < -0.25f) rightStep = -rightStep;
        right.x += rightStep;
        if (leftTracked) {
            if (left.x > 0.25f || left.x < -0.25f) leftStep = -leftStep;
            left.x += leftStep;
        }
    }

    const mdojo::MovementSummary s = cov.summary();
    if (!s.handSymmetryEvidenceSufficient) {
        return fail("unequal exposure with enough bilateral observation should still be assessable");
    }
    if (!near(s.rightHandTrackedSeconds, 12.0f, 0.1f) ||
        !near(s.leftHandTrackedSeconds, 6.0f, 0.1f) ||
        !near(s.bilateralHandTrackedSeconds, 6.0f, 0.1f)) {
        return fail("symmetry observability durations were not accumulated truthfully");
    }
    if (!near(s.travelAsymmetryIndex, 0.0f, 0.04f)) {
        std::fprintf(stderr,
                     "FAIL: exposure-normalized asymmetry=%.3f, expected near 0\n",
                     s.travelAsymmetryIndex);
        return false;
    }
    return true;
}

bool checkOneSidedTravelRaisesLiveSymmetryPrompt() {
    MovementCoverage cov;
    const glm::vec3 head(0.0f, 1.7f, 0.0f);
    // The saber hand traces a smooth head-relative ring: it regularly visits
    // overhead, low, and wide regions, so this test isolates asymmetry rather
    // than accidentally earning an unused-region prompt. The raised but fixed
    // off-hand is observable and guard-ready, yet contributes no travel.
    const glm::vec3 raisedLeft(-0.20f, 1.45f, -0.10f);
    bool fired = false;
    for (int i = 0; i < 60 * 18; ++i) {
        const float phase = static_cast<float>(i) * kDt * 3.14159265f;
        const glm::vec3 right(0.45f * std::sin(phase),
                              1.45f + 0.45f * std::cos(phase),
                              -0.10f);
        cov.update(kDt, frameLR(head, right, true, raisedLeft));
        if (cov.activePrompt() == MovementPromptId::HandAsymmetry) {
            fired = true;
            break;
        }
    }
    if (!fired) return fail("one-sided observed travel never raised the live symmetry prompt");
    if (std::strlen(mdojo::movementPromptText(MovementPromptId::HandAsymmetry)) == 0) {
        return fail("hand-symmetry prompt has no coaching text");
    }
    if (cov.summary().handSymmetryPrompts != 1) {
        return fail("hand-symmetry summary did not record the prompt edge");
    }
    return true;
}

bool checkReachCoverageFlowsIntoSummary() {
    // MovementCoverage owns the ReachCoverage grid (analytics owns
    // analytics); its summary must carry the envelope outcome so the
    // sidecar/review layer never re-derives grid knowledge.
    MovementCoverage cov;

    // Untouched: nothing tracked yet -> zero coverage, all 20 cells dead.
    mdojo::MovementSummary before = cov.summary();
    if (before.reachEnvelopeCoverage01 != 0.0f ||
        before.reachDeadCellCount != mdojo::ReachCoverage::kEnvelopeCells) {
        return fail("an untouched session must report zero reach coverage / all cells dead");
    }

    // 2 s of a front-low hold: exactly one envelope cell passes the
    // visited threshold (deterministic — same binning as ReachCoverage's
    // own contract), so coverage = 1/20 and 19 cells stay dead.
    const glm::vec3 head(0.0f, 1.7f, 0.0f);
    const glm::vec3 hand(0.0f, 1.25f, -0.45f);  // front (-Z), low band
    for (int i = 0; i < 120; ++i) cov.update(kDt, frame(true, head, hand));

    if (cov.reach().trackedSeconds() <= 0.0f) {
        return fail("reach analytics never advanced through MovementCoverage::update");
    }
    const mdojo::MovementSummary s = cov.summary();
    if (!near(s.reachEnvelopeCoverage01, 1.0f / 20.0f, 1.0e-5f)) {
        std::fprintf(stderr, "FAIL: reach coverage=%.4f, expected 0.05\n",
                     s.reachEnvelopeCoverage01);
        return false;
    }
    if (s.reachDeadCellCount != 19) {
        std::fprintf(stderr, "FAIL: reach dead cells=%u, expected 19\n",
                     s.reachDeadCellCount);
        return false;
    }
    return true;
}

// Cross-body range is distinct from wide reach: a player can make large
// right-side arcs forever without ever moving through the body's centreline.
// Cycle all existing regions under their idle limits so this test proves the
// new body-relative timer is the only prompt that becomes eligible.
bool checkCrossBodyReachIsPromptedAndPersisted() {
    MovementCoverage cov;
    const glm::vec3 head(0.0f, 1.7f, 0.0f);
    const glm::vec3 stations[3] = {
        glm::vec3(0.45f, 1.80f, -0.20f),  // overhead + wide
        glm::vec3(0.00f, 1.20f, -0.35f),  // low
        glm::vec3(0.00f, 1.45f, -0.35f),  // centred chest reach
    };
    bool fired = false;
    for (int i = 0; i < 60 * 12; ++i) {
        cov.update(kDt, frame(true, head, stations[(i / 90) % 3]));
        if (cov.activePrompt() == MovementPromptId::ReachCrossBody) {
            fired = true;
            break;
        }
    }
    if (!fired) return fail("unused cross-body reach never raised the live prompt");
    if (std::strlen(mdojo::movementPromptText(MovementPromptId::ReachCrossBody)) == 0) {
        return fail("cross-body prompt has no coaching text");
    }
    const mdojo::MovementSummary before = cov.summary();
    if (before.crossBodyPrompts != 1 || !before.crossBodyEvidenceSufficient ||
        before.crossBodyReachSeconds != 0.0f || before.crossBodyCoverage01 != 0.0f) {
        return fail("cross-body summary did not preserve unused-range evidence");
    }

    // A deliberately modest left-side station resets the idle timer and
    // contributes coverage without making the cross-body cue a safety-risky
    // demand for extreme torso rotation.
    for (int i = 0; i < 60; ++i) {
        cov.update(kDt, frame(true, head, glm::vec3(-0.20f, 1.45f, -0.35f)));
    }
    const mdojo::MovementSummary after = cov.summary();
    if (after.crossBodyReachSeconds <= 0.0f || after.crossBodyCoverage01 <= 0.0f) {
        return fail("observed cross-body reach did not enter the summary");
    }
    return true;
}

// --- Live motion-quality (jerky-swings) nudge ------------------------------
// Fixture shape: an arc that sweeps through ALL THREE reach regions every
// cycle (so no reach timer ever starves) with optional high-frequency tremor
// layered on. With tremor, the ONLY starving signal is measured smoothness —
// isolating the new prompt from the pre-existing selection behavior.
mdojo::TrackingFrame regionSweepFrame(float t, bool tremor) {
    const float w = 2.0f;  // rad/s: each region revisited every ~3.1 s << kIdleSeconds
    const float s = std::sin(w * t);
    glm::vec3 hand(0.45f * s, 1.7f + 0.45f * s, -0.45f);
    if (tremor) hand.x += 0.02f * std::sin(94.2f * t);  // 2 cm @ 15 Hz
    return frame(true, glm::vec3(0.0f, 1.7f, 0.0f), hand);
}

bool checkJerkySwingsRaiseTheMotionQualityPromptAfterTheGate() {
    MovementCoverage cov;
    bool sawJerky = false;
    for (int i = 0; i < 60 * 30; ++i) {  // 30 s of sustained tremor
        cov.update(kDt, regionSweepFrame(static_cast<float>(i) * kDt, true));
        if (cov.activePrompt() == MovementPromptId::JerkyMotion) {
            // Honesty gate: the verdict needs kMinVerdictSeconds of sampled
            // motion AND kIdleSeconds of sustained low smoothness — firing
            // inside the first 10 s would mean the gate was skipped.
            if (i < 60 * 10) {
                return fail("jerky-motion prompt fired before the verdict+idle gates could pass");
            }
            sawJerky = true;
            break;
        }
        if (cov.activePrompt() != MovementPromptId::None) {
            return fail("a reach prompt fired despite continuous coverage of all regions");
        }
    }
    if (!sawJerky) return fail("sustained jerky swinging never raised the motion-quality prompt");
    if (std::strlen(mdojo::movementPromptText(MovementPromptId::JerkyMotion)) == 0) {
        return fail("jerky-motion prompt has no coaching text");
    }
    return true;
}

bool checkSmoothSwingsNeverRaiseTheMotionQualityPrompt() {
    MovementCoverage cov;
    for (int i = 0; i < 60 * 120; ++i) {  // 120 s, well past every gate
        cov.update(kDt, regionSweepFrame(static_cast<float>(i) * kDt, false));
        if (cov.activePrompt() != MovementPromptId::None) {
            return fail("a smooth all-region sweep raised a prompt");
        }
    }
    return true;
}

bool checkJerkyPromptRearmsAndCapsInsteadOfCampingTheSlot() {
    // The smoothness average moves slowly: once low it stays low for the
    // whole run, so without the display window + session cap this prompt
    // would own the shared HUD slot forever (the off-hand failure mode).
    MovementCoverage cov;
    uint32_t starts = 0;
    bool sawAfterCap = false;
    MovementPromptId previous = MovementPromptId::None;
    for (int i = 0; i < 60 * 300; ++i) {  // 5 minutes of sustained tremor
        cov.update(kDt, regionSweepFrame(static_cast<float>(i) * kDt, true));
        const MovementPromptId active = cov.activePrompt();
        if (active == MovementPromptId::JerkyMotion &&
            previous != MovementPromptId::JerkyMotion) {
            ++starts;
            if (starts > MovementCoverage::kJerkyMaxOccurrencesPerSession) sawAfterCap = true;
        }
        previous = active;
    }
    if (starts != MovementCoverage::kJerkyMaxOccurrencesPerSession) {
        std::fprintf(stderr, "FAIL: jerky prompt started %u times, expected the cap (%u)\n",
                     starts, MovementCoverage::kJerkyMaxOccurrencesPerSession);
        return false;
    }
    if (sawAfterCap) return fail("jerky prompt fired again after reaching its session cap");
    return true;
}

bool checkMockScriptedSourceNeverTriggersTheJerkyPrompt() {
    // Golden-inertness guarantee: the mock source's scripted swing is a pure
    // ~2.2 rad/s arc (smoothness well above the threshold), so the new
    // prompt must be provably silent on every mock/replay fixture run.
    MovementCoverage cov;
    for (int i = 0; i < 60 * 120; ++i) {  // 120 s of the real mock script
        const double t = static_cast<double>(i) * kDt;
        const mdojo::XRSample s = mdojo::mockSaberSwingSample(t);
        TrackingFrame f;
        f.headsetTracked         = s.headTracked ? 1 : 0;
        f.leftControllerTracked  = s.leftTracked ? 1 : 0;
        f.rightControllerTracked = s.rightTracked ? 1 : 0;
        f.headsetPose            = s.head;
        f.leftControllerPose     = s.leftPose;
        f.rightControllerPose    = s.rightPose;
        cov.update(kDt, f);
        if (cov.activePrompt() == MovementPromptId::JerkyMotion) {
            return fail("the mock scripted swing triggered the jerky-motion prompt");
        }
    }
    return true;
}

// Off-hand posture is a separate wellness signal from hand-travel symmetry:
// it measures whether the observable off-hand was actually held in the shared
// guard band. A short observation must not manufacture a ratio verdict; once
// enough tracked time exists, the persisted fraction must match the frames.
bool checkOffHandGuardCoverageIsEvidenceGated() {
    MovementCoverage cov;
    const glm::vec3 head(0.0f, 1.7f, 0.0f);
    const glm::vec3 right(0.0f, 1.45f, 0.0f);
    const glm::vec3 passiveLeft(-0.25f, 0.95f, -0.10f);
    const glm::vec3 raisedLeft(-0.25f, 1.45f, -0.10f);

    for (int i = 0; i < 60 * 4; ++i) {
        cov.update(kDt, frameLR(head, right, true, passiveLeft));
    }
    const mdojo::MovementSummary early = cov.summary();
    if (!near(early.offHandGuardTrackedSeconds, 4.0f, 0.05f) ||
        early.offHandGuardRaisedSeconds != 0.0f ||
        early.offHandGuardCoverage01 != 0.0f ||
        early.offHandGuardEvidenceSufficient) {
        return fail("short off-hand observation produced an ungated posture verdict");
    }

    for (int i = 0; i < 60 * 6; ++i) {
        cov.update(kDt, frameLR(head, right, true, raisedLeft));
    }
    const mdojo::MovementSummary complete = cov.summary();
    if (!near(complete.offHandGuardTrackedSeconds, 10.0f, 0.05f) ||
        !near(complete.offHandGuardRaisedSeconds, 6.0f, 0.05f) ||
        !near(complete.offHandGuardCoverage01, 0.60f, 0.02f) ||
        !complete.offHandGuardEvidenceSufficient) {
        return fail("off-hand guard coverage did not match tracked raised time");
    }
    return true;
}

}  // namespace

int main() {
    bool ok = true;
    ok = checkWidePromptFollowsHeadFacing() && ok;
    ok = checkNoPromptWhileMovingThroughAllRegions() && ok;
    ok = checkIdleNeutralHoldRaisesAPrompt() && ok;
    ok = checkTrackingLossSuppressesPrompts() && ok;
    ok = checkPromptReachesHudLayout() && ok;
    ok = checkOffHandNudgeRearmsInsteadOfStarvingOtherPrompts() && ok;
    ok = checkOffHandNudgeCapsOccurrencesOverLongSession() && ok;
    ok = checkHandTravelAccumulatesAndIgnoresTeleports() && ok;
    ok = checkTravelPausesAcrossTrackingGapsPerHand() && ok;
    ok = checkAsymmetryIndexSeparatesOneSidedFromBalancedMotion() && ok;
    ok = checkSymmetryNormalizesUnequalTrackingExposure() && ok;
    ok = checkOneSidedTravelRaisesLiveSymmetryPrompt() && ok;
    ok = checkReachCoverageFlowsIntoSummary() && ok;
    ok = checkCrossBodyReachIsPromptedAndPersisted() && ok;
    ok = checkJerkySwingsRaiseTheMotionQualityPromptAfterTheGate() && ok;
    ok = checkSmoothSwingsNeverRaiseTheMotionQualityPrompt() && ok;
    ok = checkJerkyPromptRearmsAndCapsInsteadOfCampingTheSlot() && ok;
    ok = checkMockScriptedSourceNeverTriggersTheJerkyPrompt() && ok;
    ok = checkOffHandGuardCoverageIsEvidenceGated() && ok;
    if (!ok) return 1;
    std::printf("movement coverage contract ok\n");
    return 0;
}
