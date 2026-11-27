#include "render/DojoForestRoom.h"

#include <algorithm>
#include <utility>

namespace mdojo {

DojoForestRoomConfig dojoForestRoomConfigForProfile(
    const DojoSceneProfile& profile,
    std::uint32_t seed) noexcept {
    DojoForestRoomConfig cfg{};
    cfg.seed = seed;

    const auto& budget = profile.forestBudget;
    cfg.botany.terrainGridX = budget.terrainGridX;
    cfg.botany.terrainGridZ = budget.terrainGridZ;
    cfg.botany.textureEdge = budget.textureEdge;
    cfg.botany.includeSunbeamShafts = budget.sunbeams;
    cfg.botany.allowExtendedPbrLobes = budget.extendedPbr;
    cfg.scatter.maxTrees = budget.maxTrees;
    cfg.scatter.maxBoulders = budget.maxBoulders;
    cfg.scatter.maxFerns = budget.maxFerns;
    cfg.scatter.maxGrassClusters = budget.maxGrassClusters;
    cfg.scatter.flowerColonies = budget.flowerColonies;
    cfg.scatter.flowersPerColony = budget.flowersPerColony;
    cfg.petalFlurry.numPetals = budget.petals;

    return cfg;
}

DojoForestRoomBuildResult buildDojoForestRoomPrimary(
    const DojoForestRoomConfig& cfg) {
    forest::ForestWorldFieldConfig worldCfg = cfg.worldField;
    worldCfg.seed = cfg.seed;
    forest::ForestWorldField worldField(worldCfg);

    forest::ForestScatterConfig scatterCfg = cfg.scatter;
    scatterCfg.seed = cfg.seed;
    forest::ForestEcologyScatterResult ecology =
        forest::generateForestEcologyScatter(worldField, scatterCfg);

    forest::ForestBotanyBuildResult botany =
        forest::buildForestBotanyScene(worldField, ecology, cfg.botany);

    DojoForestRoomBuildResult out;
    out.recipe = forestRecipeIdentity(cfg);
    out.roomScene        = std::move(botany.scene);
    out.ecology          = std::move(ecology);
    out.stats            = botany.stats;
    return out;
}

DojoForestRoomBuildResult buildDojoForestRoom(
    const DojoForestRoomConfig& cfg) {
    auto out = buildDojoForestRoomPrimary(cfg);
    forest::ForestPetalFlurryConfig flurryCfg = cfg.petalFlurry;
    flurryCfg.seed = cfg.seed;
    out.petalFlurryScene = buildDojoForestPetalFlurryScene(flurryCfg);
    return out;
}

mgfx::scene::Scene buildDojoForestRoomScene(
    const DojoForestRoomConfig& cfg) {
    return buildDojoForestRoomPrimary(cfg).roomScene;
}

mgfx::scene::Scene buildDojoForestPetalFlurryScene(
    const forest::ForestPetalFlurryConfig& cfg) {
    return forest::buildForestPetalFlurryScene(cfg);
}

DojoVisualProfile dojoForestVisualProfile() {
    using namespace mgfx;

    DojoVisualProfile profile{};
    profile.exposure = 1.05f;

    // Forest Lichtung analytical sky & valley atmosphere
    profile.atmosphere.horizonTint    = math::vec3(0.16f, 0.28f, 0.26f);
    profile.atmosphere.zenithTint     = math::vec3(0.05f, 0.11f, 0.18f);
    profile.atmosphere.groundTint     = math::vec3(0.07f, 0.14f, 0.08f);
    profile.atmosphere.worldRadiance  = 0.52f;
    profile.atmosphere.auroraStrength = 0.08f;
    profile.atmosphere.auroraTint     = math::vec3(0.32f, 0.85f, 0.62f);

    // Slot 0: Warm golden-amber forest canopy sunbeams filtering into the clearing
    auto& sunKey = profile.lights[0];
    sunKey.kind                = pbr::LightKind::Directional;
    sunKey.positionOrDirection = math::vec3(0.36f, -0.68f, -0.64f);
    sunKey.color               = math::vec3(1.00f, 0.91f, 0.74f);
    sunKey.radiance            = 3.25f;
    sunKey.label               = "forest-canopy-sun";

    // Slot 1: Cool misty sky-canopy diffuse fill
    auto& skyFill = profile.lights[1];
    skyFill.kind                = pbr::LightKind::Directional;
    skyFill.positionOrDirection = math::vec3(-0.42f, -0.72f, 0.55f);
    skyFill.color               = math::vec3(0.46f, 0.72f, 0.84f);
    skyFill.radiance            = 1.35f;
    skyFill.label               = "forest-sky-fill";

    // Accent Light 0: Upward emerald moss & sunlit fern bounce fill
    {
        pbr::LightDescriptor mossBounce{};
        mossBounce.kind                = pbr::LightKind::Directional;
        mossBounce.positionOrDirection = math::vec3(0.0f, 0.92f, 0.38f);
        mossBounce.color               = math::vec3(0.24f, 0.50f, 0.26f);
        mossBounce.radiance            = 0.58f;
        mossBounce.label               = "forest-moss-bounce";
        profile.accentLights.push_back(mossBounce);
    }

    return profile;
}

std::vector<mgfx::pbr::LightDescriptor> dojoForestColonyLights(
    std::span<const forest::ForestColonyLight> colonies) {
    std::vector<mgfx::pbr::LightDescriptor> lights;
    lights.reserve(colonies.size());
    for (const auto& colony : colonies) {
        mgfx::pbr::LightDescriptor pt{};
        pt.kind                = mgfx::pbr::LightKind::Point;
        pt.positionOrDirection = colony.position;
        pt.color               = colony.color;
        pt.radiance            = colony.radiance;
        pt.rangeMeters         = colony.rangeMeters;
        pt.falloffExponent     = 2.0f;
        pt.label               = "forest-flower-colony";
        lights.push_back(std::move(pt));
    }
    return lights;
}

}  // namespace mdojo
