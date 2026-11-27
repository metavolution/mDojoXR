#pragma once

// Toroidal Periodic Gray-Scott Reaction-Diffusion Solver (`ReactionDiffusion`)
// for `mgfx::procedural2B`.
//
// Solves the coupled 2D Turing morphogenesis PDE on a seamless periodic grid:
//   dU/dt = Du * laplacian(U) - U * V^2 + F * (1 - U)
//   dV/dt = Dv * laplacian(V) + U * V^2 - (F + k) * V
//
// Features:
//   - Curated biological/ornamental presets (Coral, Lichen, MitosisSpots,
//     LabyrinthMaze, BioluminescentVeins)
//   - 9-point isotropic Laplacian stencil with exact periodic wraparound so
//     baked L0 textures tile with zero seam discontinuity
//   - Optional multi-threaded row-stripe execution via `mgfx::core::TaskGraph`
//   - Bilinear periodic sampler returning normalized morphogen V in [0, 1] and
//     analytical gradient (dV/du, dV/dv) for normal/height/emissive maps!

#include <cstdint>
#include <vector>

#include "mgfx/core/TaskGraph.h"
#include "mgfx/math/Types.h"
#include "mgfx/procedural2B/core/SeedTree.h"

namespace mgfx::procedural2B::patterns {

enum class GrayScottPreset : std::uint8_t {
    Coral               = 0, // F=0.0545, k=0.0620 (branching coral / moss fronds)
    Lichen              = 1, // F=0.0370, k=0.0600 (organic stone lichen colonies)
    MitosisSpots        = 2, // F=0.0367, k=0.0649 (cellular spore / bioluminescent dots)
    LabyrinthMaze       = 3, // F=0.0290, k=0.0570 (Turing labyrinthine temple carvings)
    BioluminescentVeins = 4, // F=0.0580, k=0.0650 (connected glowing ridge filaments)
    Custom              = 5,
};

struct ReactionDiffusionParams {
    GrayScottPreset preset = GrayScottPreset::LabyrinthMaze;
    std::uint32_t width = 128u;
    std::uint32_t height = 128u;
    std::uint32_t steps = 420u;

    float diffU = 0.20f;
    float diffV = 0.10f;
    float feed = 0.0290f;
    float kill = 0.0570f;
    float dt = 1.0f;

    std::uint32_t seedPatchCount = 18u;
    std::uint32_t seedPatchRadiusTexels = 4u;
};

struct ReactionDiffusionSample {
    float vNormalized = 0.0f; // normalized V concentration in [0, 1]
    float uRaw = 1.0f;
    float vRaw = 0.0f;
    math::vec2 gradient{0.0f}; // d(vNormalized)/d(uv)
};

class ReactionDiffusionField {
public:
    std::uint32_t width = 0u;
    std::uint32_t height = 0u;
    std::vector<float> u;
    std::vector<float> v;
    float vMin = 0.0f;
    float vMax = 1.0f;

    // Seamless periodic bilinear lookup for uv in R^2 (wraps modulo 1.0).
    [[nodiscard]] ReactionDiffusionSample samplePeriodic(const math::vec2& uv) const noexcept;
};

[[nodiscard]] ReactionDiffusionField solveReactionDiffusion(
    const ReactionDiffusionParams& params,
    const SeedTree& seed,
    core::TaskGraph* optionalTaskGraph = nullptr);

} // namespace mgfx::procedural2B::patterns
