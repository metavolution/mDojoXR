#include <cstdio>
#include <cstring>

#include <glm/glm.hpp>

#include "gameplay/SimpleDojoMode.h"
#include "gameplay/immortal/MeTaImmOrTaLSystem.h"
#include "persistence/CombatSummaryWriter.h"

// Contract for the end-of-run combat truth capture:
//   - every system produces a SessionSummary that round-trips to JSON,
//   - the MeTaImmOrTaL survival run reaches a terminal (runComplete) state and
//     reports "defeated",
//   - drone kills are captured (intercept a buzzsaw and see dronesDestroyed>0),
//   - free-play is endless (runComplete stays false).

namespace {

using mdojo::CombatArena;
using mdojo::Drone;
using mdojo::ImmortalLevel;
using mdojo::MeTaImmOrTaLSystem;
using mdojo::SessionSummary;
using mdojo::TrackingFrame;

constexpr float kDt = 1.0f / 60.0f;

bool fail(const char* msg) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    return false;
}

bool has(const std::string& hay, const char* needle) {
    return hay.find(needle) != std::string::npos;
}

TrackingFrame headFrame(bool saberTracked, glm::vec3 saberPos = glm::vec3(0.0f)) {
    TrackingFrame f;
    f.headsetTracked = 1;
    f.headsetPose.position[1] = 1.7f;
    f.rightControllerTracked = saberTracked ? 1 : 0;
    f.rightControllerPose.position[0] = saberPos.x;
    f.rightControllerPose.position[1] = saberPos.y;
    f.rightControllerPose.position[2] = saberPos.z;
    f.rightControllerPose.orientation[3] = 1.0f;
    return f;
}

bool checkBasicSummaryShape() {
    mdojo::SimpleDojoMode game;
    const TrackingFrame f = headFrame(false);
    double t = 0.0;
    for (int i = 0; i < 60 * 2; ++i) { t += kDt; game.update(t, kDt, kDt, f); }

    const SessionSummary s = game.summary();
    if (std::strcmp(s.mode, "basic") != 0) return fail("basic summary mode mismatch");
    if (std::strcmp(s.stage, "free-play") != 0) return fail("basic summary stage mismatch");
    if (game.runComplete()) return fail("free-play must be endless (runComplete==false)");

    const std::string json = mdojo::combatSummaryJson(s);
    if (!has(json, "mdojoxr.combatSummary.v9")) return fail("json missing schema");
    if (!has(json, "\"mode\": \"basic\"")) return fail("json missing basic mode");
    if (!has(json, "\"outcome\": \"active\"")) return fail("undamaged basic should be active");
    if (!has(json, "\"dronesDestroyed\"")) return fail("json missing dronesDestroyed field");
    if (!has(json, "\"offHandBlocks\": 0")) {
        return fail("json missing offHandBlocks field or non-zero with no off-hand input");
    }
    if (!has(json, "\"focusBonusPoints\": 0")) {
        return fail("json missing zero-valued focus bonus attribution");
    }
    if (!has(json, "\"spatialSymmetryQualifiedBlocks\": 0")) {
        return fail("json missing zero-valued spatialSymmetryQualifiedBlocks field");
    }

    SessionSummary attributed = s;
    attributed.focusBonusPoints = 3;
    attributed.basicDrill.spatialSymmetryQualifiedBlocks = 2;
    const std::string attributedJson = mdojo::combatSummaryJson(attributed);
    if (!has(attributedJson, "\"focusBonusPoints\": 3")) {
        return fail("json did not preserve focus bonus attribution");
    }
    if (!has(attributedJson, "\"spatialSymmetryQualifiedBlocks\": 2")) {
        return fail("json did not preserve spatialSymmetryQualifiedBlocks attribution");
    }
    return true;
}

bool checkSurvivalTerminalSummary() {
    MeTaImmOrTaLSystem game(ImmortalLevel::Survival);
    const TrackingFrame f = headFrame(false);  // never defend → hull depletes
    double t = 0.0;
    for (int i = 0; i < 60 * 300 && !game.runComplete(); ++i) {
        t += kDt;
        game.update(t, kDt, kDt, f);
    }
    if (!game.runComplete()) return fail("survival never reached a terminal state");

    const SessionSummary s = game.summary();
    if (std::strcmp(s.mode, "immortal") != 0) return fail("immortal summary mode mismatch");
    if (!s.defeated) return fail("terminal survival summary should be defeated");
    if (s.hullRemaining > 0.0f) return fail("defeated summary should have no hull");
    if (s.stageSeconds <= 0.0f) return fail("survival defeat should record time survived");

    const std::string json = mdojo::combatSummaryJson(s);
    if (!has(json, "\"outcome\": \"defeated\"")) return fail("json outcome should be defeated");
    if (!has(json, "\"mode\": \"immortal\"")) return fail("json missing immortal mode");
    if (!has(json, "\"stageSeconds\"")) return fail("json missing stageSeconds field");
    if (!has(json, "\"stagesCleared\"")) return fail("json missing stagesCleared field");
    // Wellness-only additive field: present (as 0) in every mode's document
    // so readers never need mode-conditional parsing.
    if (!has(json, "\"holdsCompleted\": 0")) return fail("json missing holdsCompleted field");
    return true;
}

bool checkKillsCaptured() {
    MeTaImmOrTaLSystem game(ImmortalLevel::Buzzsaw);
    TrackingFrame f = headFrame(false);
    game.update(kDt, kDt, kDt, f);  // spawn roster
    if (game.arena().drones().empty()) return fail("buzzsaw level spawned no drones");

    const glm::vec3 head(0.0f, 1.7f, 0.0f);
    const glm::vec3 intercept = glm::mix(game.arena().drones()[0].anchor, head, 0.5f);
    f = headFrame(true, intercept);  // hold the blade in drone[0]'s lunge path

    double t = kDt;
    for (int i = 0; i < 60 * 15 && game.summary().dronesDestroyed == 0; ++i) {
        t += kDt;
        game.update(t, kDt, kDt, f);
    }
    if (game.summary().dronesDestroyed == 0) {
        return fail("holding the blade in the path never captured a drone kill");
    }
    return true;
}

}  // namespace

int main() {
    bool ok = true;
    ok = checkBasicSummaryShape() && ok;
    ok = checkSurvivalTerminalSummary() && ok;
    ok = checkKillsCaptured() && ok;
    if (!ok) return 1;
    std::printf("combat summary contract ok\n");
    return 0;
}
