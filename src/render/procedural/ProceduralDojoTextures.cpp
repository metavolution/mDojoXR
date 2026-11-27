#include "render/procedural/ProceduralDojoTextures.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <mutex>
#include <unordered_map>

#include <glm/geometric.hpp>

#include "mgfx/scene/TextureDecode.h"

namespace mdojo::procedural {
namespace {

[[nodiscard]] inline std::uint8_t quantizeUnorm8(float v) noexcept {
    const float clamped = std::clamp(v, 0.0f, 1.0f);
    return static_cast<std::uint8_t>(std::lround(clamped * 255.0f));
}

[[nodiscard]] inline float frac01(float x) noexcept {
    return x - std::floor(x);
}

// Deterministic 2D value/gradient hash for micro-surface grain
[[nodiscard]] float hashNoise2D(float u, float v, std::uint64_t seed) noexcept {
    const int ix = static_cast<int>(std::floor(u));
    const int iy = static_cast<int>(std::floor(v));
    const float fx = u - static_cast<float>(ix);
    const float fy = v - static_cast<float>(iy);
    const float ux = fx * fx * (3.0f - 2.0f * fx);
    const float uy = fy * fy * (3.0f - 2.0f * fy);

    auto corner = [&](int dx, int dy) noexcept {
        const std::uint64_t h = ProceduralDojoRng::mix64(
            seed ^ (static_cast<std::uint64_t>(ix + dx) * 0x9e3779b97f4a7c15ULL)
                 ^ (static_cast<std::uint64_t>(iy + dy) * 0xbf58476d1ce4e5b9ULL));
        return static_cast<float>((h >> 40u) & 0xFFFFFFu) / static_cast<float>(0x1000000u);
    };

    const float c00 = corner(0, 0);
    const float c10 = corner(1, 0);
    const float c01 = corner(0, 1);
    const float c11 = corner(1, 1);
    const float nx0 = c00 + (c10 - c00) * ux;
    const float nx1 = c01 + (c11 - c01) * ux;
    return nx0 + (nx1 - nx0) * uy;
}

// ── Thread-Safe Texture Cache ───────────────────────────────────────────────
struct TextureCacheKey {
    std::uint64_t seed = 0;
    std::uint32_t slotTag = 0;
    std::uint32_t resolution = 0;

    bool operator==(const TextureCacheKey& o) const noexcept {
        return seed == o.seed && slotTag == o.slotTag && resolution == o.resolution;
    }
};

struct TextureCacheKeyHash {
    std::size_t operator()(const TextureCacheKey& k) const noexcept {
        return static_cast<std::size_t>(ProceduralDojoRng::mix64(
            k.seed ^ (static_cast<std::uint64_t>(k.slotTag) << 16u) ^ k.resolution));
    }
};

std::mutex s_textureCacheMutex;
std::unordered_map<TextureCacheKey, mgfx::scene::TextureSource, TextureCacheKeyHash> s_textureCache;

template <typename HeightFn>
mgfx::scene::TextureSource synthesizeNormalTextureCached(
    std::string_view uriPrefix,
    std::uint32_t resolution,
    std::uint64_t seed,
    std::uint32_t slotTag,
    float slopeScale,
    HeightFn&& evalHeight) {
    const std::uint32_t dim = std::clamp(resolution, 16u, 512u);
    const TextureCacheKey key{seed, slotTag, dim};
    {
        std::lock_guard<std::mutex> lock(s_textureCacheMutex);
        auto it = s_textureCache.find(key);
        if (it != s_textureCache.end()) return it->second;
    }

    const std::size_t byteCount = static_cast<std::size_t>(dim) * dim * 4u;
    mgfx::scene::DecodedImage img;
    img.width = dim;
    img.height = dim;
    img.ok = true;
    img.pixels = mgfx::scene::DecodedImage::pixels_type(new std::uint8_t[byteCount], mgfx::scene::DecodedImage::Deleter{false});

    const float invDim = 1.0f / static_cast<float>(dim);
    const float eps = invDim;
    const float gradientScale = slopeScale / (2.0f * eps);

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

    mgfx::scene::TextureSource src;
    src.uri = std::string(uriPrefix) + "?seed=" + std::to_string(seed);
    src.sRGB = false;
    src.role = mgfx::scene::TextureSource::Role::Normal;
    src.wrapU = mgfx::scene::TextureSource::Wrap::Repeat;
    src.wrapV = mgfx::scene::TextureSource::Wrap::Repeat;
    src.mag = mgfx::scene::TextureSource::Filter::Linear;
    src.min = mgfx::scene::TextureSource::Filter::Linear;
    src.preparedPayload = std::make_shared<const mgfx::scene::TexturePayload>(
        mgfx::scene::TexturePayload::fromDecodedRgba8(img, src));
    src.verifiedContentSha256 = std::string(src.preparedPayload->contentSha256());

    std::lock_guard<std::mutex> lock(s_textureCacheMutex);
    s_textureCache.emplace(key, src);
    return src;
}

template <typename MraoFn>
mgfx::scene::TextureSource synthesizeMraoTextureCached(
    std::string_view uriPrefix,
    std::uint32_t resolution,
    std::uint64_t seed,
    std::uint32_t slotTag,
    MraoFn&& evalMrao) {
    const std::uint32_t dim = std::clamp(resolution, 16u, 512u);
    const TextureCacheKey key{seed, slotTag, dim};
    {
        std::lock_guard<std::mutex> lock(s_textureCacheMutex);
        auto it = s_textureCache.find(key);
        if (it != s_textureCache.end()) return it->second;
    }

    const std::size_t byteCount = static_cast<std::size_t>(dim) * dim * 4u;
    mgfx::scene::DecodedImage img;
    img.width = dim;
    img.height = dim;
    img.ok = true;
    img.pixels = mgfx::scene::DecodedImage::pixels_type(new std::uint8_t[byteCount], mgfx::scene::DecodedImage::Deleter{false});

    const float invDim = 1.0f / static_cast<float>(dim);
    for (std::uint32_t y = 0; y < dim; ++y) {
        const float v = (static_cast<float>(y) + 0.5f) * invDim;
        for (std::uint32_t x = 0; x < dim; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) * invDim;
            const mgfx::math::vec3 orm = evalMrao(u, v);
            const std::size_t idx = (static_cast<std::size_t>(y) * dim + x) * 4u;
            img.pixels[idx + 0u] = quantizeUnorm8(orm.x); // R = Ambient Occlusion
            img.pixels[idx + 1u] = quantizeUnorm8(orm.y); // G = Roughness
            img.pixels[idx + 2u] = quantizeUnorm8(orm.z); // B = Metallic
            img.pixels[idx + 3u] = 255u;
        }
    }

