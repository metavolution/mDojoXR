#include <cmath>
#include <cstdio>

#include "gameplay/SimpleDojoMode.h"
#include "tracking/MockTrackingSource.h"

namespace {

using mdojo::TrackingFrame;
using mdojo::XRSample;

TrackingFrame frameFromSample(const XRSample& sample, double appTimeSeconds, bool isMock) {
    TrackingFrame f;
    f.appTimeSeconds         = appTimeSeconds;
    f.sourceTimestampNs = sample.sourceTimestampNs;
    f.headsetPose            = sample.head;
    f.leftControllerPose     = sample.leftPose;
    f.rightControllerPose    = sample.rightPose;
    f.headsetTracked         = sample.headTracked ? 1 : 0;
    f.leftControllerTracked  = sample.leftTracked ? 1 : 0;
    f.rightControllerTracked = sample.rightTracked ? 1 : 0;
    f.sourceKind             = static_cast<uint8_t>(
        isMock ? mdojo::TrackingSourceKind::MockSaber : mdojo::TrackingSourceKind::LiveXR);
    f.leftController         = sample.leftState;
    f.rightController        = sample.rightState;
    return f;
}

bool near(float a, float b, float eps = 1e-4f) {
    return std::fabs(a - b) <= eps;
}

bool fail(const char* msg) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    return false;
}

XRSample sampleThatCutsCurrentTarget() {
    XRSample s;
    s.sourceTimestampNs = 1'000'000'000;
    s.headTracked = true;
    s.head.position[1] = 1.70f;
    s.rightTracked = true;

    // Use the current authored side lane, independent of layout art changes.
    const auto target = mdojo::BasicEncounterLayout::kTargetSpots[0];
    s.rightPose.position[0] = target.x;
    s.rightPose.position[1] = target.y;
    s.rightPose.position[2] = target.z + 0.60f;
    s.rightPose.orientation[3] = 1.0f;
    return s;
}

bool checkMockSampleProducesValidSaber() {
    const XRSample sample = mdojo::mockSaberSwingSample(0.5);
    const TrackingFrame frame = frameFromSample(sample, 0.5, true);

    mdojo::SimpleDojoMode game;
    game.update(0.5, 1.0f / 90.0f, 1.0f / 90.0f, frame);

    if (!game.saberValid()) return fail("mock frame did not produce a valid saber");
    if (frame.sourceKind != static_cast<uint8_t>(mdojo::TrackingSourceKind::MockSaber)) {
        return fail("mock frame did not preserve mock source provenance");
    }
    if (frame.rightControllerTracked != 1) return fail("mock right controller was not tracked");
    if (!near(game.saber().base.y, 1.25f)) return fail("mock saber base height changed unexpectedly");
    return true;
}

bool checkHitAndRespawnContract() {
    mdojo::SimpleDojoMode game;

    const TrackingFrame hitFrame = frameFromSample(sampleThatCutsCurrentTarget(), 1.0, true);
    game.update(1.0, 1.0f / 90.0f, 1.0f / 90.0f, hitFrame);

    if (game.score() != 1) return fail("target hit did not increment score once");
    if (game.combo() != 1) return fail("target hit did not start combo");
    if (game.bestCombo() != 1) return fail("target hit did not update best combo");
    if (game.target().alive) return fail("target stayed alive after intersecting saber hit");
    if (game.hitFlash01() <= 0.0f) return fail("hit flash was not started");
    const std::span<const mdojo::PresentationCue> hitCues = game.presentationCues();
    if (hitCues.size() != 1 || hitCues.front().id != mdojo::CueId::PracticeTargetHit ||
        !near(hitCues.front().position.x, game.target().position.x) ||
        !near(hitCues.front().position.y, game.target().position.y) ||
        !near(hitCues.front().position.z, game.target().position.z)) {
        return fail("target hit did not emit one spatial practice-target cue");
    }

    game.update(1.1, 1.0f / 90.0f, 1.0f / 90.0f, hitFrame);
    if (game.score() != 1) return fail("dead target was scored repeatedly");
    if (game.combo() != 1) return fail("dead target changed combo unexpectedly");
    if (!game.presentationCues().empty()) {
        return fail("practice-target cue leaked into a later rule step");
    }

    game.update(2.0, mdojo::SimpleDojoMode::kRespawnSeconds + 0.01f, mdojo::SimpleDojoMode::kRespawnSeconds + 0.01f, hitFrame);
    if (!game.target().alive) return fail("target did not respawn after respawn interval");
    if (game.score() != 1) return fail("respawn update changed score unexpectedly");
    if (game.target().arrival01 != 1.0f)
        return fail("respawn must start the target's visual arrival");

    TrackingFrame idle = hitFrame;
    idle.rightControllerPose.position[0] = 3.0f;
    game.breakKinematicContinuity();
    game.update(2.1, mdojo::kPracticeTargetArrivalSeconds * 0.5f,
                mdojo::kPracticeTargetArrivalSeconds * 0.5f, idle);
    if (!game.target().alive || !near(game.target().arrival01, 0.5f) || game.score() != 1)
        return fail("arrival must decay while the respawned target remains interactive");
    game.update(2.2, mdojo::kPracticeTargetArrivalSeconds,
                mdojo::kPracticeTargetArrivalSeconds, idle);
    if (game.target().arrival01 != 0.0f || game.score() != 1)
        return fail("arrival must expire without changing score");
    game.update(6.0, mdojo::SimpleDojoMode::kComboTimeoutSeconds + 0.01f,
                mdojo::SimpleDojoMode::kComboTimeoutSeconds + 0.01f, idle);
    if (game.combo() != 0) return fail("combo did not time out");
    if (game.bestCombo() != 1) return fail("combo timeout lost best combo");
    return true;
}

