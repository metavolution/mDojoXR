// Forest Lichtung 02 "Opus" — renderer-free verification of the procedural core
// plus CPU <-> OpenCL agreement of world fields and the petal integrator.
#include "ForestOpusEcology.h"
#include "ForestOpusFields.h"
#include "ForestOpusFlurry.h"
#include "ForestOpusFlurryProducer.h"
#include "ForestOpusGeometry.h"
#include "ForestOpusHerbGeometry.h"
#include "ForestOpusLod.h"
#include "ForestOpusPhenology.h"
#include "ForestOpusPollinators.h"
#include "ForestOpusRockApron.h"
#include "ForestOpusWind.h"
#include "ForestOpusBiome.h"
#include "ForestOpusNoise.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#if FOREST_OPUS_HAS_OPENCL
#include <CL/cl.h>
#endif

using namespace epi_sculpt::forest_opus;

namespace {

bool finite3(V3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

void testNoise() {
    float lo = 1e9f, hi = -1e9f;
    for (int i = 0; i < 20000; ++i) {
        const float x = static_cast<float>(i) * 0.137f - 300.0f, y = static_cast<float>(i % 211) * 0.71f;
        const float n = simplex2(x, y, 7u);
        lo = std::min(lo, n); hi = std::max(hi, n);
        assert(n == simplex2(x, y, 7u)); // deterministic
        // analytic gradient vs finite difference
        if (i % 97 == 0) {
            float dx, dy;
            simplex2Grad(x, y, 7u, dx, dy);
            const float e = 1e-3f;
            const float fdx = (simplex2(x + e, y, 7u) - simplex2(x - e, y, 7u)) / (2 * e);
            assert(std::fabs(fdx - dx) < 0.05f * (1.0f + std::fabs(dx)));
        }
    }
    assert(lo > -1.1f && hi < 1.1f && hi - lo > 1.0f);
    // Curl field is divergence-free.
    for (int i = 0; i < 50; ++i) {
        const V3 p{0.3f * i, 1.7f - 0.05f * i, -2.0f + 0.11f * i};
        const float e = 1e-3f;
        const float div = (curlNoise(p + V3{e, 0, 0}, 0.4f).x - curlNoise(p - V3{e, 0, 0}, 0.4f).x
                         + curlNoise(p + V3{0, e, 0}, 0.4f).y - curlNoise(p - V3{0, e, 0}, 0.4f).y
                         + curlNoise(p + V3{0, 0, e}, 0.4f).z - curlNoise(p - V3{0, 0, e}, 0.4f).z) / (2 * e);
        assert(std::fabs(div) < 2e-2f);
    }
    std::printf("[PASS] noise determinism/range/gradient/divergence-free curl\n");
}

void testFields(const FieldGrid& grid) {
    const FieldConfig& c = grid.config;
    for (float z = -40.0f; z <= 40.0f; z += 5.0f) {
        const FieldSample s = sampleField(pathCenterX(z, c), z, c);
        assert(s.path > 0.75f);
    }
    assert(sampleField(c.clearingCenterX, c.clearingCenterZ, c).clearing > 0.9f);
    assert(sampleField(-50.0f, -50.0f, c).clearing < 0.05f);
    for (int k = 0; k < 200; ++k) {
        const float x = -55.0f + 0.55f * k, z = 40.0f - 0.4f * k;
        const FieldSample a = sampleField(x, z, c), b = grid.sample(x, z);
        assert(std::isfinite(a.height) && finite3(a.normal) && a.normal.y > 0.0f);
        assert(std::fabs(a.height - b.height) < 0.25f);
    }
    std::printf("[PASS] fields: trail, clearing, grid agreement\n");
}

void testEcology(const FieldGrid& base, const BiomeSpec& biome) {
    std::printf("  biome %s\n", biome.name.c_str());
    FieldGrid g1 = base, g2 = base;
    const Ecosystem e1 = synthesizeEcosystem(g1, biome);
    const Ecosystem e2 = synthesizeEcosystem(g2, biome);
    assert(e1.instances.size() == e2.instances.size());
    for (std::size_t i = 0; i < e1.instances.size(); i += 101)
        assert(e1.instances[i].position.x == e2.instances[i].position.x && e1.instances[i].seed == e2.instances[i].seed);
    for (std::size_t l = 0; l < kLayerCount; ++l)
        std::printf("    %-14s %u\n", layerName(static_cast<Layer>(l)), e1.counts[l]);
    for (Layer l : {Layer::Boulder, Layer::GrassTuft, Layer::Herb, treeLayer(biome.edgeTree), treeLayer(biome.forestTree)})
        assert(e1.count(l) > 0);
    // Rocks stay sparse: a few readable outcrops, not a boulder field.
    assert(e1.count(Layer::Boulder) < 40);
    for (std::size_t s = 0; s < biome.species.size(); ++s) {
        std::printf("    species %-12s %u\n", biome.species[s].name.c_str(), e1.speciesCounts[s]);
        assert(e1.speciesCounts[s] > 0); // every species finds a niche somewhere
    }
    float shadedSum = 0.0f;
    int trees = 0;
    for (const PlantInstance& p : e1.instances) {
        assert(finite3(p.position) && p.scale.x > 0 && p.scale.y > 0 && p.scale.z > 0);
        const FieldSample f = base.sample(p.position.x, p.position.z);
        if (p.layer == Layer::Herb) assert(p.species < biome.species.size());
        if (p.layer == Layer::PineTree || p.layer == Layer::SpruceTree || p.layer == Layer::UmbrellaPine || p.layer == Layer::OliveTree) {
            assert(f.pathDistance > 1.4f); // trail stays clear
            shadedSum += base.sample(p.position.x, p.position.z).openness - g1.sample(p.position.x, p.position.z).openness;
            ++trees;
        }
        if (p.layer == Layer::Boulder) assert(f.pathDistance > 1.2f);
    }
    assert(trees > 0 && shadedSum / static_cast<float>(trees) > 0.0f); // canopy feedback lowered openness
    Ecosystem attached = e1;
    const TerrainSurface surface(g1);
    attachVegetationToSurface(attached, surface);
    std::size_t moved = 0;
    for (std::size_t i = 0; i < attached.instances.size(); ++i) {
        const auto& before = e1.instances[i];
        const auto& after = attached.instances[i];
        const bool vegetation = before.layer != Layer::Boulder && before.layer != Layer::Pebble;
        if (vegetation) {
            // Preserve the existing authored burial independently of the new
            // offset helper. Counts, habitat decisions and random draws stay fixed.
            const float burial = before.position.y - g1.height(before.position.x, before.position.z);
            assert(std::fabs(after.position.y - surface.sample(after.position.x, after.position.z).height - burial) < 1e-5f);
            if (after.position.y != before.position.y) ++moved;
        } else assert(after.position.y == before.position.y);
        auto restored = after;
        restored.position.y = before.position.y;
        // Compare members via the original copied record, avoiding padding bytes.
        assert(restored.position.x == before.position.x && restored.position.z == before.position.z);
        assert(restored.seed == before.seed && restored.species == before.species);
        assert(restored.scale.x == before.scale.x && restored.scale.y == before.scale.y && restored.scale.z == before.scale.z);
    }
    assert(moved > 0);
    const auto once = attached.instances;
    attachVegetationToSurface(attached, surface);
    attachVegetationToSurface(attached, TerrainSurface{});
    for (std::size_t i = 0; i < once.size(); ++i)
        assert(attached.instances[i].position.y == once[i].position.y);
    std::printf("[PASS] ecology: deterministic, all layers populated, trail exclusion, canopy feedback\n");
}

void checkMesh(const OpusMesh& m, const char* name, bool closedOutward) {
    assert(!m.vertices.empty() && m.indices.size() % 3 == 0);
    for (std::uint32_t i : m.indices) assert(i < m.vertices.size());
    V3 center{};
    for (const auto& v : m.vertices) { assert(finite3(v.p) && finite3(v.n)); center = center + v.p; }
    center = center * (1.0f / static_cast<float>(m.vertices.size()));
    std::size_t agree = 0, total = 0;
    for (std::size_t i = 0; i + 2 < m.indices.size(); i += 3) {
        const V3 a = m.vertices[m.indices[i]].p, b = m.vertices[m.indices[i + 1]].p, c = m.vertices[m.indices[i + 2]].p;
        const V3 g = cross(b - a, c - a);
        if (length(g) < 1e-10f) continue;
        ++total;
        const V3 vn = m.vertices[m.indices[i]].n + m.vertices[m.indices[i + 1]].n + m.vertices[m.indices[i + 2]].n;
        const bool ok = closedOutward ? dot(g, (a + b + c) * (1.0f / 3.0f) - center) > 0.0f : dot(g, vn) >= 0.0f;
        agree += ok ? 1 : 0;
    }
    const double ratio = total ? static_cast<double>(agree) / static_cast<double>(total) : 0.0;
    std::printf("    %-14s v=%zu t=%zu winding %.4f\n", name, m.vertices.size(), m.triangleCount(), ratio);
    assert(ratio > (closedOutward ? 0.97 : 0.999));
}

void testGeometry(const FieldGrid& grid) {
    const OpusMesh terrain = buildTerrainMesh(grid);
    checkMesh(terrain, "terrain", false);
    const std::size_t gridTris = static_cast<std::size_t>(grid.resolution - 1) * (grid.resolution - 1) * 2;
    assert(terrain.triangleCount() > gridTris); // includes 4-edge perimeter skirt
    for (std::size_t i = 0; i + 2 < gridTris * 3; i += 3 * 97) {
        const V3 a = terrain.vertices[terrain.indices[i]].p, b = terrain.vertices[terrain.indices[i + 1]].p,
                 c = terrain.vertices[terrain.indices[i + 2]].p;
        assert(cross(b - a, c - a).y > 0.0f); // terrain top faces point up
    }
    for (int v = 0; v < 4; ++v) checkMesh(buildBoulderMesh(0xB0u + v * 7919u, v), "boulder", true);
    checkMesh(buildPebbleMesh(3u), "pebble", true);
    checkMesh(buildPineTreeMesh(1u, 1), "pine", false);
    checkMesh(buildSpruceTreeMesh(2u, 0), "spruce", false);
    checkMesh(buildShrubMesh(3u, 0), "shrub", false);
    checkMesh(buildGrassTuftMesh(4u, 2), "grass", false);
    const FlowerMeshes lupine = buildLupineMeshes(5u, 0);
    checkMesh(lupine.stem, "lupine stem", false);
    checkMesh(lupine.bloom, "lupine bloom", false);
    const FlowerMeshes yellow = buildYellowFlowerMeshes(6u, 1);
    checkMesh(yellow.stem, "yellow stem", false);
    checkMesh(yellow.bloom, "yellow bloom", false);
    checkMesh(buildPetalMesh(), "petal", false);
    checkMesh(buildUmbrellaPineMesh(7u), "umbrella pine", false);
    checkMesh(buildOliveTreeMesh(8u), "olive", false);
    checkMesh(buildGrassCardMesh(9u), "grass card", false);
    checkMesh(buildBeeMesh(), "bee", false);
    checkMesh(buildButterflyMesh(), "butterfly", false);
    checkMesh(buildDragonflyMesh(), "dragonfly", false);
    const BiomeSpec lichtung = lichtungGraniteMeadow();
    FieldGrid ecoGrid = grid;
    const Ecosystem lichtungEco = synthesizeEcosystem(ecoGrid, lichtung);
    const OpusMesh puddles = buildPathPuddleMesh(ecoGrid, lichtung);
    if (!puddles.vertices.empty()) checkMesh(puddles, "path puddles", false);
    const OpusMesh sunShafts = buildSunShaftMesh(ecoGrid, lichtungEco, lichtung);
    assert(!sunShafts.vertices.empty());
    checkMesh(sunShafts, "sun shafts", false);
    float maxOpacity = 0.0f;
    for (const auto& v : sunShafts.vertices) {
        assert(std::isfinite(v.alpha) && v.alpha >= 0.0f && v.alpha <= 0.12f);
        if (v.uv.x == 0.0f || v.uv.x == 1.0f || v.uv.y == 0.0f || v.uv.y == 1.0f)
            assert(v.alpha == 0.0f); // no hard rectangle at either side or end
        maxOpacity = std::max(maxOpacity, v.alpha);
    }
    assert(maxOpacity > 0.0f);
    float alpineMaxY = -1e9f, duneMaxY = -1e9f, duneMinY = 1e9f;
    for (const BiomeSpec& b : {lichtungGraniteMeadow(), mediterraneanIslandMeadow(), alpinePasture(), heathland(), coastalDune()}) {
        const OpusMesh horizon = buildHorizonMesh(grid, b);
        checkMesh(horizon, (b.name + " horizon").c_str(), false);
        assert(horizon.boundsMax.x > grid.config.worldHalfExtent + 40.0f);
        if (b.name == "alpine-pasture") alpineMaxY = horizon.boundsMax.y;
        if (b.name == "coastal-dune") { duneMaxY = horizon.boundsMax.y; duneMinY = horizon.boundsMin.y; }
        for (std::size_t s = 0; s < b.species.size(); ++s) {
            const FlowerMeshes herb = buildHerbMeshes(b.species[s].morphology, 11u + static_cast<std::uint32_t>(s));
            checkMesh(herb.stem, b.species[s].name.c_str(), false);
            if (b.species[s].morphology.inflorescence != Inflorescence::None) checkMesh(herb.bloom, (b.species[s].name + " bloom").c_str(), false);
            if (b.species[s].morphology.inflorescence == Inflorescence::Panicle) {
                const auto reduced = buildHerbMeshes(b.species[s].morphology,
                    11u + static_cast<std::uint32_t>(s), SeedHeadDetail::Reduced);
                checkMesh(reduced.bloom, "reduced panicle", false);
                assert(reduced.bloom.triangleCount() * 5 == herb.bloom.triangleCount() * 2);
                assert(reduced.stem.indices == herb.stem.indices);
                assert(reduced.stem.vertices.size() == herb.stem.vertices.size());
                for (std::size_t i = 0; i < herb.stem.vertices.size(); ++i) {
                    const auto& a = herb.stem.vertices[i]; const auto& c = reduced.stem.vertices[i];
                    assert(length(a.p - c.p) == 0.0f && length(a.n - c.n) == 0.0f && length(a.c - c.c) == 0.0f);
                }
                assert(length(reduced.bloom.boundsMin - herb.bloom.boundsMin) < 1e-6f);
                assert(length(reduced.bloom.boundsMax - herb.bloom.boundsMax) < 1e-6f);
                // Each seed retains center/color; this also catches RNG drift
                // affecting later stems despite a different vertex count.
                assert(herb.bloom.vertices.size() / 12 == reduced.bloom.vertices.size() / 6);
                for (std::size_t seed = 0; seed < herb.bloom.vertices.size() / 12; ++seed) {
                    V3 fullCenter{}, reducedCenter{};
                    for (int v = 0; v < 12; ++v) fullCenter = fullCenter + herb.bloom.vertices[seed*12+v].p;
                    for (int v = 0; v < 6; ++v) {
                        reducedCenter = reducedCenter + reduced.bloom.vertices[seed*6+v].p;
                        assert(length(reduced.bloom.vertices[seed*6+v].c - herb.bloom.vertices[seed*12].c) == 0.0f);
                    }
                    assert(length(fullCenter*(1.0f/12.0f) - reducedCenter*(1.0f/6.0f)) < 1e-6f);
                }
            }
            const FlowerMeshes card = buildHerbImpostorMeshes(b.species[s].morphology, 31u + static_cast<std::uint32_t>(s));
            checkMesh(card.stem, (b.species[s].name + " far").c_str(), false);
            if (!card.bloom.vertices.empty()) checkMesh(card.bloom, (b.species[s].name + " far bloom").c_str(), false);
            assert(card.stem.triangleCount() < herb.stem.triangleCount());
        }
    }
    assert(alpineMaxY > duneMaxY + 8.0f); // alpine cirque peaks rise well above coastal dunes
    assert(duneMinY <= coastalDune().horizon.seaLevel + 0.25f); // coastal horizon drops to sea level
    std::printf("[PASS] geometry: finite, in-range, winding agrees with outward normals, horizon ring & impostor cards verified\n");
}

void testApronPhenologyLodWind(const FieldGrid& grid) {
    // 1. Rock apron around an outcrop: gravel near rim, soil outside, crevice between twins.
    const BiomeSpec b = lichtungGraniteMeadow();
    const std::vector<RockFootprint> rocks{{0.0f, 0.0f, 1.5f}, {3.2f, 0.0f, 1.5f}};
    const RockApronField apron = buildRockApronField(grid, rocks, b.apron, 42u);
    assert(!apron.empty());
    const ApronSample nearRim = apron.sample(-1.8f, 0.0f);
    const ApronSample joint = apron.sample(1.6f, 0.0f);
    const ApronSample farAway = apron.sample(30.0f, 30.0f);
    assert(nearRim.gravel > 0.2f && nearRim.soil > 0.1f);
    assert(joint.crevice > 0.3f);
    assert(farAway.gravel == 0.0f && farAway.soil == 0.0f && farAway.crevice == 0.0f);
    const OpusMesh apronTerrain = buildTerrainMesh(grid, b.ground, &apron, b.apron);
    checkMesh(apronTerrain, "apron terrain", false);

    // 2. Phenology: lupine peaks early (0.34), ragwort mid (0.52), heather late (0.70); matrix grass cures to straw.
    const PhenologySpec& lupineP = b.species[0].phenology;
    const PhenologySpec& ragwortP = b.species[1].phenology;
    const BiomeSpec heath = heathland();
    const PhenologySpec& heatherP = heath.species[0].phenology;
    assert(bloomCurve(lupineP, 0.34f) > 0.8f && bloomCurve(lupineP, 0.80f) < 0.05f);
    assert(bloomCurve(ragwortP, 0.52f) > 0.8f && bloomCurve(ragwortP, 0.15f) < 0.05f);
    assert(bloomCurve(heatherP, 0.70f) > 0.8f && bloomCurve(heatherP, 0.25f) < 0.05f);
    const V3 springG = matrixGrassSeasonTint(b.season, 0.10f, 1u, 0.8f);
    const V3 autumnG = matrixGrassSeasonTint(b.season, 0.95f, 1u, 0.8f);
    assert(autumnG.x > springG.x && autumnG.z < springG.z); // warmer straw

    // 3. LOD hysteresis & thinning.
    LodConfig lc;
    assert(useFullSeedHeads(2.0f, false, lc));
    assert(!useFullSeedHeads(12.0f, true, lc));
    assert(useFullSeedHeads(8.0f, true, lc) && !useFullSeedHeads(8.0f, false, lc));
    auto reference = lc; reference.simplifySeedHeads = false;
    assert(useFullSeedHeads(50.0f, false, reference));
    reference = lc; reference.enabled = false;
    assert(useFullSeedHeads(50.0f, false, reference));
    assert(classifyLod(10.0f, false, 1u, lc).near);
    assert(!classifyLod(40.0f, true, 1u, lc).near);
    assert(classifyLod(lc.nearRadius, true, 1u, lc).near);
    assert(!classifyLod(lc.nearRadius, false, 1u, lc).near);
    int keptNearFar = 0, keptHorizon = 0;
    for (std::uint32_t i = 0; i < 1000; ++i) {
        if (classifyLod(30.0f, false, i, lc).keep) ++keptNearFar;
        if (classifyLod(90.0f, false, i, lc).keep) ++keptHorizon;
    }
    assert(keptNearFar > 900 && keptHorizon > 100 && keptHorizon < 400);

    // 4. Wind gust waves: bounded in [0,1] and travel downwind.
    const V3 wind{1.5f, 0.0f, 0.0f};
    float gmin = 1e9f, gmax = -1e9f;
    for (int i = 0; i < 200; ++i) {
        const float g = gustAt(0.7f * i, 0.3f * i, 1.2f, wind);
        gmin = std::min(gmin, g); gmax = std::max(gmax, g);
        assert(finite3(windSwayOffset({0.7f * i, 0.0f, 0.3f * i}, 0.6f, 1.2f, wind, true)));
    }
    assert(gmin >= 0.0f && gmax <= 1.0f && gmax - gmin > 0.5f);
    std::printf("[PASS] rock apron, phenology seasons, LOD hysteresis/thinning, wind gust waves\n");
}

void testFlurry(const HeightRaster& raster) {
    FlurryConfig cfg;
    const FlurryParamsGpu P = packFlurryParams(cfg, raster);
    std::vector<PetalState> petals = initializePetals(2000, cfg, raster);
    float t = 0.0f;
    for (int s = 0; s < 900; ++s, t += 1.0f / 60.0f) stepPetalsCpu(petals, 1.0f / 60.0f, t, P, raster);
    int airborne = 0;
    for (const PetalState& p : petals) {
        for (int k = 0; k < 4; ++k) assert(std::isfinite(p.position[k]) && std::isfinite(p.velocity[k]) && std::isfinite(p.color[k]));
        assert(p.position[3] >= 0.0f && p.position[3] <= 1.0f);
        const float ground = raster.sample(p.position[0], p.position[2]);
        assert(p.position[1] >= ground - 1e-3f);
        if (p.position[1] > ground + 0.5f) ++airborne;
        for (int k = 0; k < 3; ++k) assert(p.color[k] >= 0.0f && p.color[k] <= 1.0f);
    }
    assert(airborne > 200);
    // Rooted flower glow stays bounded and varies over time.
    const SpeciesSpec lupine = lichtungGraniteMeadow().species[0];
    PlantInstance f;
    f.layer = Layer::Herb;
    f.species = 0;
    f.glowPhase = 1.0f;
    float emin = 1e9f, emax = -1e9f;
    for (int s = 0; s < 400; ++s) {
        const GlowSample g = evaluateFlowerGlow(f, lupine, 0.1f * s);
        emin = std::min(emin, g.emission); emax = std::max(emax, g.emission);
    }
    assert(emin >= 0.0f && emax <= lupine.glowMax + 1e-5f && emax - emin > 0.2f * lupine.glowMax);
    GlowConfig disabledGlow;
    disabledGlow.intensity = 0.0f;
    for (float time : {0.0f, 1.0f, 17.0f}) {
        const auto off = evaluateFlowerGlow(f, lupine, time, disabledGlow);
        const auto on = evaluateFlowerGlow(f, lupine, time);
        assert(off.emission == 0.0f && on.emission > 0.0f);
        assert(off.tint.x == on.tint.x && off.tint.y == on.tint.y && off.tint.z == on.tint.z);
    }
    std::printf("[PASS] flurry: finite, bounded ages/colours, ground contact; glow bounded and animated\n");
}

void testFlurryProducer(const HeightRaster& raster) {
    FlurryConfig cfg;
    ForestOpusFlurryProducer cpuProd, autoProd;
    assert(cpuProd.reset(1024, cfg, raster, FlurryBackendRequest::CpuReferenceOnly));
    assert(autoProd.reset(1024, cfg, raster, FlurryBackendRequest::Auto));
    assert(cpuProd.activeBackend() == FlurryBackend::CpuReference);
    assert(cpuProd.delivered().generation == 1 && cpuProd.delivered().petals.size() == 1024);

    const float dt = 1.0f / 60.0f;
    for (int step = 0; step < 20; ++step) {
        for (auto* producer : {&cpuProd, &autoProd}) {
            const auto before = producer->delivered();
            const std::vector<PetalState> snapshot(before.petals.begin(), before.petals.end());
            for (const auto bad : {producer->step(0.0f, before.simulationTime),
                                   producer->step(-dt, before.simulationTime),
                                   producer->step(dt, std::numeric_limits<double>::quiet_NaN())}) {
                const auto after = producer->delivered();
                assert(!bad.accepted && after.generation == before.generation);
                assert(after.resetEpoch == before.resetEpoch && after.simulationTime == before.simulationTime);
                assert(std::memcmp(snapshot.data(), after.petals.data(), snapshot.size() * sizeof(PetalState)) == 0);
            }
            const auto accepted = producer->step(dt, before.simulationTime);
            assert(accepted.accepted && accepted.generation == before.generation + 1);
            assert(producer->delivered().simulationTime == before.simulationTime + dt);
        }
    }
    assert(cpuProd.delivered().generation == 21 && autoProd.delivered().generation == 21);
    float maxDiff = 0.0f;
    for (std::size_t i = 0; i < 1024; ++i)
        for (int k = 0; k < 3; ++k)
            maxDiff = std::max(maxDiff, std::fabs(cpuProd.delivered().petals[i].position[k] - autoProd.delivered().petals[i].position[k]));
    assert(maxDiff < 1e-2f);
    // Failed replacement must preserve the complete active publication.
    const auto beforeReset = cpuProd.delivered();
    const std::vector<PetalState> snapshot(beforeReset.petals.begin(), beforeReset.petals.end());
    // Invalid contact replacement must not consume an epoch or mutate state.
    for (int fault = 0; fault < 3; ++fault) {
        auto badRaster = raster;
        if (fault == 0) badRaster.heights.pop_back();
        if (fault == 1) badRaster.heights[0] = std::numeric_limits<float>::quiet_NaN();
        if (fault == 2) badRaster.halfExtent = 0.0f;
        assert(!cpuProd.reset(64, cfg, badRaster, FlurryBackendRequest::CpuReferenceOnly));
        assert(cpuProd.delivered().resetEpoch == beforeReset.resetEpoch);
        assert(cpuProd.delivered().generation == beforeReset.generation);
        assert(std::memcmp(snapshot.data(), cpuProd.delivered().petals.data(), snapshot.size()*sizeof(PetalState)) == 0);
    }
    FlurryProducerConfig invalid;
    invalid.petalCount = 64;
    invalid.backend = FlurryBackendRequest::OpenClOnly;
    invalid.kernelPath.clear(); // deterministic rejection even on machines with an OpenCL GPU
    assert(!cpuProd.configure(invalid, raster));
    const auto afterReset = cpuProd.delivered();
    assert(afterReset.resetEpoch == beforeReset.resetEpoch && afterReset.generation == beforeReset.generation);
    assert(afterReset.simulationTime == beforeReset.simulationTime && afterReset.backend == beforeReset.backend);
    assert(afterReset.petals.size() == snapshot.size());
    assert(std::memcmp(snapshot.data(), afterReset.petals.data(), snapshot.size() * sizeof(PetalState)) == 0);
    assert(cpuProd.step(dt, afterReset.simulationTime).accepted);
    assert(cpuProd.reset(0, cfg, raster, FlurryBackendRequest::CpuReferenceOnly));
    assert(cpuProd.delivered().resetEpoch == beforeReset.resetEpoch + 1);
    assert(cpuProd.delivered().generation == 0 && cpuProd.delivered().simulationTime == 0.0);
    assert(cpuProd.delivered().petals.empty() && !cpuProd.step(dt, 0.0).accepted);
    assert(cpuProd.reset(32, cfg, raster, FlurryBackendRequest::CpuReferenceOnly));
    assert(cpuProd.delivered().generation == 1 && cpuProd.delivered().simulationTime == 0.0);
    assert(cpuProd.step(dt, cpuProd.delivered().simulationTime).accepted);
    std::printf("[PASS] flurry producer: transactional generation, rejected steps/reset preserve publication, reset recovery, CPU/%s parity (max |dP| %.2e)\n",
                flurryBackendName(autoProd.activeBackend()), maxDiff);
}

void testWave4PollinatorsFootpathDappledLight(const FieldGrid& grid) {
    // 1. Footpath micro-erosion: wheel/boot ruts inside path, shoulder gravel along edges, puddles in moist low-slope basins.
    const FieldConfig& fc = grid.config;
    float maxRut = 0.0f, maxShoulder = 0.0f, maxRoot = 0.0f, minDeltaH = 0.0f;
    for (float z = -45.0f; z <= 45.0f; z += 1.5f) {
        const float cx = pathCenterX(z, fc);
        for (float dx = -2.6f; dx <= 2.6f; dx += 0.15f) {
            const float x = cx + dx;
            const FieldSample fs = grid.sample(x, z);
            const FootpathMicroSample m = sampleFootpathMicro(x, z, fs, fc);
            assert(m.rutMask >= 0.0f && m.rutMask <= 1.0f);
            assert(m.shoulderMask >= 0.0f && m.shoulderMask <= 1.0f);
            assert(m.puddleMask >= 0.0f && m.puddleMask <= 1.0f);
            assert(std::isfinite(m.deltaHeight));
            maxRut = std::max(maxRut, m.rutMask);
            maxShoulder = std::max(maxShoulder, m.shoulderMask);
            maxRoot = std::max(maxRoot, m.rootRib);
            minDeltaH = std::min(minDeltaH, m.deltaHeight);
        }
    }
    assert(maxRut > 0.5f && maxShoulder > 0.5f && maxRoot > 0.1f && minDeltaH < -0.02f);

    // 2. Canopy dappled-light gobo projection: full sun in clearing, moving sun-flecks under partial canopy.
    const BiomeSpec b = lichtungGraniteMeadow();
    const DappledLightSample openSun = evaluateCanopyDappledLight(
        0.0f, 0.0f, 0.98f, 1.0f, b.light.sunDirection, b.light.sunColor, b.light.windDirection, b.light.windSpeed, fc.seed);
    assert(openSun.transmittance > 0.9f);
    float dMin = 1e9f, dMax = -1e9f;
    for (int i = 0; i < 60; ++i) {
        const DappledLightSample d = evaluateCanopyDappledLight(
            18.0f + 0.35f * i, -14.0f + 0.25f * i, 0.35f, 0.4f * i,
            b.light.sunDirection, b.light.sunColor, b.light.windDirection, b.light.windSpeed, fc.seed);
        assert(d.transmittance >= 0.15f && d.transmittance <= 1.25f && finite3(d.tint));
        dMin = std::min(dMin, d.transmittance);
        dMax = std::max(dMax, d.transmittance);
    }
    assert(dMax - dMin > 0.18f);

    // 3. Pollinator guilds coupled to phenology, flower glow, and wind-gust lee-sheltering.
    FieldGrid ecoGrid = grid;
    Ecosystem eco = synthesizeEcosystem(ecoGrid, b);
    const TerrainSurface surface(ecoGrid);
    attachVegetationToSurface(eco, surface);
    PollinatorConfig pcfg;
    pcfg.defaultCount = 96;
    const auto attractors = buildPollinatorAttractors(ecoGrid, surface, eco, b, b.season.phase, 1.0f);
    assert(!attractors.empty());
    auto flock = initializePollinators(pcfg.defaultCount, ecoGrid, surface, eco, b, b.season.phase, pcfg);
    assert(flock.size() == pcfg.defaultCount);
    std::uint32_t guildCounts[3] = {0, 0, 0};
    for (const PollinatorState& p : flock) {
        assert(static_cast<std::uint8_t>(p.guild) < 3u);
        ++guildCounts[static_cast<std::uint8_t>(p.guild)];
        assert(finite3(p.position) && finite3(p.velocity) && finite3(p.color));
        assert(p.position.y >= surface.sample(p.position.x, p.position.z).height + 0.24f - 1e-5f);
        assert(p.position.y <= surface.sample(p.position.x, p.position.z).height + 4.5f + 1e-5f);
        assert(p.target.y >= surface.sample(p.target.x, p.target.z).height + 0.24f - 1e-5f);
    }
    assert(guildCounts[0] > 0 && guildCounts[1] > 0 && guildCounts[2] > 0);

    // Step under calm breeze vs strong gale (checks finite kinematics + lee-sheltering behind boulders).
    BiomeSpec calm = b;
    calm.light.windGusts = false;
    for (int s = 0; s < 30; ++s) {
        stepPollinatorsCpu(flock, 1.0f / 60.0f, 0.2f * s, ecoGrid, surface, eco, calm, attractors, pcfg);
    }
    int shelteredInGale = 0;
    BiomeSpec gale = b;
    gale.light.windSpeed = 3.5f;
    for (int s = 0; s < 30; ++s) {
        stepPollinatorsCpu(flock, 1.0f / 60.0f, 10.0f + 0.15f * s, ecoGrid, surface, eco, gale, attractors, pcfg);
        for (const PollinatorState& p : flock) {
            assert(finite3(p.position) && finite3(p.velocity));
            if (p.sheltered) ++shelteredInGale;
        }
    }
    assert(shelteredInGale > 0);
    for (const auto& a : attractors)
        if (a.wetWaypoint)
            assert(std::fabs(a.position.y - surface.sample(a.position.x, a.position.z).height - 0.32f) < 1e-5f);

    // Nonplanar two-triangle fixture: bilinear base contact would be wrong by
    // metres. Analytic height is zero below the diagonal and 2/3*(x+z) above.
    FieldGrid slope;
    slope.resolution = 2;
    slope.config.worldHalfExtent = 60.0f;
    slope.cellSize = 120.0f;
    slope.cells.resize(4);
    for (auto& f : slope.cells) f.pathDistance = 100.0f;
    slope.cells[3].height = 80.0f;
    const TerrainSurface contact(slope);
    Ecosystem emptyEco;
    auto height = [](V3 p) { return std::max(0.0f, (p.x + p.z) * (2.0f / 3.0f)); };
    auto spawned = initializePollinators(96, slope, contact, emptyEco, calm, 0.4f, pcfg);
    const auto repeated = initializePollinators(96, slope, contact, emptyEco, calm, 0.4f, pcfg);
    for (std::size_t i = 0; i < spawned.size(); ++i) {
        const auto& p = spawned[i];
        assert(p.position.y >= height(p.position) + 0.24f - 1e-5f);
        assert(p.target.y >= height(p.target) + 0.45f - 1e-5f);
        assert(p.position.y == repeated[i].position.y && p.target.y == repeated[i].target.y);
    }
    float maxFloorError = 0.0f;
    for (bool sheltered : {false, true}) {
        PollinatorConfig forced = pcfg;
        forced.gustShelterThreshold = sheltered ? -1.0f : 2.0f;
        for (auto& p : spawned) {
            p.position = {20.0f, -10.0f, 20.0f};
            p.velocity = {0.0f, -1.0f, 0.0f};
            p.target = p.position;
            p.dwellTimer = 0.0f;
        }
        stepPollinatorsCpu(spawned, 1.0f/60.0f, 0.0f, slope, contact, emptyEco, calm, {}, forced);
        for (const auto& p : spawned) {
            assert(p.sheltered == sheltered);
            const float floorError = std::fabs(p.position.y - height(p.position) - (sheltered ? 0.10f : 0.24f));
            maxFloorError = std::max(maxFloorError, floorError);
            // 80 m fixture: allow float coordinate normalization roundoff.
            assert(floorError < 3e-5f);
            assert(p.velocity.y >= 0.0f);
            if (sheltered) assert(std::fabs(p.target.y - height(p.target) - 0.14f) < 3e-5f);
        }
    }
    std::printf("[PASS] pollinator forced floor max error %.9g m\n", maxFloorError);
    // Lee shelter uses terrain at the displaced target, not the rock centre.
    RockFootprint rock{};
    rock.x = 20.0f; rock.z = 20.0f; rock.radius = 2.0f;
    emptyEco.rocks.push_back(rock);
    PollinatorConfig forced = pcfg;
    forced.gustShelterThreshold = -1.0f;
    stepPollinatorsCpu(spawned, 1.0f/60.0f, 0.0f, slope, contact, emptyEco, calm, {}, forced);
    for (const auto& p : spawned)
        assert(std::fabs(p.target.y - height(p.target) - 0.22f) < 3e-5f);
    const auto beforeEmpty = spawned;
    stepPollinatorsCpu(spawned, 1.0f/60.0f, 0.0f, slope, TerrainSurface{}, emptyEco, calm, {}, forced);
    for (std::size_t i = 0; i < spawned.size(); ++i)
        assert(spawned[i].position.y == beforeEmpty[i].position.y);
    assert(initializePollinators(96, slope, TerrainSurface{}, emptyEco, calm, 0.4f).empty());

    std::printf("[PASS] Wave 4: footpath ruts/shoulders/puddles, canopy dappled-light gobo, and pollinator guilds + lee-sheltering\n");
}

#if FOREST_OPUS_HAS_OPENCL
void testOpenCl(const FieldConfig& fieldCfg, const HeightRaster& raster) {
    cl_platform_id platform = nullptr;
    cl_uint np = 0;
    if (clGetPlatformIDs(1, &platform, &np) != CL_SUCCESS || np == 0) { std::printf("[SKIP] no OpenCL platform\n"); return; }
    cl_device_id device = nullptr;
    cl_uint nd = 0;
    if (clGetDeviceIDs(platform, CL_DEVICE_TYPE_DEFAULT, 1, &device, &nd) != CL_SUCCESS || nd == 0) { std::printf("[SKIP] no OpenCL device\n"); return; }
    cl_int err = CL_SUCCESS;
    cl_context ctx = clCreateContext(nullptr, 1, &device, nullptr, nullptr, &err);
    assert(err == CL_SUCCESS);
    cl_command_queue q = clCreateCommandQueue(ctx, device, 0, &err);
    assert(err == CL_SUCCESS);
    std::ifstream in(std::string(FOREST_OPUS_RESOURCE_ROOT) + "/3dEpiSculpTMorph/kernels/ForestOpus.cl");
    assert(in.good());
    std::ostringstream ss;
    ss << in.rdbuf();
    // Test-only probe calls the production sampler, including its actual device math.
    ss << R"CLC(
__kernel void probe_contact(__global const float* h, uint res, float extent,
                            __global const float2* points, __global float* results) {
    const uint id = get_global_id(0);
    results[id] = fo_raster(h, res, extent, points[id].x, points[id].y);
}
)CLC";
    const std::string src = ss.str();
    const char* ptr = src.c_str();
    const std::size_t len = src.size();
    cl_program prog = clCreateProgramWithSource(ctx, 1, &ptr, &len, &err);
    assert(err == CL_SUCCESS);
    err = clBuildProgram(prog, 1, &device, "-cl-std=CL1.2", nullptr, nullptr);
    if (err != CL_SUCCESS) {
        char log[16384] = {};
        clGetProgramBuildInfo(prog, device, CL_PROGRAM_BUILD_LOG, sizeof(log) - 1, log, nullptr);
        std::printf("%s\n", log);
        assert(false);
    }

    // World fields.
    FieldConfig c = fieldCfg;
    c.gridResolution = 97;
    const FieldParamsGpu fp = packFieldParams(c);
    const std::size_t cells = static_cast<std::size_t>(fp.resolution) * fp.resolution;
    cl_mem dCells = clCreateBuffer(ctx, CL_MEM_WRITE_ONLY, sizeof(WorldCellGpu) * cells, nullptr, &err);
    cl_kernel kWorld = clCreateKernel(prog, "generate_world_cells", &err);
    assert(err == CL_SUCCESS);
    clSetKernelArg(kWorld, 0, sizeof(cl_mem), &dCells);
    clSetKernelArg(kWorld, 1, sizeof(FieldParamsGpu), &fp);
    std::size_t global = cells;
    err = clEnqueueNDRangeKernel(q, kWorld, 1, nullptr, &global, nullptr, 0, nullptr, nullptr);
    assert(err == CL_SUCCESS);
    std::vector<WorldCellGpu> gpu(cells);
    clEnqueueReadBuffer(q, dCells, CL_TRUE, 0, sizeof(WorldCellGpu) * cells, gpu.data(), 0, nullptr, nullptr);
    float maxH = 0.0f, maxOther = 0.0f;
    for (std::uint32_t j = 0; j < fp.resolution; ++j)
        for (std::uint32_t i = 0; i < fp.resolution; ++i) {
            const FieldSample s = sampleField(-fp.halfExtent + fp.cellSize * i, -fp.halfExtent + fp.cellSize * j, c);
            const WorldCellGpu& w = gpu[j * fp.resolution + i];
            maxH = std::max(maxH, std::fabs(s.height - w.height));
            maxOther = std::max({maxOther, std::fabs(s.clearing - w.clearing), std::fabs(s.path - w.path),
                                 std::fabs(s.moisture - w.moisture), std::fabs(s.openness - w.openness),
                                 std::fabs(s.slope - w.slope)});
        }
    std::printf("    world cells: max |dH| %.2e, max |d field| %.2e\n", maxH, maxOther);
    assert(maxH < 5e-3f && maxOther < 5e-3f);

    // Petals: short horizon (the flow is chaotic, so compare early trajectories).
    FlurryConfig fc;
    const FlurryParamsGpu P = packFlurryParams(fc, raster);
    std::vector<PetalState> cpu = initializePetals(4096, fc, raster);
    // Force a subset through collision, not only airborne sampling/respawn.
    for (std::size_t i = 0; i < 64; ++i)
        cpu[i].position[1] = raster.sample(cpu[i].position[0], cpu[i].position[2]) - 0.5f;
    std::vector<PetalState> dev = cpu;
    cl_mem dPetals = clCreateBuffer(ctx, CL_MEM_READ_WRITE | CL_MEM_COPY_HOST_PTR, sizeof(PetalState) * dev.size(), dev.data(), &err);
    cl_mem dHeights = clCreateBuffer(ctx, CL_MEM_READ_ONLY | CL_MEM_COPY_HOST_PTR, sizeof(float) * raster.heights.size(),
                                     const_cast<float*>(raster.heights.data()), &err);
    // Probe both sides of cell diagonals, edges, corners and clamped outside.
    std::vector<float> points;
    const float cellWidth = 2.0f * raster.halfExtent / (raster.resolution-1);
    for (std::uint32_t j = 0; j + 1 < raster.resolution; j += 7)
        for (std::uint32_t i = 0; i + 1 < raster.resolution; i += 7)
            for (float offset : {0.2f, 0.8f}) {
                points.push_back(-raster.halfExtent + (i+offset)*cellWidth);
                points.push_back(-raster.halfExtent + (j+offset)*cellWidth);
            }
    for (float x : {-raster.halfExtent*2, -raster.halfExtent, raster.halfExtent, raster.halfExtent*2})
        for (float z : {-raster.halfExtent, raster.halfExtent}) {
            points.push_back(x); points.push_back(z);
        }
    std::vector<float> sampled(points.size()/2);
    cl_mem dPoints = clCreateBuffer(ctx, CL_MEM_READ_ONLY | CL_MEM_COPY_HOST_PTR,
                                    sizeof(float)*points.size(), points.data(), &err);
    assert(err == CL_SUCCESS);
    cl_mem dSamples = clCreateBuffer(ctx, CL_MEM_WRITE_ONLY, sizeof(float)*sampled.size(), nullptr, &err);
    assert(err == CL_SUCCESS);
    cl_kernel probe = clCreateKernel(prog, "probe_contact", &err);
    assert(err == CL_SUCCESS);
    const cl_uint resolution = raster.resolution;
    assert(clSetKernelArg(probe,0,sizeof(cl_mem),&dHeights) == CL_SUCCESS);
    assert(clSetKernelArg(probe,1,sizeof(resolution),&resolution) == CL_SUCCESS);
    assert(clSetKernelArg(probe,2,sizeof(float),&raster.halfExtent) == CL_SUCCESS);
    assert(clSetKernelArg(probe,3,sizeof(cl_mem),&dPoints) == CL_SUCCESS);
    assert(clSetKernelArg(probe,4,sizeof(cl_mem),&dSamples) == CL_SUCCESS);
    const std::size_t sampleCount = sampled.size();
    assert(clEnqueueNDRangeKernel(q,probe,1,nullptr,&sampleCount,nullptr,0,nullptr,nullptr) == CL_SUCCESS);
    assert(clEnqueueReadBuffer(q,dSamples,CL_TRUE,0,sizeof(float)*sampled.size(),sampled.data(),0,nullptr,nullptr) == CL_SUCCESS);
    float contactError = 0.0f;
    for (std::size_t i = 0; i < sampled.size(); ++i) {
        assert(std::isfinite(sampled[i]));
        contactError = std::max(contactError, std::fabs(sampled[i]-raster.sample(points[2*i],points[2*i+1])));
    }
    std::printf("    GPU contact probe: %zu positions, max error %.2e m\n",sampled.size(),contactError);
    // Metre-scale float interpolation: tolerate 20 micrometres on this fixture,
    // below millimetre-scale scene detail; CPU/device division need not be bit-identical.
    assert(contactError < 2e-5f);
    clReleaseKernel(probe); clReleaseMemObject(dPoints); clReleaseMemObject(dSamples);
    cl_kernel kPetals = clCreateKernel(prog, "update_petals", &err);
    assert(err == CL_SUCCESS);
    const cl_uint n = static_cast<cl_uint>(dev.size());
    const float dt = 1.0f / 60.0f;
    float t = 0.0f;
    for (int s = 0; s < 30; ++s, t += dt) {
        clSetKernelArg(kPetals, 0, sizeof(cl_mem), &dPetals);
        clSetKernelArg(kPetals, 1, sizeof(cl_mem), &dHeights);
        clSetKernelArg(kPetals, 2, sizeof(FlurryParamsGpu), &P);
        clSetKernelArg(kPetals, 3, sizeof(float), &dt);
        clSetKernelArg(kPetals, 4, sizeof(float), &t);
        clSetKernelArg(kPetals, 5, sizeof(cl_uint), &n);
        std::size_t gsz = n;
        err = clEnqueueNDRangeKernel(q, kPetals, 1, nullptr, &gsz, nullptr, 0, nullptr, nullptr);
        assert(err == CL_SUCCESS);
        stepPetalsCpu(cpu, dt, t, P, raster);
    }
    clEnqueueReadBuffer(q, dPetals, CL_TRUE, 0, sizeof(PetalState) * dev.size(), dev.data(), 0, nullptr, nullptr);
    float maxP = 0.0f, maxC = 0.0f;
    for (std::size_t i = 0; i < dev.size(); ++i)
        for (int k = 0; k < 3; ++k) {
            maxP = std::max(maxP, std::fabs(cpu[i].position[k] - dev[i].position[k]));
            maxC = std::max(maxC, std::fabs(cpu[i].color[k] - dev[i].color[k]));
        }
    std::printf("    petals after 30 steps: max |dP| %.2e m, max |dC| %.2e\n", maxP, maxC);
    assert(maxP < 1e-2f && maxC < 1e-2f);

    clReleaseKernel(kPetals); clReleaseKernel(kWorld);
    clReleaseMemObject(dPetals); clReleaseMemObject(dHeights); clReleaseMemObject(dCells);
    clReleaseProgram(prog); clReleaseCommandQueue(q); clReleaseContext(ctx);
    std::printf("[PASS] OpenCL world fields + petal flurry agree with CPU reference\n");
}
#endif

void testFinalSurface() {
    FieldGrid g;
    g.resolution = 2;
    g.config.worldHalfExtent = 1.0f;
    g.cellSize = 2.0f;
    g.cells.resize(4);
    // No micro-relief: a non-planar cell distinguishes triangles from bilinear.
    const float heights[] = {0.0f, 1.0f, 2.0f, 6.0f};
    for (int i = 0; i < 4; ++i) {
        g.cells[i].height = heights[i];
        g.cells[i].pathDistance = 100.0f;
    }
    const TerrainSurface surface(g);
    assert(!surface.empty());
    // Analytical triangle fixture: every vegetation layer keeps its authored
    // burial, while rock layers remain exactly at their supplied heights.
    Ecosystem attachments;
    for (std::size_t l = 0; l < kLayerCount; ++l) {
        PlantInstance p;
        p.layer = static_cast<Layer>(l);
        p.position = {-0.5f, -9.0f, -0.5f};
        attachments.instances.push_back(p);
    }
    attachVegetationToSurface(attachments, surface);
    const float expected[] = {0.65f,0.65f,0.65f,0.65f,-9.0f,0.70f,0.72f,0.73f,-9.0f};
    static_assert(sizeof(expected)/sizeof(float) == kLayerCount);
    for (std::size_t l = 0; l < kLayerCount; ++l)
        assert(std::fabs(attachments.instances[l].position.y - expected[l]) < 1e-6f);
    const auto contactRaster = makeHeightRaster(surface);
    assert(contactRaster.valid() && contactRaster.resolution == 2);
    assert(contactRaster.sample(-0.5f,-0.5f) == 0.75f);
    assert(contactRaster.sample(0.5f,0.5f) == 3.75f);
    assert(contactRaster.sample(1,1) == 6.0f);
    assert(contactRaster.sample(10,10) == 6.0f);
    assert(!makeHeightRaster(TerrainSurface{}).valid());
    assert(std::fabs(surface.sample(-0.5f, -0.5f).height - 0.75f) < 1e-6f);
    assert(std::fabs(surface.sample(0.5f, 0.5f).height - 3.75f) < 1e-6f);
    assert(surface.sample(1.0f, 1.0f).height == 6.0f);
    assert(surface.sample(10.0f, 10.0f).height == 6.0f);
    assert(surface.sample(-10.0f, -10.0f).height == 0.0f);
    assert(surface.sample(std::numeric_limits<float>::quiet_NaN(), 0.0f).height == 0.0f);
    const auto terrain = buildTerrainMesh(g, surface);
    for (std::size_t t = 0; t < 6; t += 3) {
        const auto& a = terrain.vertices[terrain.indices[t]];
        const auto& b = terrain.vertices[terrain.indices[t+1]];
        const auto& c = terrain.vertices[terrain.indices[t+2]];
        const V3 p = a.p * 0.2f + b.p * 0.3f + c.p * 0.5f;
        const auto contact = surface.sample(p.x, p.z);
        assert(std::fabs(contact.height - p.y) < 1e-6f);
        assert(dot(contact.normal, normalize(cross(b.p-a.p, c.p-a.p))) > 0.99999f);
    }
    for (int i = 0; i < 4; ++i) {
        const auto& v = terrain.vertices[i];
        assert(v.p.y == heights[i]);
        assert(dot(v.n, surface.vertex(i).normal) > 0.99999f);
        assert(std::fabs(dot(v.n,v.n)-1.0f) < 1e-5f);
    }
    // Real displaced surface: rendered top and sampled contact agree inside
    // every triangle, independently of micro-relief and shading normals.
    FieldConfig cfg;
    cfg.worldHalfExtent = 4.0f;
    cfg.gridResolution = 17;
    const auto field = generateFieldGrid(cfg);
    const TerrainSurface displaced(field);
    const auto mesh = buildTerrainMesh(field, displaced);
    const auto finalRaster = makeHeightRaster(displaced);
    assert(finalRaster.valid() && finalRaster.resolution == field.resolution);
    float maxError = 0.0f;
    for (std::size_t t = 0; t < 6U * 16U * 16U; t += 3) {
        const V3 a = mesh.vertices[mesh.indices[t]].p;
        const V3 b = mesh.vertices[mesh.indices[t+1]].p;
        const V3 c = mesh.vertices[mesh.indices[t+2]].p;
        const V3 p = a*0.2f + b*0.3f + c*0.5f;
        maxError = std::max({maxError, std::fabs(displaced.sample(p.x,p.z).height-p.y),
                             std::fabs(finalRaster.sample(p.x,p.z)-p.y)});
    }
    assert(maxError < 1e-5f);
    g.cells.pop_back();
    assert(TerrainSurface(g).empty());
    assert(TerrainSurface{}.sample(0,0).height == 0.0f);
    std::printf("[PASS] final surface: triangle contact, smooth normals, edges (max error %.2e m)\n", maxError);
}

void testWetPatchSupport() {
    const auto biome = lichtungGraniteMeadow();
    for (std::uint32_t n : {0U, 1U, 2U, 3U, 9U}) {
        FieldGrid g;
        g.resolution = n;
        g.config.worldHalfExtent = 1.0f;
        g.config.pathAmplitude = 0.0f;
        g.cellSize = n > 1 ? 2.0f / (n - 1) : 1.0f;
        g.cells.resize(n * n);
        assert(buildPathPuddleMesh(g, biome).vertices.empty());
        if (n < 2) continue;
        for (std::uint32_t j = 0; j < n; ++j)
            for (std::uint32_t i = 0; i < n; ++i) {
                auto& f = g.at(i, j);
                f.path = 1.0f;
                f.moisture = 1.0f;
                f.height = 0.2f * g.worldX(i) + 0.1f * g.worldZ(j);
            }
        const auto mesh = buildPathPuddleMesh(g, biome);
        const auto again = buildPathPuddleMesh(g, biome);
        assert(mesh.indices == again.indices && mesh.vertices.size() == again.vertices.size());
        assert(mesh.triangleCount() <= 4U * (n - 1) * (n - 1));
        if (n == 9) assert(!mesh.vertices.empty());
        for (std::size_t k = 0; k < mesh.vertices.size(); ++k) {
            const auto& v = mesh.vertices[k];
            assert(finite3(v.p) && finite3(v.n));
            assert(v.p.x == again.vertices[k].p.x && v.p.y == again.vertices[k].p.y &&
                   v.p.z == again.vertices[k].p.z);
            const float gx = (v.p.x + 1.0f) / g.cellSize;
            const float gz = (v.p.z + 1.0f) / g.cellSize;
            const auto i = std::min(n - 2, static_cast<std::uint32_t>(std::max(0.0f, gx)));
            const auto j = std::min(n - 2, static_cast<std::uint32_t>(std::max(0.0f, gz)));
            const float u = gx - i, w = gz - j;
            // Independent barycentric oracle using the terrain's two cell triangles.
            float h[4], masks[4];
            for (int c = 0; c < 4; ++c) {
                const auto x = i + (c & 1), z = j + (c >> 1);
                const auto micro = sampleFootpathMicro(g.worldX(x), g.worldZ(z), g.at(x,z), g.config);
                h[c] = g.at(x,z).height + micro.deltaHeight;
                masks[c] = micro.puddleMask;
            }
            auto interpolate = [&](const float* f) {
                return u + w <= 1.0f ? f[0] * (1-u-w) + f[1]*u + f[2]*w
                    : f[1]*(1-w) + f[2]*(1-u) + f[3]*(u+w-1);
            };
            assert(std::fabs(v.p.y - 0.006f - interpolate(h)) < 2e-6f);
            assert(interpolate(masks) >= 0.14f - 2e-6f);
        }
        for (std::size_t k = 0; k < mesh.indices.size(); k += 3) {
            const auto& a = mesh.vertices.at(mesh.indices[k]);
            const auto& b = mesh.vertices.at(mesh.indices[k+1]);
            const auto& c = mesh.vertices.at(mesh.indices[k+2]);
            assert(dot(cross(b.p-a.p, c.p-a.p), a.n) > 0.0f);
        }
        auto bad = g;
        bad.cells.pop_back();
        assert(buildPathPuddleMesh(bad, biome).vertices.empty());
        bad = g; bad.cellSize = std::numeric_limits<float>::quiet_NaN();
        assert(buildPathPuddleMesh(bad, biome).vertices.empty());
        bad = g; bad.cells[0].height = std::numeric_limits<float>::quiet_NaN();
        assert(buildPathPuddleMesh(bad, biome).vertices.empty());
    }
    std::printf("[PASS] wet patches: dry/tiny grids, bounded clipping, terrain support and winding\n");
}

} // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    testNoise();
    FieldConfig cfg;
    cfg.gridResolution = 129;
    const FieldGrid grid = generateFieldGrid(cfg);
    testFields(grid);
    for (const BiomeSpec& biome : {lichtungGraniteMeadow(),
                                   mediterraneanIslandMeadow(),
                                   alpinePasture(),
                                   heathland(),
                                   coastalDune()}) {
        FieldConfig bc = cfg;
        applyBiomeToFieldConfig(bc, biome);
        testEcology(generateFieldGrid(bc), biome);
    }
    testApronPhenologyLodWind(grid);
    testWave4PollinatorsFootpathDappledLight(grid);
    testGeometry(grid);
    testWetPatchSupport();
    testFinalSurface();
    const HeightRaster raster = makeHeightRaster(TerrainSurface(grid));
    testFlurry(raster);
    testFlurryProducer(raster);
#if FOREST_OPUS_HAS_OPENCL
    testOpenCl(cfg, raster);
#else
    std::printf("[SKIP] OpenCL not configured\n");
#endif
    std::printf("Forest Opus: all tests passed\n");
    return 0;
}
