#include <cstdio>
#include <cstring>
#include <string>

#include <glm/glm.hpp>

#include "gameplay/SimpleDojoMode.h"
#include "gameplay/immortal/MeTaImmOrTaLSystem.h"
#include "persistence/MovementSummaryWriter.h"

// Contract for movement-coaching truth capture (the movement-pillar
// counterpart to combat_summary_contract.cpp):
//   - both GameSystem implementations expose movementSummary() through the
//     seam, backed by their own MovementCoverage member;
//   - a sustained idle region counts as ONE occurrence, not one per frame
//     (edge-triggered), and accumulates promptActiveSeconds;
//   - the JSON sidecar round-trips every field.

namespace {

using mdojo::ImmortalLevel;
using mdojo::MeTaImmOrTaLSystem;
using mdojo::MovementSummary;
using mdojo::TrackingFrame;

constexpr float kDt = 1.0f / 60.0f;

bool fail(const char* msg) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    return false;
}

bool has(const std::string& hay, const char* needle) {
    return hay.find(needle) != std::string::npos;
}

// Neutral chest-height, centred hand: not overhead, not low, not wide — the
// same idle-inducing pose used by movement_coverage_contract.cpp.
TrackingFrame idleNeutralFrame() {
    TrackingFrame f;
    f.headsetTracked = 1;
    f.headsetPose.position[1] = 1.7f;
    f.rightControllerTracked = 1;
    f.rightControllerPose.position[0] = 0.05f;
    f.rightControllerPose.position[1] = 1.45f;
    return f;
}

bool checkSustainedIdleCountsOnceAndAccumulatesTime() {
    mdojo::SimpleDojoMode game;
    const TrackingFrame f = idleNeutralFrame();
    double t = 0.0;
    for (int i = 0; i < 60 * 20; ++i) {  // 20 s, well past the 8 s idle threshold
        t += kDt;
        game.update(t, kDt, kDt, f);
    }
    const MovementSummary s = game.movementSummary();
    const uint32_t total = s.overheadPrompts + s.lowGuardPrompts + s.sidewaysPrompts;
    if (total != 1) return fail("a sustained idle hold should count as exactly one occurrence");
    if (s.promptActiveSeconds <= 0.0f) return fail("no active prompt time recorded");
    if (s.promptActiveSeconds >= 20.0f) {
        return fail("active seconds should be less than the full run (idle ramp-up excluded)");
    }
    return true;
}

bool checkBothSystemsExposeMovementSummary() {
    MeTaImmOrTaLSystem game(ImmortalLevel::Marksman);
    const TrackingFrame f = idleNeutralFrame();
    double t = 0.0;
    for (int i = 0; i < 60 * 20; ++i) {
        t += kDt;
        game.update(t, kDt, kDt, f);
    }
    const MovementSummary s = game.movementSummary();
    if (s.overheadPrompts + s.lowGuardPrompts + s.sidewaysPrompts == 0) {
        return fail("MeTaImmOrTaLSystem never surfaced a movement summary occurrence");
    }
    // Reach analytics ride the same MovementCoverage member, so every mode
    // gets the envelope outcome for free: the 20 s hold covers exactly one
    // envelope cell (front, chest offset) — coverage > 0 but nowhere near 1.
    if (s.reachEnvelopeCoverage01 <= 0.0f || s.reachEnvelopeCoverage01 >= 1.0f) {
        return fail("MeTaImmOrTaLSystem summary carries no plausible reach coverage");
    }
    if (s.reachDeadCellCount == 0 || s.reachDeadCellCount >= 20) {
        return fail("MeTaImmOrTaLSystem summary carries no plausible reach dead-cell count");
    }
    return true;
}

