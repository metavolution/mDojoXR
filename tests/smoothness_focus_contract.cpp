#include <cstdio>

#include "gameplay/SimpleDojoMode.h"

namespace {

constexpr float kDt = 0.01f;

bool fail(const char* message) {
    std::fprintf(stderr, "FAIL: %s\n", message);
    return false;
}

mdojo::TrackingFrame trackedFrame(float x, float z, double appTime) {
    mdojo::TrackingFrame frame;
    frame.appTimeSeconds = appTime;
    frame.headsetTracked = 1;
    frame.rightControllerTracked = 1;
    frame.headsetPose.position[1] = 1.70f;
    frame.headsetPose.orientation[3] = 1.0f;
    frame.rightControllerPose.position[0] = x;
    frame.rightControllerPose.position[1] = 1.25f;
    frame.rightControllerPose.position[2] = z;
    frame.rightControllerPose.orientation[3] = 1.0f;
    return frame;
}

// A constant-speed hand path develops a high FlowQuality score without
// touching the target: the blade points down -Z and remains far in front of
// the target at z = -0.35. It is deterministic recorder truth, not a test
// backdoor into analytics state.
bool establishSmoothEvidence(mdojo::SimpleDojoMode& game, double& appTime) {
    for (int i = 0; i < 1200; ++i) {
        const float x = -1.0f + 0.004f * static_cast<float>(i);
        game.update(appTime, kDt, trackedFrame(x, 1.0f, appTime));
        appTime += kDt;
    }
    const mdojo::MovementSummary summary = game.movementSummary();
    return summary.flowSampleSeconds >= mdojo::FlowQuality::kMinVerdictSeconds &&
           summary.flowSmoothness01 >= mdojo::SimpleDojoMode::kSmoothnessRewardThreshold;
}

void cutInitialTarget(mdojo::SimpleDojoMode& game, double& appTime) {
    // Target starts at (0.45, 1.25, -0.35); this identity-orientation grip
    // produces a -Z blade segment through it.
    game.update(appTime, kDt, trackedFrame(0.45f, 0.05f, appTime));
    appTime += kDt;
}

bool checkSmoothnessFocusRewardsOnlyVerifiedCleanMotion() {
    mdojo::SimpleDojoMode focused;
    focused.setSessionTuning(mdojo::SessionTuning{.smoothnessEmphasis = 1.0f});
    double focusedTime = 0.0;
    if (!establishSmoothEvidence(focused, focusedTime)) {
        return fail("constant-speed path did not establish smoothness evidence");
    }
    cutInitialTarget(focused, focusedTime);
    if (focused.score() != 2 || focused.combo() != 2) {
        return fail("verified smoothness focus did not award one bounded target bonus");
    }
    if (focused.summary().focusBonusPoints != 1) {
        return fail("summary did not attribute the smoothness bonus point");
    }

    mdojo::SimpleDojoMode neutral;
    double neutralTime = 0.0;
    if (!establishSmoothEvidence(neutral, neutralTime)) {
        return fail("neutral control did not establish smoothness evidence");
    }
    cutInitialTarget(neutral, neutralTime);
    if (neutral.score() != 1 || neutral.combo() != 1) {
        return fail("neutral tuning changed the authored target score path");
    }
    if (neutral.summary().focusBonusPoints != 0) {
        return fail("neutral summary attributed a nonexistent focus bonus");
    }
    return true;
}

bool checkFocusNeverRewardsUnverifiedMotion() {
    mdojo::SimpleDojoMode game;
    game.setSessionTuning(mdojo::SessionTuning{.smoothnessEmphasis = 1.0f});
    double appTime = 0.0;
    cutInitialTarget(game, appTime);
    if (game.score() != 1 || game.combo() != 1) {
        return fail("smoothness focus rewarded a target before evidence existed");
    }
    if (game.summary().focusBonusPoints != 0) {
        return fail("unverified motion leaked into focus bonus attribution");
    }
    return true;
}

}  // namespace

int main() {
    if (!checkSmoothnessFocusRewardsOnlyVerifiedCleanMotion()) return 1;
    if (!checkFocusNeverRewardsUnverifiedMotion()) return 1;
    std::puts("smoothness focus contract ok");
    return 0;
}
