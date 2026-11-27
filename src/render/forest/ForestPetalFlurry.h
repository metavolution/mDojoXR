#pragma once

// ============================================================================
// ForestPetalFlurry.h — Euler-Cromer + Curl-Noise Chromodynamic Petal Flurry
// ----------------------------------------------------------------------------
// Implements the mathematical particle-fluid petal simulation from the
// Algorithmic Nature specification:
//   - State:
//       position  (x, y, z, age in [0, 1])
//       velocity  (vx, vy, vz, drag alpha)
//       baseColor (r, g, b, unique seed)
//   - Wind Field:
//       v_wind(P, t) = V_ambient + V_turbulent(P, t)
//   - Euler-Cromer Integration:
//       v_i(t + dt) = v_i(t) + (g + alpha * (v_wind(P_i(t)) - v_i(t))) * dt
//       P_i(t + dt) = P_i(t) + v_i(t + dt) * dt
//   - Chromodynamic Evolution:
//       C_i(t) = lerp(C_pink, C_violet, sin^2(theta_i + P_i . k)) * (1 - age^4)
//   - Dual-Ready Instanced Rendering:
//       `ForestPetalFlurrySim` steps the Euler-Cromer + curl-noise equations
//       deterministically and emits both `vk::InstanceData` (3D oriented petal
//       flutter + HDR emissive override) and `vk::CompactInstanceData` (64B
//       GPU/OpenCL compute-ready particle layout).
// ============================================================================

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <span>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>

#include "mgfx/Drawable.h"
#include "mgfx/math/Frame.h"
#include "mgfx/math/Types.h"
#include "mgfx/scene/Scene.h"
#include "mgfx/scene/SceneHandle.h"
#include "mgfx/vk/Instance.h"
#include "render/forest/ForestNoiseField.h"

