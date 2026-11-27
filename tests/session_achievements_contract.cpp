#include <cstdio>
#include <cstring>
#include <string>

#include "persistence/AchievementsWriter.h"
#include "persistence/SessionAchievements.h"

// Contract for session achievements (persistence/SessionAchievements.h),
// the third derived-analytics summary alongside CombatSummaryWriter and
// MovementSummaryWriter:
//   - combat achievements only fire for basic/immortal, never wellness
//     (wellness repurposes score/bestCombo for flow touches/value, not
//     real combat truth -- a false positive here would be a real bug);
//   - DojoSurvivor is immortal-only;
//   - movement achievements require a long-enough session so "never
//     nudged" is a real signal, not a short session that never had time to;
//   - the JSON sidecar round-trips id/label for every unlocked entry.

namespace {

using mdojo::AchievementId;
using mdojo::AchievementSet;
using mdojo::evaluateAchievements;
using mdojo::MovementSummary;
using mdojo::SessionSummary;

bool fail(const char* msg) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    return false;
}

bool has(const std::string& hay, const char* needle) {
    return hay.find(needle) != std::string::npos;
}

SessionSummary basicCombat(uint32_t deflections, uint32_t kills, uint32_t hits,
                            uint32_t bestCombo) {
    SessionSummary s;
    std::snprintf(s.mode, sizeof(s.mode), "basic");
    std::snprintf(s.stage, sizeof(s.stage), "free-play");
    s.deflections     = deflections;
    s.dronesDestroyed = kills;
    s.hitsTaken        = hits;
    s.bestCombo        = bestCombo;
    return s;
}

MovementSummary idleMovement(double durationSeconds, uint32_t overhead, uint32_t low,
                              uint32_t wide, uint32_t offHand) {
    MovementSummary m;
    m.durationSeconds  = durationSeconds;
    m.overheadPrompts  = overhead;
    m.lowGuardPrompts  = low;
    m.sidewaysPrompts  = wide;
    m.offHandPrompts   = offHand;
    return m;
}

bool checkFirstBloodAndFlawless() {
    const SessionSummary combat = basicCombat(/*deflections=*/1, /*kills=*/1, /*hits=*/0, /*bestCombo=*/2);
    const AchievementSet set = evaluateAchievements(combat, MovementSummary{});
    if (!set.has(AchievementId::FirstBlood)) return fail("expected FirstBlood");
    if (!set.has(AchievementId::Flawless)) return fail("expected Flawless (engaged, zero hits)");
    if (set.has(AchievementId::ComboMaster)) return fail("bestCombo=2 should not unlock ComboMaster");
    return true;
}

bool checkFlawlessRequiresEngagement() {
    // Zero hits but also zero engagement (never fought) must not read as
    // "flawless" -- that would reward doing nothing.
    const SessionSummary combat = basicCombat(0, 0, 0, 0);
    const AchievementSet set = evaluateAchievements(combat, MovementSummary{});
    if (set.has(AchievementId::Flawless)) return fail("no engagement should not unlock Flawless");
    if (set.has(AchievementId::FirstBlood)) return fail("no deflections should not unlock FirstBlood");
    return true;
}

bool checkComboMasterThreshold() {
    const AchievementSet below = evaluateAchievements(basicCombat(1, 0, 0, 4), MovementSummary{});
    if (below.has(AchievementId::ComboMaster)) return fail("bestCombo=4 is below threshold");
    const AchievementSet at = evaluateAchievements(basicCombat(1, 0, 0, 5), MovementSummary{});
    if (!at.has(AchievementId::ComboMaster)) return fail("bestCombo=5 should meet threshold");
    return true;
}

bool checkGuardianThreshold() {
    SessionSummary below = basicCombat(1, 0, 0, 0);
    below.offHandBlocks = 2;
    if (evaluateAchievements(below, MovementSummary{}).has(AchievementId::Guardian)) {
        return fail("offHandBlocks=2 is below the Guardian threshold");
    }

    SessionSummary at = basicCombat(1, 0, 0, 0);
    at.offHandBlocks = 3;
    if (!evaluateAchievements(at, MovementSummary{}).has(AchievementId::Guardian)) {
        return fail("offHandBlocks=3 should meet the Guardian threshold");
    }

    // Wellness has no real off-hand-guard combat truth (see the mode branch
    // in evaluateAchievements) -- a crafted offHandBlocks must not leak in.
    SessionSummary wellness;
    std::snprintf(wellness.mode, sizeof(wellness.mode), "wellness");
    wellness.offHandBlocks = 99;
    if (evaluateAchievements(wellness, MovementSummary{}).has(AchievementId::Guardian)) {
        return fail("wellness must never unlock the combat-only Guardian achievement");
    }
    return true;
}

