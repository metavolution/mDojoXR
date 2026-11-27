#pragma once

// 45°-Octilinear Multi-Net Sacred Circuit & Mandala Bus Router (`CircuitRouter`)
// for `mgfx::procedural2B`.
//
// Synthesizes retro-futuristic / Jedi-Sith / spaceship temple circuit boards,
// LED energy conduits, chamfered multi-lane parallel data buses, annular via
// pads, and bilateral / dihedral ($Z_2, D_2, D_4$) mandala pillar patterns into
// `math2B::PatternGraph` (supporting L0 textures, L1 chamfered relief grooves,
// L2 extruded conduit pipes, and L3 arc-length traveling soliton pulses!).

#include <cstdint>

#include "mgfx/math/Types.h"
#include "mgfx/procedural2B/core/SeedTree.h"
#include "mgfx/procedural2B/math/PatternGraph.h"

namespace mgfx::procedural2B::patterns {

enum class CircuitSymmetryMode : std::uint8_t {
    Asymmetric = 0, // Single technical PCB / bulkhead layout
    BilateralX = 1, // Z_2 left-right sacred temple symmetry
    QuadrantD2 = 2, // Z_2 x Z_2 4-quadrant temple door / ceiling symmetry
    MandalaD4  = 3, // 8-fold dihedral mandala symmetry (holocron / altar seal)
};

struct CircuitRouterParams {
    math::vec2 domainMin{-1.0f, -1.0f};
    math::vec2 domainMax{ 1.0f,  1.0f};
    bool embedOnXZPlane = false;
    float planeCoord = 0.0f;

    CircuitSymmetryMode symmetry = CircuitSymmetryMode::BilateralX;
    std::uint32_t busBundleCount = 7u;
    std::uint32_t lanesPerBundle = 3u;
    float activeFraction = 1.0f;

    float gridPitch = 0.055f;
    float traceRadius = 0.0085f;
    float laneSpacing = 0.032f;
    float chamferLength = 0.055f;
    float viaOuterRadius = 0.022f;
    float viaInnerRadius = 0.009f;
    bool includeCentralCoreRing = true;
    bool strictGraphContract = false;
    math2B::PatternGraphUnits graphUnits = math2B::PatternGraphUnits::Meters;
};

[[nodiscard]] math2B::PatternGraph generateCircuitPattern(
    const CircuitRouterParams& params,
    const SeedTree& seed);

} // namespace mgfx::procedural2B::patterns