namespace mdojo::forest {

struct ForestPetalParticle {
    mgfx::math::vec4 position{0.0f, 2.0f, -4.0f, 0.0f};   // xyz = pos, w = age [0, 1]
    mgfx::math::vec4 velocity{0.0f, -0.8f, 0.0f, 1.85f};  // xyz = vel, w = drag alpha
    mgfx::math::vec4 baseColor{1.0f, 0.4f, 0.65f, 0.5f};  // rgb = color, w = unique seed
};

struct ForestPetalFlurryConfig {
    std::uint32_t numPetals   = 240u;
    std::uint32_t seed        = 1337u;
    std::uint32_t warmupSteps = 28u;
    float warmupDt            = 0.08f;
    float petalSize           = 0.036f;
    float hdrGlowMultiplier   = 1.65f;
    mgfx::math::vec3 windAmbient{0.32f, -0.12f, 0.18f};
    mgfx::math::vec3 spawnCenter{0.0f, 3.2f, -4.8f};
    mgfx::math::vec3 spawnHalfExtents{6.8f, 2.2f, 7.5f};
};

namespace detail {

[[nodiscard]] inline float fractPositive(float x) noexcept {
    return x - std::floor(x);
}

[[nodiscard]] inline ForestPetalParticle respawnPetal(
    std::uint32_t gid,
    const ForestPetalFlurryConfig& cfg,
    float initialAge = 0.0f) noexcept {
    const float hashVal =
        std::sin(static_cast<float>(gid + 1u) * 12.9898f + static_cast<float>(cfg.seed) * 0.13f) *
        43758.5453f;
    const float rx = fractPositive(hashVal) * 2.0f - 1.0f;
    const float rz = fractPositive(hashVal * 1.41421356f) * 2.0f - 1.0f;
    const float ry = fractPositive(hashVal * 3.14159265f);
    const float seed01 = fractPositive(hashVal * 2.7182818f);

    ForestPetalParticle p;
    p.position = mgfx::math::vec4(
        cfg.spawnCenter.x + rx * cfg.spawnHalfExtents.x,
        cfg.spawnCenter.y + ry * cfg.spawnHalfExtents.y,
        cfg.spawnCenter.z + rz * cfg.spawnHalfExtents.z,
        std::clamp(initialAge, 0.0f, 0.99f));
    p.velocity = mgfx::math::vec4(
        0.0f,
        -0.55f - fractPositive(hashVal * 1.732f) * 0.75f,
        0.0f,
        1.45f + 0.95f * seed01);  // drag coefficient alpha
    p.baseColor = mgfx::math::vec4(1.0f, 0.40f, 0.65f, seed01);
    return p;
}

}  // namespace detail

// Runs one parallel-equivalent simulation step over `petals` using Euler-Cromer
// integration, curl-noise wind turbulence, and chromodynamic color evolution.
inline void updatePetalsEulerCromer(
    std::span<ForestPetalParticle> petals,
    float dt,
    float time,
    const ForestPetalFlurryConfig& cfg = {}) noexcept {
    if (!std::isfinite(dt) || dt <= 0.0f) return;

    const mgfx::math::vec3 gravity(0.0f, -1.5f, 0.0f);
    const mgfx::math::vec3 startColor(1.0f, 0.40f, 0.65f);  // Vibrant Pink
    const mgfx::math::vec3 endColor(0.55f, 0.08f, 0.68f);   // Magenta / Deep Violet
    const mgfx::math::vec3 spatialWaveK(0.32f, 0.45f, 0.28f);

    for (std::size_t gid = 0; gid < petals.size(); ++gid) {
        ForestPetalParticle petal = petals[gid];

        mgfx::math::vec3 pos(petal.position.x, petal.position.y, petal.position.z);
        float age = petal.position.w;
        mgfx::math::vec3 vel(petal.velocity.x, petal.velocity.y, petal.velocity.z);
        const float drag = petal.velocity.w;
        const float seed = petal.baseColor.w;

        age += dt * 0.15f;
        if (age > 1.0f || pos.y < 0.68f) {
            petal = detail::respawnPetal(static_cast<std::uint32_t>(gid), cfg, 0.0f);
            pos = mgfx::math::vec3(petal.position.x, petal.position.y, petal.position.z);
            age = 0.0f;
            vel = mgfx::math::vec3(petal.velocity.x, petal.velocity.y, petal.velocity.z);
        }

        // 3D turbulent curl-noise wind field
        const mgfx::math::vec3 turbulence =
            curlNoise3D(pos * 0.22f, time * 0.5f, cfg.seed) * 1.65f;
        const mgfx::math::vec3 currentWind = cfg.windAmbient + turbulence;

        // Forces: Gravity + Air Coupling / Drag
        const mgfx::math::vec3 force = gravity + drag * (currentWind - vel);

        // Euler-Cromer integration: update velocity first, then position using v(t + dt)
        vel += force * dt;
        pos += vel * dt;

        // Sinusoidal fluttering oscillation
        const float flutter = std::sin(time * 5.0f + seed * 6.2831853f);
        pos.x += flutter * 0.035f;

        // Chromodynamics:
        // theta_i = seed * 2*pi + omega_color * t
        // C_i(t) = lerp(C_pink, C_violet, sin^2(theta_i + P_i . k)) * (1 - age^4)
        const float theta = seed * 6.2831853f + time * 2.0f + glm::dot(pos, spatialWaveK);
        const float sinTheta = std::sin(theta);
        const float colorWave = sinTheta * sinTheta;
        mgfx::math::vec3 currentColor = glm::mix(startColor, endColor, colorWave);

        // Blend subtle spectral gold/cyan shimmer on a subset of petals
        if (seed > 0.72f) {
            const mgfx::math::vec3 spectral = evalFlowerSpectralColor(seed, colorWave);
            currentColor = glm::mix(currentColor, spectral, 0.55f);
        }

        const float age2 = age * age;
        const float fade = std::clamp(1.0f - age2 * age2, 0.12f, 1.0f);
        currentColor *= fade;

        petal.position  = mgfx::math::vec4(pos, age);
        petal.velocity  = mgfx::math::vec4(vel, drag);
        petal.baseColor = mgfx::math::vec4(currentColor, seed);
        petals[gid] = petal;
    }
}

[[nodiscard]] inline std::vector<ForestPetalParticle> initializePetalFlurry(
    const ForestPetalFlurryConfig& cfg = {}) {
    std::vector<ForestPetalParticle> petals(cfg.numPetals);
    for (std::uint32_t i = 0; i < cfg.numPetals; ++i) {
        const float initAge = hash01(cfg.seed + i * 7919u) * 0.88f;
        petals[i] = detail::respawnPetal(i, cfg, initAge);
    }
    float simTime = 0.0f;
    for (std::uint32_t step = 0; step < cfg.warmupSteps; ++step) {
        updatePetalsEulerCromer(petals, cfg.warmupDt, simTime, cfg);
        simTime += cfg.warmupDt;
    }
    return petals;
}

// Builds a local-space 3D cupped diamond-petal prototype mesh anchored at (0,0,0).
[[nodiscard]] inline mgfx::scene::MeshData buildLocalPetalPrototypeMesh(
    float baseRadius = 1.0f) {
    using namespace mgfx;
    scene::MeshData mesh;
    mesh.name              = "forest-petal-prototype";
    mesh.sourceHasNormals  = true;
    mesh.sourceHasUv0      = true;
    mesh.sourceHasTangents = true;
    mesh.sourceHasColors   = true;

    const math::vec4 tangent(1.0f, 0.0f, 0.0f, 1.0f);
    const math::vec4 colCenter(1.0f, 0.96f, 0.98f, 1.0f);
    const math::vec4 colTip(1.12f, 1.05f, 1.15f, 1.0f);

    scene::Vertex v0{};
    v0.position = math::vec3(-1.25f * baseRadius, 0.0f, 0.0f);
    v0.normal   = math::vec3(0.0f, 1.0f, 0.0f);
    v0.uv       = math::vec2(0.5f, 0.0f);
    v0.color    = colCenter;
    v0.tangent  = tangent;

    scene::Vertex v1{};
    v1.position = math::vec3(0.0f, 0.18f * baseRadius, 0.78f * baseRadius);
    v1.normal   = glm::normalize(math::vec3(0.0f, 0.94f, 0.34f));
    v1.uv       = math::vec2(1.0f, 0.5f);
    v1.color    = colTip;
    v1.tangent  = tangent;

    scene::Vertex v2{};
    v2.position = math::vec3(1.25f * baseRadius, 0.05f * baseRadius, 0.0f);
    v2.normal   = math::vec3(0.0f, 1.0f, 0.0f);
    v2.uv       = math::vec2(0.5f, 1.0f);
    v2.color    = colTip;
    v2.tangent  = tangent;

    scene::Vertex v3{};
    v3.position = math::vec3(0.0f, 0.18f * baseRadius, -0.78f * baseRadius);
    v3.normal   = glm::normalize(math::vec3(0.0f, 0.94f, -0.34f));
    v3.uv       = math::vec2(0.0f, 0.5f);
    v3.color    = colTip;
    v3.tangent  = tangent;

    mesh.vertices = {v0, v1, v2, v3};
    mesh.indices  = {0u, 1u, 2u, 0u, 2u, 3u};
    return mesh;
}

// ============================================================================
// ForestPetalFlurrySim — Stateful/Deterministic Per-Frame Instanced Simulator
// ----------------------------------------------------------------------------
// Maintains the live Euler-Cromer particle array and emits both:
//   1. `vk::InstanceData` (112B) with full 3D velocity-aligned flutter basis
//      and per-instance HDR chromodynamic color + emission (`pbrOverride.w`).
//   2. `vk::CompactInstanceData` (64B) matching the OpenCL/GL compute SSBO ABI.
// ============================================================================
class ForestPetalFlurrySim {
public:
    explicit ForestPetalFlurrySim(ForestPetalFlurryConfig cfg = {})
        : m_cfg(cfg),
          m_petals(initializePetalFlurry(cfg)),
          m_instances(m_petals.size()),
          m_compactInstances(m_petals.size()),
          m_lastTime(static_cast<float>(cfg.warmupSteps) * cfg.warmupDt) {
        // Allocate in the throwing constructor, before any noexcept frame work.
        // Failure belongs to the enclosing presentation-generation owner.
        rebuildInstanceBuffers();
    }