// The world-anchor gate must preserve a live target/combo through a headset
// dropout, even if the recorder pose bytes themselves fall back to zero. A
// recovered, tracked frame then resumes the normal target and combo clocks.
bool checkHeadTrackingLossPausesTargetAndCombo() {
    mdojo::SimpleDojoMode game;
    const TrackingFrame tracked = frameFromSample(sampleThatCutsCurrentTarget(), 1.0, true);
    game.update(1.0, 1.0f / 90.0f, 1.0f / 90.0f, tracked);
    if (game.score() != 1 || game.combo() != 1 || game.target().alive) {
        return fail("target setup did not create a live combo and respawn timer");
    }

    TrackingFrame lost = tracked;
    lost.headsetTracked = 0;
    lost.headsetPose = {};  // exercise the actual stale/default-pose hazard
    for (int i = 0; i < 60 * 4; ++i) {  // exceeds the normal 3 s combo timeout
        game.update(1.0 + static_cast<double>(i) / 60.0, 1.0f / 60.0f, 1.0f / 60.0f, lost);
    }
    if (game.score() != 1 || game.combo() != 1 || game.target().alive) {
        return fail("head tracking loss advanced target state or consumed the combo");
    }

    // A normal tracked frame owns the old behavior again: the target respawns
    // and an elapsed combo expires.
    game.update(6.0, mdojo::SimpleDojoMode::kComboTimeoutSeconds + 0.01f, mdojo::SimpleDojoMode::kComboTimeoutSeconds + 0.01f, tracked);
    if (!game.target().alive) return fail("target did not resume its respawn clock");
    if (game.combo() != 0) return fail("combo did not resume its timeout clock");
    return true;
}

bool checkTargetArrivalPausesWithInteraction() {
    mdojo::SimpleDojoMode game;
    TrackingFrame frame = frameFromSample(sampleThatCutsCurrentTarget(), 1.0, true);
    game.update(1.0, 0.01f, 0.01f, frame);
    if (game.score() != 1 || game.target().alive)
        return fail("arrival pause fixture must cut the target");
    frame.rightControllerPose.position[0] = 3.0f;
    game.breakKinematicContinuity();
    game.update(2.0, mdojo::SimpleDojoMode::kRespawnSeconds + 0.01f,
                mdojo::SimpleDojoMode::kRespawnSeconds + 0.01f, frame);
    if (!game.target().alive || game.target().arrival01 != 1.0f)
        return fail("arrival pause fixture must respawn the target");
    const auto position = game.target().position;
    TrackingFrame lost = frame;
    lost.headsetTracked = 0;
    game.update(3.0, 1.0f, 1.0f, lost);
    if (game.target().arrival01 != 1.0f || game.target().position != position || game.score() != 1)
        return fail("head tracking loss must pause the target arrival");
    lost = frame;
    lost.rightControllerTracked = 0;
    game.update(4.0, 1.0f, 1.0f, lost);
    if (game.target().arrival01 != 1.0f || game.target().position != position || game.score() != 1)
        return fail("saber tracking loss must pause the target arrival");
    game.update(4.1, mdojo::kPracticeTargetArrivalSeconds * 0.25f,
                mdojo::kPracticeTargetArrivalSeconds * 0.25f, frame);
    if (!near(game.target().arrival01, 0.75f) || game.score() != 1)
        return fail("target arrival must resume only on an interactive step");
    return true;
}

