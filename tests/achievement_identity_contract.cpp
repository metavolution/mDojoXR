#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "persistence/SessionAchievements.h"

namespace {

struct ExpectedAchievement {
    mdojo::AchievementId id;
    const char*          slug;
    const char*          label;
};

// AchievementId's raw value is the persisted career-mask bit. An append to
// the enum must extend this contract before Python review accepts the new id.
constexpr std::array kExpected = {
    ExpectedAchievement{mdojo::AchievementId::FirstBlood, "FIRST_BLOOD", "First Blood: landed your first deflection"},
    ExpectedAchievement{mdojo::AchievementId::Flawless, "FLAWLESS", "Flawless: engaged without taking a hit"},
    ExpectedAchievement{mdojo::AchievementId::ComboMaster, "COMBO_MASTER", "Combo Master: chained a high-value combo"},
    ExpectedAchievement{mdojo::AchievementId::DojoSurvivor, "DOJO_SURVIVOR", "Dojo Survivor: cleared both purist stages"},
    ExpectedAchievement{mdojo::AchievementId::FullCircle, "FULL_CIRCLE", "Full Circle: completed a flow cycle"},
    ExpectedAchievement{mdojo::AchievementId::FullRangeOfMotion, "FULL_RANGE_OF_MOTION", "Full Range of Motion: no reach region went unused"},
    ExpectedAchievement{mdojo::AchievementId::BalancedGuard, "BALANCED_GUARD", "Balanced Guard: off-hand stayed engaged"},
    ExpectedAchievement{mdojo::AchievementId::Guardian, "GUARDIAN", "Guardian: off-hand guard stopped incoming fire"},
};

static_assert(kExpected.size() == mdojo::AchievementSet::kMaxAchievements,
              "extend the persisted achievement identity contract");

}  // namespace

int main() {
    for (std::size_t bit = 0; bit < kExpected.size(); ++bit) {
        const ExpectedAchievement expected = kExpected[bit];
        if (static_cast<std::size_t>(expected.id) != bit) {
            std::fprintf(stderr, "FAIL: achievement enum bit order changed at %zu\n", bit);
            return 1;
        }
        const char* actual = mdojo::achievementSlug(expected.id);
        if (std::strcmp(actual, expected.slug) != 0) {
            std::fprintf(stderr, "FAIL: achievement slug changed at bit %zu\n", bit);
            return 1;
        }
        const char* actualLabel = mdojo::achievementLabel(expected.id);
        if (std::strcmp(actualLabel, expected.label) != 0) {
            std::fprintf(stderr, "FAIL: achievement label changed at bit %zu\n", bit);
            return 1;
        }
        std::printf("%zu\t%s\t%s\n", bit, actual, actualLabel);
    }
    return 0;
}
