#pragma once

// Phase P6.2a — Procedural Galactic Starfield & Curl-Filament Nebula (`StarfieldNebula2B`).
//
// Synthesizes a low-draw, high-aesthetic deep-space backdrop outside open hangar
// portals and sanctuary skylights:
//   - Galactic-plane weighted instanced star gems with blackbody O/B/A/G/K/M tints
//   - Swept Bishop-frame curl-noise nebula filament ribbons with living luminescence

#include <cstdint>

#include "mgfx/procedural2B/core/SceneCompiler.h"
#include "mgfx/procedural2B/core/SeedTree.h"

namespace mgfx::procedural2B::environment {

struct StarfieldNebulaParams {
    std::uint32_t maxStars = 900u;
    std::uint32_t nebulaRibbonCount = 7u;
    float domeRadius = 68.0f;
    float featureDensity = 1.0f;
    math::vec3 centerOffset{0.0f, 0.0f, -18.0f};
    bool hemisphereFrontOnly = false; // true focuses density toward -Z hangar portal view
    math::vec3 primaryNebulaColor{0.16f, 0.62f, 0.96f};
    math::vec3 secondaryNebulaColor{0.86f, 0.30f, 0.64f};
};

void synthesizeStarfieldAndNebula2B(
    SceneCompiler& compiler,
    const StarfieldNebulaParams& params,
    const SeedTree& seed);

} // namespace mgfx::procedural2B::environment
