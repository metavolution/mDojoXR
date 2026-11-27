#pragma once

// Deterministic CPU Scene for the dojo starfield background.
//
// The orbital hall opens onto space, so between the structure the background
// should read as a real starfield rather than the flat (darkened) analytical
// sky. This prepares unlit "star" quads across a large sphere as ordinary CPU
// Scene data; Engine::adopt() owns GPU publication, so the background follows
// the same generation lifetime as other static environment content. Stars are deterministic (hash-seeded, so the visual goldens
// stay stable) and carry per-star brightness/tint in COLOR_0; an UNLIT material
// (Material.unlit → mesh.frag base-color-only) renders each at that color
// regardless of scene lights, and the bright ones (>1) bloom.
//
// DojoScene draws it first, behind everything, at a radius below the camera
// zfar (100), with an optional slow spin (dojoStarfieldTransform) for a subtle
// "the station is rotating" drift. The quads never fully enclose the view, so
// the dark atmosphere sky still fills the gaps between stars.

#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

#include "mgfx/math/Types.h"
#include "mgfx/scene/Scene.h"

namespace mdojo {

struct StarfieldParams {
    std::uint32_t starCount   = 1500;
    float         radius      = 85.0f;    // keep < camera zfar (100)
    float         angularSize = 0.0028f;  // base star radius as a fraction of `radius`
    float         sizeJitter  = 0.85f;    // extra per-star size spread (0..1)

    // Color mix: fractions of stars tinted cool / warm; the rest are coreColor.
    float            coolFraction = 0.32f;
    float            warmFraction = 0.12f;
    mgfx::math::vec3 coreColor    = mgfx::math::vec3(1.00f, 1.00f, 1.00f);
    mgfx::math::vec3 coolColor    = mgfx::math::vec3(0.72f, 0.82f, 1.00f);
    mgfx::math::vec3 warmColor    = mgfx::math::vec3(1.00f, 0.86f, 0.72f);

    // A few big bright "hero" stars for depth (they flare through bloom).
    std::uint32_t heroCount      = 8;
    float         heroBrightness = 2.6f;
    float         heroSizeMul    = 3.4f;

    // Optional faint nebula clouds — large soft blobs behind the stars. 0 = off.
    std::uint32_t    nebulaCount      = 5;
    float            nebulaSizeFrac   = 0.16f;   // blob radius as a fraction of `radius`
    float            nebulaBrightness = 0.12f;
    mgfx::math::vec3 nebulaTint       = mgfx::math::vec3(0.42f, 0.30f, 0.60f);  // faint violet