    mgfx::scene::TextureSource src;
    src.uri = std::string(uriPrefix) + "?seed=" + std::to_string(seed);
    src.sRGB = false;
    src.role = mgfx::scene::TextureSource::Role::ScalarData;
    src.wrapU = mgfx::scene::TextureSource::Wrap::Repeat;
    src.wrapV = mgfx::scene::TextureSource::Wrap::Repeat;
    src.mag = mgfx::scene::TextureSource::Filter::Linear;
    src.min = mgfx::scene::TextureSource::Filter::Linear;
    src.preparedPayload = std::make_shared<const mgfx::scene::TexturePayload>(
        mgfx::scene::TexturePayload::fromDecodedRgba8(img, src));
    src.verifiedContentSha256 = std::string(src.preparedPayload->contentSha256());

    std::lock_guard<std::mutex> lock(s_textureCacheMutex);
    s_textureCache.emplace(key, src);
    return src;
}

template <typename ColorFn>
mgfx::scene::TextureSource synthesizeColorTextureCached(
    std::string_view uriPrefix,
    std::uint32_t resolution,
    std::uint64_t seed,
    std::uint32_t slotTag,
    ColorFn&& evalColorRgba) {
    const std::uint32_t dim = std::clamp(resolution, 16u, 512u);
    const TextureCacheKey key{seed, slotTag, dim};
    {
        std::lock_guard<std::mutex> lock(s_textureCacheMutex);
        auto it = s_textureCache.find(key);
        if (it != s_textureCache.end()) return it->second;
    }

    const std::size_t byteCount = static_cast<std::size_t>(dim) * dim * 4u;
    mgfx::scene::DecodedImage img;
    img.width = dim;
    img.height = dim;
    img.ok = true;
    img.pixels = mgfx::scene::DecodedImage::pixels_type(new std::uint8_t[byteCount], mgfx::scene::DecodedImage::Deleter{false});

    const float invDim = 1.0f / static_cast<float>(dim);
    for (std::uint32_t y = 0; y < dim; ++y) {
        const float v = (static_cast<float>(y) + 0.5f) * invDim;
        for (std::uint32_t x = 0; x < dim; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) * invDim;
            const mgfx::math::vec4 rgba = evalColorRgba(u, v);
            const std::size_t idx = (static_cast<std::size_t>(y) * dim + x) * 4u;
            img.pixels[idx + 0u] = quantizeUnorm8(rgba.r);
            img.pixels[idx + 1u] = quantizeUnorm8(rgba.g);
            img.pixels[idx + 2u] = quantizeUnorm8(rgba.b);
            img.pixels[idx + 3u] = quantizeUnorm8(rgba.a);
        }
    }

    mgfx::scene::TextureSource src;
    src.uri = std::string(uriPrefix) + "?seed=" + std::to_string(seed);
    src.sRGB = true;
    src.role = mgfx::scene::TextureSource::Role::Color;
    src.wrapU = mgfx::scene::TextureSource::Wrap::Repeat;
    src.wrapV = mgfx::scene::TextureSource::Wrap::Repeat;
    src.mag = mgfx::scene::TextureSource::Filter::Linear;
    src.min = mgfx::scene::TextureSource::Filter::Linear;
    src.preparedPayload = std::make_shared<const mgfx::scene::TexturePayload>(
        mgfx::scene::TexturePayload::fromDecodedRgba8(img, src));
    src.verifiedContentSha256 = std::string(src.preparedPayload->contentSha256());

    std::lock_guard<std::mutex> lock(s_textureCacheMutex);
    s_textureCache.emplace(key, src);
    return src;
}

// ── 1. Structural Hull Metal Height & MRAO ──────────────────────────────────
struct StructuralPatternParams {
    float splitU = 0.5f;
    float splitV = 0.5f;
    float rivetInset = 0.11f;
    float grooveWidth = 0.024f;
    float grainFreq = 24.0f;
    std::uint64_t noiseSeed = 1ULL;

