#pragma once

// Transient Quest HUD feedback for live operator exercise-switch requests.
// The durable training policy/receipt belongs to BasicTrainingState; this
// value owns neither input nor game state and is never persisted.

#include <algorithm>
#include <cmath>

#include "gameplay/BasicTrainingPolicy.h"

namespace mdojo {

// This is the ONE operator-cycle ordering, shared by the Quest gesture and
// its HUD. The Basic domain still authorizes and commits the requested policy.
[[nodiscard]] constexpr BasicExercise nextQuestResearchExercise(
    BasicExercise current) noexcept {
    switch (current) {
        case BasicExercise::Deflection: return BasicExercise::Melee;
        case BasicExercise::Melee: return BasicExercise::Mixed;
        case BasicExercise::Mixed: return BasicExercise::Deflection;
    }
    return BasicExercise::Deflection;
}

struct QuestExerciseSwitchView {
    bool enabled = false;
    bool holding = false;
    float holdProgress01 = 0.0f;
    bool notice = false;
    BasicExercise requested = BasicExercise::Deflection;
    BasicTrainingRequest request = BasicTrainingRequest::None;

    // Display-only normalization shared by the status and mirrored header.
    // Bound before integer conversion; missing progress is not a valid hold.
    [[nodiscard]] unsigned holdProgressPercent() const noexcept {
        const float progress = std::isfinite(holdProgress01)
            ? std::clamp(holdProgress01, 0.0f, 1.0f) : 0.0f;
        return static_cast<unsigned>(progress * 100.0f);
    }
};

} // namespace mdojo