bool checkJsonRoundTrips() {
    MovementSummary s;
    s.frames             = 500;
    s.durationSeconds     = 8.333;
    s.overheadPrompts     = 2;
    s.lowGuardPrompts     = 0;
    s.sidewaysPrompts     = 1;
    s.crossBodyPrompts    = 2;
    s.promptActiveSeconds = 12.5f;
    s.rightHandTravelM     = 42.25f;
    s.leftHandTravelM      = 10.5f;
    s.rightHandTrackedSeconds = 52.0f;
    s.leftHandTrackedSeconds = 48.0f;
    s.bilateralHandTrackedSeconds = 44.0f;
    s.travelAsymmetryIndex = 0.602f;
    s.handSymmetryEvidenceSufficient = true;
    s.reachEnvelopeCoverage01 = 0.35f;
    s.reachDeadCellCount      = 13;
    s.reachTrackedSeconds     = 20.0f;
    s.reachEvidenceSufficient = true;
    s.crossBodyTrackedSeconds = 20.0f;
    s.crossBodyReachSeconds   = 3.5f;
    s.crossBodyCoverage01     = 0.175f;
    s.crossBodyEvidenceSufficient = true;
    s.flowSmoothness01  = 0.82f;
    s.flowSampleSeconds = 41.5f;
    s.flowEvidenceSufficient = true;
    s.stillnessSeconds  = 6.25f;
    s.peakHandSpeedMps  = 3.125f;
    s.jerkyPrompts      = 3;
    s.offHandGuardTrackedSeconds = 20.0f;
    s.offHandGuardRaisedSeconds  = 7.5f;
    s.offHandGuardCoverage01     = 0.375f;
    s.offHandGuardEvidenceSufficient = true;
    s.handSymmetryPrompts = 3;

    const std::string json = mdojo::movementSummaryJson(s);
    if (!has(json, "mdojoxr.movementSummary.v3")) return fail("json missing schema");
    if (!has(json, "\"frames\": 500")) return fail("json missing frames");
    if (!has(json, "\"overheadPrompts\": 2")) return fail("json missing overheadPrompts");
    if (!has(json, "\"sidewaysPrompts\": 1")) return fail("json missing sidewaysPrompts");
    if (!has(json, "\"crossBodyPrompts\": 2")) return fail("json missing cross-body prompts");
    if (!has(json, "\"promptActiveSeconds\": 12.500")) return fail("json missing promptActiveSeconds");
    if (!has(json, "\"rightHandTravelM\": 42.250")) return fail("json missing rightHandTravelM");
    if (!has(json, "\"leftHandTravelM\": 10.500")) return fail("json missing leftHandTravelM");
    if (!has(json, "\"rightHandTrackedSeconds\": 52.000")) return fail("json missing right-hand observed time");
    if (!has(json, "\"leftHandTrackedSeconds\": 48.000")) return fail("json missing left-hand observed time");
    if (!has(json, "\"bilateralHandTrackedSeconds\": 44.000")) return fail("json missing bilateral observed time");
    if (!has(json, "\"travelAsymmetryIndex\": 0.602")) return fail("json missing travelAsymmetryIndex");
    if (!has(json, "\"handSymmetryEvidenceSufficient\": true")) return fail("json missing symmetry evidence verdict");
    if (!has(json, "\"reachEnvelopeCoverage01\": 0.350")) return fail("json missing reachEnvelopeCoverage01");
    if (!has(json, "\"reachDeadCellCount\": 13")) return fail("json missing reachDeadCellCount");
    if (!has(json, "\"reachTrackedSeconds\": 20.000")) return fail("json missing reach observed time");
    if (!has(json, "\"reachEvidenceSufficient\": true")) return fail("json missing reach evidence verdict");
    if (!has(json, "\"crossBodyTrackedSeconds\": 20.000")) return fail("json missing cross-body observed time");
    if (!has(json, "\"crossBodyReachSeconds\": 3.500")) return fail("json missing cross-body reach time");
    if (!has(json, "\"crossBodyCoverage01\": 0.175")) return fail("json missing cross-body coverage");
    if (!has(json, "\"crossBodyEvidenceSufficient\": true")) return fail("json missing cross-body evidence verdict");
    if (!has(json, "\"flowSmoothness01\": 0.820")) return fail("json missing flowSmoothness01");
    if (!has(json, "\"flowSampleSeconds\": 41.500")) return fail("json missing flowSampleSeconds");
    if (!has(json, "\"flowEvidenceSufficient\": true")) return fail("json missing flow evidence verdict");
    if (!has(json, "\"stillnessSeconds\": 6.250")) return fail("json missing stillnessSeconds");
    if (!has(json, "\"peakHandSpeedMps\": 3.125")) return fail("json missing peakHandSpeedMps");
    if (!has(json, "\"jerkyPrompts\": 3")) return fail("json missing jerkyPrompts");
    if (!has(json, "\"offHandGuardTrackedSeconds\": 20.000")) return fail("json missing off-hand observed time");
    if (!has(json, "\"offHandGuardRaisedSeconds\": 7.500")) return fail("json missing off-hand raised time");
    if (!has(json, "\"offHandGuardCoverage01\": 0.375")) return fail("json missing off-hand guard coverage");
    if (!has(json, "\"offHandGuardEvidenceSufficient\": true")) return fail("json missing off-hand evidence verdict");
    if (!has(json, "\"handSymmetryPrompts\": 3")) return fail("json missing hand-symmetry prompt count");
    return true;
}

}  // namespace

int main() {
    bool ok = true;
    ok = checkSustainedIdleCountsOnceAndAccumulatesTime() && ok;
    ok = checkBothSystemsExposeMovementSummary() && ok;
    ok = checkJsonRoundTrips() && ok;
    if (!ok) return 1;
    std::printf("movement summary contract ok\n");
    return 0;
}
