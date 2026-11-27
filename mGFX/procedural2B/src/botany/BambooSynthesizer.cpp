#include "mgfx/procedural2B/botany/BambooSynthesizer.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>

#include "mgfx/procedural2B/geometry/InstancingPacker.h"
#include "mgfx/procedural2B/geometry/TubeSweeper.h"
#include "mgfx/procedural2B/math/ParallelTransportSpline.h"

namespace mgfx::procedural2B::botany {

namespace {

// Synthesizes a 5-blade lanceolate Zen bamboo leaf spray radiating from a node twig.
scene::MeshData buildBambooLeafSprayMesh(const std::string& name) {
    scene::MeshData m{};
    m.name = name;

    constexpr float kAngles[5] = {-0.72f, -0.34f, 0.0f, 0.34f, 0.72f};
    constexpr float kLengths[5] = {0.20f, 0.25f, 0.28f, 0.25f, 0.20f};

    for (int b = 0; b < 5; ++b) {
        const float yaw = kAngles[b];
        const float len = kLengths[b];
        const float wid = 0.022f;

        const math::vec3 dir{std::sin(yaw), 0.14f, std::cos(yaw)};
        const math::vec3 side{std::cos(yaw), 0.0f, -std::sin(yaw)};
        const math::vec3 nrm = glm::normalize(math::vec3(0.0f, 0.94f, -0.30f));

        const auto base = static_cast<std::uint32_t>(m.vertices.size());
        const math::vec3 p0{0.0f, 0.0f, 0.0f};
        const math::vec3 p1 = dir * (0.38f * len) - side * wid + math::vec3(0.0f, 0.012f, 0.0f);
        const math::vec3 p2 = dir * (0.38f * len) + side * wid + math::vec3(0.0f, 0.012f, 0.0f);
        const math::vec3 p3 = dir * (0.72f * len) - side * (0.55f * wid) - math::vec3(0.0f, 0.008f, 0.0f);
        const math::vec3 p4 = dir * (0.72f * len) + side * (0.55f * wid) - math::vec3(0.0f, 0.008f, 0.0f);
        const math::vec3 p5 = dir * len - math::vec3(0.0f, 0.036f, 0.0f);

        const math::vec4 cBase{0.78f, 0.92f, 0.72f, 1.0f};
        const math::vec4 cTip{1.05f, 1.12f, 0.88f, 1.0f};
        const math::vec4 tan{side.x, side.y, side.z, 1.0f};

        m.vertices.push_back(scene::Vertex{p0, nrm, {0.5f, 0.00f}, cBase, tan});
        m.vertices.push_back(scene::Vertex{p1, nrm, {0.0f, 0.38f}, cBase, tan});
        m.vertices.push_back(scene::Vertex{p2, nrm, {1.0f, 0.38f}, cBase, tan});
        m.vertices.push_back(scene::Vertex{p3, nrm, {0.15f, 0.72f}, cTip, tan});
        m.vertices.push_back(scene::Vertex{p4, nrm, {0.85f, 0.72f}, cTip, tan});
        m.vertices.push_back(scene::Vertex{p5, nrm, {0.5f, 1.00f}, cTip, tan});

        m.indices.insert(m.indices.end(), {
            base + 0u, base + 2u, base + 1u,
            base + 1u, base + 2u, base + 4u,
            base + 1u, base + 4u, base + 3u,
            base + 3u, base + 4u, base + 5u,
        });
    }
    return m;
}

} // namespace

void synthesizeBambooGroves(
    SceneCompiler& compiler,
    std::span<const math::vec3> pocketCenters,
    const BambooGroveParams& params,
    const SeedTree& seed) {
    if (pocketCenters.empty()) return;

    const auto& budget = compiler.budget();
    const float rho = std::clamp(params.featureDensity, 0.25f, 2.0f);
    const float H = std::max(1.4f, params.culmHeight);

    scene::MaterialIndex culmMat = params.culmMaterial;
    if (culmMat < 0) {
        SemanticMaterialSpec spec{};
        spec.name = "bamboo_celadon_culm";
        spec.role = SemanticMaterialRole::PrimaryDielectric;
        spec.baseColorFactor = {0.34f, 0.54f, 0.28f, 1.0f};
        spec.roughnessFactor = 0.34f;
        spec.metallicFactor = 0.02f;
        culmMat = compiler.addSemanticMaterial(spec);
    }

    scene::MaterialIndex leafMat = params.leafMaterial;
    if (leafMat < 0) {
        SemanticMaterialSpec spec{};
        spec.name = "bamboo_jade_leaf_spray";
        spec.role = SemanticMaterialRole::PrimaryDielectric;
        spec.baseColorFactor = {0.26f, 0.48f, 0.22f, 1.0f};
        spec.roughnessFactor = 0.56f;
        spec.sheenColorFactor = {0.20f, 0.36f, 0.18f};
        spec.sheenRoughnessFactor = 0.48f;
        spec.doubleSided = true;
        leafMat = compiler.addSemanticMaterial(spec);
    }

    // 1. Build 2 Curved Segmented Bamboo Culm Prototypes with Raised Nodal Rings:
    scene::MeshIndex culmProtos[2]{scene::kInvalidIndex, scene::kInvalidIndex};
    using CP = math2B::ParallelTransportSpline::ControlPoint;
    for (int p = 0; p < 2; ++p) {
        const float bow = (p == 0) ? 0.16f : 0.28f;
        const std::vector<CP> pts = {
            CP{{0.0f, 0.0f, 0.0f}, 0.036f},
            CP{{bow * 0.22f, H * 0.33f, 0.0f}, 0.033f},
            CP{{bow * 0.62f, H * 0.68f, bow * 0.12f}, 0.027f},
            CP{{bow, H, bow * 0.24f}, 0.017f},
        };
        const math2B::ParallelTransportSpline spline(pts, 10u);

        geometry::TubeSweepParams sweep{};
        sweep.name = "bamboo_culm_proto_" + std::to_string(p);
        sweep.radialSegments = std::max(6u, budget.splineRadialSegmentsTwig + 2u);
        sweep.bambooInternodeLength = 0.34f;
        sweep.bambooNodeRidgeScale = 0.16f;
        sweep.rootFlareScale = 0.14f;
        auto cm = geometry::sweepSplineTube(spline, sweep);
        for (auto& v : cm.vertices) {
            const float h01 = std::clamp(v.position.y / H, 0.0f, 1.0f);
            v.color = math::vec4(glm::mix(math::vec3(0.72f, 0.78f, 0.62f),
                                          math::vec3(1.06f, 1.10f, 0.96f), h01), 1.0f);
        }
        culmProtos[p] = compiler.addMesh(std::move(cm), /*partitionIntoChunks=*/false);
    }

    const auto leafSprayIdx = compiler.addMesh(
        buildBambooLeafSprayMesh("bamboo_leaf_spray_proto"), false);

    // 2. Prefix-Stable Culm & Upper-Node Leaf Spray Placement Across All Pockets:
    geometry::SpatialInstancePacker culmPackers[2];
    geometry::SpatialInstancePacker leafPacker;
    const float activeFrac = std::clamp(rho / 1.6f, 0.30f, 1.0f);
    const std::uint32_t maxCulms = std::clamp(params.maxCulmsPerPocket, 2u, 12u);

    for (std::size_t pk = 0; pk < pocketCenters.size(); ++pk) {
        const math::vec3 center = pocketCenters[pk];
        SeedStream rng = seed.child("pocket_" + std::to_string(pk)).stream();
        const SeedTree rankTree = seed.child("pocket_rank_" + std::to_string(pk));

        for (std::uint32_t c = 0; c < maxCulms; ++c) {
            const float r = std::sqrt(rng.nextFloat01()) * params.pocketRadius;
            const float theta = rng.range(0.0f, 2.0f * std::numbers::pi_v<float>);
            const float yaw = rng.range(0.0f, 2.0f * std::numbers::pi_v<float>);
            const float hScale = rng.range(0.78f, 1.06f);
            const float rScale = rng.range(0.85f, 1.15f);
            const int proto = static_cast<int>(c % 2u);

            if (rankTree.densityRank(c) > activeFrac) continue;

            const math::vec3 culmBase = center + math::vec3(r * std::cos(theta), 0.0f, r * std::sin(theta));
            math::mat4 xf = glm::translate(math::mat4(1.0f), culmBase);
            xf = glm::rotate(xf, yaw, math::vec3(0.0f, 1.0f, 0.0f));
            xf = glm::scale(xf, math::vec3(rScale, hScale, rScale));
            culmPackers[proto].addInstance(xf);

            const float bow = (proto == 0) ? 0.16f : 0.28f;
            for (int n = 0; n < 3; ++n) {
                const float frac = 0.56f + 0.18f * static_cast<float>(n);
                const math::vec3 localNode{
                    bow * frac * frac,
                    H * frac,
                    bow * 0.24f * frac * frac,
                };
                math::mat4 lXf = glm::translate(xf, localNode);
                lXf = glm::rotate(
                    lXf,
                    static_cast<float>(n) * 2.15f + static_cast<float>(c) * 0.7f,
                    math::vec3(0.0f, 1.0f, 0.0f));
                leafPacker.addInstance(lXf);
            }
        }
    }

    for (int p = 0; p < 2; ++p) {
        (void)culmPackers[p].emitIntoCompiler(
            compiler, "bamboo_culms_" + std::to_string(p),
            culmProtos[p], culmMat, 10.0f, /*castShadows=*/true, /*windSway=*/true);
    }
    (void)leafPacker.emitIntoCompiler(
        compiler, "bamboo_leaf_sprays",
        leafSprayIdx, leafMat, 10.0f, /*castShadows=*/false, /*windSway=*/true);
}

} // namespace mgfx::procedural2B::botany
