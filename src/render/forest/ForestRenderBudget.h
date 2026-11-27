#pragma once
#include <cstdint>

namespace mdojo::forest {

// Resolved construction demand, independent of decoration/material budgets.
// Defaults preserve the effective Mobile workload for both detail selections.
struct ForestRenderBudget {
    std::uint32_t terrainGridX = 56, terrainGridZ = 64, textureEdge = 32;
    std::uint32_t maxTrees = 22, maxBoulders = 12, maxFerns = 36;
    std::uint32_t maxGrassClusters = 90, flowerColonies = 8, flowersPerColony = 5;
    std::uint32_t petals = 128;
    bool sunbeams = false, extendedPbr = false;
    bool operator==(const ForestRenderBudget&) const = default;
};

} // namespace mdojo::forest