    explicit StructuralPatternParams(std::uint64_t seed) noexcept {
        ProceduralDojoRng rng(seed ^ 0x243f6a8885a308d3ULL);
        splitU = rng.nextFloat(0.36f, 0.64f);
        splitV = rng.nextFloat(0.38f, 0.62f);
        rivetInset = rng.nextFloat(0.08f, 0.15f);
        grooveWidth = rng.nextFloat(0.018f, 0.032f);
        grainFreq = rng.nextFloat(18.0f, 36.0f);
        noiseSeed = rng.nextU64();
    }
};

float evalStructuralHeight(float u, float v, const StructuralPatternParams& p) noexcept {
    u = frac01(u);
    v = frac01(v);

    const float dOuterU = std::min(u, 1.0f - u);
    const float dOuterV = std::min(v, 1.0f - v);
    const float dSplitU = std::abs(u - p.splitU);
    const float dSplitV = std::abs(v - p.splitV);
    const float seamDist = std::min({dOuterU, dOuterV, dSplitU, dSplitV});

    // Per-subplate stochastic micro-elevation step within the periodic hull grid
    const int plateX = (u < p.splitU) ? 0 : 1;
    const int plateY = (v < p.splitV) ? 0 : 1;
    const std::uint64_t plateHash = ProceduralDojoRng::spatialHash2D(plateX, plateY, p.noiseSeed);
    const float plateOffset = (static_cast<float>(plateHash & 0xFFFFu) / 65535.0f - 0.5f) * 0.014f;

    float h = plateOffset;
    if (seamDist < p.grooveWidth) {
        const float t = seamDist / p.grooveWidth;
        h -= 0.065f * (1.0f - t * t);
    } else if (seamDist < p.grooveWidth * 2.6f) {
        const float t = (seamDist - p.grooveWidth) / (p.grooveWidth * 1.6f);
        h -= 0.022f * (1.0f - t);
    }

    // Corner rivets
    const float rivets[4][2] = {
        {p.rivetInset, p.rivetInset},
        {1.0f - p.rivetInset, p.rivetInset},
        {p.rivetInset, 1.0f - p.rivetInset},
        {1.0f - p.rivetInset, 1.0f - p.rivetInset},
    };
    for (const auto& rv : rivets) {
        const float du = u - rv[0];
        const float dv = v - rv[1];
        const float r = std::sqrt(du * du + dv * dv);
        constexpr float kRivetRadius = 0.036f;
        if (r < kRivetRadius) {
            const float t = r / kRivetRadius;
            h += (t < 0.55f) ? 0.028f * (1.0f - t) : -0.025f * (1.0f - (t - 0.55f) / 0.45f);
        }
    }

    // Torus-periodic directional rolled steel micro-grain (C^1 seamless across UV wrap)
    const int grainPeriodU = std::max(4, static_cast<int>(std::lround(p.grainFreq)));
    const float grain = math_field::periodicFbm2D(u, v, grainPeriodU, 6, 3, 0.5f, p.noiseSeed);
    h += 0.008f * grain;
    return h;
}

// ── 2. Recessed Wall Panel Height & MRAO ────────────────────────────────────
struct PanelPatternParams {
    float ribCount = 8.0f;
    float boltOffset = 0.14f;
    float bevelWidth = 0.085f;
    std::uint64_t noiseSeed = 2ULL;

    explicit PanelPatternParams(std::uint64_t seed) noexcept {
        ProceduralDojoRng rng(seed ^ 0x13198a2e03707344ULL);
        ribCount = static_cast<float>(rng.nextInt(5, 12));
        boltOffset = rng.nextFloat(0.11f, 0.18f);
        bevelWidth = rng.nextFloat(0.065f, 0.110f);
        noiseSeed = rng.nextU64();
    }
};

float evalPanelHeight(float u, float v, const PanelPatternParams& p) noexcept {
    u = frac01(u);
    v = frac01(v);

    const float edgeDistU = std::min(u, 1.0f - u);
    const float edgeDistV = std::min(v, 1.0f - v);
    const float edgeDist = std::min(edgeDistU, edgeDistV);

    float h = 0.0f;
    if (edgeDist < 0.025f) {
        h = -0.06f * (1.0f - edgeDist / 0.025f);
    } else if (edgeDist < p.bevelWidth) {
        const float t = (edgeDist - 0.025f) / (p.bevelWidth - 0.025f);
        h = -0.03f * (1.0f - t);
    } else {
        // Horizontal acoustic micro-ribs inside panel
        const float ribWave = std::sin(v * p.ribCount * 6.2831853f);
        h += 0.012f * ribWave;
    }

    const float boltCorners[4][2] = {
        {p.boltOffset, p.boltOffset},
        {1.0f - p.boltOffset, p.boltOffset},
        {p.boltOffset, 1.0f - p.boltOffset},
        {1.0f - p.boltOffset, 1.0f - p.boltOffset}
    };
    for (const auto& bc : boltCorners) {
        const float du = u - bc[0];
        const float dv = v - bc[1];
        const float r = std::sqrt(du * du + dv * dv);
        constexpr float kBoltR = 0.044f;
        if (r < kBoltR) {
            const float t = r / kBoltR;
            h += (t < 0.5f) ? -0.02f * (1.0f - t * 2.0f) : -0.04f * (1.0f - (t - 0.5f) * 2.0f);
        }
    }

    h += 0.005f * math_field::periodicFbm2D(u, v, 16, 4, 2, 0.5f, p.noiseSeed);
    return h;
}

