#pragma once

// Golden-Angle Vogel Phyllotaxis & Deterministic 3D Bracketed L-System
// (`PhyllotaxisLSystem`) for `mgfx::procedural2B`.
//
// Provides two complementary botanical / ornamental generators:
//   1. `generatePhyllotaxisSpiral`: places organs (lotus petals, bell-flower
//      tepals, fern fronds, rosette leaves, temple ceiling mandala studs)
//      along Vogel's golden-angle spiral (137.507764 degrees) with dome/cup
//      elevation and radial tilt frames.
//   2. `generateBracketedLSystem`: deterministic 3D turtle interpreter for
//      bracketed parametric L-systems (`F`, `+`, `-`, `&`, `^`, `\`, `/`,
//      `[`, `]`, `L`, `B`) emitting a Murray's-Law `PatternGraph` plus
//      foliage/blossom attachment anchors!

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "mgfx/math/Types.h"
#include "mgfx/procedural2B/core/SeedTree.h"
#include "mgfx/procedural2B/math/PatternGraph.h"

namespace mgfx::procedural2B::patterns {

struct PhyllotaxisParams {
    std::uint32_t organCount = 55u; // Fibonacci numbers (13, 21, 34, 55, 89, 144) produce clean parastichies
    float activeFraction = 1.0f;
    float outerRadius = 0.35f;
    float innerRadiusOffset = 0.02f;
    float cupHeight = 0.12f;        // > 0 cups upward (lotus), < 0 domes downward (bell blossom)
    float cupExponent = 1.65f;
    float innerPitchRadians = 0.22f; // nearly upright near center
    float outerPitchRadians = 1.28f; // opening outward near rim
    float goldenAngleRadians = 2.39996323f; // pi * (3 - sqrt(5))
    float organScaleInner = 0.45f;
    float organScaleOuter = 1.0f;
};

struct PhyllotaxisOrgan {
    math::vec3 position{0.0f};
    math::vec3 radialDir{1.0f, 0.0f, 0.0f}; // outward organ axis
    math::vec3 normal{0.0f, 1.0f, 0.0f};    // upper surface normal
    math::vec3 tangent{0.0f, 0.0f, 1.0f};   // lateral width axis
    float scale = 1.0f;
    float normalizedIndex = 0.0f;           // 0 at center, 1 at rim
    std::uint32_t index = 0u;
};

[[nodiscard]] std::vector<PhyllotaxisOrgan> generatePhyllotaxisSpiral(
    const PhyllotaxisParams& params,
    const SeedTree& seed);

struct LSystemAttachment {
    math::vec3 position{0.0f};
    math::vec3 direction{0.0f, 1.0f, 0.0f};
    math::vec3 up{0.0f, 0.0f, 1.0f};
    std::uint32_t hostNode = 0u;
    bool isBlossom = false; // false = leaf/foliage pad ('L'), true = blossom ('B')
};

struct BracketedLSystemParams {
    std::string axiom = "FFA";
    std::unordered_map<char, std::string> rules{
        {'A', "[&FL!A]/////[&FL!A]///////[&FL!A]"},
        {'F', "S/////F"},
        {'S', "FL"},
    };
    std::uint32_t iterations = 4u;
    float stepLength = 0.18f;
    float stepDecayPerDepth = 0.86f;
    float turnAngleRadians = 0.44f; // ~25.2 deg
    float angleJitterRadians = 0.06f;

    math::vec3 rootPosition{0.0f};
    math::vec3 initialHeading{0.0f, 1.0f, 0.0f};
    math::vec3 tropismVector{0.0f, 0.10f, 0.0f};

    float tipRadius = 0.010f;
    float murrayExponent = 2.49f;
    float maxRootRadius = 0.16f;
    std::uint32_t maxNodes = 1500u;
};

struct LSystemSynthesisResult {
    math2B::PatternGraph graph{};
    std::vector<LSystemAttachment> attachments{};
    std::string expandedString{};
};

[[nodiscard]] LSystemSynthesisResult generateBracketedLSystem(
    const BracketedLSystemParams& params,
    const SeedTree& seed);

} // namespace mgfx::procedural2B::patterns