    void stepToTime(float presentationTimeSeconds) noexcept {
        advanceParticlesToTime(presentationTimeSeconds);
        rebuildInstanceBuffers();
    }

    // Zero-copy direct-write path: steps the Euler-Cromer simulation to
    // `presentationTimeSeconds` and writes the oriented 3D `vk::InstanceData`
    // records directly into the mapped `InstanceArena` span returned by
    // `draw.drawInstancedDirect(...)`, eliminating per-frame intermediate
    // vector copies and O(N) bounds scans.
    void stepToTimeAndWriteDirect(
        float presentationTimeSeconds,
        std::span<mgfx::vk::InstanceData> dstInstances) noexcept {
        advanceParticlesToTime(presentationTimeSeconds);
        writeFullInstancesToSpan(dstInstances);
    }

    [[nodiscard]] std::size_t particleCount() const noexcept {
        return m_petals.size();
    }

    [[nodiscard]] mgfx::math::BoundingSphere clearingBounds() const noexcept {
        const float r = glm::length(m_cfg.spawnHalfExtents) + 3.5f;
        return mgfx::math::BoundingSphere{m_cfg.spawnCenter, r};
    }

    [[nodiscard]] std::span<const ForestPetalParticle> particles() const noexcept {
        return m_petals;
    }