// ── 3. Floor Deck Treadplate Height & MRAO ──────────────────────────────────
struct DeckPatternParams {
    float tileFreq = 4.0f;
    float gripThickness = 0.024f;
    int patternKind = 0;
    std::uint64_t noiseSeed = 3ULL;

    explicit DeckPatternParams(std::uint64_t seed) noexcept {
        ProceduralDojoRng rng(seed ^ 0xa4093822299f31d0ULL);
        tileFreq = static_cast<float>(rng.nextInt(3, 6));
        gripThickness = rng.nextFloat(0.018f, 0.032f);
        patternKind = rng.nextInt(0, 2);
        noiseSeed = rng.nextU64();
    }
};

float evalDeckHeight(float u, float v, const DeckPatternParams& p) noexcept {
    const int freqInt = std::max(1, static_cast<int>(std::lround(p.tileFreq)));
    const float scaledU = frac01(u) * static_cast<float>(freqInt);
    const float scaledV = frac01(v) * static_cast<float>(freqInt);
    const int cellX = math_field::wrapMod(static_cast<int>(std::floor(scaledU)), freqInt);
    const int cellY = math_field::wrapMod(static_cast<int>(std::floor(scaledV)), freqInt);
    const float tu = scaledU - std::floor(scaledU);
    const float tv = scaledV - std::floor(scaledV);

    // Per-tile stochastic height jitter inside the periodic deck grid
    const std::uint64_t tileHash = ProceduralDojoRng::spatialHash2D(cellX, cellY, p.noiseSeed);
    const float tileJitter = (static_cast<float>(tileHash & 0xFFFFu) / 65535.0f - 0.5f) * 0.010f;

    const float edgeDist = std::min(std::min(tu, 1.0f - tu), std::min(tv, 1.0f - tv));
    if (edgeDist < 0.04f) {
        return -0.05f * (1.0f - edgeDist / 0.04f);
    }

    if (p.patternKind == 0) {
        const float d1 = std::abs(tu - tv);
        const float d2 = std::abs((1.0f - tu) - tv);
        const float grip = std::min(d1, d2);
        if (grip < p.gripThickness) {
            return tileJitter + 0.024f * (1.0f - grip / p.gripThickness);
        }
    } else if (p.patternKind == 1) {
        // Raised hexagonal anti-slip lugs using 2D hexagon SDF
        const mgfx::math::vec2 hexP(frac01(tu * 2.0f) - 0.5f, frac01(tv * 2.0f) - 0.5f);
        const float hexSd = math_field::sdHexagon2D(hexP, 0.24f);
        if (hexSd < 0.0f) {
            return tileJitter + 0.024f * std::clamp(-hexSd / 0.12f, 0.0f, 1.0f);
        }
    } else {
        // Parallel traction ribs
        const float rib = std::abs(frac01(tv * 3.0f) - 0.5f);
        if (rib < 0.16f) {
            return tileJitter + 0.020f * (1.0f - rib / 0.16f);
        }
    }

    return tileJitter + 0.004f * math_field::periodicFbm2D(u, v, 12, 12, 2, 0.5f, p.noiseSeed);
}

// ── 4. Crystal Facet Striation Height & MRAO ────────────────────────────────
float evalCrystalHeight(float u, float v, std::uint64_t seed) noexcept {
    ProceduralDojoRng rng(seed ^ 0x082efa98ec4e6c89ULL);
    const float striationFreq = static_cast<float>(rng.nextInt(10, 22));
    const float chevronAngle = rng.nextFloat(0.25f, 0.65f);

    u = frac01(u);
    v = frac01(v);
    // Crystalline growth striations + chevron cleavage steps + Worley cellular facet planes
    const float chevron = frac01(v * striationFreq + std::abs(u - 0.5f) * chevronAngle * striationFreq);
    const float step = (chevron < 0.15f) ? (chevron / 0.15f) : (1.0f - (chevron - 0.15f) / 0.85f);
    const float ridge = std::cos(u * 4.0f * 6.2831853f) * 0.012f;
    const auto worley = math_field::periodicWorley2D(u, v, 6, 6, seed);
    const float cleavage = math_field::smoothStep(0.0f, 0.18f, worley.edgeDistance()) * 0.014f;
    return 0.024f * step + ridge + cleavage;
}

// ── 5. Botany Foliage Venation Height & MRAO ────────────────────────────────
float evalFoliageHeight(float u, float v, std::uint64_t seed) noexcept {
    ProceduralDojoRng rng(seed ^ 0x452821e638d01377ULL);
    const float veinCount = static_cast<float>(rng.nextInt(6, 12));
    const float veinSlope = rng.nextFloat(1.4f, 2.4f);

    u = frac01(u);
    v = frac01(v);
    const float midribDist = std::abs(u - 0.5f);
    float h = 0.0f;
    // Central midrib ridge
    if (midribDist < 0.05f) {
        h += 0.045f * (1.0f - midribDist / 0.05f);
    }
    // Lateral secondary veins branching at chevron angle
    const float lateralCoord = frac01((v - midribDist * veinSlope) * veinCount);
    const float veinDist = std::abs(lateralCoord - 0.5f);
    if (veinDist < 0.14f) {
        h += 0.022f * (1.0f - veinDist / 0.14f) * (1.0f - 0.5f * midribDist);
    }
    return h;
}

}  // namespace

