#pragma once

// ============================================================================
// ForestProceduralTextures.h — Deterministic Procedural Micro-PBR Texture Kit
// ----------------------------------------------------------------------------
// Synthesizes compact, deterministic, mip-complete CPU `TexturePayload` maps
// and calibrated `SurfaceResponseRecipe` presets for the Forest Lichtung:
//   0. Humic Soil / Bryophyte Moss Normal Map      (Role::Normal,      sRGB=false)
//   1. Humic Soil / Bryophyte Moss MRAO Map        (Role::ScalarData,  sRGB=false)
//   2. Furrowed Bark & Lichen Normal Map           (Role::Normal,      sRGB=false)
//   3. Furrowed Bark & Lichen MRAO Map             (Role::ScalarData,  sRGB=false)
//   4. Weathered Granite & Moss Normal Map         (Role::Normal,      sRGB=false)
//   5. Weathered Granite & Moss MRAO Map           (Role::ScalarData,  sRGB=false)
//   6. Botanical Leaf & Petal Venation Normal Map  (Role::Normal,      sRGB=false)
//   7. Botanical Leaf & Petal Venation MRAO Map    (Role::ScalarData,  sRGB=false)
//
// Channel packing follows glTF 2.0 & mGFX conventions:
//   - Normal Map : RGB = tangent-space normal (nx*0.5+0.5, ny*0.5+0.5, nz*0.5+0.5)
//   - MRAO Map   : R = Ambient Occlusion, G = Roughness, B = Metallic, A = 1.0
// ============================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "assets/style/SurfaceRecipe.h"
#include "mgfx/scene/Scene.h"
#include "mgfx/scene/TextureDecode.h"
#include "mgfx/scene/TexturePayload.h"
#include "render/forest/ForestNoiseField.h"

namespace mdojo::forest {

struct ForestProceduralTextureIndices {
    mgfx::scene::TextureIndex soilMossNormal     = mgfx::scene::kNoTexture;
    mgfx::scene::TextureIndex soilMossMrao       = mgfx::scene::kNoTexture;
    mgfx::scene::TextureIndex barkNormal         = mgfx::scene::kNoTexture;
    mgfx::scene::TextureIndex barkMrao           = mgfx::scene::kNoTexture;
    mgfx::scene::TextureIndex graniteNormal      = mgfx::scene::kNoTexture;
    mgfx::scene::TextureIndex graniteMrao        = mgfx::scene::kNoTexture;
    mgfx::scene::TextureIndex foliageVeinNormal  = mgfx::scene::kNoTexture;
    mgfx::scene::TextureIndex foliageVeinMrao    = mgfx::scene::kNoTexture;
};

namespace detail {

[[nodiscard]] inline std::uint8_t quantizeUnorm8(float v) noexcept {
    const float clamped = std::clamp(v, 0.0f, 1.0f);
    return static_cast<std::uint8_t>(std::lround(clamped * 255.0f));
}

// Evaluates periodic 2D fBm on a seamless torus so procedural UV tiles wrap
// cleanly with zero seam artifacts under Repeat sampler mode.
[[nodiscard]] inline float tileableFbm2D(
    float u,
    float v,
    float periodU,
    float periodV,
    int octaves,
    std::uint32_t seed) noexcept {
    constexpr float kTwoPi = 6.28318530718f;
    const float angleU = u * kTwoPi;
    const float angleV = v * kTwoPi;
    const float rU = periodU / kTwoPi;
    const float rV = periodV / kTwoPi;
    const mgfx::math::vec3 p(
        std::cos(angleU) * rU,
        std::sin(angleU) * rU + std::cos(angleV) * rV,
        std::sin(angleV) * rV);
    return fbm3D(p, octaves, 2.0f, 0.5f, seed);
}

template <typename HeightFn>
[[nodiscard]] inline mgfx::scene::TextureSource makeProceduralNormalTexture(
    const char* uriName,
    std::uint32_t edge,
    float heightScale,
    std::uint32_t /* seed */,
    std::uint32_t /* slotTag */,
    HeightFn&& evalHeight) {
    using namespace mgfx::scene;

    const std::uint32_t dim = std::clamp(edge, 16u, 256u);
    const std::size_t byteCount = static_cast<std::size_t>(dim) * dim * 4u;
    DecodedImage img;
    img.width  = dim;
    img.height = dim;
    img.ok     = true;
    img.pixels = DecodedImage::pixels_type(new std::uint8_t[byteCount], DecodedImage::Deleter{false});

    const float invDim = 1.0f / static_cast<float>(dim);
    const float eps    = invDim;
    // Height is authored in the normalized UV chart, independent of texel count.
    // Central differences divide by the full sample distance; sampling/aliasing
    // still depends on resolution, but a smooth slope no longer scales with it.
    const float gradientScale = heightScale / (2.0f * eps);

    for (std::uint32_t y = 0; y < dim; ++y) {
        const float v = (static_cast<float>(y) + 0.5f) * invDim;
        for (std::uint32_t x = 0; x < dim; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) * invDim;

            const float hL = evalHeight(u - eps, v);
            const float hR = evalHeight(u + eps, v);
            const float hD = evalHeight(u, v - eps);
            const float hU = evalHeight(u, v + eps);

            const float dX = (hR - hL) * gradientScale;
            const float dY = (hU - hD) * gradientScale;

            mgfx::math::vec3 n(-dX, -dY, 1.0f);
            const float len = std::sqrt(std::max(1e-8f, glm::dot(n, n)));
            n /= len;

            const std::size_t idx = (static_cast<std::size_t>(y) * dim + x) * 4u;
            img.pixels[idx + 0u] = quantizeUnorm8(n.x * 0.5f + 0.5f);
            img.pixels[idx + 1u] = quantizeUnorm8(n.y * 0.5f + 0.5f);
            img.pixels[idx + 2u] = quantizeUnorm8(n.z * 0.5f + 0.5f);
            img.pixels[idx + 3u] = 255u;
        }
    }

