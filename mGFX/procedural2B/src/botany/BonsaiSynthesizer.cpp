#include "mgfx/procedural2B/botany/BonsaiSynthesizer.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>

#include "mgfx/procedural2B/geometry/InstancingPacker.h"
#include "mgfx/procedural2B/geometry/ReliefExtruder.h"
#include "mgfx/procedural2B/geometry/TubeSweeper.h"
#include "mgfx/procedural2B/math/ParallelTransportSpline.h"
#include "mgfx/procedural2B/patterns/PhyllotaxisLSystem.h"
#include "mgfx/procedural2B/patterns/SpaceColonization.h"

namespace mgfx::procedural2B::botany {

namespace {

// Builds a small multi-petal accent blossom prototype for bonsai crown tips.
scene::MeshData buildMiniBlossomMesh(const std::string& name) {
    scene::MeshData m{};
    m.name = name;

    patterns::PhyllotaxisParams pp{};
    pp.organCount = 13u;
    pp.outerRadius = 0.032f;
    pp.cupHeight = 0.014f;
    pp.activeFraction = 1.0f;
    const auto organs = patterns::generatePhyllotaxisSpiral(pp, SeedTree(0xB10550ull));

    for (const auto& org : organs) {
        const math::vec3 radial = org.radialDir;
        const math::vec3 side = org.tangent;
        const math::vec3 nrm = org.normal;

        const float len = 0.052f * org.scale;
        const float wid = 0.022f * org.scale;
        const auto base = static_cast<std::uint32_t>(m.vertices.size());
        const math::vec3 p0 = org.position;
        const math::vec3 p1 = org.position + radial * (0.55f * len) - side * wid + nrm * 0.006f;
        const math::vec3 p2 = org.position + radial * (0.55f * len) + side * wid + nrm * 0.006f;
        const math::vec3 p3 = org.position + radial * len;

        m.vertices.push_back(scene::Vertex{p0, nrm, {0.5f, 0.0f}, {1.0f, 0.92f, 0.96f, 1.0f}, {side.x, side.y, side.z, 1.0f}});
        m.vertices.push_back(scene::Vertex{p1, nrm, {0.0f, 0.6f}, {1.0f, 0.85f, 0.92f, 1.0f}, {side.x, side.y, side.z, 1.0f}});
        m.vertices.push_back(scene::Vertex{p2, nrm, {1.0f, 0.6f}, {1.0f, 0.85f, 0.92f, 1.0f}, {side.x, side.y, side.z, 1.0f}});
        m.vertices.push_back(scene::Vertex{p3, nrm, {0.5f, 1.0f}, {1.0f, 0.96f, 1.0f, 1.0f},  {side.x, side.y, side.z, 1.0f}});

        m.indices.insert(m.indices.end(), {base + 0u, base + 2u, base + 1u, base + 1u, base + 2u, base + 3u});
    }
    return m;
}

} // namespace

void synthesizeHeroBonsai(
    SceneCompiler& compiler,
    const std::string& namePrefix,
    const math::vec3& basePosition,
    float facingYawRadians,
    const BonsaiParams& params,
    const BonsaiSynthesisMaterials& materials,
    const SeedTree& seed) {
    if (materials.barkMaterial < 0 || materials.foliageMaterial < 0) return;

    const auto& budget = compiler.budget();
    const float rho = std::clamp(params.featureDensity, 0.25f, 2.0f);
    const float H = std::max(0.55f, params.height);
    const float R = std::max(0.35f, params.crownRadius);

    // 1. Gnarled Space-Colonization Trunk & Multi-Order Branch Skeleton:
    patterns::SpaceColonizationParams sc{};
    sc.rootPositions = {{0.0f, 0.0f, 0.0f}};
    sc.initialTrunkDirection = glm::normalize(math::vec3(params.windsweptLean, 1.0f, 0.08f));
    sc.attractorMin = {-R, H * 0.34f, -R * 0.85f};
    sc.attractorMax = { R, H * 1.04f,  R * 0.85f};
    sc.maxAttractors = std::min(budget.maxSpaceColonizationAttractors, 220u);
    sc.activeFraction = std::clamp(0.45f + 0.38f * rho, 0.30f, 1.0f);
    sc.influenceRadius = R * 0.78f;
    sc.killRadius = 0.11f * H;
    sc.stepLength = 0.085f * H;
    sc.maxIterations = 42u;
    sc.tropismDirection = glm::normalize(math::vec3(params.windsweptLean, 0.85f, 0.0f));
    sc.tropismWeight = 0.16f;
    sc.murrayExponent = 2.42f;
    sc.tipRadius = 0.011f * H;
    sc.maxRootRadius = 0.098f * H;

    const auto crownGraph = patterns::generateSpaceColonization(sc, seed.child("crown_graph"));

    geometry::TubeSweepParams trunkSweep{};
    trunkSweep.name = namePrefix + "_gnarled_trunk";
    trunkSweep.radialSegments = budget.splineRadialSegmentsPrimary;
    trunkSweep.splineSubdivisions = 2u;
    trunkSweep.rootFlareScale = 0.44f;
    trunkSweep.rootFlareFalloff = 3.6f;
    trunkSweep.fluteLobeCount = 5u;
    trunkSweep.fluteAmplitude = 0.18f;
    auto woodMesh = geometry::sweepPatternGraph(crownGraph, trunkSweep);

    // 2. Append Surface-Creeping *Nebari* Roots gripping the pedestal:
    {
        SeedStream rootRng = seed.child("nebari_roots").stream();
        const SeedTree rootRank = seed.child("nebari_rank");
        const float activeFrac = std::clamp(rho / 1.5f, 0.35f, 1.0f);
        const std::uint32_t maxRoots = std::clamp(params.maxNebariRoots, 3u, 8u);

        geometry::TubeSweepParams rootSweep{};
        rootSweep.radialSegments = std::max(5u, budget.splineRadialSegmentsTwig);
        rootSweep.splineSubdivisions = 3u;
        rootSweep.fluteLobeCount = 3u;
        rootSweep.fluteAmplitude = 0.12f;

        for (std::uint32_t r = 0; r < maxRoots; ++r) {
            const float baseAngle =
                (static_cast<float>(r) / static_cast<float>(maxRoots)) * 2.0f * std::numbers::pi_v<float> +
                rootRng.range(-0.28f, 0.28f);
            const float reach = R * rootRng.range(0.32f, 0.54f);
            const float wiggle = rootRng.range(-0.18f, 0.18f);

            if (rootRank.densityRank(r) > activeFrac) continue;

            const math::vec3 dir0{std::cos(baseAngle), 0.0f, std::sin(baseAngle)};
            const math::vec3 dir1{std::cos(baseAngle + wiggle), 0.0f, std::sin(baseAngle + wiggle)};
            using CP = math2B::ParallelTransportSpline::ControlPoint;
            const std::vector<CP> pts = {
                CP{{0.0f, H * 0.12f, 0.0f}, sc.maxRootRadius * 0.52f},
                CP{dir0 * (reach * 0.35f) + math::vec3(0.0f, H * 0.045f, 0.0f), sc.maxRootRadius * 0.34f},
                CP{dir1 * (reach * 0.72f) + math::vec3(0.0f, 0.018f, 0.0f), sc.maxRootRadius * 0.20f},
                CP{dir1 * reach + math::vec3(0.0f, -0.008f, 0.0f), sc.maxRootRadius * 0.07f},
            };
            const math2B::ParallelTransportSpline spline(pts, 3u);
            geometry::appendSweptSpline(woodMesh, spline, rootSweep);
        }
    }

    math::mat4 worldXf = glm::translate(math::mat4(1.0f), basePosition);
    worldXf = glm::rotate(worldXf, facingYawRadians, math::vec3(0.0f, 1.0f, 0.0f));

    const auto woodMeshIdx = compiler.addMesh(std::move(woodMesh));
    compiler.addObject(namePrefix + "_wood", woodMeshIdx, materials.barkMaterial, worldXf, /*castShadows=*/true);

    // 3. Layered *Matsu* Cloud Foliage Pads + Optional Golden-Angle Accent Blossoms:
    const std::uint32_t padLat = budget.highTessellation() ? 10u : 7u;
    const std::uint32_t padLon = budget.highTessellation() ? 14u : 10u;
    auto padMesh = geometry::buildZenBoulderMesh(
        namePrefix + "_cloud_pad", {0.26f * R, 0.085f * H, 0.24f * R}, padLat, padLon,
        seed.child("cloud_pad_mesh"));
    for (auto& v : padMesh.vertices) {
        const float up = std::clamp(v.normal.y * 0.5f + 0.5f, 0.0f, 1.0f);
        v.color = math::vec4(glm::mix(math::vec3(0.45f, 0.55f, 0.46f),
                                      math::vec3(1.05f, 1.12f, 0.96f), up), 1.0f);
    }
    const auto padMeshIdx = compiler.addMesh(std::move(padMesh), /*partitionIntoChunks=*/false);

    geometry::SpatialInstancePacker padPacker;
    geometry::SpatialInstancePacker blossomPacker;
    SeedStream tipRng = seed.child("tip_pads").stream();
    const SeedTree tipRank = seed.child("tip_rank");
    const float padActiveFrac = std::clamp(0.45f + 0.40f * rho, 0.30f, 1.0f);

    std::uint32_t tipIdx = 0u;
    for (const auto& nd : crownGraph.nodes) {
        if (nd.kind != math2B::PatternNodeKind::Tip) continue;
        const float padScale = tipRng.range(0.75f, 1.28f);
        const float padYaw = tipRng.range(0.0f, 2.0f * std::numbers::pi_v<float>);
        const bool wantBlossom = tipRng.nextFloat01() < 0.38f;
        const std::uint32_t curRank = tipIdx++;

        if (tipRank.densityRank(curRank) > padActiveFrac) continue;

        math::mat4 localPad = glm::translate(worldXf, nd.position);
        localPad = glm::rotate(localPad, padYaw, math::vec3(0.0f, 1.0f, 0.0f));
        localPad = glm::scale(localPad, math::vec3(padScale, padScale * 0.85f, padScale));
        padPacker.addInstance(localPad);

        if (params.includeAccentBlossoms && materials.blossomMaterial >= 0 && wantBlossom) {
            math::mat4 bXf = glm::translate(
                worldXf, nd.position + math::vec3(0.0f, 0.075f * H * padScale, 0.0f));
            bXf = glm::rotate(bXf, padYaw * 1.7f, math::vec3(0.0f, 1.0f, 0.0f));
            blossomPacker.addInstance(bXf);
        }
    }

    (void)padPacker.emitIntoCompiler(
        compiler, namePrefix + "_cloud_pads", padMeshIdx, materials.foliageMaterial,
        12.0f, /*castShadows=*/true, /*windSway=*/true);

    if (params.includeAccentBlossoms && materials.blossomMaterial >= 0 && !blossomPacker.empty()) {
        const auto blossomMeshIdx = compiler.addMesh(
            buildMiniBlossomMesh(namePrefix + "_accent_blossom"), false);
        (void)blossomPacker.emitIntoCompiler(
            compiler, namePrefix + "_blossoms", blossomMeshIdx, materials.blossomMaterial,
            12.0f, /*castShadows=*/false, /*windSway=*/true);
    }
}

} // namespace mgfx::procedural2B::botany
