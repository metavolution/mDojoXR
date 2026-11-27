#include "mgfx/procedural2B/botany/FloralMossSynthesizer.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>

#include "mgfx/procedural2B/geometry/InstancingPacker.h"
#include "mgfx/procedural2B/geometry/ReliefExtruder.h"
#include "mgfx/procedural2B/patterns/PhyllotaxisLSystem.h"

namespace mgfx::procedural2B::botany {

namespace {

// Builds a sacred golden-angle (`137.507764 deg`) multi-whorl Zen lotus blossom
// with cupped petals and radial `uv.y` (`0..1`) for thin-film iridescence & living shimmer.
scene::MeshData buildIridescentLotusMesh(const std::string& name, std::uint32_t petalCount) {
    scene::MeshData m{};
    m.name = name;

    patterns::PhyllotaxisParams pp{};
    pp.organCount = std::clamp(petalCount, 13u, 34u);
    pp.outerRadius = 0.068f;
    pp.cupHeight = 0.032f;
    pp.activeFraction = 1.0f;
    const auto organs = patterns::generatePhyllotaxisSpiral(pp, SeedTree(0x107052Bull));

    for (const auto& org : organs) {
        const float t01 = org.normalizedIndex;
        const math::vec3 radial = org.radialDir;
        const math::vec3 side = org.tangent;
        const math::vec3 nrm = org.normal;

        const float len = glm::mix(0.065f, 0.135f, t01) * org.scale;
        const float wid = glm::mix(0.022f, 0.042f, t01) * org.scale;
        const auto base = static_cast<std::uint32_t>(m.vertices.size());

        const math::vec3 p0 = org.position;
        const math::vec3 p1 = org.position + radial * (0.48f * len) - side * wid + nrm * 0.008f;
        const math::vec3 p2 = org.position + radial * (0.48f * len) + side * wid + nrm * 0.008f;
        const math::vec3 p3 = org.position + radial * len - nrm * 0.010f;

        const math::vec4 cBase{0.92f, 0.76f, 0.88f, 1.0f};
        const math::vec4 cTip{1.08f, 0.96f, 1.04f, 1.0f};
        const math::vec4 tan{side.x, side.y, side.z, 1.0f};

        m.vertices.push_back(scene::Vertex{p0, nrm, {0.5f, 0.00f}, cBase, tan});
        m.vertices.push_back(scene::Vertex{p1, nrm, {0.0f, 0.52f}, cBase, tan});
        m.vertices.push_back(scene::Vertex{p2, nrm, {1.0f, 0.52f}, cBase, tan});
        m.vertices.push_back(scene::Vertex{p3, nrm, {0.5f, 1.00f}, cTip,  tan});

        m.indices.insert(m.indices.end(), {
            base + 0u, base + 2u, base + 1u,
            base + 1u, base + 2u, base + 3u,
        });
    }
    return m;
}

// Builds a graceful 7-frond arched Zen fern rosette.
scene::MeshData buildFernRosetteMesh(const std::string& name) {
    scene::MeshData m{};
    m.name = name;

    constexpr int kFronds = 7;
    for (int f = 0; f < kFronds; ++f) {
        const float az = (static_cast<float>(f) / static_cast<float>(kFronds)) *
                         2.0f * std::numbers::pi_v<float>;
        const math::vec3 out{std::cos(az), 0.0f, std::sin(az)};
        const math::vec3 side{-std::sin(az), 0.0f, std::cos(az)};
        const math::vec3 nrm = glm::normalize(math::vec3(-0.22f * out.x, 0.96f, -0.22f * out.z));

        const float len = 0.34f + 0.05f * static_cast<float>(f % 2);
        const float wid = 0.052f;
        const auto base = static_cast<std::uint32_t>(m.vertices.size());

        const math::vec3 p0{0.0f, 0.01f, 0.0f};
        const math::vec3 p1 = out * (0.42f * len) - side * wid + math::vec3(0.0f, 0.11f, 0.0f);
        const math::vec3 p2 = out * (0.42f * len) + side * wid + math::vec3(0.0f, 0.11f, 0.0f);
        const math::vec3 p3 = out * (0.78f * len) - side * (0.5f * wid) + math::vec3(0.0f, 0.10f, 0.0f);
        const math::vec3 p4 = out * (0.78f * len) + side * (0.5f * wid) + math::vec3(0.0f, 0.10f, 0.0f);
        const math::vec3 p5 = out * len + math::vec3(0.0f, 0.04f, 0.0f);

        const math::vec4 cBase{0.55f, 0.76f, 0.48f, 1.0f};
        const math::vec4 cTip{0.92f, 1.08f, 0.76f, 1.0f};
        const math::vec4 tan{side.x, side.y, side.z, 1.0f};

        m.vertices.push_back(scene::Vertex{p0, nrm, {0.5f, 0.00f}, cBase, tan});
        m.vertices.push_back(scene::Vertex{p1, nrm, {0.0f, 0.42f}, cBase, tan});
        m.vertices.push_back(scene::Vertex{p2, nrm, {1.0f, 0.42f}, cBase, tan});
        m.vertices.push_back(scene::Vertex{p3, nrm, {0.2f, 0.78f}, cTip,  tan});
        m.vertices.push_back(scene::Vertex{p4, nrm, {0.8f, 0.78f}, cTip,  tan});
        m.vertices.push_back(scene::Vertex{p5, nrm, {0.5f, 1.00f}, cTip,  tan});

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

void synthesizeBoulderMossAndBlossoms(
    SceneCompiler& compiler,
    std::span<const math::vec3> anchorCenters,
    const FloralMossParams& params,
    const SeedTree& seed) {
    if (anchorCenters.empty()) return;

    const auto& budget = compiler.budget();
    const float rho = std::clamp(params.featureDensity, 0.25f, 2.0f);
    const float activeFrac = std::clamp(rho / 1.6f, 0.30f, 1.0f);

    scene::MaterialIndex blossomMat = params.iridescentBlossomMaterial;
    if (blossomMat < 0) {
        SemanticMaterialSpec spec{};
        spec.name = "lotus_thinfilm_iridescent";
        spec.role = SemanticMaterialRole::HeroIridescent;
        spec.baseColorFactor = {0.94f, 0.76f, 0.88f, 1.0f};
        spec.roughnessFactor = 0.26f;
        spec.iridescenceFactor = 0.90f;
        spec.iridescenceIor = 1.34f;
        spec.iridescenceThicknessMin = 170.0f;
        spec.iridescenceThicknessMax = 450.0f;
        spec.emissiveFactor = {0.35f, 0.22f, 0.30f};
        spec.emissiveStrength = 0.38f;
        spec.doubleSided = true;
        blossomMat = compiler.addSemanticMaterial(spec);
    }

    scene::MaterialIndex mossMat = params.mossMaterial;
    if (mossMat < 0) {
        SemanticMaterialSpec spec{};
        spec.name = "koke_velvet_moss_cushion";
        spec.role = SemanticMaterialRole::PrimaryDielectric;
        spec.baseColorFactor = {0.20f, 0.42f, 0.16f, 1.0f};
        spec.roughnessFactor = 0.88f;
        spec.sheenColorFactor = {0.30f, 0.52f, 0.22f};
        spec.sheenRoughnessFactor = 0.72f;
        mossMat = compiler.addSemanticMaterial(spec);
    }

    scene::MaterialIndex fernMat = params.fernMaterial;
    if (fernMat < 0) {
        SemanticMaterialSpec spec{};
        spec.name = "zen_pinnate_fern";
        spec.role = SemanticMaterialRole::PrimaryDielectric;
        spec.baseColorFactor = {0.22f, 0.46f, 0.20f, 1.0f};
        spec.roughnessFactor = 0.62f;
        spec.doubleSided = true;
        fernMat = compiler.addSemanticMaterial(spec);
    }

    const std::uint32_t petals = budget.highTessellation() ? 26u : 18u;
    const auto lotusMeshIdx = compiler.addMesh(
        buildIridescentLotusMesh("sacred_lotus_blossom", petals), false);
    const auto fernMeshIdx = compiler.addMesh(
        buildFernRosetteMesh("zen_fern_rosette"), false);
    auto mossMesh = geometry::buildZenBoulderMesh(
        "koke_moss_cushion_cap", {0.26f, 0.075f, 0.24f}, 7u, 11u, seed.child("moss_cap_mesh"));
    const auto mossMeshIdx = compiler.addMesh(std::move(mossMesh), false);

    geometry::SpatialInstancePacker mossPacker;
    geometry::SpatialInstancePacker fernPacker;
    geometry::SpatialInstancePacker lotusPacker;

    for (std::size_t a = 0; a < anchorCenters.size(); ++a) {
        const math::vec3 anchor = anchorCenters[a];
        SeedStream rng = seed.child("anchor_" + std::to_string(a)).stream();
        const SeedTree rankTree = seed.child("anchor_rank_" + std::to_string(a));

        const float mossYaw = rng.range(0.0f, 2.0f * std::numbers::pi_v<float>);
        const float mossScale = rng.range(0.85f, 1.30f);
        if (rankTree.densityRank(0u) <= std::max(0.45f, activeFrac)) {
            math::mat4 mXf = glm::translate(math::mat4(1.0f), anchor);
            mXf = glm::rotate(mXf, mossYaw, math::vec3(0.0f, 1.0f, 0.0f));
            mXf = glm::scale(mXf, math::vec3(mossScale, mossScale * 0.8f, mossScale));
            mossPacker.addInstance(mXf);
        }

        for (std::uint32_t b = 0; b < params.maxBlossomsPerAnchor; ++b) {
            const float rad = rng.range(0.04f, 0.22f);
            const float th = rng.range(0.0f, 2.0f * std::numbers::pi_v<float>);
            const float yaw = rng.range(0.0f, 2.0f * std::numbers::pi_v<float>);
            const float sc = rng.range(0.80f, 1.25f);
            if (rankTree.densityRank(10u + b) > activeFrac) continue;

            math::mat4 bXf = glm::translate(
                math::mat4(1.0f),
                anchor + math::vec3(rad * std::cos(th), 0.045f * mossScale, rad * std::sin(th)));
            bXf = glm::rotate(bXf, yaw, math::vec3(0.0f, 1.0f, 0.0f));
            bXf = glm::scale(bXf, math::vec3(sc));
            lotusPacker.addInstance(bXf);
        }

        for (std::uint32_t f = 0; f < params.maxFernsPerAnchor; ++f) {
            const float rad = rng.range(0.18f, 0.36f);
            const float th = rng.range(0.0f, 2.0f * std::numbers::pi_v<float>);
            const float yaw = rng.range(0.0f, 2.0f * std::numbers::pi_v<float>);
            const float sc = rng.range(0.75f, 1.15f);
            if (rankTree.densityRank(50u + f) > activeFrac) continue;

            math::mat4 fXf = glm::translate(
                math::mat4(1.0f),
                anchor + math::vec3(rad * std::cos(th), -0.06f, rad * std::sin(th)));
            fXf = glm::rotate(fXf, yaw, math::vec3(0.0f, 1.0f, 0.0f));
            fXf = glm::scale(fXf, math::vec3(sc));
            fernPacker.addInstance(fXf);
        }
    }

    (void)mossPacker.emitIntoCompiler(
        compiler, "boulder_koke_moss", mossMeshIdx, mossMat, 10.0f, true, false);
    (void)fernPacker.emitIntoCompiler(
        compiler, "boulder_zen_ferns", fernMeshIdx, fernMat, 10.0f, false, true);
    (void)lotusPacker.emitIntoCompiler(
        compiler, "sacred_iridescent_lotus", lotusMeshIdx, blossomMat, 10.0f, false, true);
}

} // namespace mgfx::procedural2B::botany