    TextureSource src;
    src.uri   = uriName;
    src.sRGB  = false;
    src.role  = TextureSource::Role::Normal;
    src.wrapU = TextureSource::Wrap::Repeat;
    src.wrapV = TextureSource::Wrap::Repeat;
    src.mag   = TextureSource::Filter::Linear;
    src.min   = TextureSource::Filter::Linear;
    src.preparedPayload = std::make_shared<const TexturePayload>(
        TexturePayload::fromDecodedRgba8(img, src));
    // Verified identity must describe the cooked mip bytes, not seed metadata.
    src.verifiedContentSha256 = std::string(src.preparedPayload->contentSha256());
    return src;
}

template <typename MraoFn>
[[nodiscard]] inline mgfx::scene::TextureSource makeProceduralMraoTexture(
    const char* uriName,
    std::uint32_t edge,
    std::uint32_t /* seed */,
    std::uint32_t /* slotTag */,
    MraoFn&& evalAoRoughMetal) {
    using namespace mgfx::scene;

    const std::uint32_t dim = std::clamp(edge, 16u, 256u);
    const std::size_t byteCount = static_cast<std::size_t>(dim) * dim * 4u;
    DecodedImage img;
    img.width  = dim;
    img.height = dim;
    img.ok     = true;
    img.pixels = DecodedImage::pixels_type(new std::uint8_t[byteCount], DecodedImage::Deleter{false});

    const float invDim = 1.0f / static_cast<float>(dim);
    for (std::uint32_t y = 0; y < dim; ++y) {
        const float v = (static_cast<float>(y) + 0.5f) * invDim;
        for (std::uint32_t x = 0; x < dim; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) * invDim;
            const mgfx::math::vec3 arm = evalAoRoughMetal(u, v);
            const std::size_t idx = (static_cast<std::size_t>(y) * dim + x) * 4u;
            img.pixels[idx + 0u] = quantizeUnorm8(arm.x);  // R = Ambient Occlusion
            img.pixels[idx + 1u] = quantizeUnorm8(arm.y);  // G = Roughness
            img.pixels[idx + 2u] = quantizeUnorm8(arm.z);  // B = Metallic
            img.pixels[idx + 3u] = 255u;
        }
    }

    TextureSource src;
    src.uri   = uriName;
    src.sRGB  = false;
    src.role  = TextureSource::Role::ScalarData;
    src.wrapU = TextureSource::Wrap::Repeat;
    src.wrapV = TextureSource::Wrap::Repeat;
    src.mag   = TextureSource::Filter::Linear;
    src.min   = TextureSource::Filter::Linear;
    src.preparedPayload = std::make_shared<const TexturePayload>(
        TexturePayload::fromDecodedRgba8(img, src));
    src.verifiedContentSha256 = std::string(src.preparedPayload->contentSha256());
    return src;
}

