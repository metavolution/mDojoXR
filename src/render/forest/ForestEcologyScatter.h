#pragma once

// ============================================================================
// ForestEcologyScatter.h — Ecologically Weighted Poisson / Blue-Noise Scatter
// ----------------------------------------------------------------------------
// Distributes the 5 botanical & geological layers of the Forest Lichtung:
//   1. Canopy Trees     : Perimeter forest ring (L(x,z) < 0.65), avoiding the
//                         winding dirt footpath and central dojo play space;
//                         stamps canopy shade into the WorldField.
//   2. Mossy Boulders   : Clearing transition & trail banks with minimum-
//                         distance Poisson rejection; stamps moisture halos.
//   3. Fern Rosettes    : Moist understory & boulder bases.
//   4. Meadow Grass     : Sunlit clearing floor & trail verges (avoiding the
//                         worn dirt footpath center M_path < 0.32).
//   5. Rooted Flowers   : Multi-color glowing bell-flower colonies permanently
//                         rooted on slender stems in the meadow grass along
//                         the winding footpath; populates the ground bounce
//                         irradiance field and cluster point lights.
// ============================================================================

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "mgfx/math/Types.h"
#include "render/forest/ForestNoiseField.h"
#include "render/forest/ForestWorldField.h"

namespace mdojo::forest {

enum class ForestSpeciesKind : std::uint8_t {
    Tree    = 0,
    Boulder = 1,
    Fern    = 2,
    Grass   = 3,
    Flower  = 4,
};

struct ForestScatterInstance {
    ForestSpeciesKind kind = ForestSpeciesKind::Grass;
    mgfx::math::vec3 position{0.0f};
    mgfx::math::vec3 groundNormal{0.0f, 1.0f, 0.0f};
    mgfx::math::vec3 scale{1.0f};
    float rotationY     = 0.0f;
    float tiltRadians   = 0.0f;
    float spectralPhase = 0.0f;  // [0, 1] hue phase for rooted glowing flowers
    float moisture      = 0.5f;
    float clearing      = 1.0f;
    std::uint32_t seed      = 0u;
    std::uint32_t variantId = 0u;
    std::uint32_t colonyId  = 0u;
};

struct ForestColonyLight {
    mgfx::math::vec3 position{0.0f};
    mgfx::math::vec3 color{1.0f, 0.5f, 0.8f};
    float radiance    = 1.6f;
    float rangeMeters = 3.4f;
};

struct ForestScatterConfig {
    std::uint32_t seed = 1337u;

    // Spatial domain bounds (X and Z in metres)
    float minX = -15.5f;
    float maxX =  15.5f;
    float minZ = -19.5f;
    float maxZ =   5.5f;

    // Layer budgets (scalable by Low / High quality tiers)
    std::uint32_t maxTrees          = 32u;
    std::uint32_t maxBoulders       = 18u;
    std::uint32_t maxFerns          = 58u;
    std::uint32_t maxGrassClusters  = 150u;
    std::uint32_t flowerColonies    = 10u;
    std::uint32_t flowersPerColony  = 7u;

