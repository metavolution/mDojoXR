#pragma once

#include <glm/glm.hpp>

#include "gameplay/GameSystem.h"
#include "movement/MovementCoverage.h"
#include "render/MixedDrillGuidance.h"

namespace mdojo {

// A read-only hint that the next target completes the existing round. It is
// deliberately suppressed during defense coaching and hit flashes so those
// more immediate cues remain legible. Alpha and gameplay state are unchanged.
[[nodiscard]] inline glm::vec4 practiceRoundTargetTint(
    glm::vec4 tint, const PracticeRoundModel& round,
    bool flashing, bool defenseFocus) noexcept {
    if (flashing || defenseFocus || !round.available || round.targetHitGoal < 2 ||
        round.targetHits != round.targetHitGoal - 1) {
        return tint;
    }
    // The target material is red and draw tint multiplies it. Raising the
    // green-to-red ratio moves the existing color toward amber.
    const glm::vec3 nearCompletion(1.0f, 1.5f, 0.6f);
    const glm::vec3 rgb = glm::mix(glm::vec3(tint), nearCompletion, 0.35f);
    return glm::vec4(rgb, tint.a);
}

// Mixed remains a soft drill: when target work is already complete, cue the
// remaining defense work without changing target collision or eligibility.
[[nodiscard]] inline bool basicDrillDefenseEmphasis(
    const BasicDrillModel& drill, bool allowMixedGuidance = true) noexcept {
    if (!drill.available) return false;
    if (drill.phase == BasicDrillPhase::Defense) return true;
    return allowMixedGuidance &&
           mixedDrillRemainingObjective(drill) == MixedDrillObjective::Defense;
}

// A quiet cue for one remaining reach curriculum credit. Credits may include
// adaptive bonuses, so this is not a prediction of one physical hit. The
// existing round-completion cue owns the target when both milestones coincide.
[[nodiscard]] inline bool basicDrillFinalReachCredit(
    const BasicDrillModel& drill, const PracticeRoundModel& round,
    bool allowGuidance) noexcept {
    if (!allowGuidance || !drill.available || drill.targetHitGoal < 2 ||
        drill.targetHits != drill.targetHitGoal - 1) return false;
    if (round.available && round.targetHitGoal >= 2 &&
        round.targetHits == round.targetHitGoal - 1) return false;
    if (drill.phase == BasicDrillPhase::Reach) return true;
    return mixedDrillRemainingObjective(drill) == MixedDrillObjective::Reach;
}

// Shared Desktop/Quest tint projection, composed before both core and glow.
[[nodiscard]] inline glm::vec4 practiceTargetProgressTint(
    glm::vec4 tint, const PracticeRoundModel& round,
    const BasicDrillModel& drill, bool flashing,
    bool allowMixedGuidance = true) noexcept {
    const bool defenseEmphasis = basicDrillDefenseEmphasis(drill, allowMixedGuidance);
    if (!flashing && drill.available) {
        if (defenseEmphasis) {
            tint.r *= 0.58f;
            tint.g *= 0.62f;
            tint.b *= 0.66f;
        } else if (drill.targetHitGoal > 0) {
            const float progress = glm::clamp(
                static_cast<float>(drill.targetHits) / static_cast<float>(drill.targetHitGoal),
                0.0f, 1.0f);
            tint = glm::vec4(glm::mix(glm::vec3(tint), glm::vec3(0.68f, 1.18f, 0.92f),
                                      0.34f * progress), tint.a);
        }
    } else if (!flashing && round.available && round.targetHitGoal > 0) {
        const float progress = glm::clamp(
            static_cast<float>(round.targetHits) / static_cast<float>(round.targetHitGoal),
            0.0f, 1.0f);
        tint = glm::vec4(glm::mix(glm::vec3(tint), glm::vec3(0.72f, 1.16f, 0.88f),
                                  0.28f * progress), tint.a);
    }
    // When Mixed defense is already complete, gently distinguish the remaining
    // reach work using the same objective as the HUD. This modifies only the
    // existing target/glow tint; it adds no draw or curriculum authority.
    // The round's near-completion amber hint is composed afterward, while a
    // hit flash or immediate reach coaching retains its existing priority.
    if (!flashing && allowMixedGuidance &&
        mixedDrillRemainingObjective(drill) == MixedDrillObjective::Reach) {
        const glm::vec3 reachTint(0.62f, 1.14f, 1.30f);
        tint = glm::vec4(glm::mix(glm::vec3(tint), reachTint, 0.25f), tint.a);
    }
    if (!flashing && !defenseEmphasis &&
        basicDrillFinalReachCredit(drill, round, allowMixedGuidance)) {
        // Cool green is distinct from the round's warm amber. Change only the
        // existing color factor so the cue adds no geometry or draw calls.
        const glm::vec3 finalCreditTint(0.72f, 1.35f, 1.10f);
        tint = glm::vec4(glm::mix(glm::vec3(tint), finalCreditTint, 0.32f), tint.a);
    }
    return practiceRoundTargetTint(tint, round, flashing, defenseEmphasis);
}

// Immediate target-reach coaching owns the color until it clears. Keeping the
// priority here gives both hosts one inspectable, read-only decision.
[[nodiscard]] inline glm::vec4 practiceTargetPresentationTint(
    MovementPromptId targetPrompt, const glm::vec4& promptTint,
    const PracticeRoundModel& round, const BasicDrillModel& drill,
    bool flashing, bool allowMixedGuidance) noexcept {
    if (targetPrompt != MovementPromptId::None) {
        return glm::mix(glm::vec4(1.0f), promptTint, 0.30f);
    }
    return practiceTargetProgressTint(glm::vec4(1.0f), round, drill,
                                      flashing, allowMixedGuidance);
}

} // namespace mdojo