[[nodiscard]] inline std::array<mgfx::scene::TextureSource, 8> buildUncachedForestTextures(
    std::uint32_t seed,
    std::uint32_t texEdge) {
    // Preserve the authored 128px appearance: its old unnormalized difference
    // spanned 2/128 UV units. Values below now specify UV-space relief height.
    constexpr float referenceSampleSpan = 2.0f / 128.0f;
    // 1. Humic Soil, Pebble & Bryophyte Moss Micro-Relief
    auto soilHeight = [seed](float u, float v) noexcept -> float {
        const float pebble = tileableFbm2D(u, v, 10.0f, 10.0f, 3, seed + 101u);
        const float moss   = tileableFbm2D(u, v, 22.0f, 22.0f, 2, seed + 137u);
        return 0.65f * pebble + 0.35f * moss;
    };
    auto soilNormal = makeProceduralNormalTexture(
        "procedural://forest/soil_moss_normal", texEdge, 2.4f * referenceSampleSpan, seed, 1u, soilHeight);
    auto soilMrao = makeProceduralMraoTexture(
        "procedural://forest/soil_moss_mrao", texEdge, seed, 2u,
        [&](float u, float v) noexcept -> mgfx::math::vec3 {
            const float h = 0.5f + 0.5f * soilHeight(u, v);
            const float ao = std::clamp(0.68f + 0.32f * h, 0.45f, 1.0f);
            const float rough = std::clamp(0.96f - 0.14f * h, 0.78f, 0.98f);
            return mgfx::math::vec3(ao, rough, 0.0f);
        });

    // 2. Furrowed Tree Bark & Lichen Micro-Relief
    auto barkHeight = [seed](float u, float v) noexcept -> float {
        constexpr float kTwoPi = 6.28318530718f;
        const float warp = 0.18f * tileableFbm2D(u, v, 6.0f, 12.0f, 2, seed + 211u);
        const float ridges = std::sin((u + warp) * kTwoPi * 9.0f);
        const float crags  = tileableFbm2D(u, v, 14.0f, 18.0f, 3, seed + 251u);
        return 0.62f * ridges + 0.38f * crags;
    };
    auto barkNormal = makeProceduralNormalTexture(
        "procedural://forest/bark_normal", texEdge, 3.0f * referenceSampleSpan, seed, 3u, barkHeight);
    auto barkMrao = makeProceduralMraoTexture(
        "procedural://forest/bark_mrao", texEdge, seed, 4u,
        [&](float u, float v) noexcept -> mgfx::math::vec3 {
            const float h = 0.5f + 0.5f * barkHeight(u, v);
            const float ao = std::clamp(0.58f + 0.42f * h, 0.38f, 1.0f);
            const float rough = std::clamp(0.94f - 0.12f * h, 0.76f, 0.97f);
            return mgfx::math::vec3(ao, rough, 0.0f);
        });

    // 3. Weathered Granite & Velvet Moss Micro-Relief
    auto graniteHeight = [seed](float u, float v) noexcept -> float {
        const float grain = tileableFbm2D(u, v, 16.0f, 16.0f, 3, seed + 307u);
        const float micro = tileableFbm2D(u, v, 32.0f, 32.0f, 2, seed + 349u);
        return 0.70f * grain + 0.30f * micro;
    };
    auto graniteNormal = makeProceduralNormalTexture(
        "procedural://forest/granite_normal", texEdge, 2.6f * referenceSampleSpan, seed, 5u, graniteHeight);
    auto graniteMrao = makeProceduralMraoTexture(
        "procedural://forest/granite_mrao", texEdge, seed, 6u,
        [&](float u, float v) noexcept -> mgfx::math::vec3 {
            const float h = 0.5f + 0.5f * graniteHeight(u, v);
            const float ao = std::clamp(0.64f + 0.36f * h, 0.42f, 1.0f);
            const float rough = std::clamp(0.88f - 0.18f * h, 0.66f, 0.94f);
            return mgfx::math::vec3(ao, rough, 0.02f);
        });

    // 4. Botanical Leaf & Bell-Flower Venation Micro-Relief
    auto veinHeight = [seed](float u, float v) noexcept -> float {
        constexpr float kTwoPi = 6.28318530718f;
        const float midrib = std::cos((u - 0.5f) * kTwoPi * 6.0f);
        const float lateral = std::sin((v * 10.0f - std::fabs(u - 0.5f) * 8.0f) * kTwoPi);
        const float cell = tileableFbm2D(u, v, 18.0f, 18.0f, 2, seed + 419u);
        return 0.45f * midrib + 0.35f * lateral + 0.20f * cell;
    };
    auto veinNormal = makeProceduralNormalTexture(
        "procedural://forest/foliage_vein_normal", texEdge, 1.8f * referenceSampleSpan, seed, 7u, veinHeight);
    auto veinMrao = makeProceduralMraoTexture(
        "procedural://forest/foliage_vein_mrao", texEdge, seed, 8u,
        [&](float u, float v) noexcept -> mgfx::math::vec3 {
            const float h = 0.5f + 0.5f * veinHeight(u, v);
            const float ao = std::clamp(0.76f + 0.24f * h, 0.58f, 1.0f);
            const float rough = std::clamp(0.72f - 0.18f * h, 0.48f, 0.84f);
            return mgfx::math::vec3(ao, rough, 0.0f);
        });

    return {
        std::move(soilNormal),
        std::move(soilMrao),
        std::move(barkNormal),
        std::move(barkMrao),
        std::move(graniteNormal),
        std::move(graniteMrao),
        std::move(veinNormal),
        std::move(veinMrao),
    };
}

