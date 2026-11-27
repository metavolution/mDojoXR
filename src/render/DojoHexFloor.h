#pragma once

// CPU-side dojo deck and optional energy-grout presentation geometry.
//
// The deck itself is intentionally tiny: one four-vertex plane with stable
// metric/physical UV scale. Its repeating hex/grout identity now lives in the
// optional host-cooked `dojo_deck` SceneStyle material (color + MR + normal mips),
// so changing visual surface detail no longer changes vertex/index complexity.
// Engine::adopt() publishes the plane through the same transactional scene path
// as imported/procedural room content.
//
// Glow is either fused into the opaque deck's emissive map (Mobile High), or
// a separate two-triangle plane with mipmapped alpha coverage. Both paths keep
// the same physical pattern, including when scene themes are disabled.
//
// Winding matches Mesh::makePlane (outward-CCW seen from +Y). The GPU contracts
// verify front-face identity and single-sided visibility under desktop and
// asymmetric XR projection/raster conventions.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

#include "mgfx/scene/Scene.h"
#include "render/DojoHexGlowTexture.h"

namespace mdojo {

struct HexFloorParams {
    float areaHalfX = 16.0f;   // XZ half-extent covered, world units
    float areaHalfZ = 20.0f;

    // Physical radius of one visual flat-top hex. The cooked deck texture uses
    // the smallest axis-aligned repeating lattice cell: 3R in X by sqrt(3)R in
    // Z. This is world-art scale, not a quality knob: Low/High may change
    // texture/filter/effect cost, but must not visibly rescale the room floor.
    float hexRadius = 0.72f;

    // Valid fallback when external SceneStyle/cooked assets are unavailable.
    // The authored deck texture replaces this factor with white before binding
    // its sRGB base-color texture, so there is no double tint on the normal path.
    mgfx::math::vec4 tileColor = mgfx::math::vec4(0.52f, 0.55f, 0.63f, 1.0f);

    // ── Energy-grout glow (buildDojoHexGlowScene; UNLIT above the deck) ──
    float glowRadiusFrac = 0.90f;  // glow ring radius, fraction of hexRadius
    float glowWidth      = 0.035f; // half-width of the glow line, world units
    float glowLift       = 0.02f;  // height above the deck tiles (anti-z-fight)
    mgfx::math::vec4 glowColor = mgfx::math::vec4(0.18f, 1.45f, 1.90f, 1.0f);
};

namespace detail {
inline constexpr float kDeckPatternPeriodXInRadii = 3.0f;
inline constexpr float kDeckPatternPeriodZInRadii = 1.7320508075688772935f; // sqrt(3)
}  // namespace detail

inline mgfx::scene::Scene buildDojoHexFloorScene(const HexFloorParams& p = {}) {
    using namespace mgfx;

    scene::Scene scene;
    scene::MeshData mesh;
    mesh.name = "procedural-dojo-deck-plane";
    mesh.sourceHasNormals = true;
    mesh.sourceHasUv0 = true;
    mesh.sourceHasTangents = true;

    const float radius = std::max(p.hexRadius, 1.0e-3f);
    const float periodX = detail::kDeckPatternPeriodXInRadii * radius;
    const float periodZ = detail::kDeckPatternPeriodZInRadii * radius;
    const math::vec3 up(0.0f, 1.0f, 0.0f);

    // UV U follows +X and V follows +Z. With N=+Y and T=+X, cross(N,T)
    // points -Z, therefore handedness -1 reconstructs the intended +Z bitangent.
    const math::vec4 tangent(1.0f, 0.0f, 0.0f, -1.0f);
    auto vertex = [&](float x, float z) {
        scene::Vertex v{};
        v.position = math::vec3(x, 0.0f, z);
        v.normal = up;
        v.uv = math::vec2(x / periodX, z / periodZ);
        v.tangent = tangent;
        return v;
    };

    mesh.vertices = {
        vertex(-p.areaHalfX, -p.areaHalfZ),
        vertex( p.areaHalfX, -p.areaHalfZ),
        vertex( p.areaHalfX,  p.areaHalfZ),
        vertex(-p.areaHalfX,  p.areaHalfZ),
    };
    // +Y-facing winding in XZ space.
    mesh.indices = {0u, 3u, 2u, 0u, 2u, 1u};

    scene::MaterialDef material;
    material.name = "procedural-hex-floor";
    material.baseColorFactor = p.tileColor;
    material.metallicFactor = 0.25f;
    material.roughnessFactor = 0.68f;
    // The corrected projected front-face convention preserves the +Y face.
    // Keep opaque deck culling, including Mobile High's fused emissive guide;
    // a two-sided workaround would hide incorrect back-face normal handling.
    material.doubleSided = false;
    material.sourceFormat = "PROCEDURAL";
    scene.materials.push_back(std::move(material));
    scene.meshes.push_back(std::move(mesh));

    scene::SceneObject object;
    object.name = "procedural-room/deck";
    object.mesh = 0;
    object.material = 0;
    object.metadata.emplace("mdojo:surface", "floor.deck");
    scene.objects.push_back(std::move(object));
    return scene;
}

// Companion energy grout: one lifted plane, with the original metric ring
// pattern stored as filtered alpha coverage. Unlike thin geometry strips, a
// mipmapped mask converges to average coverage when rings become subpixel.
inline mgfx::scene::Scene buildDojoHexGlowScene(const HexFloorParams& p = {}) {
    using namespace mgfx;
    auto scene = buildDojoHexFloorScene(p);
    auto& mesh = scene.meshes.front();
    mesh.name = "procedural-dojo-hex-glow";
    for (auto& vertex : mesh.vertices) vertex.position.y = p.glowLift;

    scene.textures.push_back(detail::buildHexGlowCoverageTexture(
        p.glowRadiusFrac, p.glowWidth / std::max(p.hexRadius, 1.0e-3f)));
    auto& material = scene.materials.front();
    material.name = "procedural-hex-energy-guide";
    material.baseColorFactor = p.glowColor;
    material.baseColor = 0;
    material.alphaMode = scene::AlphaMode::Blend;
    material.unlit = true;
    // Preserve fractional coverage: alpha testing would recreate the aliasing.
    material.doubleSided = true; // Preserve the former guide's two-sided visibility.

    auto& object = scene.objects.front();
    object.name = "procedural-room/deck-energy-guide";
    object.metadata["mdojo:surface"] = "light.guide";
    return scene;
}

}  // namespace mdojo
