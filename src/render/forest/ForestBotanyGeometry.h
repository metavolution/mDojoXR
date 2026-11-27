#pragma once

// ============================================================================
// ForestBotanyGeometry.h — Procedural Terrain, Geology & Botanical Mesh Builders
// ----------------------------------------------------------------------------
// Synthesizes the complete CPU-side geometry and materials for the Forest
// Lichtung (clearing) from the continuous ForestWorldField and discrete
// ForestEcologyScatterResult:
//   - Valley terrain mesh with sunken winding dirt footpath, mossy banks, and
//     vertex-baked multi-color flower bounce irradiance.
//   - Atmospheric forest mist & distant canopy ridge backdrop dome.
//   - Weathered granite boulders with Worley/fBm fracture facets and top-down +
//     basal-moisture velvety moss blankets.
//   - Perimeter canopy trees with root-flared furrowed trunks, branching limbs,
//     and sun-dappled layered foliage crowns.
//   - Understory arched fern rosettes and sunlit meadow grass tufts.
//   - Permanently rooted glowing multi-color bell-flowers (cantilevered green
//     stems + basal leaves + 5-lobed cupped bell corollas with HDR spectral glow).
// ============================================================================

#include <cstddef>
#include <cstdint>

#include "mgfx/scene/Scene.h"
#include "render/forest/ForestEcologyScatter.h"
#include "render/forest/ForestWorldField.h"

namespace mdojo::forest {

struct ForestBotanyBuildConfig {
    std::uint32_t terrainGridX     = 84u;
    std::uint32_t terrainGridZ     = 92u;
    std::uint32_t terrainSectorsX  = 2u;
    std::uint32_t terrainSectorsZ  = 2u;
    std::uint32_t textureEdge      = 64u;
    float terrainMinX              = -19.5f;
    float terrainMaxX              =  19.5f;
    float terrainMinZ              = -25.0f;
    float terrainMaxZ              =   6.5f;
    // The current enclosing backdrop is a translucent horizon treeline/mist skirt.
    bool includeBackdropDome       = false;
    bool includeSunbeamShafts      = true;
    bool enableProceduralTextures  = true;
    bool allowExtendedPbrLobes     = true;
    // Artistic baked irradiance added to terrain color; zero keeps reflectance independent.
    float terrainFlowerBounceGain = 1.45f;
    // Optional artistic tint/emission bake; disable where direct colony lights suffice.
    bool bakeBoulderFlowerBounce = true;
};

struct ForestBotanyStats {
    std::size_t treeCount        = 0u;
    std::size_t boulderCount     = 0u;
    std::size_t fernCount        = 0u;
    std::size_t grassCount       = 0u;
    std::size_t flowerCount      = 0u;
    std::size_t sunbeamCount     = 0u;
    std::size_t instancedObjects = 0u;
    std::size_t totalVertices    = 0u;
    std::size_t totalTriangles   = 0u;
};

struct ForestBotanyBuildResult {
    mgfx::scene::Scene scene;
    ForestBotanyStats  stats;
};

[[nodiscard]] ForestBotanyBuildResult buildForestBotanyScene(
    const ForestWorldField& field,
    const ForestEcologyScatterResult& scatter,
    const ForestBotanyBuildConfig& cfg = {});

}  // namespace mdojo::forest