mgfx::scene::TextureSource makeSciFiStructuralNormalTexture(
    std::uint32_t resolution,
    std::uint64_t seed,
    std::uint32_t slotTag) {
    const StructuralPatternParams params(seed);
    return synthesizeNormalTextureCached(
        "procedural://dojo/structural-normal", resolution, seed, slotTag, 2.0f,
        [params](float u, float v) { return evalStructuralHeight(u, v, params); });
}

mgfx::scene::TextureSource makeSciFiStructuralMraoTexture(
    std::uint32_t resolution,
    std::uint64_t seed,
    std::uint32_t slotTag) {
    const StructuralPatternParams params(seed);
    return synthesizeMraoTextureCached(
        "procedural://dojo/structural-mrao", resolution, seed, slotTag,
        [params](float u, float v) {
            u = frac01(u);
            v = frac01(v);
            const float dOuterU = std::min(u, 1.0f - u);
            const float dOuterV = std::min(v, 1.0f - v);
            const float dSplitU = std::abs(u - params.splitU);
            const float dSplitV = std::abs(v - params.splitV);
            const float seamDist = std::min({dOuterU, dOuterV, dSplitU, dSplitV});

            float ao = 1.0f;
            float roughness = 0.42f;
            float metallic = 0.78f;
            if (seamDist < params.grooveWidth) {
                const float t = seamDist / params.grooveWidth;
                ao = 0.30f + 0.55f * t;
                roughness = 0.76f - 0.25f * t;
                metallic = 0.25f + 0.40f * t;
            }
            const float grain = hashNoise2D(u * params.grainFreq, v * 6.0f, params.noiseSeed) - 0.5f;
            roughness = std::clamp(roughness + 0.06f * grain, 0.15f, 0.95f);
            return mgfx::math::vec3(ao, roughness, metallic);
        });
}

mgfx::scene::TextureSource makeSciFiPanelNormalTexture(
    std::uint32_t resolution,
    std::uint64_t seed,
    std::uint32_t slotTag) {
    const PanelPatternParams params(seed);
    return synthesizeNormalTextureCached(
        "procedural://dojo/panel-normal", resolution, seed, slotTag, 2.0f,
        [params](float u, float v) { return evalPanelHeight(u, v, params); });
}

mgfx::scene::TextureSource makeSciFiPanelMraoTexture(
    std::uint32_t resolution,
    std::uint64_t seed,
    std::uint32_t slotTag) {
    const PanelPatternParams params(seed);
    return synthesizeMraoTextureCached(
        "procedural://dojo/panel-mrao", resolution, seed, slotTag,
        [params](float u, float v) {
            u = frac01(u);
            v = frac01(v);
            const float edgeDist = std::min(std::min(u, 1.0f - u), std::min(v, 1.0f - v));

            float ao = 1.0f;
            float roughness = 0.38f;
            float metallic = 0.82f;

            if (edgeDist < 0.025f) {
                const float t = edgeDist / 0.025f;
                ao = 0.25f + 0.50f * t;
                roughness = 0.75f - 0.20f * t;
                metallic = 0.18f;
            } else if (edgeDist < params.bevelWidth) {
                const float t = (edgeDist - 0.025f) / (params.bevelWidth - 0.025f);
                ao = 0.75f + 0.25f * t;
                roughness = 0.55f - 0.17f * t;
                metallic = 0.72f + 0.10f * t;
            }

            const float boltCorners[4][2] = {
                {params.boltOffset, params.boltOffset},
                {1.0f - params.boltOffset, params.boltOffset},
                {params.boltOffset, 1.0f - params.boltOffset},
                {1.0f - params.boltOffset, 1.0f - params.boltOffset}
            };
            for (const auto& bc : boltCorners) {
                const float du = u - bc[0];
                const float dv = v - bc[1];
                const float r = std::sqrt(du * du + dv * dv);
                constexpr float kBoltR = 0.044f;
                if (r < kBoltR) {
                    ao = std::min(ao, 0.35f + 0.55f * (r / kBoltR));
                    roughness = 0.50f;
                    metallic = 0.90f;
                }
            }
            return mgfx::math::vec3(ao, roughness, metallic);
        });
}

mgfx::scene::TextureSource makeSciFiDeckNormalTexture(
    std::uint32_t resolution,
    std::uint64_t seed,
    std::uint32_t slotTag) {
    const DeckPatternParams params(seed);
    return synthesizeNormalTextureCached(
        "procedural://dojo/deck-normal", resolution, seed, slotTag, 2.0f,
        [params](float u, float v) { return evalDeckHeight(u, v, params); });
}