    std::uint32_t seed = 0x51ed2701u;
};

namespace detail {
// Integer avalanche hash → deterministic float in [0, 1). No RNG state, so the
// field is identical every run (goldens depend on it).
inline float starHash01(std::uint32_t x) {
    x ^= x >> 16; x *= 0x7feb352dU;
    x ^= x >> 15; x *= 0x846ca68bU;
    x ^= x >> 16;
    return static_cast<float>(x >> 8) * (1.0f / 16777216.0f);
}
}  // namespace detail

inline mgfx::scene::Scene buildDojoStarfieldScene(const StarfieldParams& p = {}) {
    using namespace mgfx;

    scene::Scene scene;
    scene::MeshData mesh;
    mesh.name = "procedural-dojo-starfield";
    mesh.sourceHasNormals = true;
    mesh.sourceHasColors = true;
    auto& verts = mesh.vertices;
    auto& idx = mesh.indices;
    const std::size_t est = (static_cast<std::size_t>(p.starCount) + p.heroCount) * 4u
                          + static_cast<std::size_t>(p.nebulaCount) * 7u;
    verts.reserve(est);
    idx.reserve(est * 2u);

    // Uniform direction on the unit sphere from two hashes.
    auto dirFromHashes = [](float u1, float u2) -> math::vec3 {
        const float zc  = 1.0f - 2.0f * u1;
        const float rho = std::sqrt(std::max(0.0f, 1.0f - zc * zc));
        const float phi = 6.28318530718f * u2;
        return math::vec3(rho * std::cos(phi), zc, rho * std::sin(phi));
    };
    // Build an in-plane basis perpendicular to `dir`.
    auto basis = [](const math::vec3& dir, math::vec3& u, math::vec3& v) {
        const math::vec3 worldUp = (std::fabs(dir.y) > 0.98f)
                                     ? math::vec3(1.0f, 0.0f, 0.0f)
                                     : math::vec3(0.0f, 1.0f, 0.0f);
        u = glm::normalize(glm::cross(worldUp, dir));
        v = glm::cross(dir, u);
    };
    auto pushVert = [&](const math::vec3& pos, const math::vec3& n,
                        const math::vec4& col) -> std::uint32_t {
        scene::Vertex vv{};
        vv.position = pos; vv.normal = n; vv.uv = math::vec2(0.0f, 0.0f); vv.color = col;
        vv.tangent = math::vec4(1.0f, 0.0f, 0.0f, 1.0f);
        const auto id = static_cast<std::uint32_t>(verts.size());
        verts.push_back(vv);
        return id;
    };
    // A camera-facing quad at `dir*radius`, half-size `s`, uniform color.
    auto addQuad = [&](const math::vec3& dir, float radius, float s, const math::vec4& col) {
        const math::vec3 C = dir * radius;
        math::vec3 uA, vA; basis(dir, uA, vA);
        const math::vec3 n = -dir;
        const std::uint32_t v0 = pushVert(C - uA * s - vA * s, n, col);
        const std::uint32_t v1 = pushVert(C + uA * s - vA * s, n, col);
        const std::uint32_t v2 = pushVert(C + uA * s + vA * s, n, col);
        const std::uint32_t v3 = pushVert(C - uA * s + vA * s, n, col);
        idx.push_back(v0); idx.push_back(v1); idx.push_back(v2);
        idx.push_back(v0); idx.push_back(v2); idx.push_back(v3);
    };
    // A soft radial "nebula" blob: bright center fading to black at the rim.
    auto addBlob = [&](const math::vec3& dir, float radius, float s, const math::vec3& color) {
        const math::vec3 C = dir * radius;
        math::vec3 uA, vA; basis(dir, uA, vA);
        const math::vec3 n = -dir;
        const std::uint32_t c = pushVert(C, n, math::vec4(color, 1.0f));
        std::uint32_t rim[6];
        for (int k = 0; k < 6; ++k) {
            const float a = static_cast<float>(k) * (3.14159265358979323846f / 3.0f);
            rim[k] = pushVert(C + (uA * std::cos(a) + vA * std::sin(a)) * s, n,
                              math::vec4(0.0f, 0.0f, 0.0f, 1.0f));
        }
        for (int k = 0; k < 6; ++k) {
            idx.push_back(c); idx.push_back(rim[k]); idx.push_back(rim[(k + 1) % 6]);
        }
    };

    // ── Nebula clouds first (behind the stars), so bright stars overdraw them ──
    for (std::uint32_t i = 0; i < p.nebulaCount; ++i) {
        const std::uint32_t h = p.seed + 0x9000u + i * 8u;
        const math::vec3 dir = dirFromHashes(detail::starHash01(h + 0u), detail::starHash01(h + 1u));
        const float sz = p.radius * p.nebulaSizeFrac * (0.7f + 0.6f * detail::starHash01(h + 2u));
        // Bias the tint per blob for variety while staying near nebulaTint.
        const math::vec3 col = p.nebulaTint * (p.nebulaBrightness * (0.7f + 0.6f * detail::starHash01(h + 3u)));
        addBlob(dir, p.radius * 1.03f, sz, col);
    }

    // ── Regular stars ──
    for (std::uint32_t i = 0; i < p.starCount; ++i) {
        const std::uint32_t h = p.seed + i * 8u;
        const math::vec3 dir = dirFromHashes(detail::starHash01(h + 0u), detail::starHash01(h + 1u));
        const float s = p.radius * p.angularSize * (0.55f + p.sizeJitter * detail::starHash01(h + 2u));
        const float u4 = detail::starHash01(h + 3u);
        const float b = 0.45f + 1.35f * u4 * u4;  // skew dim; a few > 1 bloom
        math::vec3 tint = p.coreColor;
        const float ct = detail::starHash01(h + 4u);
        if (ct < p.warmFraction)                       tint = p.warmColor;
        else if (ct < p.warmFraction + p.coolFraction) tint = p.coolColor;
        addQuad(dir, p.radius, s, math::vec4(tint * b, 1.0f));
    }

    // ── Hero stars: big and bright, a handful, for depth ──
    const float heroBase = p.radius * p.angularSize;
    for (std::uint32_t i = 0; i < p.heroCount; ++i) {
        const std::uint32_t h = p.seed + 0x5000u + i * 8u;
        const math::vec3 dir = dirFromHashes(detail::starHash01(h + 0u), detail::starHash01(h + 1u));
        const float s = heroBase * p.heroSizeMul * (0.8f + 0.4f * detail::starHash01(h + 2u));
        // A couple lean cool, the rest white — all bright enough to flare.
        const math::vec3 tint = (detail::starHash01(h + 4u) > 0.6f) ? p.coolColor : p.coreColor;
        addQuad(dir, p.radius, s, math::vec4(tint * p.heroBrightness, 1.0f));
    }

    scene::MaterialDef material;
    material.name = "procedural-starfield";
    material.baseColorFactor = math::vec4(1.0f);
    material.unlit = true;
    material.doubleSided = true;
    material.sourceFormat = "PROCEDURAL";
    scene.materials.push_back(std::move(material));
    scene.meshes.push_back(std::move(mesh));

    scene::SceneObject object;
    object.name = "procedural-room/starfield";
    object.mesh = 0;
    object.material = 0;
    object.castShadows = false;
    object.metadata.emplace("mdojo:surface", "backdrop.starfield");
    scene.objects.push_back(std::move(object));
    return scene;
}

}  // namespace mdojo
