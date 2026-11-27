#include "mgfx/procedural2B/environment/StarfieldNebula2B.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>

#include "mgfx/procedural2B/geometry/InstancingPacker.h"
#include "mgfx/procedural2B/geometry/TubeSweeper.h"
#include "mgfx/procedural2B/math/ParallelTransportSpline.h"
#include "mgfx/procedural2B/surfaces/LivingMaterialCompiler.h"

namespace mgfx::procedural2B::environment {

namespace {

// Compact 8-triangle diamond star gem so distant stars crisp-sparkle without sprite quads.
scene::MeshData buildStarGemMesh(const std::string& name) {
    scene::MeshData m{};
    m.name = name;
    constexpr float r = 0.14f;
    const math::vec3 pts[6] = {
        {0,  r, 0}, {0, -r, 0},
        { r, 0, 0}, {-r, 0, 0},
        {0, 0,  r}, {0, 0, -r},
    };
    for (int i = 0; i < 6; ++i) {
        const math::vec3 n = glm::normalize(pts[i]);
        m.vertices.push_back(scene::Vertex{pts[i], n, {0.5f, 0.5f}, {1.0f, 1.0f, 1.0f, 1.0f}, {1.0f, 0.0f, 0.0f, 1.0f}});
    }
    m.indices = {
        0, 4, 2,  0, 2, 5,  0, 5, 3,  0, 3, 4,
        1, 2, 4,  1, 5, 2,  1, 3, 5,  1, 4, 3,
    };
    return m;
}

math::vec3 sampleStellarBlackbodyTint(float u) noexcept {
    if (u < 0.18f) return {0.65f, 0.82f, 1.00f}; // O/B blue-white supergiant
    if (u < 0.52f) return {0.96f, 0.98f, 1.00f}; // A/F pure white
    if (u < 0.80f) return {1.00f, 0.93f, 0.78f}; // G solar gold
    return {1.00f, 0.72f, 0.48f};                // K/M warm amber giant
}

} // namespace

void synthesizeStarfieldAndNebula2B(
    SceneCompiler& compiler,
    const StarfieldNebulaParams& params,
    const SeedTree& seed) {
    const float rho = std::clamp(params.featureDensity, 0.25f, 2.0f);
    const float activeFrac = std::clamp(rho / 1.6f, 0.30f, 1.0f);
    const float R = std::max(24.0f, params.domeRadius);

    // 1. Galactic-Plane Weighted Instanced Starfield:
    SemanticMaterialSpec starMatSpec{};
    starMatSpec.name = "celestial_star_gem_unlit";
    starMatSpec.role = SemanticMaterialRole::LivingLuminaire;
    starMatSpec.baseColorFactor = {1.0f, 1.0f, 1.0f, 1.0f};
    starMatSpec.emissiveFactor = {1.0f, 0.98f, 0.94f};
    starMatSpec.emissiveStrength = 2.6f;
    starMatSpec.preferOpaqueUnlit = true;
    const auto starMat = compiler.addSemanticMaterial(starMatSpec);
    const auto starMeshIdx = compiler.addMesh(buildStarGemMesh("celestial_star_gem"), false);

    geometry::SpatialInstancePacker starPacker;
    SeedStream rng = seed.child("stars").stream();
    const SeedTree rankTree = seed.child("star_rank");

    // Tilted galactic band normal:
    const math::vec3 galacticAxis = glm::normalize(math::vec3(0.36f, 0.82f, 0.44f));

    for (std::uint32_t i = 0; i < params.maxStars; ++i) {
        const float u = rng.range(-1.0f, 1.0f);
        const float az = rng.range(0.0f, 2.0f * std::numbers::pi_v<float>);
        const float bandPull = rng.nextFloat01();
        const float mag = rng.range(0.45f, 2.15f);
        const float colorU = rng.nextFloat01();

        if (rankTree.densityRank(i) > activeFrac) continue;

        const float s = std::sqrt(std::max(0.0f, 1.0f - u * u));
        math::vec3 dir{s * std::cos(az), std::abs(u) * 0.88f + 0.05f, s * std::sin(az)};
        if (params.hemisphereFrontOnly && dir.z > 0.15f) {
            dir.z = -std::abs(dir.z);
        }
        // Pull 55% of stars toward the tilted galactic Milky Way plane:
        if (bandPull < 0.55f) {
            dir = glm::normalize(dir - galacticAxis * (0.68f * glm::dot(dir, galacticAxis)));
            if (dir.y < -0.12f) dir.y = std::abs(dir.y);
        } else {
            dir = glm::normalize(dir);
        }

        const math::vec3 pos = params.centerOffset + dir * (R * (0.92f + 0.14f * bandPull));
        math::mat4 xf = glm::translate(math::mat4(1.0f), pos);
        xf = glm::scale(xf, math::vec3(mag));
        const math::vec3 tint = sampleStellarBlackbodyTint(colorU);
        starPacker.addInstance(xf, math::vec4(tint, 1.0f));
    }

    (void)starPacker.emitIntoCompiler(
        compiler, "galactic_starfield_gems", starMeshIdx, starMat, 0.0f, false, false);

    // 2. Swept Curl-Filament Nebula Ribbons along the Galactic Plane:
    surfaces::LivingPhaseBankSpec nebSpec{};
    nebSpec.baseName = "galactic_nebula_filament";
    nebSpec.emissiveColor = params.primaryNebulaColor;
    nebSpec.baseStrength = 0.65f;
    nebSpec.pulseAmplitude = 0.35f;
    nebSpec.pulseFrequencyHz = 0.14f;
    nebSpec.solitonSpeed = 0.18f;
    const auto nebBank = surfaces::compileLivingPhaseBank(compiler, nebSpec);

    SeedStream nebRng = seed.child("nebula_filaments").stream();
    const std::uint32_t ribbons = std::clamp(params.nebulaRibbonCount, 2u, 14u);
    using CP = math2B::ParallelTransportSpline::ControlPoint;

    for (std::uint32_t f = 0; f < ribbons; ++f) {
        if (rankTree.densityRank(2000u + f) > std::max(0.45f, activeFrac)) continue;

        const float baseAz = std::numbers::pi_v<float> + nebRng.range(-0.95f, 0.95f);
        const float baseEl = nebRng.range(0.18f, 0.62f);
        std::vector<CP> pts;
        pts.reserve(6u);
        for (int k = 0; k < 6; ++k) {
            const float stepT = static_cast<float>(k) / 5.0f;
            const float az = baseAz + (stepT - 0.5f) * 0.65f + 0.08f * std::sin(stepT * 6.0f + static_cast<float>(f));
            const float el = baseEl + 0.14f * std::cos(stepT * 4.5f + static_cast<float>(f) * 1.3f);
            const math::vec3 dir{
                std::cos(el) * std::sin(az),
                std::sin(el),
                std::cos(el) * std::cos(az),
            };
            const float rad = glm::mix(0.22f, 0.95f, std::sin(stepT * std::numbers::pi_v<float>));
            pts.push_back(CP{params.centerOffset + dir * (R * 0.86f), rad});
        }

        const math2B::ParallelTransportSpline spline(std::move(pts), 6u);
        geometry::TubeSweepParams sweep{};
        sweep.name = "nebula_filament_" + std::to_string(f);
        sweep.radialSegments = 6u;
        sweep.stampNormalizedArcLengthInUvY = true;
        auto mesh = geometry::sweepSplineTube(spline, sweep);
        const math::vec3 cBlend = glm::mix(
            params.primaryNebulaColor, params.secondaryNebulaColor,
            static_cast<float>(f % 3u) * 0.45f);
        for (auto& v : mesh.vertices) {
            v.color = math::vec4(cBlend, 1.0f);
        }

        const auto meshIdx = compiler.addMesh(std::move(mesh), false);
        const std::size_t phase = f % 4u;
        compiler.addLivingObject(
            "nebula_filament_obj_" + std::to_string(f),
            meshIdx,
            nebBank.materials[phase],
            nebBank.channels[phase]);
    }
}

} // namespace mgfx::procedural2B::environment
