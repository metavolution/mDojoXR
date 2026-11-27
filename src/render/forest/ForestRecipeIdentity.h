#pragma once
#include <cstdint>

namespace mdojo::forest {

// Revision identifies the built-in recipe defaults/algorithms. Bind the binary
// separately; this budget snapshot is not a digest of arbitrary custom configs.
// Revision 7: colony lights follow the resolved room ecology and publish only
// with the accepted primary room, rather than a separately scattered profile.
inline constexpr std::uint32_t kForestGeneratorRevision = 7;
struct ForestRecipeIdentity {
    std::uint32_t seed = 0;
    std::uint32_t generatorRevision = kForestGeneratorRevision;
    std::uint32_t terrainGridX = 0, terrainGridZ = 0;
    std::uint32_t terrainSectorsX = 0, terrainSectorsZ = 0, textureEdge = 0;
    std::uint32_t maxTrees = 0, maxBoulders = 0, maxFerns = 0, maxGrassClusters = 0;
    std::uint32_t flowerColonies = 0, flowersPerColony = 0, petals = 0;
    bool backdrop = false, sunbeams = false, proceduralTextures = false, extendedPbr = false;
    bool operator==(const ForestRecipeIdentity&) const = default;
};

} // namespace mdojo::forest