bool checkDojoSurvivorIsImmortalOnly() {
    SessionSummary immortalCleared;
    std::snprintf(immortalCleared.mode, sizeof(immortalCleared.mode), "immortal");
    immortalCleared.stagesCleared = 2;
    if (!evaluateAchievements(immortalCleared, MovementSummary{}).has(AchievementId::DojoSurvivor)) {
        return fail("immortal with stagesCleared=2 should unlock DojoSurvivor");
    }

    SessionSummary immortalPartial;
    std::snprintf(immortalPartial.mode, sizeof(immortalPartial.mode), "immortal");
    immortalPartial.stagesCleared = 1;
    if (evaluateAchievements(immortalPartial, MovementSummary{}).has(AchievementId::DojoSurvivor)) {
        return fail("stagesCleared=1 should not unlock DojoSurvivor");
    }

    // basic mode never sets stagesCleared, but even a crafted stagesCleared=2
    // on basic must not unlock the immortal-only badge.
    SessionSummary basic = basicCombat(0, 0, 0, 0);
    basic.stagesCleared = 2;
    if (evaluateAchievements(basic, MovementSummary{}).has(AchievementId::DojoSurvivor)) {
        return fail("basic mode should never unlock DojoSurvivor");
    }
    return true;
}

bool checkWellnessOnlyGetsFullCircle() {
    SessionSummary wellness;
    std::snprintf(wellness.mode, sizeof(wellness.mode), "wellness");
    wellness.stagesCleared = 1;   // one full flow cycle
    wellness.score         = 40;  // station touches, not a combat score
    wellness.bestCombo     = 9;   // flow value, not a real combo -- must not leak into ComboMaster
    wellness.deflections   = 0;

    const AchievementSet set = evaluateAchievements(wellness, MovementSummary{});
    if (!set.has(AchievementId::FullCircle)) return fail("stagesCleared=1 should unlock FullCircle");
    if (set.has(AchievementId::ComboMaster)) {
        return fail("wellness bestCombo must not unlock the combat-only ComboMaster achievement");
    }
    if (set.has(AchievementId::FirstBlood) || set.has(AchievementId::Flawless)) {
        return fail("wellness must never unlock combat-only achievements");
    }

    SessionSummary wellnessNoCycle;
    std::snprintf(wellnessNoCycle.mode, sizeof(wellnessNoCycle.mode), "wellness");
    wellnessNoCycle.stagesCleared = 0;
    if (evaluateAchievements(wellnessNoCycle, MovementSummary{}).has(AchievementId::FullCircle)) {
        return fail("stagesCleared=0 should not unlock FullCircle");
    }
    return true;
}

bool checkMovementAchievementsNeedLongEnoughSession() {
    const SessionSummary combat = basicCombat(0, 0, 0, 0);

    // All-idle counters, but too short a session -- must not unlock either
    // movement achievement (nothing had time to go idle for real).
    const AchievementSet tooShort =
        evaluateAchievements(combat, idleMovement(5.0, 0, 0, 0, 0));
    if (tooShort.has(AchievementId::FullRangeOfMotion) || tooShort.has(AchievementId::BalancedGuard)) {
        return fail("a too-short session should not unlock movement achievements");
    }

    // Long enough, all-idle counters -- both should unlock.
    const AchievementSet longEnough =
        evaluateAchievements(combat, idleMovement(25.0, 0, 0, 0, 0));
    if (!longEnough.has(AchievementId::FullRangeOfMotion)) return fail("expected FullRangeOfMotion");
    if (!longEnough.has(AchievementId::BalancedGuard)) return fail("expected BalancedGuard");

    // Long enough, but one reach region did go idle -- FullRangeOfMotion
    // drops, BalancedGuard (independent of reach) still unlocks.
    const AchievementSet oneRegionIdle =
        evaluateAchievements(combat, idleMovement(25.0, 1, 0, 0, 0));
    if (oneRegionIdle.has(AchievementId::FullRangeOfMotion)) {
        return fail("an idle overhead region should block FullRangeOfMotion");
    }
    if (!oneRegionIdle.has(AchievementId::BalancedGuard)) {
        return fail("BalancedGuard should be independent of reach-region idling");
    }
    return true;
}

bool checkJsonRoundTrips() {
    AchievementSet set;
    set.add(AchievementId::FirstBlood);
    set.add(AchievementId::ComboMaster);

    const std::string json = mdojo::achievementsJson(set);
    if (!has(json, "mdojoxr.achievements.v1")) return fail("json missing schema");
    if (!has(json, "\"count\": 2")) return fail("json missing count");
    if (!has(json, "\"id\": \"FIRST_BLOOD\"")) return fail("json missing FIRST_BLOOD id");
    if (!has(json, "\"id\": \"COMBO_MASTER\"")) return fail("json missing COMBO_MASTER id");
    if (!has(json, "landed your first deflection")) return fail("json missing FirstBlood label");
    return true;
}

bool checkEmptySetRoundTrips() {
    const std::string json = mdojo::achievementsJson(AchievementSet{});
    if (!has(json, "\"count\": 0")) return fail("empty set json missing count 0");
    if (has(json, "\"id\"")) return fail("empty set json should list no achievements");
    return true;
}

}  // namespace

int main() {
    bool ok = true;
    ok = checkFirstBloodAndFlawless() && ok;
    ok = checkFlawlessRequiresEngagement() && ok;
    ok = checkComboMasterThreshold() && ok;
    ok = checkGuardianThreshold() && ok;
    ok = checkDojoSurvivorIsImmortalOnly() && ok;
    ok = checkWellnessOnlyGetsFullCircle() && ok;
    ok = checkMovementAchievementsNeedLongEnoughSession() && ok;
    ok = checkJsonRoundTrips() && ok;
    ok = checkEmptySetRoundTrips() && ok;
    if (!ok) return 1;
    std::printf("session achievements contract ok\n");
    return 0;
}
