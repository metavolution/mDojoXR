#pragma once

#include <array>
#include <cstddef>
#include <cmath>

#include "gameplay/BasicEncounterFrame.h"
#include "gameplay/BasicTrainingPolicy.h"

namespace mdojo {

struct BasicEncounterRecipe {
    static constexpr std::size_t kMaxDrones = 8;
    std::array<BasicMarksmanSpawn, kMaxDrones> marksmen{};
    // True: simulation-only buzzsaw; same sphere/color renderer, no knife mesh.
    std::array<bool, kMaxDrones> buzzsaws{};
    std::size_t count = 0;
    float hoverScale = 1.0f;
};

// Bounded authoring in the captured encounter frame; no allocation or arena
// mutation. Reanchoring rebuilds this same recipe without advancing its seed.
[[nodiscard]] inline BasicEncounterRecipe makeBasicEncounterRecipe(
    const BasicTrainingPolicy& policy,
    BasicResearchPolicy research = BasicResearchPolicy::Disabled) noexcept {
    BasicEncounterRecipe result;
    if (!validBasicTrainingPolicy(policy) || !basicExerciseAvailable(policy.exercise, research)) {
        return result;
    }
    // Alternating typed members keeps Mixed's roster and attack pressure
    // bounded by the same existing token/8-actor admission as Deflection.
    // Authored-front's two anchors therefore become one of each in Mixed.
    const auto assignTypes = [&] {
        for (std::size_t i = 0; i < result.count; ++i) {
            result.buzzsaws[i] = policy.exercise == BasicExercise::Melee ||
                (policy.exercise == BasicExercise::Mixed && (i % 2u == 1u));
            if (!result.buzzsaws[i]) {
                result.marksmen[i].authoredPosition.y +=
                    BasicEncounterLayout::kMarksmanHeightOffsetM;
            }
        }
    };
    if (policy.coverage == BasicCoverage::AuthoredFront) {
        result.count = BasicEncounterLayout::kMarksmen.size();
        for (std::size_t i = 0; i < result.count; ++i) {
            result.marksmen[i] = BasicEncounterLayout::kMarksmen[i];
        }
        assignTypes();
        return result;
    }
    const float width = static_cast<float>(policy.coverage);
    result.count = width <= 90.0f ? 2 : (width <= 180.0f ? 4 : 8);
    result.hoverScale = 0.5f;
    std::uint32_t seed = policy.encounterSeed;
    constexpr float kRadiansPerDegree = 0.01745329251994329577f;
    for (std::size_t i = 0; i < result.count; ++i) {
        // Stratified bin centers leave at least 11.25 degrees to the outer
        // sector edge. At radius 3.6m, horizontal hover <= sqrt(.35^2+.20^2)
        // changes azimuth by <6.5 degrees, including its radial displacement.
        const float degrees = policy.centerAzimuthDegrees - width * 0.5f +
            width * (static_cast<float>(i) + 0.5f) / static_cast<float>(result.count);
        const float angle = degrees * kRadiansPerDegree;
        seed = seed * 1664525u + 1013904223u;
        const float phase = static_cast<float>(seed >> 8) * (6.28318530718f / 16777216.0f);
        result.marksmen[i] = {
            BasicEncounterLayout::kAuthoredHead +
                glm::vec3(std::sin(angle) * 3.6f, (i & 1u) ? 0.20f : 0.0f,
                          -std::cos(angle) * 3.6f),
            phase,
        };
    }
    assignTypes();
    return result;
}
} // namespace mdojo