mgfx::scene::TextureSource makeSciFiDeckMraoTexture(
    std::uint32_t resolution,
    std::uint64_t seed,
    std::uint32_t slotTag) {
    const DeckPatternParams params(seed);
    return synthesizeMraoTextureCached(
        "procedural://dojo/deck-mrao", resolution, seed, slotTag,
        [params](float u, float v) {
            const float tu = frac01(u * params.tileFreq);
            const float tv = frac01(v * params.tileFreq);
            const float edgeDist = std::min(std::min(tu, 1.0f - tu), std::min(tv, 1.0f - tv));

            float ao = 1.0f;
            float roughness = 0.54f;
            float metallic = 0.52f;

            if (edgeDist < 0.04f) {
                const float t = edgeDist / 0.04f;
                ao = 0.35f + 0.50f * t;
                roughness = 0.80f - 0.20f * t;
                metallic = 0.15f;
            }
            return mgfx::math::vec3(ao, roughness, metallic);
        });
}

mgfx::scene::TextureSource makeSpaceBackdropEmissiveTexture(
    std::uint32_t resolution,
    std::uint64_t seed,
    std::uint32_t slotTag) {
    ProceduralDojoRng rng(seed ^ 0x9e3779b97f4a7c15ULL);
    const int palette = rng.nextInt(0, 2);
    mgfx::math::vec3 nebulaPrimary(0.06f, 0.28f, 0.54f);
    mgfx::math::vec3 nebulaSecondary(0.38f, 0.08f, 0.46f);
    if (palette == 1) {
        nebulaPrimary   = mgfx::math::vec3(0.08f, 0.44f, 0.36f);
        nebulaSecondary = mgfx::math::vec3(0.12f, 0.22f, 0.56f);
    } else if (palette == 2) {
        nebulaPrimary   = mgfx::math::vec3(0.46f, 0.16f, 0.10f);
        nebulaSecondary = mgfx::math::vec3(0.18f, 0.10f, 0.42f);
    }
    const std::uint64_t nebulaSeed = rng.nextU64();
    const std::uint64_t starSeed1  = rng.nextU64();
    const std::uint64_t starSeed2  = rng.nextU64();

    return synthesizeColorTextureCached(
        "procedural://dojo/space-backdrop", resolution, seed, slotTag,
        [nebulaPrimary, nebulaSecondary, nebulaSeed, starSeed1, starSeed2](float u, float v) {
            u = frac01(u);
            v = frac01(v);

            // 1. Torus-periodic domain-warped nebula emission
            const float warpU = 0.08f * math_field::periodicFbm2D(u, v, 3, 3, 2, 0.5f, nebulaSeed);
            const float warpV = 0.08f * math_field::periodicFbm2D(u + 0.37f, v + 0.61f, 3, 3, 2, 0.5f, nebulaSeed ^ 0x55ULL);
            const float nebA = std::max(0.0f, math_field::periodicFbm2D(u + warpU, v + warpV, 4, 4, 3, 0.55f, nebulaSeed ^ 0xAAULL));
            const float nebB = std::max(0.0f, math_field::periodicFbm2D(u - warpV, v + warpU, 6, 6, 3, 0.50f, nebulaSeed ^ 0xFFULL));

            mgfx::math::vec3 col = mgfx::math::vec3(0.012f, 0.018f, 0.032f)
                + nebulaPrimary * (nebA * 0.85f)
                + nebulaSecondary * (nebB * 0.65f);

            // 2. Subtle planetary limb / orbital station horizon band near v = 0.28
            const float limbCurve = 0.26f + 0.04f * std::cos(u * 6.2831853f);
            const float limbDist  = v - limbCurve;
            if (limbDist < 0.0f) {
                // Darkened planetary silhouette below horizon limb
                col *= 0.22f;
            } else if (limbDist < 0.09f) {
                // Atmospheric limb scattering glow
                const float glow = 1.0f - (limbDist / 0.09f);
                col += nebulaPrimary * (glow * glow * 0.55f);
            }

            // 3. Two-tier periodic Worley starfield (dense faint stars + sparse bright stars)
            const auto wFine = math_field::periodicWorley2D(u, v, 16, 16, starSeed1);
            if (wFine.f1 < 0.09f) {
                const float starI = math_field::smoothStep(0.09f, 0.0f, wFine.f1);
                col += mgfx::math::vec3(0.75f, 0.85f, 1.00f) * (starI * starI * 0.65f);
            }
            const auto wBright = math_field::periodicWorley2D(u, v, 8, 8, starSeed2);
            if (wBright.f1 < 0.075f) {
                const float starI = math_field::smoothStep(0.075f, 0.0f, wBright.f1);
                col += mgfx::math::vec3(1.00f, 0.96f, 0.88f) * (starI * starI * 1.15f);
            }

            return mgfx::math::vec4(
                std::clamp(col.r, 0.0f, 1.0f),
                std::clamp(col.g, 0.0f, 1.0f),
                std::clamp(col.b, 0.0f, 1.0f),
                1.0f);
        });
}