[[nodiscard]] inline const std::array<mgfx::scene::TextureSource, 8>&
cachedForestProceduralTextures(std::uint32_t seed, std::uint32_t texEdge) {
    const std::uint32_t dim = std::clamp(texEdge, 16u, 256u);
    const std::uint64_t key = (static_cast<std::uint64_t>(seed) << 32u) | dim;
    static std::mutex cacheMutex;
    static std::unordered_map<std::uint64_t, std::array<mgfx::scene::TextureSource, 8>> cache;
    std::lock_guard<std::mutex> lock(cacheMutex);
    auto it = cache.find(key);
    if (it == cache.end()) {
        it = cache.emplace(key, buildUncachedForestTextures(seed, dim)).first;
    }
    return it->second;
}

}  // namespace detail

// Appends the 8 procedural micro-PBR textures into `scene.textures` (reusing
// process-cached immutable TexturePayload singletons + SHA-256 keys) and returns
// their slot indices.
[[nodiscard]] inline ForestProceduralTextureIndices appendForestProceduralTextures(
    mgfx::scene::Scene& scene,
    std::uint32_t seed = 1337u,
    std::uint32_t texEdge = 64u) {
    const auto& cached = detail::cachedForestProceduralTextures(seed, texEdge);
    const auto base = static_cast<mgfx::scene::TextureIndex>(scene.textures.size());
    scene.textures.insert(scene.textures.end(), cached.begin(), cached.end());

    ForestProceduralTextureIndices indices;
    indices.soilMossNormal    = base + 0;
    indices.soilMossMrao      = base + 1;
    indices.barkNormal        = base + 2;
    indices.barkMrao          = base + 3;
    indices.graniteNormal     = base + 4;
    indices.graniteMrao       = base + 5;
    indices.foliageVeinNormal = base + 6;
    indices.foliageVeinMrao   = base + 7;
    return indices;
}

// ----------------------------------------------------------------------------
// Physically Calibrated Organic SurfaceResponseRecipe Presets
// ----------------------------------------------------------------------------
// High-coverage rough terrain soil, granite boulders, and tree bark execute on
// fast `MaterialExecutionClass::CorePbr` (relying on normal/MRAO maps + scalar
// `specularWeight` in `MaterialScalars` UBO with zero extended lobes).
// Botanical foliage and bell-flower corollas use `ExtendedPbr` (`clearcoat` +
// `sheenColor`) when `allowExtendedLobes == true`, and demote to `CorePbr` on
// Mobile/Basic tiers (`allowExtendedLobes == false`).

[[nodiscard]] inline style::SurfaceResponseRecipe forestTerrainSoilMossRecipe() noexcept {
    style::SurfaceResponseRecipe r{};
    r.id                = "forest_terrain_soil_moss";
    r.metallic          = 0.0f;
    r.roughness         = 0.91f;
    r.normalScale       = 0.85f;
    r.occlusionStrength = 0.90f;
    r.specularWeight    = 0.15f;  // evaluated in CorePbr UBO; suppresses sky-teal glare
    r.specularColor     = mgfx::math::vec3(0.75f, 0.82f, 0.72f);
    r.ior               = 1.42f;
    return r;
}

