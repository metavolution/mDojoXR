#pragma once

// ============================================================================
// DojoForestRoom.h — Procedural Forest Clearing ("Lichtung") Room Composer
// ----------------------------------------------------------------------------
// Composes the modular algorithmic-nature subsystems in `render/forest/`:
//   1. `ForestNoiseField.h`     — Deterministic Simplex/fBm/Worley/Curl noise
//   2. `ForestWorldField.h`     — Valley geomorphology, clearing field L(x,z),
//                                 winding dirt footpath, and flower bounce GI
//   3. `ForestEcologyScatter.h` — Poisson-disk / blue-noise ecological placement
//                                 of perimeter trees, mossy boulders, ferns,
//                                 meadow grass, and rooted glowing bell-flowers
//   4. `ForestBotanyGeometry.h` — Terrain, backdrop dome, boulder, tree, fern,
//                                 grass, and rooted bell-flower mesh synthesis
//   5. `ForestPetalFlurry.h`    — Euler-Cromer + 3D curl-noise wind turbulence
//                                 and chromodynamic flower petal flurry
// ============================================================================

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

#include "mgfx/scene/Scene.h"
#include "render/DojoSceneProfile.h"
#include "render/DojoVisualProfile.h"
#include "render/forest/ForestBotanyGeometry.h"
#include "render/forest/ForestEcologyScatter.h"
#include "render/forest/ForestNoiseField.h"
#include "render/forest/ForestPetalFlurry.h"
#include "render/forest/ForestWorldField.h"
#include "render/forest/ForestRecipeIdentity.h"

namespace mdojo {

inline constexpr std::string_view kProceduralForestRoomUri =
    "procedural://forest-lichtung";

inline constexpr std::string_view kProceduralForestAstraRoomUri =
    "procedural://forest-lichtung-02-astra";

[[nodiscard]] inline bool isProceduralForestRoomAssetPath(
    std::string_view path) noexcept {
    return path == kProceduralForestRoomUri || path == kProceduralForestAstraRoomUri;
}

struct DojoForestRoomConfig {
    std::uint32_t seed = 1337u;
    forest::ForestWorldFieldConfig  worldField{};
    forest::ForestScatterConfig     scatter{};
    forest::ForestBotanyBuildConfig botany = [] {
        forest::ForestBotanyBuildConfig config;
        // Colony point lights already illuminate this room. Keep terrain albedo
        // independent of their irradiance instead of lighting that term twice.
        config.terrainFlowerBounceGain = 0.0f;
        config.bakeBoulderFlowerBounce = false;
        return config;
    }();
    forest::ForestPetalFlurryConfig petalFlurry{};
};

struct DojoForestRoomBuildResult {
    forest::ForestRecipeIdentity recipe;
    mgfx::scene::Scene                 roomScene;
    mgfx::scene::Scene                 petalFlurryScene;
    forest::ForestEcologyScatterResult ecology;
    forest::ForestBotanyStats          stats;
};

[[nodiscard]] inline forest::ForestRecipeIdentity forestRecipeIdentity(
    const DojoForestRoomConfig& cfg) noexcept {
    return {
        .seed = cfg.seed,
        .terrainGridX = cfg.botany.terrainGridX, .terrainGridZ = cfg.botany.terrainGridZ,
        .terrainSectorsX = cfg.botany.terrainSectorsX,
        .terrainSectorsZ = cfg.botany.terrainSectorsZ,
        .textureEdge = cfg.botany.textureEdge,
        .maxTrees = cfg.scatter.maxTrees, .maxBoulders = cfg.scatter.maxBoulders,
        .maxFerns = cfg.scatter.maxFerns, .maxGrassClusters = cfg.scatter.maxGrassClusters,
        .flowerColonies = cfg.scatter.flowerColonies,
        .flowersPerColony = cfg.scatter.flowersPerColony, .petals = cfg.petalFlurry.numPetals,
        .backdrop = cfg.botany.includeBackdropDome, .sunbeams = cfg.botany.includeSunbeamShafts,
        .proceduralTextures = cfg.botany.enableProceduralTextures,
        .extendedPbr = cfg.botany.allowExtendedPbrLobes,
    };
}

[[nodiscard]] DojoForestRoomConfig dojoForestRoomConfigForProfile(
    const DojoSceneProfile& profile,
    std::uint32_t seed = 1337u) noexcept;

[[nodiscard]] DojoForestRoomBuildResult buildDojoForestRoom(
    const DojoForestRoomConfig& cfg = {});

// Primary-only construction for staged presentation. Recipe/ecology/stats are
// retained; petalFlurryScene stays empty. The caller builds that layer separately.
[[nodiscard]] DojoForestRoomBuildResult buildDojoForestRoomPrimary(
    const DojoForestRoomConfig& cfg = {});

[[nodiscard]] mgfx::scene::Scene buildDojoForestRoomScene(
    const DojoForestRoomConfig& cfg = {});

[[nodiscard]] mgfx::scene::Scene buildDojoForestPetalFlurryScene(
    const forest::ForestPetalFlurryConfig& cfg = {});

// Fixed authored sky/key/fill/moss rig only. Scene-local colony lights belong
// to the actual generated ecology, not an independently scattered profile.
[[nodiscard]] DojoVisualProfile dojoForestVisualProfile();

// Project existing colony facts without regenerating terrain or scatter.
// Runtime callers publish these only with an accepted primary room handle.
[[nodiscard]] std::vector<mgfx::pbr::LightDescriptor> dojoForestColonyLights(
    std::span<const forest::ForestColonyLight> colonies);

}  // namespace mdojo