mgfx::scene::TextureSource makeSciFiStructuralAnisotropyTexture(
    std::uint32_t resolution,
    std::uint64_t seed,
    std::uint32_t slotTag) {
    const StructuralPatternParams params(seed);
    mgfx::scene::TextureSource src = synthesizeMraoTextureCached(
        "procedural://dojo/structural-anisotropy", resolution, seed, slotTag,
        [params](float u, float v) {
            u = frac01(u);
            v = frac01(v);
            const float dOuterU = std::min(u, 1.0f - u);
            const float dOuterV = std::min(v, 1.0f - v);
            const float dSplitU = std::abs(u - params.splitU);
            const float dSplitV = std::abs(v - params.splitV);
            const float seamDist = std::min({dOuterU, dOuterV, dSplitU, dSplitV});

            // Per-subplate brushed rolling direction + micro-grain swirl
            const int plateX = (u < params.splitU) ? 0 : 1;
            const int plateY = (v < params.splitV) ? 0 : 1;
            const std::uint64_t plateHash =
                ProceduralDojoRng::spatialHash2D(plateX, plateY, params.noiseSeed);
            const float baseAngle = ((plateX ^ plateY) != 0) ? 1.5707963f : 0.0f;
            const float jitterAngle =
                (static_cast<float>((plateHash >> 8u) & 0xFFu) / 255.0f - 0.5f) * 0.14f;
            const float swirl = 0.06f * math_field::periodicFbm2D(
                u, v, 8, 8, 2, 0.5f, params.noiseSeed ^ 0x77ULL);
            const float theta = baseAngle + jitterAngle + swirl;

            const float dirX = std::cos(theta) * 0.5f + 0.5f;
            const float dirY = std::sin(theta) * 0.5f + 0.5f;
            float strength = 0.85f;
            if (seamDist < params.grooveWidth * 1.4f) {
                strength = 0.10f; // Isotropic inside weld seams
            }
            return mgfx::math::vec3(dirX, dirY, strength);
        });
    src.role = mgfx::scene::TextureSource::Role::Anisotropy;
    return src;
}

mgfx::scene::TextureSource makeZenRakedSandNormalTexture(
    std::uint32_t resolution,
    std::uint64_t seed,
    std::uint32_t slotTag) {
    return synthesizeNormalTextureCached(
        "procedural://dojo/zen-raked-sand-normal", resolution, seed, slotTag, 0.045f,
        [seed](float u, float v) {
            return math_field::evalKareSansuiWaveHeight(u, v, seed);
        });
}

mgfx::scene::TextureSource makeZenRakedSandMraoTexture(
    std::uint32_t resolution,
    std::uint64_t seed,
    std::uint32_t slotTag) {
    return synthesizeMraoTextureCached(
        "procedural://dojo/zen-raked-sand-mrao", resolution, seed, slotTag,
        [seed](float u, float v) {
            const float wave = math_field::evalKareSansuiWaveHeight(u, v, seed);
            const float ao = std::clamp(0.76f + 0.22f * wave, 0.48f, 1.0f);
            // Quartz-basalt mineral micro-sparkle in raked sand crests
            const auto sparkleCell = math_field::periodicWorley2D(u, v, 24, 24, seed ^ 0xA5A5A5A5ULL);
            const float quartzGlint = (sparkleCell.f1 < 0.14f && wave > 0.20f) ? 0.22f : 0.0f;
            const float roughness = std::clamp(0.86f - 0.12f * wave - quartzGlint, 0.42f, 0.96f);
            const float metallic = std::clamp(0.04f + 0.35f * quartzGlint, 0.02f, 0.25f);
            return mgfx::math::vec3(ao, roughness, metallic);
        });
}

mgfx::scene::TextureSource makeCrystalFacetNormalTexture(
    std::uint32_t resolution,
    std::uint64_t seed,
    std::uint32_t slotTag) {
    return synthesizeNormalTextureCached(
        "procedural://dojo/crystal-normal", resolution, seed, slotTag, 1.8f,
        [seed](float u, float v) { return evalCrystalHeight(u, v, seed); });
}

mgfx::scene::TextureSource makeCrystalFacetMraoTexture(
    std::uint32_t resolution,
    std::uint64_t seed,
    std::uint32_t slotTag) {
    return synthesizeMraoTextureCached(
        "procedural://dojo/crystal-mrao", resolution, seed, slotTag,
        [seed](float u, float v) {
            const float h = evalCrystalHeight(u, v, seed);
            const float ao = std::clamp(0.88f + h * 2.5f, 0.65f, 1.0f);
            const float roughness = std::clamp(0.14f - h * 1.2f, 0.06f, 0.28f);
            const float metallic = 0.04f;
            return mgfx::math::vec3(ao, roughness, metallic);
        });
}

mgfx::scene::TextureSource makeCrystalIridescenceThicknessTexture(
    std::uint32_t resolution,
    std::uint64_t seed,
    std::uint32_t slotTag) {
    return synthesizeMraoTextureCached(
        "procedural://dojo/crystal-iridescence", resolution, seed, slotTag,
        [seed](float u, float v) {
            u = frac01(u);
            v = frac01(v);
            const float h = evalCrystalHeight(u, v, seed);
            const auto worley = math_field::periodicWorley2D(u, v, 5, 5, seed ^ 0x3C6EF372FE94F82BULL);
            const float factorMask = std::clamp(0.72f + 0.28f * math_field::smoothStep(0.0f, 0.25f, worley.edgeDistance()), 0.0f, 1.0f);
            const float thicknessNorm = std::clamp(0.50f + h * 8.5f + 0.25f * std::sin((u + v) * 18.849556f), 0.05f, 0.98f);
            return mgfx::math::vec3(factorMask, thicknessNorm, 1.0f);
        });
}

