#pragma once

#include "render/DojoForestRoom.h"

namespace mdojo::forest::astra {

// A room recipe, not another renderer-quality authority. All geometry budgets
// derive from the app's resolved scene profile. Coordinates are metres, +Y up.
inline DojoForestRoomConfig biomeForProfile(const DojoSceneProfile& profile) {
    DojoForestRoomConfig cfg{};
    cfg.seed = kSceneSeed;
    // Astra keeps its authored rock glow independently of original-room defaults.
    cfg.botany.bakeBoulderFlowerBounce = true;
    auto& w = cfg.worldField;
    w.seed = cfg.seed;
    w.clearingCenter = {0.2f, -6.0f};
    w.clearingInnerRadius = 3.6f;
    w.clearingOuterRadius = 8.8f;
    w.clearingZStretch = 1.55f;
    w.clearingNoiseAmplitude = 1.35f;
    w.pathAmplitude = 1.25f;
    w.pathFrequency = 0.22f;
    w.pathInnerWidth = 0.62f;
    w.pathOuterWidth = 1.5f;
    w.valleyCrossSlope = 0.004f;
    w.valleyLongitudinalSlope = 0.018f;
    w.macroHeightAmp = 0.20f;
    w.mesoHeightAmp = 0.08f;
    cfg.scatter.seed = cfg.seed;
    const auto& budget = profile.astraBudget;
    cfg.botany.terrainGridX = budget.terrainGridX;
    cfg.botany.terrainGridZ = budget.terrainGridZ;
    cfg.botany.textureEdge = budget.textureEdge;
    cfg.scatter.maxTrees = budget.maxTrees;
    cfg.scatter.maxBoulders = budget.maxBoulders;
    cfg.scatter.maxFerns = budget.maxFerns;
    cfg.scatter.maxGrassClusters = budget.maxGrassClusters;
    cfg.scatter.flowerColonies = budget.flowerColonies;
    cfg.scatter.flowersPerColony = budget.flowersPerColony;
    cfg.botany.allowExtendedPbrLobes = false; // small rough leaves: bounded CorePbr
    cfg.botany.terrainSectorsX = cfg.botany.terrainSectorsZ = 4;
    cfg.botany.includeBackdropDome = true; // existing translucent horizon skirt
    cfg.botany.includeSunbeamShafts = false; // soft daylight, restrained atmosphere
    cfg.petalFlurry.numPetals = 0; // Astra flowers never detach.
    return cfg;
}

} // namespace mdojo::forest::astra
