#pragma once

// CPU-side retrofuturism LED light bars for the dojo presentation.
//
// Emissive strips along the upper side walls and across the ceiling of the play
// envelope — the sci-fi "practical lighting" that reads the same whether the
// scene has a room glb or is fully procedural, because the bars are placed from
// the shared DojoRoomEnvelope (render/DojoSceneLayout.h), never from asset
// geometry. The builder emits a render-API-agnostic Scene with semantic surface
// metadata, metric UVs, and tangent frames; Engine::adopt() owns GPU
// publication. The fallback remains unlit bright quads (>1 → bloom), with the
// bar colour carried through COLOR_0.
//
// Cool strips run the side walls (a perspective lead-in down the hall); warm
// strips cross the ceiling (overhead panels). Both colors are configurable.

#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

#include <glm/geometric.hpp>

#include "mgfx/math/Types.h"
#include "mgfx/scene/Scene.h"
#include "render/DojoSceneLayout.h"

namespace mdojo {

struct LedBarParams {
    int   sideBars    = 2;       // horizontal strips per side wall
    int   ceilingBars = 4;       // cross strips across the ceiling
    float thickness   = 0.06f;   // bar half-thickness (world units)
    float wallInset   = 0.20f;   // pull strips just inside the envelope walls
    float sideTopGap  = 0.30f;   // highest side strip sits this far below the ceiling
    float sideSpan    = 1.30f;   // vertical spread of the side strips
    mgfx::math::vec4 coolColor = mgfx::math::vec4(0.28f, 1.35f, 1.75f, 1.0f);  // cyan side
    mgfx::math::vec4 warmColor = mgfx::math::vec4(1.75f, 1.05f, 0.55f, 1.0f);  // amber ceiling
};

inline mgfx::scene::Scene buildDojoLedBarsScene(
    const DojoRoomEnvelope& env, const LedBarParams& p = {}) {
    using namespace mgfx;

    scene::Scene scene;
    scene::MeshData mesh;
    mesh.name = "procedural-dojo-led-bars";
    mesh.sourceHasNormals = true;
    mesh.sourceHasUv0 = true;
    mesh.sourceHasTangents = true;
    mesh.sourceHasColors = true;
    auto& verts = mesh.vertices;
    auto& idx = mesh.indices;

    // Axis-aligned thin rectangle: centre ± half1 ± half2, one flat color.
    auto addRect = [&](const math::vec3& c, const math::vec3& half1,
                       const math::vec3& half2, const math::vec3& n,
                       const math::vec4& col) {
        const float halfULength = glm::length(half1);
        const float halfVLength = glm::length(half2);
        if (halfULength <= 1.0e-6f || halfVLength <= 1.0e-6f) return;

        const math::vec3 tangent = half1 / halfULength;
        const math::vec3 bitangent = half2 / halfVLength;
        const float handedness =
            glm::dot(glm::cross(n, tangent), bitangent) < 0.0f ? -1.0f : 1.0f;
        const math::vec4 tan(tangent, handedness);
        const float uSpan = 2.0f * halfULength;
        const float vSpan = 2.0f * halfVLength;
        auto add = [&](const math::vec3& pos, const math::vec2& uv) -> std::uint32_t {
            scene::Vertex v{};
            v.position = pos;
            v.normal = n;
            v.uv = uv;
            v.color = col;
            v.tangent = tan;
            const auto id = static_cast<std::uint32_t>(verts.size());
            verts.push_back(v);
            return id;
        };
        const std::uint32_t v0 = add(c - half1 - half2, math::vec2(0.0f, 0.0f));
        const std::uint32_t v1 = add(c + half1 - half2, math::vec2(uSpan, 0.0f));
        const std::uint32_t v2 = add(c + half1 + half2, math::vec2(uSpan, vSpan));
        const std::uint32_t v3 = add(c - half1 + half2, math::vec2(0.0f, vSpan));
        idx.push_back(v0); idx.push_back(v1); idx.push_back(v2);
        idx.push_back(v0); idx.push_back(v2); idx.push_back(v3);
    };

    // ── Side-wall strips: run along Z on the left and right upper walls. ──
    const float wallX = env.halfX - p.wallInset;
    const float zHalf = env.halfZ - p.wallInset;
    for (int side = -1; side <= 1; side += 2) {
        for (int b = 0; b < p.sideBars; ++b) {
            const float t = (p.sideBars <= 1) ? 0.0f
                                              : static_cast<float>(b) / static_cast<float>(p.sideBars - 1);
            const float y = env.ceilingY - p.sideTopGap - t * p.sideSpan;
            addRect(math::vec3(side * wallX, y, env.forwardZ),
                    math::vec3(0.0f, 0.0f, zHalf),        // length along Z
                    math::vec3(0.0f, p.thickness, 0.0f),  // thin in Y
                    math::vec3(-side, 0.0f, 0.0f),        // face inward
                    p.coolColor);
        }
    }

    // ── Ceiling rails: run along Z (down the hall), a few spread across X, so
    // they converge in perspective as overhead light rails rather than reading
    // edge-on. Face down. ──
    const float ceilY = env.ceilingY - p.wallInset;
    const float xHalf = env.halfX - p.wallInset;
    for (int b = 0; b < p.ceilingBars; ++b) {
        const float t = (p.ceilingBars <= 1) ? 0.5f
                                             : static_cast<float>(b) / static_cast<float>(p.ceilingBars - 1);
        const float x = (t * 2.0f - 1.0f) * xHalf * 0.62f;
        addRect(math::vec3(x, ceilY, env.forwardZ),
                math::vec3(0.0f, 0.0f, zHalf),                // length along Z
                math::vec3(p.thickness * 1.4f, 0.0f, 0.0f),   // thin in X
                math::vec3(0.0f, -1.0f, 0.0f),                // face down
                p.warmColor);
    }

    scene::MaterialDef material;
    material.name = "procedural-led-guide";
    material.baseColorFactor = math::vec4(1.0f);
    material.unlit = true;
    material.doubleSided = true;
    material.sourceFormat = "PROCEDURAL";
    scene.materials.push_back(std::move(material));
    scene.meshes.push_back(std::move(mesh));

    scene::SceneObject object;
    object.name = "procedural-room/led-guides";
    object.mesh = 0;
    object.material = 0;
    object.castShadows = false;
    object.metadata.emplace("mdojo:surface", "light.guide");
    scene.objects.push_back(std::move(object));
    return scene;
}

}  // namespace mdojo
