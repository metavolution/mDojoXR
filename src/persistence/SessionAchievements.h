#pragma once

// Session achievements — a small, deterministic derived-analytics step over
// the two truth-capture summaries a run already produces (SessionSummary /
// GameSystem.h, MovementSummary / movement/MovementCoverage.h). Closes the
// vision's Core Goals loop a step further than either summary alone:
// "...presentation and feedback -> session report, replay, and progression
// persistence" wants something a player/researcher can read at a glance
// without re-deriving thresholds from raw counters every time.
//
// Pure function over data that already exists — no new tracking, no new
// gameplay truth, no new render/HUD coupling. `writeSessionSidecar`
// (src/app/DojoApp.cpp) already anticipated exactly this: "a small universal
// component so a third summary type (e.g. a future asymmetry sidecar) reuses
// this instead of copy-pasting the announce/fail logging again." This is
// that third summary type. Header-only + Vulkan-free so tests validate it
// headless, matching MovementSummaryWriter.h/CombatSummaryWriter.h.

#include <cstdint>
#include <cstring>

#include "gameplay/GameSystem.h"
#include "movement/MovementCoverage.h"

namespace mdojo {

// APPEND-ONLY CONTRACT: persistence/CareerProfile.h's achievementsEverMask
// persists a career.json bitmask keyed by each id's raw enum value (not the
// string slug below), across process runs. Reordering or inserting an id
// here would silently remap every already-written career.json's mask to the
// wrong achievements. New ids must always be added at the end; an id must
// never be removed or renumbered, only left permanently unused if retired.
enum class AchievementId : uint8_t {
    FirstBlood,        // combat: landed a deflection this session
    Flawless,          // combat: meaningfully engaged, took zero hits
    ComboMaster,       // combat: bestCombo reached the threshold
    DojoSurvivor,      // immortal: cleared both purist stages this run
    FullCircle,        // wellness: completed a full flow cycle
    FullRangeOfMotion, // movement: no reach region ever went idle long enough to nudge
    BalancedGuard,     // movement: off-hand never went passive long enough to nudge
    Guardian,          // combat: the off-hand guard actually stopped incoming fire
};

// Short slug for JSON/logs, and a human-readable label for report prose.
// Kept as free functions (not members) so AchievementSet stays a plain POD,
// matching HudModel/MovementSummary's style in this codebase.
inline const char* achievementSlug(AchievementId id) {
    switch (id) {
        case AchievementId::FirstBlood:        return "FIRST_BLOOD";
        case AchievementId::Flawless:          return "FLAWLESS";
        case AchievementId::ComboMaster:       return "COMBO_MASTER";
        case AchievementId::DojoSurvivor:      return "DOJO_SURVIVOR";
        case AchievementId::FullCircle:        return "FULL_CIRCLE";
        case AchievementId::FullRangeOfMotion: return "FULL_RANGE_OF_MOTION";
        case AchievementId::BalancedGuard:     return "BALANCED_GUARD";
        case AchievementId::Guardian:          return "GUARDIAN";
    }
    return "";
}

inline const char* achievementLabel(AchievementId id) {
    switch (id) {
        case AchievementId::FirstBlood:        return "First Blood: landed your first deflection";
        case AchievementId::Flawless:          return "Flawless: engaged without taking a hit";
        case AchievementId::ComboMaster:       return "Combo Master: chained a high-value combo";
        case AchievementId::DojoSurvivor:      return "Dojo Survivor: cleared both purist stages";
        case AchievementId::FullCircle:        return "Full Circle: completed a flow cycle";
        case AchievementId::FullRangeOfMotion: return "Full Range of Motion: no reach region went unused";
        case AchievementId::BalancedGuard:     return "Balanced Guard: off-hand stayed engaged";
        case AchievementId::Guardian:          return "Guardian: off-hand guard stopped incoming fire";
    }
    return "";
}

// Fixed-capacity result, mirroring HudLayout's `add()`-until-full pattern —
// bounded by construction, no heap allocation in a path the app loop calls
// once at exit.
struct AchievementSet {
    static constexpr std::size_t kMaxAchievements = 8;
    AchievementId ids[kMaxAchievements] = {};
    std::size_t   count = 0;

    bool add(AchievementId id) {
        if (count >= kMaxAchievements) return false;
        ids[count++] = id;
        return true;
    }
    bool has(AchievementId id) const {
        for (std::size_t i = 0; i < count; ++i) {
            if (ids[i] == id) return true;
        }
        return false;
    }
};

// Thresholds are deliberately named constants, not magic numbers, so a
// future tuning pass has one place to look (same convention as
// MovementCoverage's kIdleSeconds/kOverheadBandM/etc.).
constexpr uint32_t kComboMasterThreshold      = 5;
constexpr uint32_t kSurvivorStagesCleared     = 2;   // SessionSummary::stagesCleared caps at 2 for immortal
constexpr double   kRangeAchievementMinSeconds = 20.0; // long enough that "never nudged" is a real signal, not luck
constexpr uint32_t kGuardianBlockThreshold    = 3;   // off-hand guard stopped real fire, not a single lucky catch

// Pure, deterministic: same two summaries always yield the same set. Never
// called mid-run; DojoApp evaluates it once at exit alongside the other two
// sidecars, after `frames`/`durationSeconds` have been filled in on both.
inline AchievementSet evaluateAchievements(const SessionSummary& combat,
                                           const MovementSummary& movement) {
    AchievementSet out;

    const bool isWellness = std::strcmp(combat.mode, "wellness") == 0;
    const bool isImmortal = std::strcmp(combat.mode, "immortal") == 0;

    if (!isWellness) {
        const uint32_t engaged = combat.deflections + combat.dronesDestroyed;
        if (combat.deflections >= 1) out.add(AchievementId::FirstBlood);
        if (engaged > 0 && combat.hitsTaken == 0) out.add(AchievementId::Flawless);
        if (combat.bestCombo >= kComboMasterThreshold) out.add(AchievementId::ComboMaster);
        if (combat.offHandBlocks >= kGuardianBlockThreshold) out.add(AchievementId::Guardian);
        if (isImmortal && combat.stagesCleared >= kSurvivorStagesCleared) {
            out.add(AchievementId::DojoSurvivor);
        }
    } else {
        if (combat.stagesCleared >= 1) out.add(AchievementId::FullCircle);
    }

    if (movement.durationSeconds >= kRangeAchievementMinSeconds) {
        if (movement.overheadPrompts == 0 && movement.lowGuardPrompts == 0 &&
            movement.sidewaysPrompts == 0) {
            out.add(AchievementId::FullRangeOfMotion);
        }
        if (movement.offHandPrompts == 0) out.add(AchievementId::BalancedGuard);
    }

    return out;
}

}  // namespace mdojo