    [[nodiscard]] std::span<const mgfx::vk::InstanceData> instances() const noexcept {
        return m_instances;
    }

    [[nodiscard]] std::span<const mgfx::vk::CompactInstanceData> compactInstances() const noexcept {
        return m_compactInstances;
    }

    [[nodiscard]] const ForestPetalFlurryConfig& config() const noexcept { return m_cfg; }

private:
    void advanceParticlesToTime(float presentationTimeSeconds) noexcept {
        if (!std::isfinite(presentationTimeSeconds)) return;
        float dt = presentationTimeSeconds - m_lastTime;
        if (dt < 0.0f || dt > 0.5f) {
            dt = 0.016f;
        }
        if (dt > 1e-5f) {
            updatePetalsEulerCromer(m_petals, dt, presentationTimeSeconds, m_cfg);
            m_lastTime = presentationTimeSeconds;
        }
    }

    void writeFullInstancesToSpan(
        std::span<mgfx::vk::InstanceData> outInstances) const noexcept {
        using namespace mgfx;
        const std::size_t count = std::min(m_petals.size(), outInstances.size());
        for (std::size_t i = 0; i < count; ++i) {
            const auto& p = m_petals[i];
            const math::vec3 center(p.position.x, p.position.y, p.position.z);
            const float seed = p.baseColor.w;
            const float size = m_cfg.petalSize * (0.75f + 0.55f * seed);

            const math::vec3 vel(p.velocity.x, p.velocity.y, p.velocity.z);
            const float velLenSq = glm::dot(vel, vel);
            const math::vec3 axisU =
                (std::isfinite(velLenSq) && velLenSq > 1e-6f)
                    ? glm::normalize(vel) : math::vec3(0.0f, -1.0f, 0.0f);
            // Rejected timestamps must not reach the GPU through flutter even
            // when particle advancement correctly held the previous state.
            const float bankAngle = std::sin(m_lastTime * 4.2f + seed * 6.2831853f) * 0.65f;
            const math::vec3 refUp(std::cos(bankAngle), 0.25f, std::sin(bankAngle));
            math::vec3 axisV = glm::cross(axisU, refUp);
            const float sideLenSq = glm::dot(axisV, axisV);
            // With unit axisU and near-unit refUp, this measures sin^2(angle).
            // A nearly parallel pair cannot define a stable transverse axis.
            constexpr float kMinFlutterSideLengthSq = 1e-6f;
            if (std::isfinite(sideLenSq) && sideLenSq > kMinFlutterSideLengthSq) {
                axisV *= 1.0f / std::sqrt(sideLenSq);
            } else {
                // Zero tangent requests the existing deterministic perpendicular
                // fallback. Keep U, normal, V column order and handedness below.
                axisV = math::buildTBN(axisU, math::vec3(0.0f), 1.0f).B;
            }
            const math::vec3 normal = glm::normalize(glm::cross(axisV, axisU));

            math::mat4 model(1.0f);
            model[0] = math::vec4(axisU * size, 0.0f);
            model[1] = math::vec4(normal * size, 0.0f);
            model[2] = math::vec4(axisV * size, 0.0f);
            model[3] = math::vec4(center, 1.0f);

            const math::vec3 hdrColor =
                math::vec3(p.baseColor.x, p.baseColor.y, p.baseColor.z) * m_cfg.hdrGlowMultiplier;

            vk::InstanceData inst{};
            inst.model         = model;
            inst.baseColorTint = math::vec4(hdrColor, 1.0f);
            inst.pbrOverride   = math::vec4(0.0f, 0.32f, 0.0f, 0.85f);
            inst.velocity      = math::vec4(vel, 0.0f);
            outInstances[i]    = inst;
        }
    }

