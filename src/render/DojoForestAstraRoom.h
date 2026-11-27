#pragma once

#include <vector>
#include "render/DojoForestRoom.h"
#include "render/forest/astra/RootedFlowerVisual.h"

namespace mdojo {

struct AstraFlowerBatch {
    std::uint32_t meshIndex = 0;
    std::uint32_t materialIndex = 0;
    std::vector<mgfx::math::mat4> roots;
    std::vector<std::uint32_t> seeds;
    mgfx::math::BoundingSphere localBounds{};
    bool hasBounds = false;
};
struct DojoForestAstraBuildResult {
    mgfx::scene::Scene roomScene;
    mgfx::scene::Scene blossomScene;
    std::vector<AstraFlowerBatch> blossoms;
    forest::ForestEcologyScatterResult ecology;
    forest::ForestBotanyStats stats;
    std::size_t shadowCasterTriangles = 0u;
};

[[nodiscard]] DojoForestAstraBuildResult buildDojoForestAstraRoom(const DojoSceneProfile& profile);
[[nodiscard]] DojoVisualProfile dojoForestAstraVisualProfile();

} // namespace mdojo
