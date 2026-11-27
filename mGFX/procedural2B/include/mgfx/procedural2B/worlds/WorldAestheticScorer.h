#pragma once

#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <utility>

#include "mgfx/procedural2B/core/QualityBudgetMatrix.h"
#include "mgfx/procedural2B/core/SceneCompiler.h"
#include "mgfx/procedural2B/core/SpatialKeepoutField.h"

namespace mgfx::procedural2B::worlds {

// ─────────────────────────────────────────────────────────────────────────────
// WorldAestheticScore — Quantitative generative aesthetic & GPU-budget audit
// for any Procedural 2B `CompiledWorld`.
//
// Evaluates 5 orthogonal dimensions in [0, 1]:
//   1. budgetScore            — Triangle & cooked-texture VRAM budget compliance
//   2. executionClassScore    — 3-class shader balance (TexturedUnlit / CorePbr / ExtendedPbr)
//   3. luminanceContrastScore — Chiaroscuro ratio between calm dark surfaces & sacred highlights
//   4. keepoutClearanceScore  — SpatialKeepoutField play/combat deck clearance health
//   5. spatialRhythmScore     — Instancing amplification & balanced quadrant framing
// ─────────────────────────────────────────────────────────────────────────────
struct WorldAestheticScore {
    float budgetScore = 0.0f;
    float executionClassScore = 0.0f;
    float luminanceContrastScore = 0.0f;
    float keepoutClearanceScore = 0.0f;
    float spatialRhythmScore = 0.0f;
    float overallScore = 0.0f;

    float triangleBudgetUtilization = 0.0f;
    float vramBudgetUtilization = 0.0f;
    float luminanceContrastRatio = 1.0f;
    float instancingAmplification = 1.0f;

    // Valid input can still miss the advisory aesthetic/budget quality threshold.
    bool valid = false;
    bool passesQualityGate = false;
    std::string summary{};
};

// Borrowed for the duration of scoring. A walkable floor can opt out of
// keepout assessment while still contributing to every other dimension.
struct CompositionScoreDomain {
    const CompiledWorld* world = nullptr;
    bool assessKeepout = true;
};

[[nodiscard]] WorldAestheticScore scoreComposition(
    std::span<const CompositionScoreDomain> domains,
    const ResolvedProc2BBudget& budget,
    const ISpatialKeepoutField* keepout = nullptr);

[[nodiscard]] WorldAestheticScore scoreCompiledWorld(
    const CompiledWorld& world,
    const ResolvedProc2BBudget& budget,
    const ISpatialKeepoutField* keepout = nullptr);

struct SelectedWorldSeedResult {
    std::uint64_t bestSeed = 0u;
    WorldAestheticScore bestScore{};
    CompiledWorld bestWorld{};
};

// Evaluates candidate seeds with `generator(seed)` and returns the highest-scoring
// world according to `scoreCompiledWorld`; the quality gate remains advisory.
// Empty seed input is rejected.
[[nodiscard]] SelectedWorldSeedResult selectBestWorldSeed(
    std::span<const std::uint64_t> candidateSeeds,
    const ResolvedProc2BBudget& budget,
    const std::function<CompiledWorld(std::uint64_t)>& generator,
    const ISpatialKeepoutField* keepout = nullptr);

} // namespace mgfx::procedural2B::worlds