    void rebuildInstanceBuffers() noexcept {
        using namespace mgfx;
        // Particle count is fixed at construction; these snapshots never grow.
        writeFullInstancesToSpan(m_instances);

        for (std::size_t i = 0; i < m_petals.size(); ++i) {
            const auto& p = m_petals[i];
            const math::vec3 center(p.position.x, p.position.y, p.position.z);
            const float seed = p.baseColor.w;
            const float size = m_cfg.petalSize * (0.75f + 0.55f * seed);
            const math::vec3 vel(p.velocity.x, p.velocity.y, p.velocity.z);
            const math::vec3 hdrColor =
                math::vec3(p.baseColor.x, p.baseColor.y, p.baseColor.z) * m_cfg.hdrGlowMultiplier;

            vk::CompactInstanceData compact{};
            compact.posRadius     = math::vec4(center, size);
            compact.baseColorTint = math::vec4(hdrColor, 1.0f);
            compact.pbrOverride   = math::vec4(0.0f, 0.32f, 0.0f, 0.85f);
            compact.velocity      = math::vec4(vel, 0.0f);
            m_compactInstances[i] = compact;
        }
    }

    ForestPetalFlurryConfig m_cfg{};
    std::vector<ForestPetalParticle> m_petals;
    std::vector<mgfx::vk::InstanceData> m_instances;
    std::vector<mgfx::vk::CompactInstanceData> m_compactInstances;
    float m_lastTime = 0.0f;
};

// Builds a validated CPU Scene containing the local-space 3D cupped petal
// prototype and initial instanced transforms for GPU adoption.
// Zero demand yields no resources or objects, so optional publication skips it.
[[nodiscard]] inline mgfx::scene::Scene buildForestPetalFlurryScene(
    const ForestPetalFlurryConfig& cfg = {}) {
    using namespace mgfx;

    scene::Scene scene;
    scene.sourceFormat = "PROCEDURAL";
    // An empty instance array is not an absent SceneObject. Omit the entire
    // layer before particle warmup or mesh/material construction instead.
    if (cfg.numPetals == 0u) return scene;

    const std::vector<ForestPetalParticle> petals = initializePetalFlurry(cfg);

    // Mesh 0: Local-space 3D cupped petal prototype (used by per-frame instanced draw)
    scene::MeshData protoMesh = buildLocalPetalPrototypeMesh(1.0f);

    scene::MaterialDef mat;
    mat.name             = "forest-petal-flurry-emissive";
    mat.baseColorFactor  = math::vec4(1.0f, 1.0f, 1.0f, 1.0f);
    mat.emissiveFactor   = math::vec3(0.38f, 0.14f, 0.42f);
    mat.emissiveStrength = 1.35f;
    mat.roughnessFactor  = 0.32f;
    mat.metallicFactor   = 0.0f;
    mat.specularWeight   = 0.0f;
    mat.clearcoat        = 0.0f;
    mat.doubleSided      = true;
    mat.unlit            = false;
    mat.sourceFormat     = "PROCEDURAL";

    scene.meshes.push_back(std::move(protoMesh));
    scene.materials.push_back(std::move(mat));

    scene::SceneObject obj;
    obj.name        = "forest-lichtung/petal-flurry";
    obj.mesh        = 0;
    obj.material    = 0;
    obj.transform   = math::mat4(1.0f);
    obj.castShadows = false;
    obj.instanceTransforms.reserve(petals.size());

    for (const auto& p : petals) {
        const math::vec3 center(p.position.x, p.position.y, p.position.z);
        const float seed = p.baseColor.w;
        const float size = cfg.petalSize * (0.75f + 0.55f * seed);
        math::mat4 m = glm::translate(math::mat4(1.0f), center);
        m = glm::scale(m, math::vec3(size));
        obj.instanceTransforms.push_back(m);
    }

    scene.objects.push_back(std::move(obj));
    return scene;
}

// Submits the live per-frame Euler-Cromer petal flurry instances directly into
// the mapped `InstanceArena` buffer with zero intermediate `memcpy` and a
// precomputed clearing bounding sphere.
inline void drawForestPetalFlurryInstanced(
    mgfx::Drawable& draw,
    const mgfx::scene::SceneHandle& flurryHandle,
    ForestPetalFlurrySim& sim,
    float presentationTimeSeconds,
    const mgfx::math::mat4& worldFromAuthored = mgfx::math::mat4(1.0f)) {
    if (flurryHandle.meshes.empty() || !flurryHandle.meshes[0] ||
        flurryHandle.materials.empty()) {
        return;
    }
    const std::size_t count = sim.particleCount();
    if (count == 0u) return;

    mgfx::DrawOptions opts{};
    opts.doubleSided      = true;
    opts.features.shadows = false;
    const mgfx::math::BoundingSphere bounds = sim.clearingBounds();
    auto directSpan = draw.drawInstancedDirect(
        *flurryHandle.meshes[0],
        flurryHandle.materials[0],
        count,
        worldFromAuthored,
        mgfx::math::vec4(1.0f),
        opts,
        &bounds);
    sim.stepToTimeAndWriteDirect(presentationTimeSeconds, directSpan);
}

// Gentle deterministic drift & canopy eddy transform for fallback static replay.
[[nodiscard]] inline mgfx::math::mat4 dojoForestPetalFlurryTransform(
    float presentationTimeSeconds,
    bool animated) noexcept {
    using namespace mgfx;
    if (!animated || !std::isfinite(presentationTimeSeconds)) {
        return math::mat4(1.0f);
    }
    const float t = presentationTimeSeconds;
    const math::vec3 drift(
        0.22f * std::sin(t * 0.42f),
        0.10f * std::sin(t * 0.68f + 0.9f),
        0.18f * std::cos(t * 0.36f));
    const math::mat4 translated = glm::translate(math::mat4(1.0f), drift);
    return glm::rotate(translated, 0.06f * std::sin(t * 0.28f),
                       math::vec3(0.0f, 1.0f, 0.0f));
}

}  // namespace mdojo::forest
