#pragma once

#include "gameplay/BasicDrillProgress.h"
#include "gameplay/BasicTrainingState.h"

namespace mdojo {

enum class MixedDrillObjective : std::uint8_t { None, Reach, Defense };

// Curriculum credits can include adaptive bonuses. Describe the remaining
// credit, not a guaranteed number of physical hits or blocks.
[[nodiscard]] inline const char* basicDrillFinalCreditHint(
    const BasicDrillModel& drill) noexcept {
    if (!drill.available) return nullptr;
    if (drill.phase == BasicDrillPhase::Reach && drill.targetHitGoal > 1 &&
        drill.targetHits == drill.targetHitGoal - 1)
        return "REACH: 1 CREDIT LEFT";
    if (drill.phase == BasicDrillPhase::Defense && drill.defenseGoal > 1 &&
        drill.defenses == drill.defenseGoal - 1)
        return "DEFEND: 1 CREDIT LEFT";
    return nullptr;
}

// Research-capable runs present their exercise policy instead of the default
// Mixed remaining-goal cue; progress itself remains owned by the drill.
[[nodiscard]] inline bool mixedDrillGuidanceAllowed(
    const BasicTrainingModel& training) noexcept {
    return !(training.available && training.meleeAvailable);
}

// One read-only interpretation for both HUD text and target presentation.
[[nodiscard]] inline MixedDrillObjective mixedDrillRemainingObjective(
    const BasicDrillModel& drill) noexcept {
    if (!drill.available || drill.phase != BasicDrillPhase::Mixed ||
        drill.targetHitGoal == 0 || drill.defenseGoal == 0) return MixedDrillObjective::None;
    const bool targetsDone = drill.targetHits >= drill.targetHitGoal;
    const bool defensesDone = drill.defenses >= drill.defenseGoal;
    if (targetsDone && !defensesDone) return MixedDrillObjective::Defense;
    if (defensesDone && !targetsDone) return MixedDrillObjective::Reach;
    return MixedDrillObjective::None;
}

// A presentation hint derived from completed curriculum progress. It neither
// awards credit nor changes which actions the player may perform.
[[nodiscard]] inline const char* mixedDrillRemainingGoal(
    const BasicDrillModel& drill) noexcept {
    // Goals count curriculum credits, which may advance faster than physical
    // actions under adaptive policy. Subtract only after proving it is safe.
    const auto remaining = mixedDrillRemainingObjective(drill);
    if (remaining == MixedDrillObjective::Defense) {
        return drill.defenseGoal - drill.defenses == 1
            ? "MIXED: DEFEND - 1 CREDIT LEFT"
            : "MIXED: TARGET GOAL MET - DEFEND";
    }
    if (remaining == MixedDrillObjective::Reach) {
        return drill.targetHitGoal - drill.targetHits == 1
            ? "MIXED: REACH - 1 CREDIT LEFT"
            : "MIXED: DEFENSE GOAL MET - REACH";
    }
    // Both objectives are still open: describe the two available activities
    // without prescribing order or implying a physical action equals a credit.
    if (drill.available && drill.phase == BasicDrillPhase::Mixed &&
        drill.targetHitGoal > 0 && drill.defenseGoal > 0 &&
        drill.targetHits < drill.targetHitGoal && drill.defenses < drill.defenseGoal) {
        // Avoid presenting a one-credit phase as nearly complete on entry.
        // Credit can include adaptive bonuses, so do not promise one action.
        if ((drill.targetHits > 0 || drill.defenses > 0) &&
            drill.targetHitGoal - drill.targetHits == 1 &&
            drill.defenseGoal - drill.defenses == 1)
            return "MIXED: 1 CREDIT EACH - REACH/DEFEND";
        return "MIXED: REACH AND DEFEND";
    }
    return nullptr;
}

} // namespace mdojo
