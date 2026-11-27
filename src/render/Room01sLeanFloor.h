#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cmath>
#include <stdexcept>

#include "render/DojoHexFloor.h"

namespace mdojo {

// A texture-free, unlit deck with four broad, opaque orientation guides. The
// rectangles partition the plane: no lifted overlay, alpha blend or Z fight.
// Duplicate boundary vertices keep the guide colors sharp without texture reads;
// the entire floor remains one mesh/material/draw through ordinary Scene adoption.
[[nodiscard]] inline mgfx::scene::Scene buildRoom01sLeanFloorScene(
    const HexFloorParams& params, bool guides) {
    using namespace mgfx;
    auto scene = buildDojoHexFloorScene(params);
    auto& material = scene.materials.front();
    material.name = "room01s-lean-matte-deck";
    material.baseColorFactor = math::vec4(1.0f);
    material.metallicFactor = 0.0f;
    material.roughnessFactor = 0.92f;
    // Vertex colors are the final authored linear color, not PBR albedo. Reuse
    // the shader's early unlit return instead of lighting this broad surface.
    // This deliberately removes dynamic lighting and floor shadow participation.
    material.unlit = true;

    auto& mesh = scene.meshes.front();
    mesh.name = "room01s-lean-deck";
    scene.objects.front().name = "procedural-room/room01s-lean-deck";
    mesh.vertices.clear();
    mesh.indices.clear();
    mesh.vertices.reserve(guides ? 100u : 4u);
    mesh.indices.reserve(guides ? 150u : 6u);

    const math::vec4 matte(0.20f, 0.25f, 0.30f, 1.0f);
    const math::vec4 guide(0.32f, 0.62f, 0.66f, 1.0f);
    const auto quad = [&](float minX, float minZ, float maxX, float maxZ,
                          const math::vec4& color) {
        const auto base = static_cast<std::uint32_t>(mesh.vertices.size());
        const auto vertex = [&](float x, float z) {
            scene::Vertex v{};
            v.position = math::vec3(x, 0.0f, z);
            v.normal = math::vec3(0.0f, 1.0f, 0.0f);
            v.tangent = math::vec4(1.0f, 0.0f, 0.0f, -1.0f);
            v.uv = math::vec2(x, z); // metric coordinates, no sampled textures
            v.color = color;
            mesh.vertices.push_back(v);
        };
        vertex(minX, minZ);
        vertex(maxX, minZ);
        vertex(maxX, maxZ);
        vertex(minX, maxZ);
        mesh.indices.insert(mesh.indices.end(),
            {base, base + 3u, base + 2u, base, base + 2u, base + 1u});
    };

    const float halfX = params.areaHalfX;
    const float halfZ = params.areaHalfZ;
    if (!guides) {
        quad(-halfX, -halfZ, halfX, halfZ, matte);
        return scene;
    }

    // Authored art scale, not collision or a suggested safe play-area boundary.
    // Fit even a smaller authored deck without moving/rescaling its footprint.
    const float outerX = std::min(2.5f, halfX * 0.75f);
    const float outerZ = std::min(5.0f, halfZ * 0.75f);
    const float width = std::min({0.08f, outerX * 0.2f, outerZ * 0.2f});
    const float innerX = outerX - width;
    const float innerZ = outerZ - width;

    // A conforming 5x5 grid avoids T-junction cracks at the guide corners.
    // Its 50 triangles are bounded; it adds no fragment layer or material bind.
    const std::array<float, 6> xs{-halfX, -outerX, -innerX, innerX, outerX, halfX};
    const std::array<float, 6> zs{-halfZ, -outerZ, -innerZ, innerZ, outerZ, halfZ};
    for (std::size_t z = 0; z + 1 < zs.size(); ++z) {
        for (std::size_t x = 0; x + 1 < xs.size(); ++x) {
            const bool border = x >= 1 && x <= 3 && z >= 1 && z <= 3 &&
                (x == 1 || x == 3 || z == 1 || z == 3);
            quad(xs[x], zs[z], xs[x + 1], zs[z + 1], border ? guide : matte);
        }
    }
    return scene;
}

// Room01s3 uses the same deck extent and authored guide dimensions as Lean10.
// A single opaque quad carries metric rectangle parameters in its vertex color;
// its explicitly tagged material requires the matching analytic unlit pipeline.
// The untagged Lean8/9/10 mesh above keeps its original geometry and colors.
[[nodiscard]] inline mgfx::scene::Scene buildRoom01s3AnalyticFloorScene(
    const HexFloorParams& params, bool guides) {
    using namespace mgfx;
    if (!std::isfinite(params.areaHalfX) || !std::isfinite(params.areaHalfZ) ||
        params.areaHalfX <= 0.0f || params.areaHalfZ <= 0.0f) {
        throw std::invalid_argument("Room01s3 analytic floor requires finite positive extents");
    }

    auto scene = buildDojoHexFloorScene(params);
    auto& material = scene.materials.front();
    material.name = "room01s3-analytic-matte-deck";
    material.baseColorFactor = math::vec4(0.20f, 0.25f, 0.30f, 1.0f);
    material.emissiveFactor = math::vec3(0.32f, 0.62f, 0.66f);
    material.emissiveStrength = 1.0f;
    material.metallicFactor = 0.0f;
    material.roughnessFactor = 0.92f;
    material.unlit = true;
    material.analyticUnlitGuides = true;

    const float outerX = std::min(2.5f, params.areaHalfX * 0.75f);
    const float outerZ = std::min(5.0f, params.areaHalfZ * 0.75f);
    const float width = std::min({0.08f, outerX * 0.2f, outerZ * 0.2f});
    if (guides && (!(width > 0.0f) || !(outerX > width) || !(outerZ > width))) {
        throw std::invalid_argument("Room01s3 analytic guides require representable dimensions");
    }
    const math::vec4 guideParameters(outerX, outerZ, width, guides ? 1.0f : 0.0f);
    auto& mesh = scene.meshes.front();
    mesh.name = "room01s3-analytic-deck";
    for (auto& vertex : mesh.vertices) vertex.color = guideParameters;
    scene.objects.front().name = "procedural-room/room01s3-analytic-deck";
    return scene;
}

} // namespace mdojo