mgfx::scene::TextureSource makeBotanyFoliageNormalTexture(
    std::uint32_t resolution,
    std::uint64_t seed,
    std::uint32_t slotTag) {
    return synthesizeNormalTextureCached(
        "procedural://dojo/foliage-normal", resolution, seed, slotTag, 1.8f,
        [seed](float u, float v) { return evalFoliageHeight(u, v, seed); });
}

mgfx::scene::TextureSource makeBotanyFoliageMraoTexture(
    std::uint32_t resolution,
    std::uint64_t seed,
    std::uint32_t slotTag) {
    return synthesizeMraoTextureCached(
        "procedural://dojo/foliage-mrao", resolution, seed, slotTag,
        [seed](float u, float v) {
            const float h = evalFoliageHeight(u, v, seed);
            const float ao = std::clamp(0.82f + h * 3.0f, 0.60f, 1.0f);
            const float roughness = std::clamp(0.46f - h * 2.0f, 0.28f, 0.68f);
            const float metallic = 0.02f;
            return mgfx::math::vec3(ao, roughness, metallic);
        });
}

ProceduralDojoTextureSet attachProceduralDojoTextures(
    mgfx::scene::Scene& scene,
    const ProceduralDojoConfig& config,
    const ProceduralDojoTextureDemand& demand) {
    ProceduralDojoTextureSet set;
    if (!config.generateProceduralTextures ||
        config.shadingMode != ProceduralShadingMode::LitPbr) return set;

    const std::uint32_t res = config.textureResolution;
    const std::uint64_t texSeed = config.subSeeds.textureSeed != 0
        ? config.subSeeds.textureSeed
        : config.seed;

    if (demand.structural) {
        set.structuralNormal = static_cast<mgfx::scene::TextureIndex>(scene.textures.size());
        scene.textures.push_back(makeSciFiStructuralNormalTexture(res, texSeed, 100u));

        set.structuralMrao = static_cast<mgfx::scene::TextureIndex>(scene.textures.size());
        scene.textures.push_back(makeSciFiStructuralMraoTexture(res, texSeed, 101u));

        if (config.structuralAnisotropyStrength > 1.0e-4f) {
            set.structuralAnisotropy = static_cast<mgfx::scene::TextureIndex>(scene.textures.size());
            scene.textures.push_back(makeSciFiStructuralAnisotropyTexture(res, texSeed, 107u));
        }
    }

    if (demand.panels) {
        set.panelNormal = static_cast<mgfx::scene::TextureIndex>(scene.textures.size());
        scene.textures.push_back(makeSciFiPanelNormalTexture(res, texSeed, 102u));

        set.panelMrao = static_cast<mgfx::scene::TextureIndex>(scene.textures.size());
        scene.textures.push_back(makeSciFiPanelMraoTexture(res, texSeed, 103u));
    }

    if (demand.floorDeck) {
        set.floorDeckNormal = static_cast<mgfx::scene::TextureIndex>(scene.textures.size());
        scene.textures.push_back(makeSciFiDeckNormalTexture(res, texSeed, 104u));

        set.floorDeckMrao = static_cast<mgfx::scene::TextureIndex>(scene.textures.size());
        scene.textures.push_back(makeSciFiDeckMraoTexture(res, texSeed, 105u));
    }

    if (demand.zenSand) {
        set.zenSandNormal = static_cast<mgfx::scene::TextureIndex>(scene.textures.size());
        scene.textures.push_back(makeZenRakedSandNormalTexture(res, texSeed, 108u));

        set.zenSandMrao = static_cast<mgfx::scene::TextureIndex>(scene.textures.size());
        scene.textures.push_back(makeZenRakedSandMraoTexture(res, texSeed, 109u));
    }

    if (demand.spaceBackdrop && config.hasExteriorBackdrop) {
        set.spaceBackdropEmissive = static_cast<mgfx::scene::TextureIndex>(scene.textures.size());
        scene.textures.push_back(makeSpaceBackdropEmissiveTexture(res, texSeed, 106u));
    }

    return set;
}

ProceduralDecorationTextureSet attachProceduralDecorationTextures(
    mgfx::scene::Scene& scene,
    std::uint32_t resolution,
    std::uint64_t seed,
    const ProceduralDecorationTextureDemand& demand) {
    ProceduralDecorationTextureSet set;
    const std::uint32_t res = std::clamp(resolution, 16u, 512u);

    if (demand.crystals) {
        set.crystalNormal = static_cast<mgfx::scene::TextureIndex>(scene.textures.size());
        scene.textures.push_back(makeCrystalFacetNormalTexture(res, seed, 201u));

        set.crystalMrao = static_cast<mgfx::scene::TextureIndex>(scene.textures.size());
        scene.textures.push_back(makeCrystalFacetMraoTexture(res, seed, 202u));

        set.crystalIridescenceThickness = static_cast<mgfx::scene::TextureIndex>(scene.textures.size());
        scene.textures.push_back(makeCrystalIridescenceThicknessTexture(res, seed, 205u));
    }

    if (demand.foliage) {
        set.foliageNormal = static_cast<mgfx::scene::TextureIndex>(scene.textures.size());
        scene.textures.push_back(makeBotanyFoliageNormalTexture(res, seed, 203u));

        set.foliageMrao = static_cast<mgfx::scene::TextureIndex>(scene.textures.size());
        scene.textures.push_back(makeBotanyFoliageMraoTexture(res, seed, 204u));
    }

    return set;
}

}  // namespace mdojo::procedural