    // Minimum-distance Poisson rejection radii
    float minTreeSpacing    = 2.45f;
    float minBoulderSpacing = 1.65f;
    float minFernSpacing    = 0.56f;
    float minFlowerSpacing  = 0.22f;
};

struct ForestEcologyScatterResult {
    std::vector<ForestScatterInstance> trees;
    std::vector<ForestScatterInstance> boulders;
    std::vector<ForestScatterInstance> ferns;
    std::vector<ForestScatterInstance> grass;
    std::vector<ForestScatterInstance> flowers;
    std::vector<ForestColonyLight>     colonyLights;
    ForestBounceLightField             bounceField;
};

namespace detail {

[[nodiscard]] inline bool passesMinDistanceXZ(
    const std::vector<ForestScatterInstance>& existing,
    float x,
    float z,
    float minDist) noexcept {
    const float minSq = minDist * minDist;
    for (const auto& inst : existing) {
        const float dx = inst.position.x - x;
        const float dz = inst.position.z - z;
        if (dx * dx + dz * dz < minSq) {
            return false;
        }
    }
    return true;
}

}  // namespace detail

[[nodiscard]] inline ForestEcologyScatterResult generateForestEcologyScatter(
    ForestWorldField& field,
    const ForestScatterConfig& cfg = {}) {
    ForestEcologyScatterResult out;
    field.clearInfluences();

    constexpr float kTwoPi = 6.28318530718f;

    // ── 1. Canopy Trees (Perimeter Forest Framing the Clearing) ──────────────
    // P_tree(x,z) = (1 - L(x,z))^gamma * M_path(x,z) * playClearance
    out.trees.reserve(cfg.maxTrees);
    const int treeGridX = 11;
    const int treeGridZ = 12;
    const float cellW = (cfg.maxX - cfg.minX) / static_cast<float>(treeGridX);
    const float cellD = (cfg.maxZ - cfg.minZ) / static_cast<float>(treeGridZ);

    for (int gz = 0; gz < treeGridZ && out.trees.size() < cfg.maxTrees; ++gz) {
        for (int gx = 0; gx < treeGridX && out.trees.size() < cfg.maxTrees; ++gx) {
            const std::uint32_t cellSeed =
                hashCoords2D(gx + 17, gz + 31, cfg.seed + 1001u);
            const mgfx::math::vec2 jitter = hash22Unit(gx, gz, cellSeed);
            const float x = cfg.minX + (static_cast<float>(gx) + 0.15f + 0.70f * jitter.x) * cellW;
            const float z = cfg.minZ + (static_cast<float>(gz) + 0.15f + 0.70f * jitter.y) * cellD;

            const ForestWorldCell cell = field.sampleCell(x, z);
            // Keep trees outside the inner sunlit glade, off the footpath, and
            // clear of the foreground sightline corridor.
            if (cell.playClearanceMask < 0.85f) continue;
            if (cell.pathDistance < 2.25f) continue;
            if (cell.clearing > 0.64f) continue;
            if (z > -0.5f && std::fabs(x) < 3.6f) continue;  // camera corridor

            const float density =
                std::pow(std::clamp(1.0f - cell.clearing, 0.0f, 1.0f), 0.75f) *
                cell.pathMask *
                (0.55f + 0.45f * (0.5f + 0.5f * fbm2D(x * 0.18f, z * 0.18f, 3, 2.0f, 0.5f, cfg.seed + 1103u)));
            if (density < 0.24f) continue;
            if (!detail::passesMinDistanceXZ(out.trees, x, z, cfg.minTreeSpacing)) continue;

            const float scaleH = 0.85f + 0.50f * hash01(cellSeed ^ 0x13579bdfu);
            const float scaleR = 0.88f + 0.36f * hash01(cellSeed ^ 0x2468ace0u);

            ForestScatterInstance tree;
            tree.kind          = ForestSpeciesKind::Tree;
            tree.position      = cell.position - mgfx::math::vec3(0.0f, 0.12f, 0.0f); // root embed
            tree.groundNormal  = cell.normal;
            tree.scale         = mgfx::math::vec3(scaleR, scaleH, scaleR);
            tree.rotationY     = hash01(cellSeed ^ 0x99887766u) * kTwoPi;
            tree.tiltRadians   = 0.03f + 0.05f * hash01(cellSeed ^ 0x55443322u);
            tree.moisture      = cell.moisture;
            tree.clearing      = cell.clearing;
            tree.seed          = cellSeed;
            tree.variantId     = cellSeed % 3u;
            out.trees.push_back(tree);

            field.addCanopyCrown(mgfx::math::vec2(x, z), 2.4f * scaleR, 0.78f);
        }
    }

    // ── 2. Weathered Mossy Granite Boulders ──────────────────────────────────
    // Placed along the clearing transition and bordering the winding dirt trail.
    out.boulders.reserve(cfg.maxBoulders);
    const int boulderCandidates = static_cast<int>(cfg.maxBoulders) * 9;
    for (int i = 0; i < boulderCandidates && out.boulders.size() < cfg.maxBoulders; ++i) {
        const std::uint32_t bSeed = hashU32(cfg.seed + 2003u + static_cast<std::uint32_t>(i) * 7919u);
        const float u = hash01(bSeed);
        const float v = hash01(bSeed ^ 0x31415926u);
        // Bias candidates toward the visible midground/foreground clearing border.
        const float x = (u * 2.0f - 1.0f) * 9.5f;
        const float z = -15.5f + v * 16.5f;

        const ForestWorldCell cell = field.sampleCell(x, z);
        if (cell.playClearanceMask < 0.72f) continue;
        if (cell.pathDistance < 1.25f) continue;  // never block the dirt footpath
        // Keep the immediate foreground camera corridor unobstructed so the
        // winding trail and foreground flower colonies are clearly framed.
        if (z > -3.8f && std::fabs(x) < 2.25f) continue;
        if (cell.slope > 0.72f) continue;

        // Bell-shaped preference for trail verge & clearing transition ring
        const float vergeWeight =
            std::exp(-std::pow((cell.pathDistance - 2.35f) / 2.2f, 2.0f));
        const float ringWeight =
            std::exp(-std::pow((cell.clearing - 0.52f) / 0.36f, 2.0f));
        const float score = 0.55f * vergeWeight + 0.45f * ringWeight;
        if (score < 0.28f) continue;
        if (!detail::passesMinDistanceXZ(out.boulders, x, z, cfg.minBoulderSpacing)) continue;
        if (!detail::passesMinDistanceXZ(out.trees, x, z, 1.35f)) continue;

        const float distScale = smoothstep01(-2.5f, -9.0f, z);
        const float rx = (0.42f + 0.52f * hash01(bSeed ^ 0x11223344u)) * (0.78f + 0.28f * distScale);
        const float ry = rx * (0.54f + 0.26f * hash01(bSeed ^ 0x55667788u));
        const float rz = rx * (0.78f + 0.40f * hash01(bSeed ^ 0x99aabbccu));

        ForestScatterInstance boulder;
        boulder.kind         = ForestSpeciesKind::Boulder;
        // Embed boulder base 22% into the soil for grounded geological weight
        boulder.position     = cell.position - mgfx::math::vec3(0.0f, ry * 0.22f, 0.0f);
        boulder.groundNormal = cell.normal;
        boulder.scale        = mgfx::math::vec3(rx, ry, rz);
        boulder.rotationY    = hash01(bSeed ^ 0xdeadbeefu) * kTwoPi;
        boulder.tiltRadians  = 0.08f * hash01(bSeed ^ 0xfaceb00cu);
        boulder.moisture     = std::clamp(cell.moisture + 0.18f, 0.0f, 1.0f);
        boulder.clearing     = cell.clearing;
        boulder.seed         = bSeed;
        boulder.variantId    = bSeed % 3u;
        out.boulders.push_back(boulder);

        field.addBoulderInfluence(mgfx::math::vec2(x, z), std::max(rx, rz) * 1.45f, 1.0f);
    }

    // ── 3. Rooted Glowing Multi-Color Bell-Flower Colonies ───────────────────
    // Placed in the meadow grass bordering both sides of the winding dirt path
    // and nestled near mossy boulders. Each flower is permanently rooted on its
    // slender green stem; its glowing corolla casts local bounce irradiance onto
    // the surrounding ground, grass, and boulders.
    const std::size_t maxFlowers =
        static_cast<std::size_t>(cfg.flowerColonies) * cfg.flowersPerColony;
    out.flowers.reserve(maxFlowers);
    out.colonyLights.reserve(cfg.flowerColonies);
    out.bounceField.reserve(maxFlowers);

    for (std::uint32_t c = 0; c < cfg.flowerColonies; ++c) {
        const std::uint32_t cSeed = hashU32(cfg.seed + 5003u + c * 4099u);
        // Distribute colonies along the visible footpath corridor z in [-10.8, -1.35]
        // alternating left and right banks of the winding trail.
        const float tZ = (static_cast<float>(c) + 0.30f * hash01(cSeed)) /
                         static_cast<float>(std::max(1u, cfg.flowerColonies));
        const float colonyZ = -1.35f - tZ * 9.4f;
        const float side = ((c % 2u) == 0u) ? -1.0f : 1.0f;
        const float bankOffset = 0.78f + 0.78f * hash01(cSeed ^ 0x77771111u);
        const float colonyX = field.pathCenterX(colonyZ) + side * bankOffset;

        // Golden-ratio spectral phase progression so adjacent colonies display
        // distinct vibrant hues (cyan, magenta, warm gold, violet, emerald).
        const float colonyHuePhase =
            std::fmod(0.08f + static_cast<float>(c) * 0.61803398875f +
                          0.05f * hash01(cSeed ^ 0x12345678u),
                      1.0f);

        mgfx::math::vec3 colonyPosAccum(0.0f);
        mgfx::math::vec3 colonyColAccum(0.0f);
        std::uint32_t placedInColony = 0u;

        for (std::uint32_t m = 0; m < cfg.flowersPerColony * 2u &&
                                  placedInColony < cfg.flowersPerColony; ++m) {
            const std::uint32_t fSeed = hashU32(cSeed + m * 131071u + 17u);
            const float angle = hash01(fSeed) * kTwoPi;
            const float radius = 0.12f + 0.68f * std::sqrt(hash01(fSeed ^ 0xabcdef01u));
            const float fx = colonyX + radius * std::cos(angle);
            const float fz = colonyZ + radius * std::sin(angle);

            const ForestWorldCell cell = field.sampleCell(fx, fz);
            // Must sit in the grassy verge/meadow, off the bare dirt trail center.
            if (cell.pathDistance < 0.62f) continue;
            if (cell.playClearanceMask < 0.18f) continue;
            if (!detail::passesMinDistanceXZ(out.flowers, fx, fz, cfg.minFlowerSpacing)) continue;
            if (!detail::passesMinDistanceXZ(out.boulders, fx, fz, 0.52f)) continue;
            if (!detail::passesMinDistanceXZ(out.trees, fx, fz, 0.90f)) continue;

            const float flowerScale = 0.88f + 0.48f * hash01(fSeed ^ 0x22446688u);
            const float flowerPhase =
                std::fmod(colonyHuePhase + 0.08f * (hash01(fSeed ^ 0x87654321u) - 0.5f) + 1.0f,
                          1.0f);

            ForestScatterInstance flower;
            flower.kind          = ForestSpeciesKind::Flower;
            flower.position      = cell.position;
            flower.groundNormal  = cell.normal;
            flower.scale         = mgfx::math::vec3(flowerScale);
            flower.rotationY     = hash01(fSeed ^ 0x13572468u) * kTwoPi;
            flower.tiltRadians   = 0.12f + 0.18f * hash01(fSeed ^ 0x97531864u);
            flower.spectralPhase = flowerPhase;
            flower.moisture      = cell.moisture;
            flower.clearing      = cell.clearing;
            flower.seed          = fSeed;
            flower.variantId     = fSeed % 3u;
            flower.colonyId      = c;
            out.flowers.push_back(flower);

            // Register blossom head emitter in the ground bounce irradiance field
            const float stemHeight = 0.44f * flowerScale;
            const mgfx::math::vec3 blossomWorldPos =
                cell.position + mgfx::math::vec3(0.0f, stemHeight, 0.0f);
            const mgfx::math::vec3 spectralCol = evalFlowerSpectralColor(flowerPhase, 0.65f);

            out.bounceField.addEmitter(ForestFlowerLightEmitter{
                .position  = blossomWorldPos,
                .color     = spectralCol,
                .intensity = 0.92f * flowerScale,
                .radius    = 2.15f,
            });

            colonyPosAccum += blossomWorldPos;
            colonyColAccum += spectralCol;
            ++placedInColony;
        }

        if (placedInColony > 0u) {
            const float invCount = 1.0f / static_cast<float>(placedInColony);
            out.colonyLights.push_back(ForestColonyLight{
                .position    = colonyPosAccum * invCount + mgfx::math::vec3(0.0f, 0.12f, 0.0f),
                .color       = colonyColAccum * invCount,
                .radiance    = 1.45f,
                .rangeMeters = 3.25f,
            });
        }
    }

    // ── 4. Understory Arched Fern Rosettes ───────────────────────────────────
    // Clustered around mossy boulder bases, trail edges, and canopy transitions.
    out.ferns.reserve(cfg.maxFerns);
    const int fernCandidates = static_cast<int>(cfg.maxFerns) * 6;
    for (int i = 0; i < fernCandidates && out.ferns.size() < cfg.maxFerns; ++i) {
        const std::uint32_t fSeed = hashU32(cfg.seed + 7001u + static_cast<std::uint32_t>(i) * 6151u);
        const float u = hash01(fSeed);
        const float v = hash01(fSeed ^ 0x55aa55aau);
        const float x = (u * 2.0f - 1.0f) * 10.5f;
        const float z = -15.5f + v * 16.5f;

        const ForestWorldCell cell = field.sampleCell(x, z);
        if (cell.playClearanceMask < 0.55f) continue;
        if (cell.pathDistance < 0.85f) continue;

        const float fernAffinity =
            0.45f * cell.boulderProximity +
            0.35f * cell.moisture +
            0.25f * (1.0f - std::fabs(cell.clearing - 0.55f));
        if (fernAffinity < 0.36f) continue;
        if (!detail::passesMinDistanceXZ(out.ferns, x, z, cfg.minFernSpacing)) continue;
        if (!detail::passesMinDistanceXZ(out.boulders, x, z, 0.45f)) continue;

        const float scale = 0.72f + 0.55f * hash01(fSeed ^ 0x19283746u);
        ForestScatterInstance fern;
        fern.kind         = ForestSpeciesKind::Fern;
        fern.position     = cell.position;
        fern.groundNormal = cell.normal;
        fern.scale        = mgfx::math::vec3(scale);
        fern.rotationY    = hash01(fSeed ^ 0x6789abcdU) * kTwoPi;
        fern.tiltRadians  = 0.08f * hash01(fSeed ^ 0x33445566u);
        fern.moisture     = cell.moisture;
        fern.clearing     = cell.clearing;
        fern.seed         = fSeed;
        fern.variantId    = fSeed % 2u;
        out.ferns.push_back(fern);
    }

    // ── 5. Sunlit Meadow Grass & Trail-Verge Tufts ───────────────────────────
    out.grass.reserve(cfg.maxGrassClusters);
    const int grassCandidates = static_cast<int>(cfg.maxGrassClusters) * 4;
    for (int i = 0; i < grassCandidates && out.grass.size() < cfg.maxGrassClusters; ++i) {
        const std::uint32_t gSeed = hashU32(cfg.seed + 9007u + static_cast<std::uint32_t>(i) * 4999u);
        const float u = hash01(gSeed);
        const float v = hash01(gSeed ^ 0x76543210u);
        const float x = (u * 2.0f - 1.0f) * 9.2f;
        const float z = -14.5f + v * 15.8f;

        const ForestWorldCell cell = field.sampleCell(x, z);
        // Leave the central dirt footpath bare (pathMask < 0.34).
        if (cell.pathMask < 0.34f) continue;
        if (cell.clearing < 0.18f) continue;
        if (!detail::passesMinDistanceXZ(out.boulders, x, z, 0.42f)) continue;

        const float vergeBoost =
            std::exp(-std::pow((cell.pathDistance - 1.25f) / 1.4f, 2.0f));
        const float prob = cell.pathMask * (0.45f * cell.clearing + 0.55f * vergeBoost);
        if (prob < 0.24f) continue;

        const float scale = 0.75f + 0.55f * hash01(gSeed ^ 0x11992288u);
        ForestScatterInstance tuft;
        tuft.kind         = ForestSpeciesKind::Grass;
        tuft.position     = cell.position;
        tuft.groundNormal = cell.normal;
        tuft.scale        = mgfx::math::vec3(scale);
        tuft.rotationY    = hash01(gSeed ^ 0x88776655u) * kTwoPi;
        tuft.tiltRadians  = 0.06f * hash01(gSeed ^ 0x44332211u);
        tuft.moisture     = cell.moisture;
        tuft.clearing     = cell.clearing;
        tuft.seed         = gSeed;
        tuft.variantId    = gSeed % 3u;
        out.grass.push_back(tuft);
    }

    return out;
}

}  // namespace mdojo::forest