[[nodiscard]] inline style::SurfaceResponseRecipe forestGraniteMossBoulderRecipe() noexcept {
    style::SurfaceResponseRecipe r{};
    r.id                = "forest_granite_moss_boulder";
    r.metallic          = 0.02f;
    r.roughness         = 0.80f;
    r.normalScale       = 0.95f;
    r.occlusionStrength = 0.92f;
    r.specularWeight    = 0.22f;  // evaluated in CorePbr UBO
    r.specularColor     = mgfx::math::vec3(0.84f, 0.88f, 0.82f);
    r.ior               = 1.48f;
    return r;
}

[[nodiscard]] inline style::SurfaceResponseRecipe forestFurrowedBarkRecipe() noexcept {
    style::SurfaceResponseRecipe r{};
    r.id                = "forest_furrowed_bark";
    r.metallic          = 0.0f;
    r.roughness         = 0.88f;
    r.normalScale       = 1.0f;
    r.occlusionStrength = 0.95f;
    r.specularWeight    = 0.16f;  // evaluated in CorePbr UBO
    r.specularColor     = mgfx::math::vec3(0.78f, 0.74f, 0.68f);
    r.ior               = 1.44f;
    return r;
}

[[nodiscard]] inline style::SurfaceResponseRecipe forestCanopyFoliageRecipe(
    bool allowExtendedLobes = true) noexcept {
    style::SurfaceResponseRecipe r{};
    r.id                = "forest_canopy_foliage";
    r.metallic          = 0.0f;
    r.roughness         = 0.68f;
    r.normalScale       = 0.75f;
    r.occlusionStrength = 0.85f;
    r.specularWeight    = 0.24f;
    r.specularColor     = mgfx::math::vec3(0.82f, 0.94f, 0.76f);
    r.ior               = 1.45f;
    if (allowExtendedLobes) {
        r.clearcoat          = 0.10f;  // waxy leaf cuticle
        r.clearcoatRoughness = 0.32f;
        r.sheenColor         = mgfx::math::vec3(0.16f, 0.32f, 0.10f);
        r.sheenRoughness     = 0.46f;
    }
    return r;
}

[[nodiscard]] inline style::SurfaceResponseRecipe forestUnderstoryFernGrassRecipe(
    bool allowExtendedLobes = true) noexcept {
    style::SurfaceResponseRecipe r{};
    r.id                = "forest_understory_fern_grass";
    r.metallic          = 0.0f;
    r.roughness         = 0.62f;
    r.normalScale       = 0.70f;
    r.occlusionStrength = 0.82f;
    r.specularWeight    = 0.22f;
    r.specularColor     = mgfx::math::vec3(0.84f, 0.95f, 0.78f);
    r.ior               = 1.45f;
    if (allowExtendedLobes) {
        r.clearcoat          = 0.12f;
        r.clearcoatRoughness = 0.28f;
        r.sheenColor         = mgfx::math::vec3(0.18f, 0.36f, 0.11f);
        r.sheenRoughness     = 0.42f;
    }
    return r;
}

[[nodiscard]] inline style::SurfaceResponseRecipe forestBellFlowerCorollaRecipe(
    bool allowExtendedLobes = true) noexcept {
    style::SurfaceResponseRecipe r{};
    r.id                = "forest_bell_flower_corolla";
    r.metallic          = 0.0f;
    r.roughness         = 0.34f;
    r.normalScale       = 0.65f;
    r.occlusionStrength = 0.75f;
    r.emissiveFactor    = mgfx::math::vec3(0.0f);
    r.emissiveStrength  = 0.0f;
    r.specularWeight    = 0.32f;
    r.ior               = 1.46f;
    if (allowExtendedLobes) {
        r.clearcoat          = 0.24f;  // dewy bell-flower petal sheen
        r.clearcoatRoughness = 0.18f;
        r.sheenColor         = mgfx::math::vec3(0.28f, 0.22f, 0.32f);
        r.sheenRoughness     = 0.35f;
    }
    return r;
}

}  // namespace mdojo::forest