bool checkOffHandSwayStaysBelowGuardBandAndFeedsAnalytics() {
    // The scripted off-hand sway exists for the analytics layer only. Two
    // tripwires guard that intent:
    //   1) no gameplay change: the left hand must NEVER clear the off-hand
    //      guard-arm band (MovementCoverage::kOffHandRaiseBandM) — otherwise
    //      the sway would start arming the guard and blocking bolts;
    //   2) real analytics: travel accumulates on BOTH hands and the
    //      asymmetry index leaves the degenerate ~1.0 a constant off-hand
    //      produced, while staying meaningfully saber-hand dominated.
    // Also pins purity: same t -> bit-identical sample (replay/repeat truth).
    const XRSample a = mdojo::mockSaberSwingSample(1.25);
    const XRSample b = mdojo::mockSaberSwingSample(1.25);
    for (int i = 0; i < 3; ++i) {
        if (a.leftPose.position[i] != b.leftPose.position[i] ||
            a.rightPose.position[i] != b.rightPose.position[i]) {
            return fail("mockSaberSwingSample is not a pure function of t");
        }
    }

    mdojo::MovementCoverage cov;
    const float dt = 1.0f / 60.0f;
    for (int i = 0; i < 60 * 120; ++i) {  // 120 s of scripted play
        const double t = static_cast<double>(i) * static_cast<double>(dt);
        const XRSample s = mdojo::mockSaberSwingSample(t);
        if (s.leftPose.position[1] - s.head.position[1] >=
            -mdojo::MovementCoverage::kOffHandRaiseBandM) {
            return fail("mock off-hand sway crossed the guard-arm band (gameplay change)");
        }
        cov.update(dt, frameFromSample(s, t, true));
    }

    const mdojo::MovementSummary sum = cov.summary();
    if (sum.leftHandTravelM <= 2.0f) {
        return fail("mock off-hand sway accumulated no meaningful travel");
    }
    if (sum.rightHandTravelM <= sum.leftHandTravelM) {
        return fail("mock saber hand should still dominate travel");
    }
    if (sum.travelAsymmetryIndex <= 0.05f || sum.travelAsymmetryIndex >= 0.95f) {
        std::fprintf(stderr, "FAIL: mock asymmetry=%.3f, expected non-degenerate saber dominance\n",
                     sum.travelAsymmetryIndex);
        return false;
    }
    return true;
}

bool checkMockGuardDrillAlternatesPostureDeterministically() {
    const XRSample rest = mdojo::mockGuardDrillSample(1.0);
    const XRSample guard = mdojo::mockGuardDrillSample(3.0);
    const XRSample guardRepeat = mdojo::mockGuardDrillSample(3.0);
    const float band = -mdojo::MovementCoverage::kOffHandRaiseBandM;
    if (rest.leftPose.position[1] - rest.head.position[1] >= band) {
        return fail("guard drill rest phase unexpectedly arms the guard");
    }
    if (guard.leftPose.position[1] - guard.head.position[1] < band ||
        guard.leftState.grip != 1.0f) {
        return fail("guard drill guard phase did not expose the raised pose");
    }
    for (int i = 0; i < 3; ++i) {
        if (guard.leftPose.position[i] != guardRepeat.leftPose.position[i]) {
            return fail("guard drill pose is not deterministic for a timestamp");
        }
    }

    mdojo::MovementCoverage cov;
    constexpr float dt = 1.0f / 60.0f;
    for (int i = 0; i < 60 * 12; ++i) {
        const double t = static_cast<double>(i) * dt;
        cov.update(dt, frameFromSample(mdojo::mockGuardDrillSample(t), t, true));
    }
    const mdojo::MovementSummary sum = cov.summary();
    if (!sum.offHandGuardEvidenceSufficient || sum.offHandGuardCoverage01 <= 0.15f ||
        sum.offHandGuardCoverage01 >= 0.65f) {
        return fail("guard drill did not produce a plausible evidence-backed posture ratio");
    }
    return true;
}

}  // namespace

int main() {
    if (!checkMockSampleProducesValidSaber()) return 1;
    if (!checkHitAndRespawnContract()) return 1;
    if (!checkHeadTrackingLossPausesTargetAndCombo()) return 1;
    if (!checkTargetArrivalPausesWithInteraction()) return 1;
    if (!checkOffHandSwayStaysBelowGuardBandAndFeedsAnalytics()) return 1;
    if (!checkMockGuardDrillAlternatesPostureDeterministically()) return 1;
    std::printf("mock gameplay contract ok\n");
    return 0;
}
