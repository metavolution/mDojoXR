#pragma once
#include <cstdint>

namespace mdojo::forest::astra {

inline constexpr std::uint32_t kSceneSeed = 20831u;
// Revision 5: normal-bake slope is normalized by its UV sample distance.
// UV-aligned tangents, ecology and the revision-2 caster partition remain intact.
inline constexpr std::uint32_t kGeneratorRevision = 5u;

// Construction demand, resolved once by GraphicsQualityPolicy. Defaults retain
// the existing effective mobile recipe; these are caps, not accepted counts.
struct AstraRenderBudget {
    std::uint32_t terrainGridX = 56, terrainGridZ = 64, textureEdge = 32;
    std::uint32_t maxTrees = 30, maxBoulders = 12, maxFerns = 72;
    std::uint32_t maxGrassClusters = 270;
    std::uint32_t flowerColonies = 8, flowersPerColony = 6;
    // Slice 77 — shadow-caster discipline (ShadowPass vertex load only; the
    // main pass always renders every leaf/fern). Every Nth canopy leaf diamond
    // keeps casting (1 = all leaves cast); the rest move to a shadow-free twin
    // object, so ground dapple survives as sparser leaf-gap light.
    std::uint32_t canopyShadowLeafStride = 2;
    // Ferns farther than this horizontal distance (metres) from the viewer
    // anchor (world origin / dojo deck) are sub-texel in the single Mobile
    // cascade and stop casting. Values beyond the room extent mean "all cast".
    std::uint32_t fernShadowCasterRadius = 9;
    bool operator==(const AstraRenderBudget&) const = default;
};

} // namespace mdojo::forest::astra
