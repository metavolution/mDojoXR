#pragma once

// Exercise selection is independent of Basic's soft Reach/Defense/Mixed
// curriculum. This contract has no host, tracking, renderer or IO dependency.
#include <cmath>
#include <cstdint>

namespace mdojo {

inline constexpr const char* kBasicTrainingPolicyName = "basic-exercise-v2";
// This capability is an opt-in GAME MODEL, not evidence of a physical severance.
// It is resolved once at the composition root and cannot change within a run.
enum class BasicResearchPolicy : std::uint8_t { Disabled, ExactArcadeColorV1 };
[[nodiscard]] constexpr bool validBasicResearchPolicy(BasicResearchPolicy policy) noexcept {
    return policy == BasicResearchPolicy::Disabled ||
           policy == BasicResearchPolicy::ExactArcadeColorV1;
}
[[nodiscard]] constexpr const char* basicResearchPolicyName(BasicResearchPolicy p) noexcept {
    switch (p) {
        case BasicResearchPolicy::Disabled: return "disabled";
        case BasicResearchPolicy::ExactArcadeColorV1: return "exact-arcade-color-v1";
    }
    return "invalid";
}

inline constexpr float kBasicTrainingEntryGraceSeconds = 1.25f;

enum class BasicExercise : std::uint8_t { Deflection = 1, Melee = 2, Mixed = 3 };
enum class BasicCoverage : std::uint16_t {
    AuthoredFront = 0, Front45 = 45, Front90 = 90, Half180 = 180, Full360 = 360,
};

struct BasicTrainingPolicy {
    BasicExercise exercise = BasicExercise::Deflection;
    BasicCoverage coverage = BasicCoverage::AuthoredFront;
    float centerAzimuthDegrees = 0.0f; // positive = player's right; +/-180 allowed
    std::uint32_t encounterSeed = 1;   // recipe phase seed, not CombatArena's RNG
};

[[nodiscard]] inline const char* basicExerciseName(BasicExercise exercise) noexcept {
    switch (exercise) {
        case BasicExercise::Deflection: return "deflection";
        case BasicExercise::Melee: return "melee";
        case BasicExercise::Mixed: return "mixed";
    }
    return "invalid";
}
[[nodiscard]] constexpr bool basicExerciseAvailable(
    BasicExercise exercise, BasicResearchPolicy research = BasicResearchPolicy::Disabled) noexcept {
    // Normal Basic keeps its original Deflection-only selection. The opt-in
    // research path uses a deliberately fictional modeled-cut classification,
    // not physical severance or visually rendered knife fragments.
    return exercise == BasicExercise::Deflection ||
        ((exercise == BasicExercise::Melee || exercise == BasicExercise::Mixed) &&
         research == BasicResearchPolicy::ExactArcadeColorV1);
}
[[nodiscard]] constexpr const char* basicExerciseCollisionName(
    BasicExercise exercise, BasicResearchPolicy research) noexcept {
    return basicExerciseAvailable(exercise, research) &&
        exercise != BasicExercise::Deflection ? "exact-solids-research-v1" : "legacy-sphere-v1";
}
[[nodiscard]] constexpr const char* basicExerciseCutRuleName(
    BasicExercise exercise, BasicResearchPolicy research) noexcept {
    return basicExerciseAvailable(exercise, research) &&
        exercise != BasicExercise::Deflection ? "research-arcade-color-v1" : "disabled";
}
[[nodiscard]] inline bool validBasicTrainingPolicy(const BasicTrainingPolicy& p) noexcept {
    if (p.exercise != BasicExercise::Deflection && p.exercise != BasicExercise::Melee &&
        p.exercise != BasicExercise::Mixed) return false;
    if (!std::isfinite(p.centerAzimuthDegrees) || p.centerAzimuthDegrees < -180.0f ||
        p.centerAzimuthDegrees > 180.0f) return false;
    switch (p.coverage) {
        case BasicCoverage::AuthoredFront:
            // Authored layout has no seed/azimuth variation; do not record
            // parameters that would falsely claim to affect its realization.
            return p.centerAzimuthDegrees == 0.0f && p.encounterSeed == 1;
        case BasicCoverage::Front45: case BasicCoverage::Front90:
        case BasicCoverage::Half180: case BasicCoverage::Full360: return true;
    }
    return false;
}
[[nodiscard]] inline bool sameBasicTrainingPolicy(const BasicTrainingPolicy& a,
                                                  const BasicTrainingPolicy& b) noexcept {
    return a.exercise == b.exercise && a.coverage == b.coverage &&
           a.centerAzimuthDegrees == b.centerAzimuthDegrees &&
           a.encounterSeed == b.encounterSeed;
}
// Construction resolves invalid/unavailable initial policy to the playable
// baseline. Context uses this SAME resolution, never an unadmitted spec value.
[[nodiscard]] inline BasicTrainingPolicy resolveBasicTrainingPolicy(
    const BasicTrainingPolicy& p,
    BasicResearchPolicy research = BasicResearchPolicy::Disabled) noexcept {
    return validBasicTrainingPolicy(p) && basicExerciseAvailable(p.exercise, research)
        ? p : BasicTrainingPolicy{};
}

enum class BasicTrainingRequest : std::uint8_t {
    None, Queued, Committed, Unchanged, Busy, InvalidPolicy, Unavailable, HistoryFull,
    NotBasic,
};
[[nodiscard]] inline const char* basicTrainingRequestName(BasicTrainingRequest r) noexcept {
    switch (r) {
        case BasicTrainingRequest::None: return "none";
        case BasicTrainingRequest::Queued: return "queued";
        case BasicTrainingRequest::Committed: return "committed";
        case BasicTrainingRequest::Unchanged: return "unchanged";
        case BasicTrainingRequest::Busy: return "busy";
        case BasicTrainingRequest::InvalidPolicy: return "invalid-policy";
        case BasicTrainingRequest::Unavailable: return "unavailable";
        case BasicTrainingRequest::HistoryFull: return "history-full";
        case BasicTrainingRequest::NotBasic: return "not-basic";
    }
    return "invalid";
}
} // namespace mdojo
