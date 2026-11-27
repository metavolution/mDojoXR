// Contract: gameplay/AchievementTracker.h — the live "ever true this
// session" latch and its HUD banner. The property under test is the one the
// header documents: achievements latch on FIRST satisfaction and survive the
// underlying condition later going false (non-monotonic conditions like
// Flawless), and the banner announces exactly the unlock moment, then ages
// out.

#include <cstdio>
#include <cstring>

#include "gameplay/AchievementTracker.h"

namespace {

using namespace mdojo;

bool fail(const char* msg) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    return false;
}

SessionSummary basicCombat() {
    SessionSummary s{};
    std::strncpy(s.mode, "basic", sizeof(s.mode) - 1);
    std::strncpy(s.stage, "free-play", sizeof(s.stage) - 1);
    return s;
}

bool checkNothingUnlockedAtRest() {
    AchievementTracker t;
    t.update(basicCombat(), MovementSummary{}, 0.016f);
    if (t.unlocked().count != 0) return fail("empty summaries unlocked something");
    if (t.bannerVisible()) return fail("banner visible with nothing unlocked");
    return true;
}

// The reason this class exists: Flawless (hitsTaken == 0 while engaged) can
// be earned, then invalidated by a later hit. The latch must keep it.
bool checkNonMonotonicLatch() {
    AchievementTracker t;

    SessionSummary combat = basicCombat();
    combat.deflections = 1;             // engaged, zero hits -> Flawless + FirstBlood
    t.update(combat, MovementSummary{}, 0.016f);
    if (!t.unlocked().has(AchievementId::Flawless)) return fail("Flawless not unlocked");
    if (!t.unlocked().has(AchievementId::FirstBlood)) return fail("FirstBlood not unlocked");
    if (!t.bannerVisible()) return fail("no banner on fresh unlock");

    combat.hitsTaken = 3;               // condition now false -- and forever
    t.update(combat, MovementSummary{}, 0.016f);
    if (!t.unlocked().has(AchievementId::Flawless)) {
        return fail("Flawless was revoked by a later hit (latch broken)");
    }
    if (t.unlocked().count != 2) return fail("re-satisfying conditions re-added ids");
    return true;
}

bool checkBannerAgesOutThenNewUnlockRestartsIt() {
    AchievementTracker t;

    SessionSummary combat = basicCombat();
    combat.deflections = 1;
    t.update(combat, MovementSummary{}, 0.016f);

    // Age the banner past its lifetime with no new unlocks.
    for (int i = 0; i < 300; ++i) t.update(combat, MovementSummary{}, 0.016f);
    if (t.bannerVisible()) return fail("banner never expired");

    // A later unlock (ComboMaster) must restart the banner with its label.
    combat.bestCombo = kComboMasterThreshold;
    t.update(combat, MovementSummary{}, 0.016f);
    if (!t.unlocked().has(AchievementId::ComboMaster)) return fail("ComboMaster not unlocked");
    if (!t.bannerVisible()) return fail("banner did not restart on a new unlock");
    if (std::strstr(t.bannerText(), "Combo Master") == nullptr) {
        return fail("banner text does not name the newest unlock");
    }
    return true;
}

// durationSeconds gates the movement achievements — the caller stamps it,
// the tracker must respect it (too-short sessions earn nothing "by luck").
bool checkMovementAchievementsNeedDuration() {
    AchievementTracker t;

    MovementSummary movement{};   // zero prompts, but zero duration too
    t.update(basicCombat(), movement, 0.016f);
    if (t.unlocked().has(AchievementId::FullRangeOfMotion)) {
        return fail("FullRangeOfMotion granted for a zero-length session");
    }

    movement.durationSeconds = kRangeAchievementMinSeconds;
    t.update(basicCombat(), movement, 0.016f);
    if (!t.unlocked().has(AchievementId::FullRangeOfMotion)) {
        return fail("FullRangeOfMotion not granted after the minimum duration");
    }
    if (!t.unlocked().has(AchievementId::BalancedGuard)) {
        return fail("BalancedGuard not granted after the minimum duration");
    }
    return true;
}

}  // namespace

int main() {
    if (!checkNothingUnlockedAtRest()) return 1;
    if (!checkNonMonotonicLatch()) return 1;
    if (!checkBannerAgesOutThenNewUnlockRestartsIt()) return 1;
    if (!checkMovementAchievementsNeedDuration()) return 1;
    std::printf("achievement tracker contract ok\n");
    return 0;
}
