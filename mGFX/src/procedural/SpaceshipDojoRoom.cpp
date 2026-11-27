//
// mgfx/src/procedural/SpaceshipDojoRoom.cpp — Parallel Procedural Spaceship
// Temple Meditation Zen Dojo & Garden Scene Generator + Algebraic Extension Ring.
//

#include "mgfx/procedural/SpaceshipDojoRoom.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numbers>
#include <numeric>
#include <type_traits>

#include "mgfx/scene/EmbeddedImageStore.h"
#include "mgfx/scene/EmbeddedSceneSourcesGuard.h"

namespace mgfx::procedural {

// Dismissing a source guard immediately before return is safe only when the
// returned object (including the Scene-only wrappers) cannot fail to move.
static_assert(std::is_nothrow_move_constructible_v<ProceduralRoomState>);
static_assert(std::is_nothrow_move_constructible_v<ProceduralTempleComplexState>);
static_assert(std::is_nothrow_move_constructible_v<scene::Scene>);
static_assert(std::is_nothrow_move_constructible_v<std::string>);
static_assert(std::is_nothrow_move_assignable_v<std::string>);

namespace {

constexpr float kPi    = std::numbers::pi_v<float>;
constexpr float kTwoPi = 2.0f * std::numbers::pi_v<float>;
constexpr float kPhiInv = 0.6180339887498948482f; // (sqrt(5) - 1) / 2
constexpr float kGoldenAngleRad = 2.39996322972865332f; // 137.50776405 deg

constexpr float saturate(float x) noexcept {
    return std::clamp(x, 0.0f, 1.0f);
}

constexpr float smoothstep01(float t) noexcept {
    t = saturate(t);
    return t * t * (3.0f - 2.0f * t);
}

constexpr float quinticFade(float t) noexcept {
    t = saturate(t);
    return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);
}

constexpr float smoothMinPoly(float a, float b, float k) noexcept {
    if (k <= 1e-5f) return std::min(a, b);
    const float h = std::clamp(0.5f + 0.5f * (b - a) / k, 0.0f, 1.0f);
    return glm::mix(b, a, h) - k * h * (1.0f - h);
}

constexpr std::int32_t positiveMod(std::int32_t x, std::int32_t m) noexcept {
    if (m <= 0) return 0;
    const std::int32_t r = x % m;
    return r < 0 ? (r + m) : r;
}

math::vec3 safeNormalize(const math::vec3& v, const math::vec3& fallback = math::vec3(0.0f, 1.0f, 0.0f)) noexcept {
    const float lenSq = glm::dot(v, v);
    if (!(lenSq > 1e-12f) || !std::isfinite(lenSq)) {
        return fallback;
    }
    return v * (1.0f / std::sqrt(lenSq));
}

// Gram-Schmidt orthonormal tangent guaranteed to satisfy AssetValidation's
// strict unit-length and |dot(N, T)| <= 0.999 invariants.
math::vec4 makeOrthonormalTangent(const math::vec3& unitNormal,
                                  const math::vec3& rawTangentDir,
                                  float handedness = 1.0f) noexcept {
    math::vec3 t = rawTangentDir - unitNormal * glm::dot(unitNormal, rawTangentDir);
    float lenSq = glm::dot(t, t);
    if (!(lenSq > 1e-8f) || !std::isfinite(lenSq)) {
        const math::vec3 axis = (std::abs(unitNormal.y) < 0.9f)
            ? math::vec3(0.0f, 1.0f, 0.0f)
            : math::vec3(1.0f, 0.0f, 0.0f);
        t = glm::cross(axis, unitNormal);
        lenSq = glm::dot(t, t);
    }
    t *= (1.0f / std::sqrt(std::max(lenSq, 1e-12f)));
    const float w = (handedness < 0.0f) ? -1.0f : 1.0f;
    return math::vec4(t.x, t.y, t.z, w);
}

// Evaluates a 3-lobe + cavity AO lighting model for `LeanBakedUnlit` mode.
math::vec4 computeBakedVertexLighting(const math::vec3& worldPos,
                                      const math::vec3& worldNormal,
                                      const math::vec4& baseVertexColor) noexcept {
    const math::vec3 N = safeNormalize(worldNormal);
    const math::vec3 keyDir  = safeNormalize(math::vec3(0.35f, 0.88f, 0.30f));
    const math::vec3 fillDir = safeNormalize(math::vec3(-0.45f, 0.35f, -0.65f));
    const math::vec3 rimDir  = safeNormalize(math::vec3(0.0f, -0.85f, 0.52f));

    const float keyNdotL  = std::max(glm::dot(N, keyDir), 0.0f);
    const float fillNdotL = std::max(glm::dot(N, fillDir), 0.0f);
    const float rimNdotL  = std::max(glm::dot(N, rimDir), 0.0f);
    const float skyHemi   = 0.5f * N.y + 0.5f;

    // Subtle spatial cavity AO near floor/wall corners
    const float floorProximity = saturate((worldPos.y + 2.3f) * 0.6f);
    const float cavityAo = 0.68f + 0.32f * floorProximity;

    const math::vec3 irradiance =
        (math::vec3(0.18f, 0.22f, 0.30f) * skyHemi +
         math::vec3(0.95f, 0.92f, 0.86f) * (0.65f * keyNdotL) +
         math::vec3(0.35f, 0.55f, 0.85f) * (0.30f * fillNdotL) +
         math::vec3(0.80f, 0.25f, 0.20f) * (0.15f * rimNdotL)) * cavityAo;

    const math::vec3 lit = glm::clamp(math::vec3(baseVertexColor) * irradiance, math::vec3(0.04f), math::vec3(1.5f));
    return math::vec4(lit, baseVertexColor.w);
}

// Helper for building validated procedural meshes with automatic non-degenerate
// triangle filtering, per-bay MeshChunk generation, and LeanBakedUnlit support.
struct MeshBuilder {
    scene::MeshData mesh;
    bool            bakeUnlitLighting = false;

    explicit MeshBuilder(std::string name, bool bakeUnlit = false)
        : bakeUnlitLighting(bakeUnlit) {
        mesh.name = std::move(name);
    }

    std::uint32_t addVertex(const math::vec3& pos,
                            const math::vec3& norm,
                            const math::vec2& uv,
                            const math::vec3& rawTan = math::vec3(1.0f, 0.0f, 0.0f),
                            const math::vec4& color = math::vec4(1.0f),
                            float tanSign = 1.0f) {
        scene::Vertex v{};
        v.position = pos;
        v.normal   = safeNormalize(norm);
        v.uv       = uv;
        v.color    = bakeUnlitLighting ? computeBakedVertexLighting(pos, v.normal, color) : color;
        v.tangent  = makeOrthonormalTangent(v.normal, rawTan, tanSign);
        const auto idx = static_cast<std::uint32_t>(mesh.vertices.size());
        mesh.vertices.push_back(v);
        return idx;
    }

    void addTriangle(std::uint32_t i0, std::uint32_t i1, std::uint32_t i2) {
        if (i0 == i1 || i1 == i2 || i2 == i0) return;
        const math::vec3& p0 = mesh.vertices[i0].position;
        const math::vec3& p1 = mesh.vertices[i1].position;
        const math::vec3& p2 = mesh.vertices[i2].position;
        const math::vec3 crossProd = glm::cross(p1 - p0, p2 - p0);
        if (!(glm::dot(crossProd, crossProd) > 1e-11f)) {
            return; // Reject degenerate triangles before AssetValidation sees them
        }
        mesh.indices.push_back(i0);
        mesh.indices.push_back(i1);
        mesh.indices.push_back(i2);
    }

    void addQuad(std::uint32_t i0, std::uint32_t i1, std::uint32_t i2, std::uint32_t i3) {
        addTriangle(i0, i1, i2);
        addTriangle(i0, i2, i3);
    }

    // Appends an axis-aligned or oriented box with outward normals and UVs.
    void addBox(const math::vec3& center,
                const math::vec3& halfExtents,
                const math::mat4& transform = math::mat4(1.0f),
                float uvScale = 0.25f,
                const math::vec4& color = math::vec4(1.0f)) {
        struct Face {
            math::vec3 normal;
            math::vec3 tangent;
            math::vec3 bitangent;
        };
        static constexpr std::array<Face, 6> kFaces = {{
            {{ 0.0f,  0.0f,  1.0f}, { 1.0f,  0.0f,  0.0f}, { 0.0f,  1.0f,  0.0f}},
            {{ 0.0f,  0.0f, -1.0f}, {-1.0f,  0.0f,  0.0f}, { 0.0f,  1.0f,  0.0f}},
            {{ 1.0f,  0.0f,  0.0f}, { 0.0f,  0.0f, -1.0f}, { 0.0f,  1.0f,  0.0f}},
            {{-1.0f,  0.0f,  0.0f}, { 0.0f,  0.0f,  1.0f}, { 0.0f,  1.0f,  0.0f}},
            {{ 0.0f,  1.0f,  0.0f}, { 1.0f,  0.0f,  0.0f}, { 0.0f,  0.0f, -1.0f}},
            {{ 0.0f, -1.0f,  0.0f}, { 1.0f,  0.0f,  0.0f}, { 0.0f,  0.0f,  1.0f}},
        }};

        const math::mat3 linear = math::mat3(transform);
        const float det = glm::determinant(linear);
        const bool flipWinding = (det < 0.0f);
        const math::mat3 normalMat = glm::transpose(glm::inverse(linear));

        for (const auto& f : kFaces) {
            const math::vec3 wn = safeNormalize(normalMat * f.normal);
            const math::vec3 wt = safeNormalize(linear * f.tangent);
            const float uSpan = glm::length(f.tangent * halfExtents) * 2.0f * uvScale;
            const float vSpan = glm::length(f.bitangent * halfExtents) * 2.0f * uvScale;

            const std::array<math::vec2, 4> corners = {{
                {-1.0f, -1.0f}, { 1.0f, -1.0f}, { 1.0f,  1.0f}, {-1.0f,  1.0f}
            }};
            std::array<std::uint32_t, 4> idx{};
            for (std::size_t c = 0; c < 4; ++c) {
                const math::vec3 localP = center +
                    (f.normal + f.tangent * corners[c].x + f.bitangent * corners[c].y) * halfExtents;
                const math::vec3 worldP = math::vec3(transform * math::vec4(localP, 1.0f));
                const math::vec2 uv((corners[c].x * 0.5f + 0.5f) * uSpan,
                                    (corners[c].y * 0.5f + 0.5f) * vSpan);
                idx[c] = addVertex(worldP, wn, uv, wt, color, flipWinding ? -1.0f : 1.0f);
            }
            if (flipWinding) {
                addQuad(idx[0], idx[3], idx[2], idx[1]);
            } else {
                addQuad(idx[0], idx[1], idx[2], idx[3]);
            }
        }
    }

    // Appends another MeshData transformed by `transform` (for static mesh baking).
    void appendTransformedMesh(const scene::MeshData& src,
                               const math::mat4& transform,
                               const math::vec4& colorTint = math::vec4(1.0f)) {
        const math::mat3 linear = math::mat3(transform);
        const float det = glm::determinant(linear);
        const bool flipWinding = (det < 0.0f);
        const math::mat3 normalMat = glm::transpose(glm::inverse(linear));
        const auto baseVertex = static_cast<std::uint32_t>(mesh.vertices.size());

        for (const auto& sv : src.vertices) {
            const math::vec3 wp = math::vec3(transform * math::vec4(sv.position, 1.0f));
            const math::vec3 wn = safeNormalize(normalMat * sv.normal);
            const math::vec3 wt = safeNormalize(linear * math::vec3(sv.tangent));
            const float sign = flipWinding ? -sv.tangent.w : sv.tangent.w;
            addVertex(wp, wn, sv.uv, wt, sv.color * colorTint, sign);
        }
        for (std::size_t i = 0; i + 2 < src.indices.size(); i += 3) {
            const std::uint32_t i0 = baseVertex + src.indices[i + 0];
            const std::uint32_t i1 = baseVertex + src.indices[i + 1];
            const std::uint32_t i2 = baseVertex + src.indices[i + 2];
            if (flipWinding) {
                addTriangle(i0, i2, i1);
            } else {
                addTriangle(i0, i1, i2);
            }
        }
    }

    // Finalizes `MeshChunk` spatial bounding spheres (partitioned into chunks of
    // at most `maxTrianglesPerChunk` triangles for per-bay frustum/HZB culling).
    scene::MeshData build(std::uint32_t maxTrianglesPerChunk = 2048U) {
        mesh.chunks.clear();
        const auto totalIndices = static_cast<std::uint32_t>(mesh.indices.size());
        const std::uint32_t indicesPerChunk = std::max(3U, maxTrianglesPerChunk * 3U);

        for (std::uint32_t first = 0; first < totalIndices; first += indicesPerChunk) {
            const std::uint32_t count = std::min(indicesPerChunk, totalIndices - first);
            math::vec3 bmin( 1e30f);
            math::vec3 bmax(-1e30f);
            for (std::uint32_t k = first; k < first + count; ++k) {
                const math::vec3& p = mesh.vertices[mesh.indices[k]].position;
                bmin = glm::min(bmin, p);
                bmax = glm::max(bmax, p);
            }
            const math::vec3 center = 0.5f * (bmin + bmax);
            float maxRadSq = 0.0f;
            for (std::uint32_t k = first; k < first + count; ++k) {
                const math::vec3 d = mesh.vertices[mesh.indices[k]].position - center;
                maxRadSq = std::max(maxRadSq, glm::dot(d, d));
            }
            scene::MeshChunk chunk{};
            chunk.firstIndex = first;
            chunk.indexCount = count;
            chunk.bounds     = math::BoundingSphere{center, std::sqrt(std::max(maxRadSq, 1e-6f))};
            mesh.chunks.push_back(chunk);
        }
        return std::move(mesh);
    }
};

} // namespace

// ─── SubspaceAnchor Matrix Construction ─────────────────────────────────────
math::mat4 SubspaceAnchor::localToWorldMatrix(float uniformScale) const noexcept {
    const math::vec3 N = safeNormalize(normal, math::vec3(0.0f, 1.0f, 0.0f));
    const math::vec4 T4 = makeOrthonormalTangent(N, tangent, 1.0f);
    const math::vec3 T(T4.x, T4.y, T4.z);
    const math::vec3 B = safeNormalize(glm::cross(N, T), math::vec3(0.0f, 0.0f, 1.0f));

    math::mat4 m(1.0f);
    m[0] = math::vec4(T * uniformScale, 0.0f);
    m[1] = math::vec4(N * uniformScale, 0.0f);
    m[2] = math::vec4(B * uniformScale, 0.0f);
    m[3] = math::vec4(position, 1.0f);
    return m;
}

// ─── KeepoutIdeal Implementation ────────────────────────────────────────────
float KeepoutIdeal::evaluateSdf(const math::vec3& p) const noexcept {
    // 1. Central longitudinal player combat/meditation corridor:
    //    |x| < corridorHalfWidthX and y in [floorY - 0.10, ceilingY]
    const float dxCorridor = std::abs(p.x) - corridorHalfWidthX;
    const float dyCorridor = std::max(floorY - 0.10f - p.y, p.y - ceilingY);
    const float dCorridor  = std::max(dxCorridor, dyCorridor);

    // 2. Entry and exit bulkhead portal clearance boxes near zMin and zMax:
    const float dzEntry = (p.z - zMin) - portalMarginZ;
    const float dzExit  = (zMax - p.z) - portalMarginZ;
    const float dPortalZ = -std::min(dzEntry, dzExit); // negative when within portalMarginZ of ends
    const float dxPortal = std::abs(p.x) - portalCorridorHalfWidthX;
    const float dPortal  = std::max(dPortalZ, std::max(dxPortal, dyCorridor));

    float dMin = std::min(dCorridor, dPortal);

    // 3. Optional lateral ±X transept portal corridors at room midpoint zMid:
    if (starboardPortalOpen || portPortalOpen) {
        const float zMid      = 0.5f * (zMin + zMax);
        const float dzLateral = std::abs(p.z - zMid) - portalCorridorHalfWidthX;
        if (starboardPortalOpen) {
            const float dxStarboard = -p.x; // negative for p.x > 0
            dMin = std::min(dMin, std::max(dxStarboard, std::max(dzLateral, dyCorridor)));
        }
        if (portPortalOpen) {
            const float dxPort = p.x; // negative for p.x < 0
            dMin = std::min(dMin, std::max(dxPort, std::max(dzLateral, dyCorridor)));
        }
    }

    return dMin;
}

// ─── DojoNoise Implementation ───────────────────────────────────────────────
float DojoNoise::quasiPeriodicWave(float x, std::uint64_t seed) noexcept {
    const float phase0 = DojoHash::uniformRange(DojoHash::deriveSeed(seed, 0x51505730ULL, 0), 0.0f, kTwoPi);
    const float phase1 = DojoHash::uniformRange(DojoHash::deriveSeed(seed, 0x51505731ULL, 1), 0.0f, kTwoPi);
    const float w0 = std::cos(kTwoPi * kPhiInv * x + phase0);
    const float w1 = std::cos(kTwoPi * (kPhiInv * kPhiInv) * x + phase1);
    return (w0 + 0.5f * w1) * (1.0f / 1.5f);
}

float DojoNoise::periodicGradient2D(float x, float y,
                                    std::int32_t periodX, std::int32_t periodY,
                                    std::uint64_t seed) noexcept {
    periodX = std::max(1, periodX);
    periodY = std::max(1, periodY);

    const float fx = std::floor(x);
    const float fy = std::floor(y);
    const auto ix0 = static_cast<std::int32_t>(fx);
    const auto iy0 = static_cast<std::int32_t>(fy);
    const float tx = x - fx;
    const float ty = y - fy;

    const std::int32_t x0 = positiveMod(ix0,     periodX);
    const std::int32_t x1 = positiveMod(ix0 + 1, periodX);
    const std::int32_t y0 = positiveMod(iy0,     periodY);
    const std::int32_t y1 = positiveMod(iy0 + 1, periodY);

    auto gradDot = [&](std::int32_t gx, std::int32_t gy, float dx, float dy) noexcept -> float {
        const std::uint64_t h = DojoHash::lattice2D(gx, gy, seed);
        const float angle = DojoHash::uniform01(h) * kTwoPi;
        return std::cos(angle) * dx + std::sin(angle) * dy;
    };

    const float n00 = gradDot(x0, y0, tx,        ty);
    const float n10 = gradDot(x1, y0, tx - 1.0f, ty);
    const float n01 = gradDot(x0, y1, tx,        ty - 1.0f);
    const float n11 = gradDot(x1, y1, tx - 1.0f, ty - 1.0f);

    const float u = quinticFade(tx);
    const float v = quinticFade(ty);
    const float nx0 = glm::mix(n00, n10, u);
    const float nx1 = glm::mix(n01, n11, u);
    return glm::mix(nx0, nx1, v);
}

float DojoNoise::periodicFbm2D(float u, float v,
                               std::int32_t basePeriod,
                               std::int32_t octaves,
                               float lacunarity,
                               float gain,
                               std::uint64_t seed) noexcept {
    basePeriod = std::max(1, basePeriod);
    octaves    = std::clamp(octaves, 1, 8);
    float sum  = 0.0f;
    float amp  = 0.5f;
    float norm = 0.0f;
    float freq = static_cast<float>(basePeriod);

    for (std::int32_t o = 0; o < octaves; ++o) {
        const std::int32_t p = std::max(1, static_cast<std::int32_t>(std::round(freq)));
        const std::uint64_t octSeed = DojoHash::deriveSeed(seed, 0x46424D32ULL, static_cast<std::uint64_t>(o));
        sum  += amp * periodicGradient2D(u * static_cast<float>(p), v * static_cast<float>(p), p, p, octSeed);
        norm += amp;
        amp  *= gain;
        freq *= lacunarity;
    }
    return (norm > 1e-6f) ? (sum / norm) : 0.0f;
}

math::vec3 DojoNoise::periodicWorley2D(float u, float v,
                                       std::int32_t cellsPerAxis,
                                       std::uint64_t seed) noexcept {
    cellsPerAxis = std::max(1, cellsPerAxis);
    const float x = u * static_cast<float>(cellsPerAxis);
    const float y = v * static_cast<float>(cellsPerAxis);
    const auto ix = static_cast<std::int32_t>(std::floor(x));
    const auto iy = static_cast<std::int32_t>(std::floor(y));

    float f1 = 1e9f;
    float f2 = 1e9f;
    float bestCellHash = 0.0f;

    for (std::int32_t dy = -1; dy <= 1; ++dy) {
        for (std::int32_t dx = -1; dx <= 1; ++dx) {
            const std::int32_t cx = positiveMod(ix + dx, cellsPerAxis);
            const std::int32_t cy = positiveMod(iy + dy, cellsPerAxis);
            const std::uint64_t h = DojoHash::lattice2D(cx, cy, seed);
            const float jx = DojoHash::uniformRange(h, 0.12f, 0.88f);
            const float jy = DojoHash::uniformRange(DojoHash::splitMix64(h), 0.12f, 0.88f);

            const float px = static_cast<float>(ix + dx) + jx;
            const float py = static_cast<float>(iy + dy) + jy;
            const float dist = std::hypot(x - px, y - py);
            if (dist < f1) {
                f2 = f1;
                f1 = dist;
                bestCellHash = DojoHash::uniform01(DojoHash::splitMix64(h ^ 0x9E3779B9ULL));
            } else if (dist < f2) {
                f2 = dist;
            }
        }
    }
    return math::vec3(f1, f2, bestCellHash);
}

float DojoNoise::gradient3D(const math::vec3& p, std::uint64_t seed) noexcept {
    const float fx = std::floor(p.x);
    const float fy = std::floor(p.y);
    const float fz = std::floor(p.z);
    const auto ix = static_cast<std::int32_t>(fx);
    const auto iy = static_cast<std::int32_t>(fy);
    const auto iz = static_cast<std::int32_t>(fz);
    const float tx = p.x - fx;
    const float ty = p.y - fy;
    const float tz = p.z - fz;

    const float u = quinticFade(tx);
    const float v = quinticFade(ty);
    const float w = quinticFade(tz);

    auto sampleCorner = [&](std::int32_t dx, std::int32_t dy, std::int32_t dz) noexcept -> float {
        const std::uint64_t h = DojoHash::lattice3D(ix + dx, iy + dy, iz + dz, seed);
        return DojoHash::uniformRange(h, -1.0f, 1.0f);
    };

    const float c000 = sampleCorner(0, 0, 0);
    const float c100 = sampleCorner(1, 0, 0);
    const float c010 = sampleCorner(0, 1, 0);
    const float c110 = sampleCorner(1, 1, 0);
    const float c001 = sampleCorner(0, 0, 1);
    const float c101 = sampleCorner(1, 0, 1);
    const float c011 = sampleCorner(0, 1, 1);
    const float c111 = sampleCorner(1, 1, 1);

    const float c00 = glm::mix(c000, c100, u);
    const float c10 = glm::mix(c010, c110, u);
    const float c01 = glm::mix(c001, c101, u);
    const float c11 = glm::mix(c011, c111, u);
    const float c0  = glm::mix(c00, c10, v);
    const float c1  = glm::mix(c01, c11, v);
    return glm::mix(c0, c1, w);
}

float DojoNoise::fbm3D(const math::vec3& p, std::int32_t octaves, std::uint64_t seed) noexcept {
    octaves   = std::clamp(octaves, 1, 8);
    float sum = 0.0f;
    float amp = 0.5f;
    float norm = 0.0f;
    math::vec3 q = p;
    for (std::int32_t o = 0; o < octaves; ++o) {
        sum  += amp * gradient3D(q, DojoHash::deriveSeed(seed, 0x46424D33ULL, static_cast<std::uint64_t>(o)));
        norm += amp;
        q    *= 2.03f;
        amp  *= 0.5f;
    }
    return (norm > 1e-6f) ? (sum / norm) : 0.0f;
}

float DojoNoise::evaluateKaresansuiHeight(
    math::vec2 uv,
    const std::vector<math::vec3>& stoneCentersAndRadiiUV,
    float rakeFreq,
    float decayGamma,
    float amplitude) noexcept {
    // Wrap UV into [0, 1)
    const float ux = uv.x - std::floor(uv.x);
    const float uy = uv.y - std::floor(uv.y);

    // Evaluate smooth-min 2D SDF d_SDF(u) around all placed meditation stones on the torus
    float dSdf = 10.0f;
    for (const auto& stone : stoneCentersAndRadiiUV) {
        float dx = std::abs(ux - stone.x);
        float dy = std::abs(uy - stone.y);
        if (dx > 0.5f) dx = 1.0f - dx;
        if (dy > 0.5f) dy = 1.0f - dy;
        const float distToStone = std::max(0.0f, std::hypot(dx, dy) - stone.z);
        dSdf = smoothMinPoly(dSdf, distToStone, 0.045f);
    }

    const float expWeight = (stoneCentersAndRadiiUV.empty())
        ? 0.0f
        : std::exp(-decayGamma * std::max(0.0f, dSdf));
    const float ringWave   = std::sin(rakeFreq * dSdf);
    const float linearWave = std::sin(rakeFreq * ux);

    // Exact Kare-sansui SDF-modulated wave equation:
    //   h(u) = A sin(k_rake d_SDF(u)) e^(-gamma d_SDF(u))
    //        + (1 - e^(-gamma d_SDF(u))) A sin(k_rake u_x)
    return amplitude * (ringWave * expWeight + (1.0f - expWeight) * linearWave);
}

// ─── Procedural PBR Texture Synthesis ───────────────────────────────────────
namespace {

std::uint8_t floatToByte(float v) noexcept {
    return static_cast<std::uint8_t>(std::clamp( std::round(saturate(v) * 255.0f), 0.0f, 255.0f));
}

void writePixel(ProceduralTextureBuffer& buf, std::uint32_t x, std::uint32_t y,
                float r, float g, float b, float a = 1.0f) noexcept {
    const std::size_t idx = (static_cast<std::size_t>(y) * buf.width + x) * 4U;
    buf.rgba[idx + 0] = floatToByte(r);
    buf.rgba[idx + 1] = floatToByte(g);
    buf.rgba[idx + 2] = floatToByte(b);
    buf.rgba[idx + 3] = floatToByte(a);
}

// Converts a scalar heightfield [0,1] into an analytic tangent-space normal map.
void buildNormalMapFromHeightfield(const std::vector<float>& heightField,
                                   std::uint32_t res,
                                   float bumpStrength,
                                   ProceduralTextureBuffer& outNormal) {
    outNormal.width  = res;
    outNormal.height = res;
    outNormal.sRGB   = false;
    outNormal.role   = scene::TextureSource::Role::Normal;
    outNormal.rgba.resize(static_cast<std::size_t>(res) * res * 4U);

    const float scale = bumpStrength * static_cast<float>(res) * 0.125f;
    for (std::uint32_t y = 0; y < res; ++y) {
        const std::uint32_t yPrev = (y + res - 1U) % res;
        const std::uint32_t yNext = (y + 1U) % res;
        for (std::uint32_t x = 0; x < res; ++x) {
            const std::uint32_t xPrev = (x + res - 1U) % res;
            const std::uint32_t xNext = (x + 1U) % res;

            const float hL = heightField[static_cast<std::size_t>(y) * res + xPrev];
            const float hR = heightField[static_cast<std::size_t>(y) * res + xNext];
            const float hD = heightField[static_cast<std::size_t>(yPrev) * res + x];
            const float hU = heightField[static_cast<std::size_t>(yNext) * res + x];

            const float dHdU = (hR - hL) * 0.5f;
            const float dHdV = (hU - hD) * 0.5f;
            const math::vec3 n = safeNormalize(math::vec3(-scale * dHdU, -scale * dHdV, 1.0f));
            writePixel(outNormal, x, y, n.x * 0.5f + 0.5f, n.y * 0.5f + 0.5f, n.z * 0.5f + 0.5f, 1.0f);
        }
    }
}

std::vector<math::vec3> makeDefaultMeditationStoneUVs(std::uint64_t seed) {
    std::vector<math::vec3> stones;
    stones.reserve(3);
    stones.push_back(math::vec3(
        DojoHash::uniformRange(DojoHash::deriveSeed(seed, 0x53544E30ULL, 0), 0.24f, 0.36f),
        DojoHash::uniformRange(DojoHash::deriveSeed(seed, 0x53544E30ULL, 1), 0.28f, 0.44f),
        0.075f));
    stones.push_back(math::vec3(
        DojoHash::uniformRange(DojoHash::deriveSeed(seed, 0x53544E31ULL, 2), 0.62f, 0.76f),
        DojoHash::uniformRange(DojoHash::deriveSeed(seed, 0x53544E31ULL, 3), 0.54f, 0.72f),
        0.062f));
    stones.push_back(math::vec3(
        DojoHash::uniformRange(DojoHash::deriveSeed(seed, 0x53544E32ULL, 4), 0.44f, 0.56f),
        DojoHash::uniformRange(DojoHash::deriveSeed(seed, 0x53544E32ULL, 5), 0.20f, 0.34f),
        0.048f));
    return stones;
}

} // namespace

ProceduralTextureBuffer makeZenRakedSandNormalTexture(
    std::uint32_t resolution,
    std::uint64_t seed,
    const std::vector<math::vec3>& stoneCentersAndRadiiUV,
    float wearAndWeathering) {
    const std::uint32_t res = std::max(16U, resolution);
    const auto stones = stoneCentersAndRadiiUV.empty()
        ? makeDefaultMeditationStoneUVs(seed)
        : stoneCentersAndRadiiUV;

    std::vector<float> heightField(static_cast<std::size_t>(res) * res, 0.5f);
    const float invRes = 1.0f / static_cast<float>(res);
    const float rakeFreq = 12.0f * kTwoPi; // 12 periodic rake ridges per tile

    for (std::uint32_t y = 0; y < res; ++y) {
        const float v = (static_cast<float>(y) + 0.5f) * invRes;
        for (std::uint32_t x = 0; x < res; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) * invRes;
            const float wave = DojoNoise::evaluateKaresansuiHeight(
                math::vec2(u, v), stones, rakeFreq, 8.5f, 1.0f);
            const float grain = DojoNoise::periodicFbm2D(
                u, v, 16, 3, 2.0f, 0.5f, DojoHash::deriveSeed(seed, 0x47524EULL, 0));
            heightField[static_cast<std::size_t>(y) * res + x] =
                0.5f + 0.38f * wave + (0.08f + 0.06f * wearAndWeathering) * grain;
        }
    }

    ProceduralTextureBuffer normalBuf{};
    normalBuf.name = "ZenRakedGravelBasin_normal";
    buildNormalMapFromHeightfield(heightField, res, 2.35f, normalBuf);
    return normalBuf;
}

ProceduralMaterialTextures synthesizeDojoMaterialTextures(
    DojoMaterialKind kind,
    std::uint64_t seed,
    DojoPerformanceTier tier,
    float wearAndWeathering) {
    const std::uint32_t res = textureResolutionForTier(tier);
    const std::uint64_t matSeed = DojoHash::deriveSeed(seed, 0x4D4154544558ULL, static_cast<std::uint64_t>(kind));
    wearAndWeathering = saturate(wearAndWeathering);

    static constexpr std::array<const char*, 12> kMaterialNames = {{
        "CosmicBackdrop",
        "HullTitaniumPlate",
        "BulkheadDoorAlloy",
        "CrimsonPlasmaLight",
        "BlueSteelLouver",
        "WalkwayTatamiStone",
        "ZenRakedGravelBasin",
        "OverheadSkylightHex",
        "PiezoelectricCrystal",
        "CyberZenBambooFoliage",
        "MossBasaltZenStone",
        "HolographicMandala",
    }};

    ProceduralMaterialTextures out{};
    out.materialName = kMaterialNames[static_cast<std::size_t>(kind)];

    auto initTex = [&](ProceduralTextureBuffer& buf, const char* suffix, bool srgb,
                       scene::TextureSource::Role role) {
        buf.name   = out.materialName + "_" + suffix;
        buf.width  = res;
        buf.height = res;
        buf.sRGB   = srgb;
        buf.role   = role;
        buf.rgba.resize(static_cast<std::size_t>(res) * res * 4U, 0U);
    };

    initTex(out.baseColor,         "albedo",   true,  scene::TextureSource::Role::Color);
    initTex(out.normal,            "normal",   false, scene::TextureSource::Role::Normal);
    initTex(out.metallicRoughness, "orm",      false, scene::TextureSource::Role::ScalarData);
    initTex(out.emissive,          "emissive", true,  scene::TextureSource::Role::Color);

    std::vector<float> heightField(static_cast<std::size_t>(res) * res, 0.5f);
    const float invRes = 1.0f / static_cast<float>(res);
    float bumpStrength = 1.4f;

    const auto stones = (kind == DojoMaterialKind::ZenRakedGravelBasin)
        ? makeDefaultMeditationStoneUVs(matSeed)
        : std::vector<math::vec3>{};

    for (std::uint32_t y = 0; y < res; ++y) {
        const float v = (static_cast<float>(y) + 0.5f) * invRes;
        for (std::uint32_t x = 0; x < res; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) * invRes;
            const std::size_t idx = static_cast<std::size_t>(y) * res + x;

            const float fbmLow  = DojoNoise::periodicFbm2D(u, v, 4,  3, 2.0f, 0.5f, matSeed);
            const float fbmHigh = DojoNoise::periodicFbm2D(u, v, 12, 3, 2.0f, 0.5f, matSeed ^ 0x12345ULL);
            const math::vec3 worley = DojoNoise::periodicWorley2D(u, v, 8, matSeed ^ 0x99887ULL);

            math::vec3 albedo(0.5f);
            float ao = 1.0f;
            float roughness = 0.5f;
            float metallic = 0.0f;
            math::vec3 emissive(0.0f);
            float h = 0.5f;

            switch (kind) {
                case DojoMaterialKind::CosmicBackdrop: {
                    const float nebula1 = saturate(0.5f + 0.8f * fbmLow);
                    const float nebula2 = saturate(0.5f + 0.8f * fbmHigh);
                    const float starField = std::exp(-worley.x * 26.0f);
                    albedo = math::vec3(0.015f, 0.025f, 0.055f)
                           + math::vec3(0.06f, 0.14f, 0.30f) * (nebula1 * nebula2)
                           + math::vec3(0.35f, 0.10f, 0.25f) * (nebula1 * (1.0f - nebula2));
                    const math::vec3 starColor = glm::mix(
                        math::vec3(0.75f, 0.88f, 1.0f),
                        math::vec3(1.0f, 0.82f, 0.65f),
                        worley.z);
                    emissive = albedo * 0.65f + starColor * starField * 1.4f;
                    albedo   = glm::clamp(albedo + starColor * starField, math::vec3(0.0f), math::vec3(1.0f));
                    roughness = 0.92f;
                    metallic  = 0.0f;
                    h = 0.5f + 0.1f * fbmLow;
                    bumpStrength = 0.25f;
                    break;
                }
                case DojoMaterialKind::HullTitaniumPlate: {
                    const float seamX = std::min( std::fmod(u * 4.0f, 1.0f), 1.0f - std::fmod(u * 4.0f, 1.0f));
                    const float seamY = std::min( std::fmod(v * 4.0f, 1.0f), 1.0f - std::fmod(v * 4.0f, 1.0f));
                    const float seam = smoothstep01(std::min(seamX, seamY) * 28.0f);
                    const float brush = DojoNoise::periodicGradient2D(u * 32.0f, v * 4.0f, 32, 4, matSeed);
                    const float panelTint = 0.88f + 0.12f * worley.z;
                    albedo = math::vec3(0.11f, 0.13f, 0.16f) * panelTint * (0.75f + 0.25f * seam)
                           + math::vec3(0.02f) * brush;
                    ao = 0.65f + 0.35f * seam;
                    roughness = std::clamp(0.32f + 0.16f * wearAndWeathering * (0.5f + fbmHigh) + (1.0f - seam) * 0.25f, 0.12f, 0.85f);
                    metallic  = 0.86f * seam;
                    h = 0.5f * seam + 0.08f * brush;
                    bumpStrength = 1.8f;
                    break;
                }
                case DojoMaterialKind::BulkheadDoorAlloy: {
                    const float chevron = std::abs(std::fmod(u * 4.0f + std::abs(v - 0.5f) * 2.0f, 1.0f) - 0.5f);
                    const float groove  = smoothstep01((chevron - 0.04f) * 22.0f);
                    albedo = glm::mix(math::vec3(0.14f, 0.11f, 0.09f),
                                      math::vec3(0.28f, 0.26f, 0.24f), groove)
                           + math::vec3(0.03f) * fbmHigh;
                    ao = 0.68f + 0.32f * groove;
                    roughness = std::clamp(0.26f + 0.15f * wearAndWeathering + (1.0f - groove) * 0.22f, 0.12f, 0.78f);
                    metallic  = 0.88f;
                    emissive  = math::vec3(0.95f, 0.45f, 0.12f) * (1.0f - groove) * 0.18f;
                    h = 0.35f + 0.45f * groove + 0.05f * fbmHigh;
                    bumpStrength = 2.0f;
                    break;
                }
                case DojoMaterialKind::CrimsonPlasmaLight: {
                    const float core = std::sin(v * kPi);
                    const float plasma = saturate(0.68f + 0.32f * fbmLow) * (0.55f + 0.45f * core);
                    albedo    = math::vec3(0.95f, 0.12f, 0.08f) * (0.6f + 0.4f * plasma);
                    emissive  = math::vec3(1.0f, 0.16f, 0.09f) * (0.55f + 0.45f * plasma);
                    roughness = 0.18f;
                    metallic  = 0.15f;
                    ao        = 1.0f;
                    h         = 0.5f + 0.2f * core;
                    bumpStrength = 0.6f;
                    break;
                }
                case DojoMaterialKind::BlueSteelLouver: {
                    // Combines brushed blue-steel sheen with subtle Kumiko geometric ribbing
                    const float kumikoA = std::abs(std::sin((u + v * 0.577f) * 6.0f * kPi));
                    const float kumikoB = std::abs(std::sin((u - v * 0.577f) * 6.0f * kPi));
                    const float rib     = smoothstep01(std::min(kumikoA, kumikoB) * 3.2f);
                    albedo = glm::mix(math::vec3(0.12f, 0.24f, 0.38f),
                                      math::vec3(0.20f, 0.38f, 0.58f), rib)
                           + math::vec3(0.03f) * fbmHigh;
                    ao = 0.78f + 0.22f * rib;
                    roughness = std::clamp(0.22f + 0.12f * wearAndWeathering + 0.08f * fbmHigh, 0.10f, 0.65f);
                    metallic  = 0.85f;
                    emissive  = math::vec3(0.12f, 0.45f, 0.78f) * (1.0f - rib) * 0.22f;
                    h = 0.4f + 0.35f * rib + 0.06f * fbmHigh;
                    bumpStrength = 1.5f;
                    break;
                }
                case DojoMaterialKind::WalkwayTatamiStone: {
                    const float slabX = smoothstep01(std::min(std::fmod(u * 2.0f, 1.0f), 1.0f - std::fmod(u * 2.0f, 1.0f)) * 30.0f);
                    const float slabY = smoothstep01(std::min(std::fmod(v * 4.0f, 1.0f), 1.0f - std::fmod(v * 4.0f, 1.0f)) * 30.0f);
                    const float border = slabX * slabY;
                    const float weave  = 0.5f + 0.5f * std::sin(u * 64.0f * kPi) * std::cos(v * 16.0f * kPi);
                    const math::vec3 basalt = math::vec3(0.18f, 0.19f, 0.21f) + math::vec3(0.04f) * fbmLow;
                    const math::vec3 tatami = math::vec3(0.32f, 0.29f, 0.22f) + math::vec3(0.04f) * weave;
                    albedo    = glm::mix(basalt * 0.65f, glm::mix(basalt, tatami, 0.38f), border);
                    ao        = 0.65f + 0.35f * border;
                    roughness = std::clamp(0.38f + 0.18f * weave + 0.12f * wearAndWeathering, 0.18f, 0.85f);
                    metallic  = 0.10f * (1.0f - border);
                    h         = 0.3f + 0.5f * border + 0.12f * weave;
                    bumpStrength = 1.9f;
                    break;
                }
                case DojoMaterialKind::ZenRakedGravelBasin: {
                    const float rakeWave = DojoNoise::evaluateKaresansuiHeight(
                        math::vec2(u, v), stones, 12.0f * kTwoPi, 8.5f, 1.0f);
                    const float ridge = 0.5f + 0.5f * rakeWave;
                    const float pebble = worley.x;
                    albedo = glm::mix(math::vec3(0.52f, 0.54f, 0.56f),
                                      math::vec3(0.76f, 0.77f, 0.79f), ridge)
                           + math::vec3(0.05f) * fbmHigh - math::vec3(0.04f) * pebble;
                    ao        = std::clamp(0.68f + 0.32f * ridge - 0.08f * pebble, 0.45f, 1.0f);
                    roughness = std::clamp(0.76f - 0.10f * ridge + 0.08f * fbmHigh, 0.55f, 0.94f);
                    metallic  = 0.02f;
                    h         = 0.5f + 0.38f * rakeWave + 0.09f * fbmHigh;
                    bumpStrength = 2.35f;
                    break;
                }
                case DojoMaterialKind::OverheadSkylightHex: {
                    const float hexCell = smoothstep01((worley.y - worley.x) * 6.5f);
                    albedo    = glm::mix(math::vec3(0.22f, 0.26f, 0.32f),
                                         math::vec3(0.88f, 0.94f, 1.00f), hexCell);
                    emissive  = math::vec3(0.78f, 0.90f, 1.00f) * hexCell * 0.85f;
                    ao        = 0.75f + 0.25f * hexCell;
                    roughness = glm::mix(0.45f, 0.18f, hexCell);
                    metallic  = glm::mix(0.78f, 0.05f, hexCell);
                    h         = 0.3f + 0.5f * hexCell;
                    bumpStrength = 1.2f;
                    break;
                }
                case DojoMaterialKind::PiezoelectricCrystal: {
                    const float facet = saturate(worley.y - worley.x);
                    const float vein  = saturate(0.5f + 0.5f * std::sin((u * 6.0f + fbmLow * 2.5f) * kTwoPi));
                    albedo    = glm::mix(math::vec3(0.18f, 0.78f, 0.92f),
                                         math::vec3(0.68f, 0.32f, 0.96f), worley.z)
                              * (0.75f + 0.25f * facet);
                    emissive  = glm::mix(math::vec3(0.10f, 0.85f, 0.95f),
                                         math::vec3(0.75f, 0.25f, 1.00f), vein) * (0.45f + 0.55f * facet);
                    ao        = 0.82f + 0.18f * facet;
                    roughness = std::clamp(0.08f + 0.10f * (1.0f - facet), 0.05f, 0.28f);
                    metallic  = 0.12f;
                    h         = 0.4f + 0.5f * facet + 0.1f * vein;
                    bumpStrength = 1.6f;
                    break;
                }
                case DojoMaterialKind::CyberZenBambooFoliage: {
                    const float nodeRing = std::exp(-std::pow(std::fmod(v * 4.0f, 1.0f) - 0.5f, 2.0f) * 180.0f);
                    const float fiber    = 0.5f + 0.5f * std::sin(u * 48.0f * kPi + fbmLow * 2.0f);
                    albedo    = glm::mix(math::vec3(0.16f, 0.44f, 0.20f),
                                         math::vec3(0.34f, 0.62f, 0.26f), fiber)
                              * (1.0f - 0.25f * nodeRing);
                    emissive  = math::vec3(0.12f, 0.88f, 0.58f) * nodeRing * 0.42f;
                    ao        = 0.76f + 0.24f * fiber;
                    roughness = std::clamp(0.32f + 0.18f * (1.0f - fiber), 0.20f, 0.68f);
                    metallic  = 0.04f;
                    h         = 0.45f + 0.25f * fiber + 0.30f * nodeRing;
                    bumpStrength = 1.4f;
                    break;
                }
                case DojoMaterialKind::MossBasaltZenStone: {
                    const float mossMask = smoothstep01((fbmLow + 0.22f * wearAndWeathering) * 1.4f);
                    const math::vec3 basalt = math::vec3(0.20f, 0.21f, 0.23f) * (0.75f + 0.25f * worley.x);
                    const math::vec3 moss   = math::vec3(0.18f, 0.42f, 0.16f) + math::vec3(0.05f) * fbmHigh;
                    albedo    = glm::mix(basalt, moss, mossMask);
                    ao        = std::clamp(0.62f + 0.38f * worley.x, 0.45f, 1.0f);
                    roughness = glm::mix(0.68f, 0.88f, mossMask);
                    metallic  = 0.03f * (1.0f - mossMask);
                    h         = 0.35f + 0.45f * worley.x + 0.20f * fbmHigh;
                    bumpStrength = 2.2f;
                    break;
                }
                case DojoMaterialKind::HolographicMandala: {
                    const float radial = std::hypot(u - 0.5f, v - 0.5f) * 2.0f;
                    const float rings  = 0.5f + 0.5f * std::cos(radial * 10.0f * kPi);
                    albedo    = glm::mix(math::vec3(0.95f, 0.72f, 0.22f),
                                         math::vec3(0.20f, 0.88f, 0.98f), rings);
                    emissive  = albedo * (0.65f + 0.35f * rings);
                    ao        = 1.0f;
                    roughness = 0.12f;
                    metallic  = 0.85f;
                    h         = 0.5f + 0.3f * rings;
                    bumpStrength = 0.8f;
                    break;
                }
            }

            heightField[idx] = h;
            writePixel(out.baseColor,         x, y, albedo.x, albedo.y, albedo.z, 1.0f);
            writePixel(out.metallicRoughness, x, y, ao, roughness, metallic, 1.0f);
            writePixel(out.emissive,          x, y, emissive.x, emissive.y, emissive.z, 1.0f);
        }
    }

    buildNormalMapFromHeightfield(heightField, res, bumpStrength, out.normal);
    return out;
}

// ─── Dihedral Bay Archetype Selection ───────────────────────────────────────
BayArchetypeKind evaluateBayArchetype(
    std::uint32_t bayIndex,
    std::int32_t sideSignX,
    const DojoRoomParams& params) noexcept {
    const std::uint32_t bayCount = std::max(1U, params.bayCount);
    std::uint32_t canonicalBay = bayIndex;
    std::int32_t  canonicalSide = (sideSignX < 0) ? -1 : 1;

    switch (params.symmetryOrbitMode) {
        case BaySymmetryOrbitMode::BilateralAndLongitudinal:
            canonicalBay  = std::min(bayIndex, bayCount - 1U - bayIndex);
            canonicalSide = 1;
            break;
        case BaySymmetryOrbitMode::BilateralOnly:
            canonicalSide = 1;
            break;
        case BaySymmetryOrbitMode::AsymmetricStochastic:
            break;
    }

    const float qpWave = DojoNoise::quasiPeriodicWave(
        static_cast<float>(canonicalBay) + (canonicalSide > 0 ? 0.0f : 0.37f),
        DojoHash::deriveSeed(params.seed, 0x4241595150ULL, 0));
    const float hashJitter = DojoHash::uniformRange(
        DojoHash::lattice2D(static_cast<std::int32_t>(canonicalBay), canonicalSide, params.seed),
        -0.35f, 0.35f);
    const float score = qpWave + hashJitter;

    if (score < -0.32f) return BayArchetypeKind::UtilityBulkheadBay;
    if (score <  0.08f) return BayArchetypeKind::ZenGardenBasinBay;
    if (score <  0.46f) return BayArchetypeKind::SpecimenAlcoveBay;
    return BayArchetypeKind::StandardPanelBay;
}

// ─── Embedded Texture & Material Registration ───────────────────────────────
namespace {

scene::TextureIndex registerTextureBuffer(scene::Scene& scene,
                                          const ProceduralTextureBuffer& buf,
                                          bool storeInEmbeddedStore) {
    if (buf.width == 0 || buf.height == 0 || buf.rgba.empty()) {
        return scene::kNoTexture;
    }
    scene::TextureSource src{};
    src.mimeType = "image/x-mgfx-raw-rgba";
    src.sRGB     = buf.sRGB;
    src.role     = buf.role;
    src.wrapU    = scene::TextureSource::Wrap::Repeat;
    src.wrapV    = scene::TextureSource::Wrap::Repeat;
    src.mag      = scene::TextureSource::Filter::Linear;
    src.min      = scene::TextureSource::Filter::Linear;
    src.mip      = scene::TextureSource::MipFilter::Linear;

    if (!storeInEmbeddedStore) {
        src.uri = "procedural://" + buf.name;
    }

    const auto idx = static_cast<scene::TextureIndex>(scene.textures.size());
    // Publish the slot before registering bytes. The store's returned string
    // moves into this guarded slot without throwing, so every published URI
    // is reachable by the scene's cleanup guard.
    scene.textures.push_back(std::move(src));
    if (storeInEmbeddedStore) {
        std::vector<std::uint8_t> rawPayload(8U + buf.rgba.size());
        std::memcpy(rawPayload.data() + 0U, &buf.width,  sizeof(std::uint32_t));
        std::memcpy(rawPayload.data() + 4U, &buf.height, sizeof(std::uint32_t));
        std::memcpy(rawPayload.data() + 8U, buf.rgba.data(), buf.rgba.size());
        scene.textures.back().uri = scene::EmbeddedImageStore::instance().store(
            "image/x-mgfx-raw-rgba", rawPayload.data(), rawPayload.size());
    }
    return idx;
}

void buildRoomMaterials(ProceduralRoomState& state) {
    const bool isUnlitMode = (state.params.shadingMode == DojoShadingMode::LeanBakedUnlit);
    const bool isHighTier  = (state.params.tier == DojoPerformanceTier::High);

    state.synthesizedTextures.clear();
    state.synthesizedTextures.reserve(12);
    state.scene.materials.clear();
    state.scene.materials.reserve(12);

    for (std::uint32_t k = 0; k < 12U; ++k) {
        const auto kind = static_cast<DojoMaterialKind>(k);
        ProceduralMaterialTextures texBundle = synthesizeDojoMaterialTextures(
            kind, state.params.seed, state.params.tier, state.params.wearAndWeathering);

        const scene::TextureIndex albedoIdx = registerTextureBuffer(
            state.scene, texBundle.baseColor, state.params.registerTexturesInEmbeddedStore);
        const scene::TextureIndex normalIdx = registerTextureBuffer(
            state.scene, texBundle.normal, state.params.registerTexturesInEmbeddedStore);
        // Share one packed ORM texture between metallicRoughness and occlusion
        // so Engine::adopt triggers GreenRoughness RMS mip filtering!
        const scene::TextureIndex ormIdx = registerTextureBuffer(
            state.scene, texBundle.metallicRoughness, state.params.registerTexturesInEmbeddedStore);
        const scene::TextureIndex emissiveIdx = registerTextureBuffer(
            state.scene, texBundle.emissive, state.params.registerTexturesInEmbeddedStore);

        scene::MaterialDef mat{};
        mat.name              = texBundle.materialName;
        mat.sourceFormat      = "PROCEDURAL_DOJO";
        mat.baseColor         = albedoIdx;
        mat.normal            = normalIdx;
        mat.metallicRoughness = ormIdx;
        mat.occlusion         = ormIdx;
        mat.emissive          = emissiveIdx;
        mat.unlit             = isUnlitMode;
        mat.normalScale       = 1.0f;
        mat.occlusionStrength = 1.0f;

        switch (kind) {
            case DojoMaterialKind::CosmicBackdrop:
                mat.baseColorFactor  = math::vec4(1.0f);
                mat.metallicFactor   = 0.0f;
                mat.roughnessFactor  = 0.95f;
                mat.emissiveFactor   = math::vec3(1.0f);
                mat.emissiveStrength = 2.2f;
                break;
            case DojoMaterialKind::HullTitaniumPlate:
                mat.baseColorFactor    = math::vec4(0.88f, 0.90f, 0.95f, 1.0f);
                mat.metallicFactor     = 0.88f;
                mat.roughnessFactor    = 0.38f;
                mat.anisotropyStrength = isHighTier ? 0.55f : 0.30f;
                mat.anisotropyRotation = 0.0f;
                break;
            case DojoMaterialKind::BulkheadDoorAlloy:
                mat.baseColorFactor    = math::vec4(0.92f, 0.88f, 0.84f, 1.0f);
                mat.metallicFactor     = 0.90f;
                mat.roughnessFactor    = 0.30f;
                mat.emissiveFactor     = math::vec3(1.0f, 0.55f, 0.20f);
                mat.emissiveStrength   = 1.4f;
                mat.anisotropyStrength = isHighTier ? 0.65f : 0.35f;
                mat.anisotropyRotation = 0.785398f;
                mat.clearcoat          = 0.35f;
                mat.clearcoatRoughness = 0.12f;
                break;
            case DojoMaterialKind::CrimsonPlasmaLight:
                mat.baseColorFactor  = math::vec4(1.0f, 0.22f, 0.14f, 1.0f);
                mat.metallicFactor   = 0.15f;
                mat.roughnessFactor  = 0.18f;
                mat.emissiveFactor   = math::vec3(1.0f, 0.16f, 0.08f);
                mat.emissiveStrength = 11.5f;
                break;
            case DojoMaterialKind::BlueSteelLouver:
                mat.baseColorFactor         = math::vec4(0.75f, 0.88f, 1.0f, 1.0f);
                mat.metallicFactor          = 0.86f;
                mat.roughnessFactor         = 0.25f;
                mat.emissiveFactor          = math::vec3(0.20f, 0.60f, 1.0f);
                mat.emissiveStrength        = (state.params.louverPattern == LouverPatternKind::KumikoShojiGrid) ? 1.8f : 0.45f;
                mat.anisotropyStrength      = 0.62f;
                mat.iridescenceFactor       = 0.38f;
                mat.iridescenceIor          = 1.42f;
                mat.iridescenceThicknessMin = 180.0f;
                mat.iridescenceThicknessMax = 380.0f;
                break;
            case DojoMaterialKind::WalkwayTatamiStone:
                mat.baseColorFactor    = math::vec4(0.95f, 0.93f, 0.88f, 1.0f);
                mat.metallicFactor     = 0.12f;
                mat.roughnessFactor    = 0.48f;
                mat.clearcoat          = 0.42f;
                mat.clearcoatRoughness = 0.16f;
                break;
            case DojoMaterialKind::ZenRakedGravelBasin:
                mat.baseColorFactor      = math::vec4(0.92f, 0.93f, 0.95f, 1.0f);
                mat.metallicFactor       = 0.04f;
                mat.roughnessFactor      = 0.82f;
                mat.sheenColorFactor     = math::vec3(0.28f, 0.30f, 0.34f);
                mat.sheenRoughnessFactor = 0.68f;
                break;
            case DojoMaterialKind::OverheadSkylightHex:
                mat.baseColorFactor  = math::vec4(0.95f, 0.98f, 1.0f, 1.0f);
                mat.metallicFactor   = 0.25f;
                mat.roughnessFactor  = 0.22f;
                mat.emissiveFactor   = math::vec3(0.85f, 0.94f, 1.0f);
                mat.emissiveStrength = 5.5f;
                break;
            case DojoMaterialKind::PiezoelectricCrystal:
                mat.baseColorFactor         = math::vec4(0.82f, 0.95f, 1.0f, 0.88f);
                mat.metallicFactor          = 0.10f;
                mat.roughnessFactor         = 0.08f;
                mat.emissiveFactor          = math::vec3(0.28f, 0.88f, 1.0f);
                mat.emissiveStrength        = 3.4f;
                mat.ior                     = 1.62f;
                mat.transmission            = isHighTier ? 0.68f : 0.42f;
                mat.thickness               = 0.45f;
                mat.attenuationDistance     = 1.8f;
                mat.attenuationColor        = math::vec3(0.30f, 0.85f, 0.98f);
                mat.clearcoat               = 0.85f;
                mat.clearcoatRoughness      = 0.04f;
                mat.iridescenceFactor       = 0.82f;
                mat.iridescenceIor          = 1.52f;
                mat.iridescenceThicknessMin = 160.0f;
                mat.iridescenceThicknessMax = 480.0f;
                break;
            case DojoMaterialKind::CyberZenBambooFoliage:
                mat.baseColorFactor      = math::vec4(0.90f, 0.98f, 0.88f, 1.0f);
                mat.metallicFactor       = 0.05f;
                mat.roughnessFactor      = 0.42f;
                mat.emissiveFactor       = math::vec3(0.15f, 0.92f, 0.62f);
                mat.emissiveStrength     = 1.65f;
                mat.clearcoat            = 0.30f;
                mat.clearcoatRoughness   = 0.22f;
                mat.sheenColorFactor     = math::vec3(0.22f, 0.48f, 0.24f);
                mat.sheenRoughnessFactor = 0.45f;
                mat.doubleSided          = true;
                break;
            case DojoMaterialKind::MossBasaltZenStone:
                mat.baseColorFactor      = math::vec4(0.92f, 0.94f, 0.90f, 1.0f);
                mat.metallicFactor       = 0.05f;
                mat.roughnessFactor      = 0.78f;
                mat.sheenColorFactor     = math::vec3(0.24f, 0.46f, 0.20f);
                mat.sheenRoughnessFactor = 0.62f;
                break;
            case DojoMaterialKind::HolographicMandala:
                mat.baseColorFactor         = math::vec4(1.0f, 0.88f, 0.55f, 1.0f);
                mat.metallicFactor          = 0.88f;
                mat.roughnessFactor         = 0.12f;
                mat.emissiveFactor          = math::vec3(1.0f, 0.82f, 0.35f);
                mat.emissiveStrength        = 6.8f;
                mat.iridescenceFactor       = 0.90f;
                mat.iridescenceIor          = 1.45f;
                mat.iridescenceThicknessMin = 200.0f;
                mat.iridescenceThicknessMax = 520.0f;
                mat.doubleSided             = true;
                break;
        }

        const auto matIdx = static_cast<scene::MaterialIndex>(state.scene.materials.size());
        state.scene.materials.push_back(std::move(mat));
        state.materialIndices[k] = matIdx;
        state.synthesizedTextures.push_back(std::move(texBundle));
    }
}

void addSceneSubsystemObject(ProceduralRoomState& state,
                             const std::string& subsystemName,
                             scene::MeshData&& meshData,
                             DojoMaterialKind matKind,
                             const std::vector<scene::InstanceData>& instances = {}) {
    if (meshData.vertices.empty() || meshData.indices.empty()) {
        return;
    }

    const auto vCount = static_cast<std::uint32_t>(meshData.vertices.size());
    const auto tCount = static_cast<std::uint32_t>(meshData.indices.size() / 3U);

    if (state.params.bakeInstancesToStaticMesh && !instances.empty()) {
        MeshBuilder baked(subsystemName + "_baked",
                          state.params.shadingMode == DojoShadingMode::LeanBakedUnlit);
        for (const auto& inst : instances) {
            baked.appendTransformedMesh(meshData, inst.model, inst.baseColorTint);
        }
        scene::MeshData bakedMesh = baked.build();
        const auto bv = static_cast<std::uint32_t>(bakedMesh.vertices.size());
        const auto bt = static_cast<std::uint32_t>(bakedMesh.indices.size() / 3U);

        const auto meshIdx = static_cast<scene::MeshIndex>(state.scene.meshes.size());
        state.scene.meshes.push_back(std::move(bakedMesh));

        scene::SceneObject obj{};
        obj.name      = subsystemName;
        obj.mesh      = meshIdx;
        obj.material  = state.materialIndices[static_cast<std::size_t>(matKind)];
        obj.transform = math::mat4(1.0f);
        state.scene.objects.push_back(std::move(obj));

        state.report.subsystems.push_back(DojoSubsystemStats{subsystemName, 1U, bv, bt});
        return;
    }

    const auto meshIdx = static_cast<scene::MeshIndex>(state.scene.meshes.size());
    state.scene.meshes.push_back(std::move(meshData));

    scene::SceneObject obj{};
    obj.name      = subsystemName;
    obj.mesh      = meshIdx;
    obj.material  = state.materialIndices[static_cast<std::size_t>(matKind)];
    obj.transform = math::mat4(1.0f);

    std::uint32_t instMult = 1U;
    if (!instances.empty()) {
        instMult = static_cast<std::uint32_t>(instances.size());
        obj.instanceAttributes = instances;
        obj.instanceTransforms.reserve(instances.size());
        for (const auto& inst : instances) {
            obj.instanceTransforms.push_back(inst.model);
        }
    }

    state.scene.objects.push_back(std::move(obj));
    state.report.subsystems.push_back(
        DojoSubsystemStats{subsystemName, instMult, vCount * instMult, tCount * instMult});
}

} // namespace

// ─── Part 1: Base Spaceship Zen Dojo Room Generator ─────────────────────────
ProceduralRoomState generateBaseDojoRoom(const DojoRoomParams& rawParams) {
    ProceduralRoomState state{};
    scene::EmbeddedSceneSourcesGuard sourceGuard(state.scene);
    state.params = rawParams;
    state.params.bayCount       = std::clamp(rawParams.bayCount, 1U, 12U);
    state.params.featureDensity = std::clamp(rawParams.featureDensity, 0.0f, 2.0f);
    state.currentGeneration     = 0U;

    const DojoRoomParams& p = state.params;
    const bool bakeUnlit = (p.shadingMode == DojoShadingMode::LeanBakedUnlit);
    const std::uint64_t roomSeed = p.seed;

    // Seed-driven subtle architectural variation around the room01 baseline
    const float varScale = std::clamp(p.seedVariation, 0.0f, 1.0f);
    const float halfW = 0.5f * p.roomWidth * (1.0f + 0.03f * varScale * DojoHash::uniformRange(DojoHash::deriveSeed(roomSeed, 0x101ULL), -1.0f, 1.0f));
    const float walkHalfW = 0.5f * p.walkwayWidth;
    const float zStart = -p.entryMarginZ;
    const float totalBaySpanZ = static_cast<float>(p.bayCount) * p.bayLength;
    const float zEnd   = totalBaySpanZ - p.entryMarginZ;
    const float halfBayLen = 0.5f * p.bayLength;

    // Configure the Keepout Ideal K_keepout for the central corridor and portals
    state.keepout.corridorHalfWidthX       = p.corridorKeepoutHalfWidth;
    state.keepout.portalCorridorHalfWidthX = p.corridorKeepoutHalfWidth + 0.60f;
    state.keepout.portalMarginZ            = 3.50f;
    state.keepout.zMin                     = zStart;
    state.keepout.zMax                     = zEnd;
    state.keepout.floorY                   = p.floorY;
    state.keepout.ceilingY                 = p.ceilingY - 1.0f;
    state.keepout.forePortalOpen           = (p.foreDoorOpenRatio > 0.5f);
    state.keepout.aftPortalOpen            = (p.aftDoorOpenRatio > 0.5f);
    state.keepout.starboardPortalOpen      = (p.starboardDoorOpenRatio > 0.05f);
    state.keepout.portPortalOpen           = (p.portDoorOpenRatio > 0.05f);

    const float zMid = 0.5f * (zStart + zEnd);
    const auto sideLateralOpenRatio = [&](int side) noexcept -> float {
        return (side > 0)
            ? std::clamp(p.starboardDoorOpenRatio, 0.0f, 1.0f)
            : std::clamp(p.portDoorOpenRatio, 0.0f, 1.0f);
    };

    state.scene.sourcePath   = "procedural://SpaceshipDojoRoom";
    state.scene.sourceFormat = "PROCEDURAL";

    // Synthesize and register all 12 procedural PBR material bundles
    buildRoomMaterials(state);

    // Evaluate Dihedral Bay Archetypes
    state.report.bayArchetypes.clear();
    for (std::uint32_t b = 0; b < p.bayCount; ++b) {
        state.report.bayArchetypes.push_back(evaluateBayArchetype(b, 1, p));
    }

    // ── Subsystem 1: Cosmic Exterior Backdrop ───────────────────────────────
    {
        MeshBuilder mb("CosmicBackdrop", bakeUnlit);
        const float backdropX = halfW + 0.01f;
        for (int side : {-1, 1}) {
            const float sx = static_cast<float>(side);
            const float latOpen = sideLateralOpenRatio(side);
            if (latOpen > 0.0f) {
                constexpr float kLatDoorHalfZ = 4.35f;
                constexpr float kLatDoorTopY  = 6.25f;
                const float foreSpanZ = 0.5f * ((zMid - kLatDoorHalfZ) - zStart);
                if (foreSpanZ > 0.1f) {
                    mb.addBox(
                        math::vec3(sx * backdropX, 0.5f * (p.floorY + p.hullTopY), zStart + foreSpanZ),
                        math::vec3(0.08f, 0.52f * (p.hullTopY - p.floorY), foreSpanZ),
                        math::mat4(1.0f), 0.08f);
                }
                const float aftSpanZ = 0.5f * (zEnd - (zMid + kLatDoorHalfZ));
                if (aftSpanZ > 0.1f) {
                    mb.addBox(
                        math::vec3(sx * backdropX, 0.5f * (p.floorY + p.hullTopY), zEnd - aftSpanZ),
                        math::vec3(0.08f, 0.52f * (p.hullTopY - p.floorY), aftSpanZ),
                        math::mat4(1.0f), 0.08f);
                }
                // Upper window backdrop above the lateral portal transom
                if (p.hullTopY > kLatDoorTopY + 0.2f) {
                    mb.addBox(
                        math::vec3(sx * backdropX, 0.5f * (kLatDoorTopY + p.hullTopY), zMid),
                        math::vec3(0.08f, 0.5f * (p.hullTopY - kLatDoorTopY), kLatDoorHalfZ),
                        math::mat4(1.0f), 0.08f);
                }
            } else {
                mb.addBox(
                    math::vec3(sx * backdropX, 0.5f * (p.floorY + p.hullTopY), 0.5f * (zStart + zEnd)),
                    math::vec3(0.08f, 0.52f * (p.hullTopY - p.floorY), 0.5f * (zEnd - zStart)),
                    math::mat4(1.0f), 0.08f);
            }
        }
        addSceneSubsystemObject(state, "CosmicBackdrop", mb.build(), DojoMaterialKind::CosmicBackdrop);
    }

    // ── Subsystem 2: Outer Chamfered Hull Shell, Window Frames & Bulkheads ──
    {
        MeshBuilder mb("OuterHullWall", bakeUnlit);
        const float wallX = halfW - 0.55f;
        const float roofY = p.hullTopY;

        // Upper roof spine & side chamfer soffits across full Z length
        mb.addBox(math::vec3(0.0f, roofY - 0.18f, 0.5f * (zStart + zEnd)),
                  math::vec3(halfW * 0.35f, 0.18f, 0.5f * (zEnd - zStart)));

        for (int side : {-1, 1}) {
            const float sx = static_cast<float>(side);
            const float latOpen = sideLateralOpenRatio(side);
            if (latOpen > 0.0f) {
                // Split lower hull baseboard around the lateral ±X portal aperture [zMid - 4.35, zMid + 4.35]
                constexpr float kLatDoorHalfZ = 4.35f;
                constexpr float kLatDoorTopY  = 6.25f;
                const float foreSpanZ = 0.5f * ((zMid - kLatDoorHalfZ) - zStart);
                if (foreSpanZ > 0.1f) {
                    mb.addBox(math::vec3(sx * wallX, p.floorY + 0.65f, zStart + foreSpanZ),
                              math::vec3(0.55f, 0.85f, foreSpanZ));
                }
                const float aftSpanZ = 0.5f * (zEnd - (zMid + kLatDoorHalfZ));
                if (aftSpanZ > 0.1f) {
                    mb.addBox(math::vec3(sx * wallX, p.floorY + 0.65f, zEnd - aftSpanZ),
                              math::vec3(0.55f, 0.85f, aftSpanZ));
                }
                // Framed lateral portal jamb pillars & overhead transom header
                for (float sz : {-1.0f, 1.0f}) {
                    mb.addBox(math::vec3(sx * wallX, 0.5f * (p.floorY + roofY), zMid + sz * (kLatDoorHalfZ + 0.55f)),
                              math::vec3(0.65f, 0.5f * (roofY - p.floorY), 0.55f));
                }
                mb.addBox(math::vec3(sx * wallX, 0.5f * (kLatDoorTopY + roofY), zMid),
                          math::vec3(0.55f, 0.5f * (roofY - kLatDoorTopY), kLatDoorHalfZ));
            } else {
                // Continuous lower hull baseboard & longitudinal service conduit
                mb.addBox(math::vec3(sx * wallX, p.floorY + 0.65f, 0.5f * (zStart + zEnd)),
                          math::vec3(0.55f, 0.85f, 0.5f * (zEnd - zStart)));
            }
            // Upper chamfered eaves beam
            mb.addBox(math::vec3(sx * (halfW - 1.45f), roofY - 0.65f, 0.5f * (zStart + zEnd)),
                      math::vec3(1.45f, 0.45f, 0.5f * (zEnd - zStart)));

            // Per-bay pillar frames & archetype-specific alcove pockets
            for (std::uint32_t b = 0; b <= p.bayCount; ++b) {
                const float zPillar = zStart + static_cast<float>(b) * p.bayLength;
                if (latOpen > 0.0f && std::abs(zPillar - zMid) < 4.10f) {
                    continue; // Omit pillar inside open lateral portal doorway
                }
                mb.addBox(math::vec3(sx * (wallX - 0.35f), 0.5f * (p.floorY + roofY), zPillar),
                          math::vec3(0.85f, 0.5f * (roofY - p.floorY), 0.95f));
            }

            for (std::uint32_t b = 0; b < p.bayCount; ++b) {
                const BayArchetypeKind arch = evaluateBayArchetype(b, side, p);
                const float zBayCenter = zStart + (static_cast<float>(b) + 0.5f) * p.bayLength;
                if (latOpen > 0.0f && std::abs(zBayCenter - zMid) < 4.50f) {
                    continue; // Omit mid-bay mullion & alcove plinth inside lateral portal doorway
                }
                // Mid-bay mullion
                mb.addBox(math::vec3(sx * (wallX - 0.20f), 0.5f * (p.floorY + roofY), zBayCenter),
                          math::vec3(0.60f, 0.5f * (roofY - p.floorY), 0.55f));

                if (arch == BayArchetypeKind::SpecimenAlcoveBay) {
                    // Alcove display plinth & frame
                    mb.addBox(math::vec3(sx * (walkHalfW - 0.95f), p.floorY + 0.42f, zBayCenter),
                              math::vec3(1.15f, 0.42f, 1.85f));
                } else if (arch == BayArchetypeKind::UtilityBulkheadBay) {
                    // Heavy armored bulkhead reinforcement struts
                    mb.addBox(math::vec3(sx * (wallX - 0.55f), p.floorY + 3.2f, zBayCenter - 0.25f * p.bayLength),
                              math::vec3(0.75f, 2.4f, 0.65f));
                    mb.addBox(math::vec3(sx * (wallX - 0.55f), p.floorY + 3.2f, zBayCenter + 0.25f * p.bayLength),
                              math::vec3(0.75f, 2.4f, 0.65f));
                }
            }
        }

        // Front (zStart) and Rear (zEnd) Bulkhead End Walls framing the portal doors
        for (float zWall : {zStart + 0.45f, zEnd - 0.45f}) {
            const float doorHalfW = 4.35f;
            const float doorTopY  = 6.25f;
            const float sideSpan  = 0.5f * (halfW - doorHalfW);
            const float sideMidX  = doorHalfW + sideSpan;
            for (float sx : {-1.0f, 1.0f}) {
                mb.addBox(math::vec3(sx * sideMidX, 0.5f * (p.floorY + roofY), zWall),
                          math::vec3(sideSpan, 0.5f * (roofY - p.floorY), 0.45f));
            }
            // Transom header above the bulkhead portal door
            mb.addBox(math::vec3(0.0f, 0.5f * (doorTopY + roofY), zWall),
                      math::vec3(doorHalfW, 0.5f * (roofY - doorTopY), 0.45f));
        }

        addSceneSubsystemObject(state, "OuterHullWall", mb.build(), DojoMaterialKind::HullTitaniumPlate);
    }

    // ── Subsystem 3: Paired Arched Traverse Structural Ribs & Cyber-Torii ───
    {
        MeshBuilder protoRib("StructuralRibStation", bakeUnlit);
        const std::uint32_t archSegs = (p.tier == DojoPerformanceTier::Low) ? 6U
                                     : (p.tier == DojoPerformanceTier::Medium) ? 10U : 16U;
        const float ribInnerX = walkHalfW - 0.35f;
        const float ribOuterX = halfW - 0.85f;
        const float shoulderY = p.floorY + p.archShoulderRatio * (p.ceilingY - p.floorY);

        for (int side : {-1, 1}) {
            const float sx = static_cast<float>(side);
            // Vertical lower stanchion
            protoRib.addBox(math::vec3(sx * 0.5f * (ribInnerX + ribOuterX),
                                       0.5f * (p.floorY + shoulderY), 0.0f),
                            math::vec3(0.5f * (ribOuterX - ribInnerX),
                                       0.5f * (shoulderY - p.floorY), 0.32f));

            // Curved upper arch haunch segments
            for (std::uint32_t s = 0; s < archSegs; ++s) {
                const float t0 = static_cast<float>(s) / static_cast<float>(archSegs);
                const float t1 = static_cast<float>(s + 1U) / static_cast<float>(archSegs);
                const float tm = 0.5f * (t0 + t1);
                const float angle = tm * (0.5f * kPi);
                const float xMid = sx * glm::mix(ribInnerX, 4.2f, 1.0f - std::cos(angle));
                const float yMid = glm::mix(shoulderY, p.ceilingY - 0.25f, std::sin(angle));
                const float tilt = sx * tm * 0.68f;

                math::mat4 rot = glm::translate(math::mat4(1.0f), math::vec3(xMid, yMid, 0.0f));
                rot = glm::rotate(rot, tilt, math::vec3(0.0f, 0.0f, 1.0f));
                protoRib.addBox(math::vec3(0.0f), math::vec3(0.45f, 0.65f, 0.30f), rot);
            }
        }

        // Motif 2: Cantilevered Cyber-Torii Shrine Portal double-lintel (Kasagi + Nuki)
        if (p.archProfile == ArchProfileKind::CyberTorii) {
            const float kasagiY = p.ceilingY - 0.42f;
            const float nukiY   = p.ceilingY - 1.55f;
            // Upper Kasagi lintel beam with upturned wing tips
            protoRib.addBox(math::vec3(0.0f, kasagiY, 0.0f),
                            math::vec3(walkHalfW * 0.92f, 0.24f, 0.38f));
            // Lower Nuki tie-beam
            protoRib.addBox(math::vec3(0.0f, nukiY, 0.0f),
                            math::vec3(walkHalfW * 0.82f, 0.18f, 0.28f));
            // Central Gaku-zuka vertical tablet strut between Nuki and Kasagi
            protoRib.addBox(math::vec3(0.0f, 0.5f * (nukiY + kasagiY), 0.0f),
                            math::vec3(0.32f, 0.5f * (kasagiY - nukiY), 0.34f));
        } else {
            // Standard horizontal traverse tie-beam across ceiling
            protoRib.addBox(math::vec3(0.0f, p.ceilingY - 0.30f, 0.0f),
                            math::vec3(walkHalfW * 0.85f, 0.22f, 0.28f));
        }

        const std::uint32_t totalHalfBays = p.bayCount * 2U;
        std::vector<scene::InstanceData> ribInstances;
        for (std::uint32_t hb = 0; hb <= totalHalfBays; ++hb) {
            const float rank = DojoHash::prefixStableRank(0x3000ULL + hb, roomSeed);
            if (hb != 0U && hb != totalHalfBays && rank > std::max(0.25f, p.featureDensity)) {
                continue;
            }
            const float zPos = zStart + static_cast<float>(hb) * halfBayLen;
            for (float pairOffset : {-0.48f, 0.48f}) {
                const float zStation = std::clamp(zPos + pairOffset, zStart + 0.6f, zEnd - 0.6f);
                scene::InstanceData id{};
                id.model = glm::translate(math::mat4(1.0f), math::vec3(0.0f, 0.0f, zStation));
                id.baseColorTint = math::vec4(0.94f, 0.96f, 1.0f, 1.0f);
                ribInstances.push_back(id);
            }
        }
        addSceneSubsystemObject(state, "StructuralRibs", protoRib.build(),
                                DojoMaterialKind::HullTitaniumPlate, ribInstances);
    }

    // ── Subsystem 4: Window Louvers & Kumiko-Shoji Waveguide Screens ────────
    {
        MeshBuilder protoLouver("WindowLouverUnit", bakeUnlit);
        if (p.louverPattern == LouverPatternKind::KumikoShojiGrid) {
            // Motif 3: Geometric hexagonal/diamond Kumiko lattice + acoustic diffuser
            protoLouver.addBox(math::vec3(0.0f, 0.0f, 0.0f), math::vec3(0.10f, 1.15f, 1.95f));
            for (float diag : {-0.75f, 0.75f}) {
                math::mat4 rot = glm::rotate(math::mat4(1.0f), diag, math::vec3(1.0f, 0.0f, 0.0f));
                protoLouver.addBox(math::vec3(0.0f), math::vec3(0.14f, 0.08f, 1.85f), rot);
            }
        } else {
            // Canonical slanted anodized blue-steel louver blade
            protoLouver.addBox(math::vec3(0.0f), math::vec3(0.42f, 0.09f, 2.05f));
        }

        std::vector<scene::InstanceData> louverInstances;
        const std::uint32_t bladesPerHalfBay = std::max(
            2U, static_cast<std::uint32_t>(std::round(6.0f * std::clamp(p.featureDensity, 0.25f, 1.5f))));
        const std::uint32_t totalHalfBays = p.bayCount * 2U;

        for (std::uint32_t hb = 0; hb < totalHalfBays; ++hb) {
            const float zCenter = zStart + (static_cast<float>(hb) + 0.5f) * halfBayLen;
            for (int side : {-1, 1}) {
                const float sx = static_cast<float>(side);
                const float latOpen = sideLateralOpenRatio(side);
                for (std::uint32_t k = 0; k < bladesPerHalfBay; ++k) {
                    const float t = (static_cast<float>(k) + 0.5f) / static_cast<float>(bladesPerHalfBay);
                    const float yBlade = glm::mix(p.floorY + 2.2f, p.ceilingY - 0.8f, t);
                    const float xBlade = sx * glm::mix(halfW - 1.15f, halfW - 3.65f, t * t);
                    const float tilt = sx * (p.louverTiltRadians + 0.35f * t);

                    for (float zSub : {-0.24f * halfBayLen, 0.24f * halfBayLen}) {
                        const float zBlade = zCenter + zSub;
                        if (latOpen > 0.0f && std::abs(zBlade - zMid) < 4.55f && yBlade < 6.45f) {
                            continue; // Clear window louvers inside lateral ±X portal aperture
                        }
                        scene::InstanceData id{};
                        math::mat4 m = glm::translate(math::mat4(1.0f), math::vec3(xBlade, yBlade, zBlade));
                        m = glm::rotate(m, tilt, math::vec3(0.0f, 0.0f, 1.0f));
                        id.model = m;
                        const float tintVar = DojoHash::uniformRange(
                            DojoHash::deriveSeed(roomSeed, 0x4C5652ULL, hb * 32U + k), 0.90f, 1.06f);
                        id.baseColorTint = math::vec4(0.85f * tintVar, 0.94f * tintVar, 1.0f, 1.0f);
                        louverInstances.push_back(id);
                    }
                }
            }
        }
        addSceneSubsystemObject(state, "WindowLouvers", protoLouver.build(),
                                DojoMaterialKind::BlueSteelLouver, louverInstances);
    }

    // ── Subsystem 5: Double Sliding Bulkhead Portal Doors ───────────────────
    {
        MeshBuilder mb("BulkheadDoors", bakeUnlit);
        const float doorTopY = 6.20f;
        const float leafW    = 2.12f;
        const float leafH    = 0.5f * (doorTopY - p.floorY);
        const float leafMidY = 0.5f * (doorTopY + p.floorY);

        const std::array<std::pair<float, float>, 2> doorSpecs = {{
            {zStart + 0.25f, std::clamp(p.foreDoorOpenRatio, 0.0f, 1.0f)},
            {zEnd   - 0.25f, std::clamp(p.aftDoorOpenRatio,  0.0f, 1.0f)},
        }};

        for (const auto& [zDoor, openRatio] : doorSpecs) {
            const float slideOffset = openRatio * 3.85f;
            for (float sx : {-1.0f, 1.0f}) {
                // Main armored door leaf (slides outward into bulkhead pocket as openRatio -> 1)
                mb.addBox(math::vec3(sx * (leafW + 0.04f + slideOffset), leafMidY, zDoor),
                          math::vec3(leafW, leafH, 0.22f));
                // Recessed geometric bevel frame & central octagonal lock boss
                mb.addBox(math::vec3(sx * (leafW * 0.85f + slideOffset), leafMidY, zDoor),
                          math::vec3(leafW * 0.65f, leafH * 0.72f, 0.28f));
                mb.addBox(math::vec3(sx * (0.55f + slideOffset), leafMidY, zDoor),
                          math::vec3(0.42f, 0.65f, 0.32f));
            }
        }

        // Optional lateral (±X) double sliding bulkhead portal doors at zMid
        for (int side : {-1, 1}) {
            const float latOpen = sideLateralOpenRatio(side);
            if (latOpen <= 0.0f) continue;
            const float sx          = static_cast<float>(side);
            const float xDoor       = sx * (halfW - 0.35f);
            const float slideOffset = latOpen * 3.85f;
            for (float sz : {-1.0f, 1.0f}) {
                mb.addBox(math::vec3(xDoor, leafMidY, zMid + sz * (leafW + 0.04f + slideOffset)),
                          math::vec3(0.22f, leafH, leafW));
                mb.addBox(math::vec3(xDoor, leafMidY, zMid + sz * (leafW * 0.85f + slideOffset)),
                          math::vec3(0.28f, leafH * 0.72f, leafW * 0.65f));
                mb.addBox(math::vec3(xDoor, leafMidY, zMid + sz * (0.55f + slideOffset)),
                          math::vec3(0.32f, 0.65f, 0.42f));
            }
        }
        addSceneSubsystemObject(state, "BulkheadDoors", mb.build(), DojoMaterialKind::BulkheadDoorAlloy);
    }

    // ── Subsystem 6: Crimson Plasma Lateral & Portal Accent Lights ──────────
    {
        MeshBuilder mb("AccentLightsRed", bakeUnlit);
        const std::uint32_t totalHalfBays = p.bayCount * 2U;
        for (std::uint32_t hb = 0; hb < totalHalfBays; ++hb) {
            const float zCenter = zStart + (static_cast<float>(hb) + 0.5f) * halfBayLen;
            for (float sx : {-1.0f, 1.0f}) {
                // Upper lateral plasma conduit strip
                mb.addBox(math::vec3(sx * (walkHalfW - 0.15f), 2.15f, zCenter),
                          math::vec3(0.08f, 0.12f, 0.36f * halfBayLen));
                // Floor border plasma accent strip
                mb.addBox(math::vec3(sx * (walkHalfW - 0.25f), p.floorY + 0.06f, zCenter),
                          math::vec3(0.06f, 0.05f, 0.32f * halfBayLen));
            }
        }
        // Portal frame vertical crimson beacon strips (±Z longitudinal portals)
        for (float zPortal : {zStart + 0.55f, zEnd - 0.55f}) {
            for (float sx : {-1.0f, 1.0f}) {
                mb.addBox(math::vec3(sx * 4.42f, 2.0f, zPortal),
                          math::vec3(0.09f, 3.8f, 0.09f));
            }
        }
        // Optional lateral (±X) portal frame vertical crimson beacon strips
        for (int side : {-1, 1}) {
            if (sideLateralOpenRatio(side) <= 0.0f) continue;
            const float sx = static_cast<float>(side);
            for (float sz : {-1.0f, 1.0f}) {
                mb.addBox(math::vec3(sx * (halfW - 0.72f), 2.0f, zMid + sz * 4.42f),
                          math::vec3(0.09f, 3.8f, 0.09f));
            }
        }
        addSceneSubsystemObject(state, "AccentLightsRed", mb.build(), DojoMaterialKind::CrimsonPlasmaLight);
    }

    // ── Subsystem 7: Elevated Tatami/Basalt Walkway & Kare-sansui Basins ────
    {
        MeshBuilder walkwayMb("WalkwayTatamiDeck", bakeUnlit);
        MeshBuilder basinMb("ZenRakedGravelBasin", bakeUnlit);

        const float centerSpineHalfW = p.corridorKeepoutHalfWidth;
        // Continuous central meditation & navigation walkway spine
        walkwayMb.addBox(math::vec3(0.0f, p.floorY - 0.08f, 0.5f * (zStart + zEnd)),
                         math::vec3(centerSpineHalfW, 0.08f, 0.5f * (zEnd - zStart)),
                         math::mat4(1.0f), 0.35f);

        // Outer side perimeter walkways
        const float outerWalkInnerX = walkHalfW - 1.85f;
        for (float sx : {-1.0f, 1.0f}) {
            walkwayMb.addBox(math::vec3(sx * 0.5f * (outerWalkInnerX + walkHalfW),
                                        p.floorY - 0.08f, 0.5f * (zStart + zEnd)),
                             math::vec3(0.5f * (walkHalfW - outerWalkInnerX),
                                        0.08f, 0.5f * (zEnd - zStart)),
                             math::mat4(1.0f), 0.35f);
        }

        // Optional lateral (±X) transept causeway deck spanning from the central
        // spine across the recessed basin to the lateral portal threshold at zMid
        for (int side : {-1, 1}) {
            if (sideLateralOpenRatio(side) <= 0.0f) continue;
            const float sx = static_cast<float>(side);
            const float causewayMidX  = sx * 0.5f * (centerSpineHalfW + halfW);
            const float causewayHalfX = 0.5f * (halfW - centerSpineHalfW);
            walkwayMb.addBox(math::vec3(causewayMidX, p.floorY - 0.07f, zMid),
                             math::vec3(causewayHalfX, 0.07f, centerSpineHalfW),
                             math::mat4(1.0f), 0.35f);
        }

        // Transverse stepping bridges at each half-bay boundary & recessed
        // Kare-sansui raked gravel basins inside each half-bay
        const std::uint32_t totalHalfBays = p.bayCount * 2U;
        const float basinInnerX = centerSpineHalfW + 0.25f;
        const float basinOuterX = outerWalkInnerX - 0.25f;

        const std::uint32_t gridX = (p.tier == DojoPerformanceTier::Low) ? 8U
                                  : (p.tier == DojoPerformanceTier::Medium) ? 14U : 22U;
        const std::uint32_t gridZ = (p.tier == DojoPerformanceTier::Low) ? 10U
                                  : (p.tier == DojoPerformanceTier::Medium) ? 18U : 28U;

        const auto stonesUV = makeDefaultMeditationStoneUVs(roomSeed);

        for (std::uint32_t hb = 0; hb <= totalHalfBays; ++hb) {
            const float zBridge = std::clamp(zStart + static_cast<float>(hb) * halfBayLen,
                                             zStart + 0.8f, zEnd - 0.8f);
            for (float sx : {-1.0f, 1.0f}) {
                walkwayMb.addBox(math::vec3(sx * 0.5f * (centerSpineHalfW + outerWalkInnerX),
                                            p.floorY - 0.07f, zBridge),
                                 math::vec3(0.5f * (outerWalkInnerX - centerSpineHalfW),
                                            0.07f, 0.68f),
                                 math::mat4(1.0f), 0.35f);
            }
        }

        for (std::uint32_t hb = 0; hb < totalHalfBays; ++hb) {
            const float z0 = zStart + static_cast<float>(hb) * halfBayLen + 0.72f;
            const float z1 = zStart + static_cast<float>(hb + 1U) * halfBayLen - 0.72f;

            for (int side : {-1, 1}) {
                const float sx = static_cast<float>(side);
                const float x0 = (side < 0) ? (-basinOuterX) : basinInnerX;
                const float x1 = (side < 0) ? (-basinInnerX) : basinOuterX;

                // Chamfered curbing around the recessed Kare-sansui basin
                walkwayMb.addBox(math::vec3(0.5f * (x0 + x1), p.floorY - 0.05f, z0 - 0.08f),
                                 math::vec3(0.5f * (x1 - x0), 0.06f, 0.08f));
                walkwayMb.addBox(math::vec3(0.5f * (x0 + x1), p.floorY - 0.05f, z1 + 0.08f),
                                 math::vec3(0.5f * (x1 - x0), 0.06f, 0.08f));

                // Subdivided Kare-sansui raked sand heightfield mesh with smooth-min
                // 2D stone SDF phase modulation
                const auto baseVert = static_cast<std::uint32_t>(basinMb.mesh.vertices.size());
                for (std::uint32_t iz = 0; iz <= gridZ; ++iz) {
                    const float vz = static_cast<float>(iz) / static_cast<float>(gridZ);
                    const float wz = glm::mix(z0, z1, vz);
                    for (std::uint32_t ix = 0; ix <= gridX; ++ix) {
                        const float ux = static_cast<float>(ix) / static_cast<float>(gridX);
                        const float wx = glm::mix(x0, x1, ux);

                        const float hVal = DojoNoise::evaluateKaresansuiHeight(
                            math::vec2(ux, vz), stonesUV, 12.0f * kTwoPi, 8.5f, 0.028f);
                        const float hDx = DojoNoise::evaluateKaresansuiHeight(
                            math::vec2(ux + 0.008f, vz), stonesUV, 12.0f * kTwoPi, 8.5f, 0.028f) - hVal;
                        const float hDz = DojoNoise::evaluateKaresansuiHeight(
                            math::vec2(ux, vz + 0.008f), stonesUV, 12.0f * kTwoPi, 8.5f, 0.028f) - hVal;

                        const math::vec3 norm = safeNormalize(math::vec3(-hDx * 18.0f, 1.0f, -hDz * 18.0f));
                        basinMb.addVertex(
                            math::vec3(wx, p.basinFloorY + hVal, wz),
                            norm,
                            math::vec2(ux * 2.0f, vz * 3.0f),
                            math::vec3(1.0f, 0.0f, 0.0f),
                            math::vec4(sx > 0.0f ? 1.0f : 0.98f, 0.99f, 1.0f, 1.0f));
                    }
                }
                const std::uint32_t stride = gridX + 1U;
                for (std::uint32_t iz = 0; iz < gridZ; ++iz) {
                    for (std::uint32_t ix = 0; ix < gridX; ++ix) {
                        const std::uint32_t i00 = baseVert + iz * stride + ix;
                        const std::uint32_t i10 = i00 + 1U;
                        const std::uint32_t i01 = i00 + stride;
                        const std::uint32_t i11 = i01 + 1U;
                        basinMb.addQuad(i00, i01, i11, i10);
                    }
                }
            }
        }

        addSceneSubsystemObject(state, "WalkwayTatamiDeck", walkwayMb.build(),
                                DojoMaterialKind::WalkwayTatamiStone);
        addSceneSubsystemObject(state, "ZenRakedGravelBasin", basinMb.build(),
                                DojoMaterialKind::ZenRakedGravelBasin);
    }

    // ── Subsystem 8: Overhead Shoji-Hex Skylight Diffuser Panels ────────────
    {
        MeshBuilder mb("CeilingSkylights", bakeUnlit);
        const std::uint32_t totalHalfBays = p.bayCount * 2U;
        for (std::uint32_t hb = 0; hb < totalHalfBays; ++hb) {
            const float zCenter = zStart + (static_cast<float>(hb) + 0.5f) * halfBayLen;
            mb.addBox(math::vec3(0.0f, p.ceilingY, zCenter),
                      math::vec3(4.15f, 0.06f, 0.36f * halfBayLen),
                      math::mat4(1.0f), 0.35f);
        }
        addSceneSubsystemObject(state, "CeilingSkylights", mb.build(),
                                DojoMaterialKind::OverheadSkylightHex);
    }

    // ── Subsystem 9 (Optional): Octagonal Meditation Rotunda Vaulted Dome ───
    if (p.includeRotundaDome) {
        MeshBuilder domeMb("OctagonalRotundaDome", bakeUnlit);
        MeshBuilder oculusMb("RotundaZenithOculus", bakeUnlit);

        const float zMid       = 0.5f * (zStart + zEnd);
        const float outerRad   = std::min(walkHalfW * 0.86f, 0.45f * (zEnd - zStart));
        const float innerRad   = outerRad * 0.52f;
        const float domeBaseY  = p.ceilingY - 0.15f;
        const float domePeakY  = p.ceilingY + 2.65f;
        constexpr std::uint32_t kOctSides = 8U;

        for (std::uint32_t s = 0; s < kOctSides; ++s) {
            const float angle = (static_cast<float>(s) + 0.5f) * (kTwoPi / static_cast<float>(kOctSides));
            const float edgeHalfLen = outerRad * std::tan(kPi / static_cast<float>(kOctSides));

            // Lower octagonal drum ring segment
            math::mat4 drumMat = glm::translate(
                math::mat4(1.0f),
                math::vec3(std::cos(angle) * outerRad, domeBaseY + 0.55f, zMid + std::sin(angle) * outerRad));
            drumMat = glm::rotate(drumMat, -angle + 0.5f * kPi, math::vec3(0.0f, 1.0f, 0.0f));
            domeMb.addBox(math::vec3(0.0f), math::vec3(edgeHalfLen, 0.65f, 0.42f), drumMat);

            // Angled radial rib ascending from drum to central zenith oculus
            const float midRad = 0.5f * (outerRad + innerRad);
            const float midY   = 0.5f * (domeBaseY + 0.8f + domePeakY);
            const float ribLen = std::hypot(outerRad - innerRad, domePeakY - (domeBaseY + 0.8f));
            const float pitch  = std::atan2(domePeakY - (domeBaseY + 0.8f), outerRad - innerRad);

            math::mat4 ribMat = glm::translate(
                math::mat4(1.0f),
                math::vec3(std::cos(angle) * midRad, midY, zMid + std::sin(angle) * midRad));
            ribMat = glm::rotate(ribMat, -angle, math::vec3(0.0f, 1.0f, 0.0f));
            ribMat = glm::rotate(ribMat, pitch, math::vec3(0.0f, 0.0f, 1.0f));
            domeMb.addBox(math::vec3(0.0f), math::vec3(0.5f * ribLen, 0.24f, 0.32f), ribMat);

            // Inner zenith oculus diffuser facet
            const float innerEdgeHalf = innerRad * std::tan(kPi / static_cast<float>(kOctSides));
            math::mat4 ocMat = glm::translate(
                math::mat4(1.0f),
                math::vec3(std::cos(angle) * innerRad * 0.65f, domePeakY - 0.12f, zMid + std::sin(angle) * innerRad * 0.65f));
            ocMat = glm::rotate(ocMat, -angle + 0.5f * kPi, math::vec3(0.0f, 1.0f, 0.0f));
            oculusMb.addBox(math::vec3(0.0f), math::vec3(innerEdgeHalf * 0.92f, 0.08f, innerRad * 0.32f), ocMat);
        }

        addSceneSubsystemObject(state, "OctagonalRotundaDome", domeMb.build(),
                                DojoMaterialKind::HullTitaniumPlate);
        addSceneSubsystemObject(state, "RotundaZenithOculus", oculusMb.build(),
                                DojoMaterialKind::OverheadSkylightHex);
    }

    // ── Punctual Light Rig (scaled by Performance Tier & Feature Density) ───
    {
        state.scene.lights.clear();
        const std::size_t maxLights = (p.tier == DojoPerformanceTier::Low)    ? 2U
                                    : (p.tier == DojoPerformanceTier::Medium) ? 6U : 16U;

        // Slot 0: Primary zenith directional skylight (drives cascaded shadows)
        if (maxLights >= 1U) {
            pbr::LightDescriptor sun{};
            sun.kind                = pbr::LightKind::Directional;
            sun.positionOrDirection = safeNormalize(math::vec3(0.18f, -0.96f, 0.21f));
            sun.color               = math::vec3(0.88f, 0.94f, 1.00f);
            sun.radiance            = 2.6f;
            state.scene.lights.push_back(sun);
        }

        // Overhead bay skylight point/area lights along Z
        for (std::uint32_t b = 0; b < p.bayCount && state.scene.lights.size() < maxLights; ++b) {
            const float zBay = zStart + (static_cast<float>(b) + 0.5f) * p.bayLength;
            pbr::LightDescriptor skyPt{};
            skyPt.kind                = pbr::LightKind::Point;
            skyPt.positionOrDirection = math::vec3(0.0f, p.ceilingY - 0.65f, zBay);
            skyPt.color               = math::vec3(0.82f, 0.92f, 1.00f);
            skyPt.radiance            = 14.0f;
            skyPt.falloffExponent     = 1.5f;
            skyPt.rangeMeters         = 32.0f;
            skyPt.width               = 0.65f;
            state.scene.lights.push_back(skyPt);
        }

        // Lateral crimson plasma accent lights & warm zen garden alcove lights
        for (std::uint32_t b = 0; b < p.bayCount && state.scene.lights.size() < maxLights; ++b) {
            const float zBay = zStart + (static_cast<float>(b) + 0.5f) * p.bayLength;
            for (float sx : {-1.0f, 1.0f}) {
                if (state.scene.lights.size() >= maxLights) break;
                pbr::LightDescriptor plasmaPt{};
                plasmaPt.kind                = pbr::LightKind::Point;
                plasmaPt.positionOrDirection = math::vec3(sx * (walkHalfW - 1.2f), 1.85f, zBay);
                plasmaPt.color               = math::vec3(1.00f, 0.24f, 0.16f);
                plasmaPt.radiance            = 7.5f;
                plasmaPt.falloffExponent     = 1.8f;
                plasmaPt.rangeMeters         = 18.0f;
                plasmaPt.width               = 0.35f;
                state.scene.lights.push_back(plasmaPt);
            }
        }
    }

    // ── Authored Spaceship Zen Temple Atmosphere ────────────────────────────
    {
        pbr::Atmosphere atmos{};
        atmos.zenithTint    = math::vec3(0.05f, 0.09f, 0.18f);
        atmos.horizonTint   = math::vec3(0.14f, 0.22f, 0.34f);
        atmos.groundTint    = math::vec3(0.08f, 0.07f, 0.09f);
        atmos.worldRadiance = 1.15f;
        atmos.pulse         = 0.0f;
        state.scene.atmosphere         = atmos;
        state.scene.atmosphereAuthored = true;
    }

    // ── Extract Grade-1 (V^(1)) Subspace Anchors with Prefix-Stable IDs ─────
    {
        state.anchors.clear();
        std::uint64_t nextStableId = 1ULL;

        auto pushAnchor = [&](RoomSubspaceKind kind,
                              const math::vec3& pos,
                              const math::vec3& norm,
                              const math::vec3& tan,
                              const math::vec2& extent,
                              std::uint32_t bayIdx) {
            SubspaceAnchor a{};
            a.kind        = kind;
            a.position    = pos;
            a.normal      = safeNormalize(norm);
            a.tangent     = safeNormalize(tan);
            a.patchExtent = extent;
            a.bayIndex    = bayIdx;
            a.generation  = 0U;
            a.stableId    = nextStableId++;
            a.anchorSeed  = DojoHash::deriveSeed(roomSeed, static_cast<std::uint64_t>(kind) + 0xA00ULL, a.stableId);
            state.anchors.push_back(a);
        };

        const std::uint32_t totalHalfBays = p.bayCount * 2U;
        for (std::uint32_t hb = 0; hb < totalHalfBays; ++hb) {
            const std::uint32_t bayIdx = hb / 2U;
            const float zCenter = zStart + (static_cast<float>(hb) + 0.5f) * halfBayLen;

            // 1. ZenGardenBasin (`zen.basin`) anchors on +X (BilateralX orbit mirrors to -X)
            pushAnchor(RoomSubspaceKind::ZenGardenBasin,
                       math::vec3(0.5f * (p.corridorKeepoutHalfWidth + walkHalfW - 1.8f), p.basinFloorY, zCenter - 1.4f),
                       math::vec3(0.0f, 1.0f, 0.0f),
                       math::vec3(1.0f, 0.0f, 0.0f),
                       math::vec2(2.2f, 2.8f), bayIdx);
            pushAnchor(RoomSubspaceKind::ZenGardenBasin,
                       math::vec3(0.5f * (p.corridorKeepoutHalfWidth + walkHalfW - 1.8f) + 0.9f, p.basinFloorY, zCenter + 1.5f),
                       math::vec3(0.0f, 1.0f, 0.0f),
                       math::vec3(0.0f, 0.0f, 1.0f),
                       math::vec2(2.0f, 2.4f), bayIdx);

            // 2. CornerAlcove (`alcove.specimen`) anchors near outer side perimeter
            pushAnchor(RoomSubspaceKind::CornerAlcove,
                       math::vec3(walkHalfW - 1.15f, p.floorY, zCenter),
                       math::vec3(0.0f, 1.0f, 0.0f),
                       math::vec3(0.0f, 0.0f, 1.0f),
                       math::vec2(1.2f, 1.8f), bayIdx);

            // 3. WalkwayBorder (`botany.mount`) anchors along basin curbing outside keepout
            pushAnchor(RoomSubspaceKind::WalkwayBorder,
                       math::vec3(p.corridorKeepoutHalfWidth + 0.55f, p.floorY, zCenter),
                       math::vec3(0.0f, 1.0f, 0.0f),
                       math::vec3(0.0f, 0.0f, 1.0f),
                       math::vec2(0.45f, 1.5f), bayIdx);

            // 4. RibPillarSurface (`crystal.mount`) anchors on inward-facing arch pillars
            pushAnchor(RoomSubspaceKind::RibPillarSurface,
                       math::vec3(walkHalfW - 0.65f, p.floorY + 2.45f, zStart + static_cast<float>(hb) * halfBayLen),
                       math::vec3(-0.92f, 0.38f, 0.0f),
                       math::vec3(0.0f, 0.0f, 1.0f),
                       math::vec2(0.55f, 0.85f), bayIdx);

            // 5. CeilingCanopy (`conduit.vine`) anchors overhead
            pushAnchor(RoomSubspaceKind::CeilingCanopy,
                       math::vec3(walkHalfW * 0.52f, p.ceilingY - 0.35f, zCenter),
                       math::vec3(0.0f, -1.0f, 0.0f),
                       math::vec3(1.0f, 0.0f, 0.0f),
                       math::vec2(1.5f, 2.2f), bayIdx);

            // 6. GeodeFracture (`geode.fracture`) anchors in lower outer wall recesses
            pushAnchor(RoomSubspaceKind::GeodeFracture,
                       math::vec3(walkHalfW - 0.55f, p.floorY + 1.15f, zCenter + 0.25f * halfBayLen),
                       math::vec3(-0.86f, 0.50f, 0.0f),
                       math::vec3(0.0f, 0.0f, 1.0f),
                       math::vec2(0.85f, 1.10f), bayIdx);
        }

        // 7. CenterSanctuary (`center.sanctuary`) elevated focal anchors above keepout ceiling
        for (std::uint32_t b = 0; b < p.bayCount; ++b) {
            const float zBay = zStart + (static_cast<float>(b) + 0.5f) * p.bayLength;
            pushAnchor(RoomSubspaceKind::CenterSanctuary,
                       math::vec3(0.0f, p.ceilingY - 1.15f, zBay),
                       math::vec3(0.0f, 1.0f, 0.0f),
                       math::vec3(1.0f, 0.0f, 0.0f),
                       math::vec2(2.4f, 2.4f), b);
        }

        state.report.baseSubspaceAnchors = state.anchors.size();
    }

    sourceGuard.dismiss();
    return state;
}

// ─── Part 2: Symmetry Group Orbit Evaluation ────────────────────────────────
std::vector<math::mat4> evaluateSymmetryOrbit(
    const SubspaceAnchor& anchor,
    const SymmetryGroupSpec& spec,
    const DojoRoomParams& roomParams) noexcept {
    std::vector<math::mat4> orbit;

    const math::vec3 N = safeNormalize(anchor.normal);
    const math::vec4 T4 = makeOrthonormalTangent(N, anchor.tangent, 1.0f);
    const math::vec3 T(T4.x, T4.y, T4.z);
    const math::vec3 B = safeNormalize(glm::cross(N, T));

    // Helper that builds an SO(3) (det = +1) world transform from a position,
    // surface normal, and tangent direction so reflected instances never flip inside-out.
    auto makeRightHandedFrame = [](const math::vec3& pos,
                                   const math::vec3& n,
                                   const math::vec3& t) noexcept -> math::mat4 {
        const math::vec3 unitN = safeNormalize(n);
        const math::vec4 orthoT = makeOrthonormalTangent(unitN, t, 1.0f);
        const math::vec3 unitT(orthoT.x, orthoT.y, orthoT.z);
        const math::vec3 unitB = safeNormalize(glm::cross(unitN, unitT));
        math::mat4 m(1.0f);
        m[0] = math::vec4(unitT, 0.0f);
        m[1] = math::vec4(unitN, 0.0f);
        m[2] = math::vec4(unitB, 0.0f);
        m[3] = math::vec4(pos, 1.0f);
        return m;
    };

    const math::vec3 radialOffset =
        (T * std::cos(spec.phaseAngle) + B * std::sin(spec.phaseAngle)) * spec.orbitRadius;
    const math::vec3 basePos = anchor.position + radialOffset;

    switch (spec.kind) {
        case SymmetryGroupKind::Identity: {
            orbit.push_back(makeRightHandedFrame(basePos, N, T));
            break;
        }
        case SymmetryGroupKind::BilateralX: {
            orbit.push_back(makeRightHandedFrame(basePos, N, T));
            if (std::abs(basePos.x) > 0.25f) {
                const math::vec3 reflPos(-basePos.x, basePos.y, basePos.z);
                const math::vec3 reflN(-N.x, N.y, N.z);
                const math::vec3 reflT(-T.x, T.y, T.z);
                orbit.push_back(makeRightHandedFrame(reflPos, reflN, reflT));
            }
            break;
        }
        case SymmetryGroupKind::CyclicAroundAnchor: {
            const std::uint32_t nOrder = std::clamp(spec.orderN, 1U, 24U);
            orbit.reserve(nOrder);
            for (std::uint32_t k = 0; k < nOrder; ++k) {
                const float theta = spec.phaseAngle + kTwoPi * static_cast<float>(k) / static_cast<float>(nOrder);
                const math::vec3 rotT = T * std::cos(theta) + B * std::sin(theta);
                const math::vec3 pos  = anchor.position + rotT * spec.orbitRadius;
                orbit.push_back(makeRightHandedFrame(pos, N, rotT));
            }
            break;
        }
        case SymmetryGroupKind::DihedralAroundAnchor: {
            const std::uint32_t nOrder = std::clamp(spec.orderN, 1U, 16U);
            orbit.reserve(nOrder * 2U);
            for (std::uint32_t k = 0; k < nOrder; ++k) {
                const float theta = spec.phaseAngle + kTwoPi * static_cast<float>(k) / static_cast<float>(nOrder);
                const math::vec3 rotT = T * std::cos(theta) + B * std::sin(theta);
                const math::vec3 pos  = anchor.position + rotT * spec.orbitRadius;
                orbit.push_back(makeRightHandedFrame(pos, N, rotT));

                const float reflTheta = spec.phaseAngle - kTwoPi * static_cast<float>(k) / static_cast<float>(nOrder)
                                      + (kPi / static_cast<float>(nOrder));
                const math::vec3 reflT = T * std::cos(reflTheta) + B * std::sin(reflTheta);
                const math::vec3 reflPos = anchor.position + reflT * std::max(0.15f, spec.orbitRadius * 0.85f);
                orbit.push_back(makeRightHandedFrame(reflPos, N, -reflT));
            }
            break;
        }
        case SymmetryGroupKind::BayTranslationLattice: {
            const std::uint32_t bays = std::clamp(roomParams.bayCount, 1U, 12U);
            for (std::uint32_t b = 0; b < bays; ++b) {
                const float dz = (static_cast<float>(b) - static_cast<float>(anchor.bayIndex)) * roomParams.bayLength;
                const math::vec3 shiftedPos = basePos + math::vec3(0.0f, 0.0f, dz);
                orbit.push_back(makeRightHandedFrame(shiftedPos, N, T));
            }
            break;
        }
        case SymmetryGroupKind::GlideReflectionXZ: {
            orbit.push_back(makeRightHandedFrame(basePos, N, T));
            const float halfBay = 0.5f * roomParams.bayLength;
            const float zMin = -roomParams.entryMarginZ + 1.0f;
            const float zMax = static_cast<float>(roomParams.bayCount) * roomParams.bayLength - roomParams.entryMarginZ - 1.0f;
            float zGlide = basePos.z + halfBay;
            if (zGlide > zMax) zGlide = basePos.z - halfBay;
            if (zGlide >= zMin && zGlide <= zMax && std::abs(basePos.x) > 0.25f) {
                const math::vec3 glidePos(-basePos.x, basePos.y, zGlide);
                const math::vec3 glideN(-N.x, N.y, N.z);
                const math::vec3 glideT(-T.x, T.y, T.z);
                orbit.push_back(makeRightHandedFrame(glidePos, glideN, glideT));
            }
            break;
        }
    }

    return orbit;
}

// ─── Semiring Operator Overloads (+ and *) ──────────────────────────────────
RoomExtensionProgram operator+(const RoomExtensionProgram& a,
                               const RoomExtensionProgram& b) {
    RoomExtensionProgram out{};
    const std::size_t maxStages = std::max(a.stages.size(), b.stages.size());
    out.stages.resize(maxStages);
    for (std::size_t i = 0; i < maxStages; ++i) {
        if (i < a.stages.size()) {
            out.stages[i].parallelOps.insert(out.stages[i].parallelOps.end(),
                                             a.stages[i].parallelOps.begin(),
                                             a.stages[i].parallelOps.end());
        }
        if (i < b.stages.size()) {
            out.stages[i].parallelOps.insert(out.stages[i].parallelOps.end(),
                                             b.stages[i].parallelOps.begin(),
                                             b.stages[i].parallelOps.end());
        }
    }
    return out;
}

RoomExtensionProgram operator*(const RoomExtensionProgram& a,
                               const RoomExtensionProgram& b) {
    RoomExtensionProgram out = a;
    out.stages.insert(out.stages.end(), b.stages.begin(), b.stages.end());
    return out;
}

RoomExtensionProgram operator+(const RoomExtensionOp& a, const RoomExtensionOp& b) {
    RoomExtensionProgram p{};
    p.stages.push_back(RoomExtensionStage{{a, b}});
    return p;
}

RoomExtensionProgram operator+(const RoomExtensionProgram& a, const RoomExtensionOp& b) {
    RoomExtensionProgram pb{};
    pb.stages.push_back(RoomExtensionStage{{b}});
    return a + pb;
}

RoomExtensionProgram operator*(const RoomExtensionOp& a, const RoomExtensionOp& b) {
    RoomExtensionProgram p{};
    p.stages.push_back(RoomExtensionStage{{a}});
    p.stages.push_back(RoomExtensionStage{{b}});
    return p;
}

RoomExtensionProgram operator*(const RoomExtensionProgram& a, const RoomExtensionOp& b) {
    RoomExtensionProgram pb{};
    pb.stages.push_back(RoomExtensionStage{{b}});
    return a * pb;
}

// ─── Part 2: Concrete Procedural Decoration Mesh Generators ─────────────────
namespace {

struct GeneratedDecorationPrototype {
    scene::MeshData             mesh;
    DojoMaterialKind            materialKind = DojoMaterialKind::PiezoelectricCrystal;
    float                       boundingRadius = 0.45f;
    // Local child anchors (position, normal, tangent, childKind) spawned per instance
    struct LocalChildAnchor {
        RoomSubspaceKind kind;
        math::vec3       localPos;
        math::vec3       localNormal;
        math::vec3       localTangent;
        math::vec2       patchExtent;
    };
    std::vector<LocalChildAnchor> localChildren;
};

// Appends a tapered hexagonal/n-sided prism crystal needle with pyramidal apex.
void appendPrismNeedle(MeshBuilder& mb,
                       const math::vec3& basePos,
                       const math::vec3& axisDir,
                       float length,
                       float radiusBase,
                       float radiusTip,
                       std::uint32_t sides,
                       const math::vec4& color,
                       math::vec3* outApexPos = nullptr) {
    sides = std::clamp(sides, 4U, 12U);
    const math::vec3 Y = safeNormalize(axisDir);
    const math::vec4 X4 = makeOrthonormalTangent(Y, math::vec3(1.0f, 0.0f, 0.0f), 1.0f);
    const math::vec3 X(X4.x, X4.y, X4.z);
    const math::vec3 Z = safeNormalize(glm::cross(Y, X));

    const float shoulderLen = length * 0.78f;
    const math::vec3 shoulderCenter = basePos + Y * shoulderLen;
    const math::vec3 apexPos        = basePos + Y * length;
    if (outApexPos) *outApexPos = apexPos;

    for (std::uint32_t s = 0; s < sides; ++s) {
        const float a0 = kTwoPi * static_cast<float>(s) / static_cast<float>(sides);
        const float a1 = kTwoPi * static_cast<float>(s + 1U) / static_cast<float>(sides);
        const float am = 0.5f * (a0 + a1);

        const math::vec3 d0 = X * std::cos(a0) + Z * std::sin(a0);
        const math::vec3 d1 = X * std::cos(a1) + Z * std::sin(a1);
        const math::vec3 dm = safeNormalize(X * std::cos(am) + Z * std::sin(am));
        const math::vec3 tanDir = safeNormalize(d1 - d0);

        const math::vec3 b0 = basePos + d0 * radiusBase;
        const math::vec3 b1 = basePos + d1 * radiusBase;
        const math::vec3 t0 = shoulderCenter + d0 * radiusTip;
        const math::vec3 t1 = shoulderCenter + d1 * radiusTip;

        const std::uint32_t ib0 = mb.addVertex(b0, dm, math::vec2(0.0f, 0.0f), tanDir, color);
        const std::uint32_t ib1 = mb.addVertex(b1, dm, math::vec2(1.0f, 0.0f), tanDir, color);
        const std::uint32_t it1 = mb.addVertex(t1, dm, math::vec2(1.0f, 0.78f), tanDir, color);
        const std::uint32_t it0 = mb.addVertex(t0, dm, math::vec2(0.0f, 0.78f), tanDir, color);
        mb.addQuad(ib0, ib1, it1, it0);

        // Pyramidal termination facet
        const math::vec3 apexNorm = safeNormalize(dm + Y * 0.55f);
        const std::uint32_t ia0 = mb.addVertex(t0,      apexNorm, math::vec2(0.0f, 0.78f), tanDir, color);
        const std::uint32_t ia1 = mb.addVertex(t1,      apexNorm, math::vec2(1.0f, 0.78f), tanDir, color);
        const std::uint32_t ia2 = mb.addVertex(apexPos, apexNorm, math::vec2(0.5f, 1.00f), tanDir, color);
        mb.addTriangle(ia0, ia1, ia2);
    }
}

GeneratedDecorationPrototype buildDecorationPrototype(
    ExtensionKind kind,
    std::uint64_t seed,
    DojoPerformanceTier tier,
    bool bakeUnlit,
    float scale) {
    GeneratedDecorationPrototype proto{};
    const std::uint32_t crystalSides = (tier == DojoPerformanceTier::Low)    ? 4U
                                     : (tier == DojoPerformanceTier::Medium) ? 6U : 8U;

    switch (kind) {
        case ExtensionKind::CrystalCluster: {
            MeshBuilder mb("CrystalClusterProto", bakeUnlit);
            proto.materialKind   = DojoMaterialKind::PiezoelectricCrystal;
            proto.boundingRadius = 0.55f * scale;

            const std::uint32_t needleCount = (tier == DojoPerformanceTier::Low) ? 4U
                                            : (tier == DojoPerformanceTier::Medium) ? 6U : 9U;
            for (std::uint32_t k = 0; k < needleCount; ++k) {
                const std::uint64_t ns = DojoHash::deriveSeed(seed, 0xC125ULL, k);
                const float theta = static_cast<float>(k) * kGoldenAngleRad;
                const float tilt  = (k == 0U) ? 0.06f : DojoHash::uniformRange(ns, 0.22f, 0.68f);
                const math::vec3 dir(
                    std::sin(tilt) * std::cos(theta),
                    std::cos(tilt),
                    std::sin(tilt) * std::sin(theta));
                const float len = scale * ((k == 0U) ? 1.45f : DojoHash::uniformRange(ns ^ 1ULL, 0.65f, 1.25f));
                const float rad = len * 0.16f;
                math::vec3 apex(0.0f);
                appendPrismNeedle(mb, math::vec3(0.0f, -0.04f, 0.0f), dir, len, rad, rad * 0.72f,
                                  crystalSides, math::vec4(0.85f, 0.96f, 1.0f, 1.0f), &apex);
                if (k < 3U) {
                    proto.localChildren.push_back({
                        RoomSubspaceKind::ChildDruzy,
                        apex * 0.72f,
                        safeNormalize(dir),
                        math::vec3(1.0f, 0.0f, 0.0f),
                        math::vec2(0.18f * scale, 0.18f * scale)
                    });
                }
            }
            proto.mesh = mb.build();
            break;
        }
        case ExtensionKind::CyberZenFlora: {
            MeshBuilder mb("CyberZenFloraProto", bakeUnlit);
            proto.materialKind   = DojoMaterialKind::CyberZenBambooFoliage;
            proto.boundingRadius = 0.50f * scale;

            const std::uint32_t stalkCount = (tier == DojoPerformanceTier::Low) ? 3U : 5U;
            for (std::uint32_t s = 0; s < stalkCount; ++s) {
                const float angle = static_cast<float>(s) * kGoldenAngleRad;
                const float dist  = (s == 0U) ? 0.0f : (0.18f * scale);
                math::vec3 curBase(std::cos(angle) * dist, 0.0f, std::sin(angle) * dist);
                const float segLen = 0.48f * scale;
                for (std::uint32_t seg = 0; seg < 4U; ++seg) {
                    const math::vec3 axis = safeNormalize(math::vec3(
                        0.06f * std::cos(angle + static_cast<float>(seg)),
                        1.0f,
                        0.06f * std::sin(angle + static_cast<float>(seg))));
                    math::vec3 nextBase(0.0f);
                    appendPrismNeedle(mb, curBase, axis, segLen, 0.055f * scale, 0.048f * scale,
                                      6U, math::vec4(0.75f, 0.95f, 0.78f, 1.0f), &nextBase);
                    curBase = nextBase - axis * (0.04f * scale);
                }
                if (s < 2U) {
                    proto.localChildren.push_back({
                        RoomSubspaceKind::ChildEpiphyte,
                        curBase * 0.65f,
                        safeNormalize(math::vec3(std::cos(angle), 0.35f, std::sin(angle))),
                        math::vec3(0.0f, 1.0f, 0.0f),
                        math::vec2(0.22f * scale, 0.22f * scale)
                    });
                }
            }
            proto.mesh = mb.build();
            break;
        }
        case ExtensionKind::ZenStoneAndLantern: {
            MeshBuilder mb("ZenStoneAndLanternProto", bakeUnlit);
            proto.materialKind   = DojoMaterialKind::MossBasaltZenStone;
            proto.boundingRadius = 0.65f * scale;

            // Displaced metaball meditation boulder + miniature ishidoro stone lantern
            const std::uint32_t latSegs = (tier == DojoPerformanceTier::Low) ? 6U : 10U;
            const std::uint32_t lonSegs = (tier == DojoPerformanceTier::Low) ? 8U : 14U;
            const auto baseVert = static_cast<std::uint32_t>(mb.mesh.vertices.size());

            for (std::uint32_t iy = 0; iy <= latSegs; ++iy) {
                const float v = static_cast<float>(iy) / static_cast<float>(latSegs);
                const float phi = v * kPi;
                for (std::uint32_t ix = 0; ix <= lonSegs; ++ix) {
                    const float u = static_cast<float>(ix) / static_cast<float>(lonSegs);
                    const float theta = u * kTwoPi;
                    const math::vec3 dir(
                        std::sin(phi) * std::cos(theta),
                        std::cos(phi),
                        std::sin(phi) * std::sin(theta));
                    const float disp = 1.0f + 0.24f * DojoNoise::fbm3D(dir * 2.2f, 3, seed);
                    math::vec3 p = dir * (0.52f * scale * disp);
                    p.y = std::max(-0.05f * scale, p.y * 0.68f + 0.22f * scale);
                    mb.addVertex(p, dir, math::vec2(u, v),
                                 math::vec3(-std::sin(theta), 0.0f, std::cos(theta)));
                }
            }
            const std::uint32_t stride = lonSegs + 1U;
            for (std::uint32_t iy = 0; iy < latSegs; ++iy) {
                for (std::uint32_t ix = 0; ix < lonSegs; ++ix) {
                    const std::uint32_t i00 = baseVert + iy * stride + ix;
                    mb.addQuad(i00, i00 + 1U, i00 + stride + 1U, i00 + stride);
                }
            }

            // Emit ChildEpiphyte & DecorationSurface anchors on the boulder ridge
            proto.localChildren.push_back({
                RoomSubspaceKind::ChildEpiphyte,
                math::vec3(0.0f, 0.56f * scale, 0.0f),
                math::vec3(0.0f, 1.0f, 0.0f),
                math::vec3(1.0f, 0.0f, 0.0f),
                math::vec2(0.28f * scale, 0.28f * scale)
            });
            proto.localChildren.push_back({
                RoomSubspaceKind::DecorationSurface,
                math::vec3(0.22f * scale, 0.42f * scale, 0.14f * scale),
                safeNormalize(math::vec3(0.45f, 0.85f, 0.25f)),
                math::vec3(0.0f, 0.0f, 1.0f),
                math::vec2(0.24f * scale, 0.24f * scale)
            });
            proto.mesh = mb.build();
            break;
        }
        case ExtensionKind::HolographicMandala: {
            MeshBuilder mb("HolographicMandalaProto", bakeUnlit);
            proto.materialKind   = DojoMaterialKind::HolographicMandala;
            proto.boundingRadius = 0.85f * scale;

            const std::uint32_t ringSegs = (tier == DojoPerformanceTier::Low) ? 12U : 24U;
            for (std::uint32_t r = 0; r < 3U; ++r) {
                const float radius = (0.55f + 0.32f * static_cast<float>(r)) * scale;
                const float tilt   = static_cast<float>(r) * 0.38f;
                math::mat4 rot = glm::rotate(math::mat4(1.0f), tilt, math::vec3(1.0f, 0.0f, 0.5f));
                for (std::uint32_t s = 0; s < ringSegs; ++s) {
                    const float a = kTwoPi * static_cast<float>(s) / static_cast<float>(ringSegs);
                    math::mat4 segMat = glm::rotate(rot, a, math::vec3(0.0f, 1.0f, 0.0f));
                    segMat = glm::translate(segMat, math::vec3(radius, 0.0f, 0.0f));
                    mb.addBox(math::vec3(0.0f),
                              math::vec3(0.04f * scale, 0.04f * scale, (kPi * radius / static_cast<float>(ringSegs)) * 0.92f),
                              segMat);
                }
            }
            proto.mesh = mb.build();
            break;
        }
        case ExtensionKind::TectonicGeodeCavity: {
            MeshBuilder mb("TectonicGeodeCavityProto", bakeUnlit);
            proto.materialKind   = DojoMaterialKind::MossBasaltZenStone;
            proto.boundingRadius = 0.62f * scale;

            // Fractured outer basalt collar framing an open geode pocket
            const std::uint32_t collarSegs = 8U;
            for (std::uint32_t s = 0; s < collarSegs; ++s) {
                const float a = kTwoPi * static_cast<float>(s) / static_cast<float>(collarSegs);
                const math::vec3 rimPos(std::cos(a) * 0.42f * scale, 0.18f * scale, std::sin(a) * 0.42f * scale);
                math::mat4 m = glm::translate(math::mat4(1.0f), rimPos);
                m = glm::rotate(m, -a, math::vec3(0.0f, 1.0f, 0.0f));
                mb.addBox(math::vec3(0.0f), math::vec3(0.14f * scale, 0.22f * scale, 0.18f * scale), m);
            }
            proto.localChildren.push_back({
                RoomSubspaceKind::ChildDruzy,
                math::vec3(0.0f, 0.12f * scale, 0.0f),
                math::vec3(0.0f, 1.0f, 0.0f),
                math::vec3(1.0f, 0.0f, 0.0f),
                math::vec2(0.32f * scale, 0.32f * scale)
            });
            proto.mesh = mb.build();
            break;
        }
        case ExtensionKind::ZenAlcoveMonolith: {
            // Motif 4: Levitating diamagnetic meditation monolith + catenary energy filaments
            MeshBuilder mb("ZenAlcoveMonolithProto", bakeUnlit);
            proto.materialKind   = DojoMaterialKind::MossBasaltZenStone;
            proto.boundingRadius = 0.72f * scale;

            // Hovering faceted obelisk stone (elevated at y in [0.45, 1.95] * scale)
            appendPrismNeedle(mb,
                              math::vec3(0.0f, 0.45f * scale, 0.0f),
                              math::vec3(0.0f, 1.0f, 0.0f),
                              1.48f * scale,
                              0.32f * scale,
                              0.22f * scale,
                              6U,
                              math::vec4(0.82f, 0.88f, 0.94f, 1.0f));
            // Basal pedestal ring
            mb.addBox(math::vec3(0.0f, 0.08f * scale, 0.0f),
                      math::vec3(0.45f * scale, 0.08f * scale, 0.45f * scale));

            proto.localChildren.push_back({
                RoomSubspaceKind::ChildEpiphyte,
                math::vec3(0.0f, 0.16f * scale, 0.0f),
                math::vec3(0.0f, 1.0f, 0.0f),
                math::vec3(1.0f, 0.0f, 0.0f),
                math::vec2(0.35f * scale, 0.35f * scale)
            });
            proto.localChildren.push_back({
                RoomSubspaceKind::ChildSpore,
                math::vec3(0.0f, 0.45f * scale, 0.0f),
                math::vec3(0.0f, -1.0f, 0.0f),
                math::vec3(1.0f, 0.0f, 0.0f),
                math::vec2(0.25f * scale, 0.25f * scale)
            });
            proto.mesh = mb.build();
            break;
        }
        case ExtensionKind::EpiphyteFernRosette: {
            // Pass 2 (D^(2)): Golden-angle phyllotaxis fern rosette + bell-flower
            MeshBuilder mb("EpiphyteFernRosetteProto", bakeUnlit);
            proto.materialKind   = DojoMaterialKind::CyberZenBambooFoliage;
            proto.boundingRadius = 0.28f * scale;

            const std::uint32_t frondCount = (tier == DojoPerformanceTier::Low) ? 5U : 8U;
            for (std::uint32_t f = 0; f < frondCount; ++f) {
                const float angle = static_cast<float>(f) * kGoldenAngleRad;
                const math::vec3 dir(
                    std::cos(angle) * 0.78f,
                    0.62f,
                    std::sin(angle) * 0.78f);
                appendPrismNeedle(mb, math::vec3(0.0f), dir, 0.38f * scale,
                                  0.045f * scale, 0.012f * scale, 4U,
                                  math::vec4(0.65f, 1.0f, 0.75f, 1.0f));
            }
            proto.localChildren.push_back({
                RoomSubspaceKind::ChildSpore,
                math::vec3(0.0f, 0.24f * scale, 0.0f),
                math::vec3(0.0f, 1.0f, 0.0f),
                math::vec3(1.0f, 0.0f, 0.0f),
                math::vec2(0.14f * scale, 0.14f * scale)
            });
            proto.mesh = mb.build();
            break;
        }
        case ExtensionKind::DruzyCrystalLining: {
            // Pass 2 (D^(2)): Radial druzy micro-crystal cluster lining
            MeshBuilder mb("DruzyCrystalLiningProto", bakeUnlit);
            proto.materialKind   = DojoMaterialKind::PiezoelectricCrystal;
            proto.boundingRadius = 0.26f * scale;

            const std::uint32_t druzyCount = (tier == DojoPerformanceTier::Low) ? 5U : 9U;
            for (std::uint32_t d = 0; d < druzyCount; ++d) {
                const float angle = static_cast<float>(d) * kGoldenAngleRad;
                const float r     = 0.06f * scale * std::sqrt(static_cast<float>(d + 1U));
                const math::vec3 base(std::cos(angle) * r, 0.0f, std::sin(angle) * r);
                const math::vec3 axis = safeNormalize(math::vec3(
                    0.35f * std::cos(angle), 1.0f, 0.35f * std::sin(angle)));
                appendPrismNeedle(mb, base, axis, 0.26f * scale,
                                  0.042f * scale, 0.025f * scale, crystalSides,
                                  math::vec4(0.92f, 0.75f, 1.0f, 1.0f));
            }
            proto.localChildren.push_back({
                RoomSubspaceKind::ChildSpore,
                math::vec3(0.0f, 0.22f * scale, 0.0f),
                math::vec3(0.0f, 1.0f, 0.0f),
                math::vec3(1.0f, 0.0f, 0.0f),
                math::vec2(0.12f * scale, 0.12f * scale)
            });
            proto.mesh = mb.build();
            break;
        }
        case ExtensionKind::SporeTendrilAndNeedles: {
            // Pass 3 (D^(3)): Bioluminescent spore tendrils & satellite crystal needles
            MeshBuilder mb("SporeTendrilAndNeedlesProto", bakeUnlit);
            proto.materialKind   = DojoMaterialKind::PiezoelectricCrystal;
            proto.boundingRadius = 0.18f * scale;

            for (std::uint32_t n = 0; n < 4U; ++n) {
                const float a = static_cast<float>(n) * (kTwoPi * 0.25f);
                const math::vec3 dir = safeNormalize(math::vec3(0.42f * std::cos(a), 1.0f, 0.42f * std::sin(a)));
                appendPrismNeedle(mb, math::vec3(0.0f), dir, 0.22f * scale,
                                  0.024f * scale, 0.008f * scale, 4U,
                                  math::vec4(0.55f, 1.0f, 0.92f, 1.0f));
            }
            proto.mesh = mb.build();
            break;
        }
    }

    return proto;
}

} // namespace

// ─── Part 2: Apply Extension Stage & Program ────────────────────────────────
void applyExtensionStage(ProceduralRoomState& state,
                         const RoomExtensionStage& stage) {
    if (stage.parallelOps.empty()) return;

    const std::uint32_t stageGen = state.currentGeneration;
    const std::size_t anchorSnapshotCount = state.anchors.size();
    std::vector<SubspaceAnchor> newlySpawnedAnchors;
    std::uint64_t nextChildStableId = (static_cast<std::uint64_t>(stageGen + 1U) << 20U) + 1ULL;

    const bool bakeUnlit = (state.params.shadingMode == DojoShadingMode::LeanBakedUnlit);
    const float globalDensity = std::clamp(state.params.featureDensity, 0.0f, 2.0f);

    for (std::size_t opIdx = 0; opIdx < stage.parallelOps.size(); ++opIdx) {
        const RoomExtensionOp& op = stage.parallelOps[opIdx];
        const std::uint64_t opSeed = DojoHash::deriveSeed(
            state.params.seed, op.seedOffset ^ 0xE710ULL, stageGen * 64ULL + opIdx);

        const float scale = std::max(0.15f, op.scale);
        GeneratedDecorationPrototype proto = buildDecorationPrototype(
            op.kind, opSeed, state.params.tier, bakeUnlit, scale);

        // Effective prefix-stable density threshold in [0, 1]:
        // Combines operator density with global `featureDensity` in [0, 2].
        const float effectiveThreshold = std::clamp(op.density * globalDensity, 0.0f, 1.0f);
        if (effectiveThreshold <= 1e-4f) continue;

        std::vector<scene::InstanceData> acceptedInstances;

        for (std::size_t aIdx = 0; aIdx < anchorSnapshotCount; ++aIdx) {
            const SubspaceAnchor& anchor = state.anchors[aIdx];

            // Match either exact target subspace or generic DecorationSurface when
            // targeting a child subspace in an iterative composition pass.
            const bool kindMatches = (anchor.kind == op.targetSubspace) ||
                (op.targetSubspace == RoomSubspaceKind::DecorationSurface && anchor.generation > 0U) ||
                ((op.targetSubspace == RoomSubspaceKind::ChildEpiphyte ||
                  op.targetSubspace == RoomSubspaceKind::ChildDruzy ||
                  op.targetSubspace == RoomSubspaceKind::ChildSpore) &&
                 anchor.kind == RoomSubspaceKind::DecorationSurface);
            if (!kindMatches) continue;

            // Prefix-stable van der Corput + SplitMix64 rank u_j in [0, 1):
            // Guarantees Active(rho_1) <= Active(rho_2) for rho_1 <= rho_2!
            const float rank = DojoHash::prefixStableRank(anchor.stableId, opSeed);
            if (rank >= effectiveThreshold) continue;

            const std::vector<math::mat4> orbit = evaluateSymmetryOrbit(anchor, op.symmetry, state.params);
            for (std::size_t mIdx = 0; mIdx < orbit.size(); ++mIdx) {
                const math::mat4& worldMat = orbit[mIdx];
                const math::vec3 worldPos  = math::vec3(worldMat[3]);

                // 1. Quotient by the Keepout Ideal K_keepout (unless suspended overhead)
                if (anchor.kind != RoomSubspaceKind::CeilingCanopy &&
                    anchor.kind != RoomSubspaceKind::CenterSanctuary &&
                    !state.keepout.isPermitted(worldPos, proto.boundingRadius * 0.5f)) {
                    state.report.keepoutRejectedCount++;
                    continue;
                }

                // 2. Spatial collision avoidance against prior placed obstacles in the same plane
                bool collides = false;
                if (anchor.generation == 0U) {
                    for (const auto& obs : state.placedObstacles) {
                        const float dist = glm::length(worldPos - math::vec3(obs));
                        if (dist < (proto.boundingRadius + obs.w) * 0.55f) {
                            collides = true;
                            break;
                        }
                    }
                }
                if (collides) continue;

                state.placedObstacles.push_back(math::vec4(worldPos, proto.boundingRadius));

                scene::InstanceData inst{};
                inst.model = worldMat;
                const float tintJit = DojoHash::uniformRange(
                    DojoHash::deriveSeed(opSeed, aIdx + 1ULL, mIdx), 0.88f, 1.10f);
                inst.baseColorTint = math::vec4(tintJit, tintJit, tintJit, 1.0f);
                if (proto.materialKind == DojoMaterialKind::PiezoelectricCrystal ||
                    proto.materialKind == DojoMaterialKind::HolographicMandala) {
                    inst.pbrOverride.w = 0.65f; // subtle per-instance emission boost
                }
                acceptedInstances.push_back(inst);

                // 3. Spawn child subspace anchors (V^(2) / V^(3)) for subsequent `*` passes
                if (op.SecondarySpawnWeight > 0.01f && !proto.localChildren.empty()) {
                    const math::mat3 linear = math::mat3(worldMat);
                    for (const auto& child : proto.localChildren) {
                        SubspaceAnchor ca{};
                        ca.kind        = child.kind;
                        ca.position    = math::vec3(worldMat * math::vec4(child.localPos, 1.0f));
                        ca.normal      = safeNormalize(linear * child.localNormal);
                        ca.tangent     = safeNormalize(linear * child.localTangent);
                        ca.patchExtent = child.patchExtent;
                        ca.bayIndex    = anchor.bayIndex;
                        ca.generation  = stageGen + 1U;
                        ca.stableId    = nextChildStableId++;
                        ca.anchorSeed  = DojoHash::deriveSeed(opSeed, 0xC411DULL, ca.stableId);
                        newlySpawnedAnchors.push_back(ca);
                    }
                }
            }
        }

        if (!acceptedInstances.empty()) {
            const std::string subName = "ExtStage" + std::to_string(stageGen) + "_Op" + std::to_string(opIdx);
            addSceneSubsystemObject(state, subName, std::move(proto.mesh),
                                    proto.materialKind, acceptedInstances);
        }
    }

    state.anchors.insert(state.anchors.end(),
                         newlySpawnedAnchors.begin(),
                         newlySpawnedAnchors.end());
    state.report.spawnedSubspaceAnchors += newlySpawnedAnchors.size();
    state.currentGeneration++;
}

void applyExtensionProgram(ProceduralRoomState& state,
                           const RoomExtensionProgram& program) {
    for (const auto& stage : program.stages) {
        applyExtensionStage(state, stage);
    }
}

// ─── End-to-End Generator & Telemetry Digest ────────────────────────────────
namespace {

void finalizeDojoRoomReport(ProceduralRoomState& state) {
    DojoRoomReport& r = state.report;
    r.masterSeed          = state.params.seed;
    r.tier                = state.params.tier;
    r.textureResolution   = textureResolutionForTier(state.params.tier);
    r.maxDecorationPasses = maxDecorationPassesForTier(state.params.tier);
    r.totalObjects        = state.scene.objects.size();
    r.totalMaterials      = state.scene.materials.size();
    r.totalTextures       = state.scene.textures.size();
    r.totalLights         = state.scene.lights.size();

    r.totalVertices  = 0;
    r.totalTriangles = 0;
    r.totalInstances = 0;

    math::vec3 bmin( 1e30f);
    math::vec3 bmax(-1e30f);
    std::uint64_t digest = DojoHash::splitMix64(state.params.seed ^ 0xD010'2026ULL);

    for (const auto& obj : state.scene.objects) {
        if (obj.mesh < 0 || static_cast<std::size_t>(obj.mesh) >= state.scene.meshes.size()) continue;
        const auto& m = state.scene.meshes[static_cast<std::size_t>(obj.mesh)];
        const std::size_t instCount = obj.instanceTransforms.empty() ? 1U : obj.instanceTransforms.size();

        r.totalInstances += instCount;
        r.totalVertices  += m.vertices.size() * instCount;
        r.totalTriangles += (m.indices.size() / 3U) * instCount;

        digest = DojoHash::splitMix64(digest ^ m.vertices.size() ^ (m.indices.size() << 16U) ^ instCount);

        // Compute world-space AABB
        if (obj.instanceTransforms.empty()) {
            for (const auto& v : m.vertices) {
                const math::vec3 wp = math::vec3(obj.transform * math::vec4(v.position, 1.0f));
                bmin = glm::min(bmin, wp);
                bmax = glm::max(bmax, wp);
            }
        } else {
            for (const auto& instMat : obj.instanceTransforms) {
                const math::mat4 fullMat = obj.transform * instMat;
                for (const auto& v : m.vertices) {
                    const math::vec3 wp = math::vec3(fullMat * math::vec4(v.position, 1.0f));
                    bmin = glm::min(bmin, wp);
                    bmax = glm::max(bmax, wp);
                }
            }
        }
    }

    r.totalTextureBytes = 0;
    for (const auto& tb : state.synthesizedTextures) {
        r.totalTextureBytes += tb.baseColor.byteSize()
                             + tb.normal.byteSize()
                             + tb.metallicRoughness.byteSize()
                             + tb.emissive.byteSize();
    }

    if (bmin.x <= bmax.x) {
        r.worldBoundsMin = bmin;
        r.worldBoundsMax = bmax;
    }
    r.deterministicDigest = digest;
}

} // namespace

ProceduralRoomState generateSpaceshipDojoRoom(const DojoRoomRecipe& recipe) {
    ProceduralRoomState state = generateBaseDojoRoom(recipe.baseRoom);
    scene::EmbeddedSceneSourcesGuard sourceGuard(state.scene);
    applyExtensionProgram(state, recipe.extensions);
    finalizeDojoRoomReport(state);
    sourceGuard.dismiss();
    return state;
}

scene::Scene generateSpaceshipDojoScene(const DojoRoomRecipe& recipe) {
    ProceduralRoomState state = generateSpaceshipDojoRoom(recipe);
    return std::move(state.scene);
}

// ─── Curated Preset Recipes ─────────────────────────────────────────────────
DojoRoomRecipe makeCanonicalRoom01Recipe(
    std::uint64_t seed,
    DojoPerformanceTier tier) {
    DojoRoomRecipe recipe{};
    recipe.baseRoom.seed           = seed;
    recipe.baseRoom.tier           = tier;
    recipe.baseRoom.featureDensity = 1.0f;
    recipe.baseRoom.archProfile    = ArchProfileKind::ChamferedSciFiArch;
    recipe.baseRoom.louverPattern  = LouverPatternKind::AnodizedSlantedBlades;
    return recipe;
}

DojoRoomRecipe makeZenSanctuaryDojoRecipe(
    std::uint64_t seed,
    DojoPerformanceTier tier,
    float featureDensity) {
    DojoRoomRecipe recipe{};
    recipe.baseRoom.seed           = seed;
    recipe.baseRoom.tier           = tier;
    recipe.baseRoom.featureDensity = featureDensity;
    recipe.baseRoom.archProfile    = ArchProfileKind::CyberTorii;
    recipe.baseRoom.louverPattern  = LouverPatternKind::KumikoShojiGrid;

    // Pass 1 (D^(1) Macro Substrates): Zen boulders + bamboo groves + alcove monoliths + central mandala
    RoomExtensionOp zenStones{
        .kind                 = ExtensionKind::ZenStoneAndLantern,
        .targetSubspace       = RoomSubspaceKind::ZenGardenBasin,
        .symmetry             = {SymmetryGroupKind::BilateralX, 4, 0.0f, 0.0f},
        .seedOffset           = 0x101ULL,
        .density              = 0.75f,
        .scale                = 1.0f,
        .SecondarySpawnWeight = 1.0f,
    };
    RoomExtensionOp bambooFlora{
        .kind                 = ExtensionKind::CyberZenFlora,
        .targetSubspace       = RoomSubspaceKind::WalkwayBorder,
        .symmetry             = {SymmetryGroupKind::BilateralX, 4, 0.0f, 0.0f},
        .seedOffset           = 0x202ULL,
        .density              = 0.70f,
        .scale                = 1.0f,
        .SecondarySpawnWeight = 1.0f,
    };
    RoomExtensionOp alcoveMonoliths{
        .kind                 = ExtensionKind::ZenAlcoveMonolith,
        .targetSubspace       = RoomSubspaceKind::CornerAlcove,
        .symmetry             = {SymmetryGroupKind::BilateralX, 2, 0.0f, 0.0f},
        .seedOffset           = 0x303ULL,
        .density              = 0.80f,
        .scale                = 0.95f,
        .SecondarySpawnWeight = 1.0f,
    };
    RoomExtensionOp ribCrystals{
        .kind                 = ExtensionKind::CrystalCluster,
        .targetSubspace       = RoomSubspaceKind::RibPillarSurface,
        .symmetry             = {SymmetryGroupKind::BilateralX, 4, 0.0f, 0.0f},
        .seedOffset           = 0x404ULL,
        .density              = 0.65f,
        .scale                = 0.85f,
        .SecondarySpawnWeight = 1.0f,
    };
    RoomExtensionOp centerMandala{
        .kind                 = ExtensionKind::HolographicMandala,
        .targetSubspace       = RoomSubspaceKind::CenterSanctuary,
        .symmetry             = {SymmetryGroupKind::Identity, 1, 0.0f, 0.0f},
        .seedOffset           = 0x505ULL,
        .density              = 0.90f,
        .scale                = 1.15f,
        .SecondarySpawnWeight = 0.0f,
    };

    // Pass 2 (D^(2) Epiphytes & Druzy Linings): grows on V^(2) child anchors spawned by Pass 1
    RoomExtensionOp epiphyteFerns{
        .kind                 = ExtensionKind::EpiphyteFernRosette,
        .targetSubspace       = RoomSubspaceKind::ChildEpiphyte,
        .symmetry             = {SymmetryGroupKind::CyclicAroundAnchor, 3, 0.14f, 0.0f},
        .seedOffset           = 0x606ULL,
        .density              = 0.80f,
        .scale                = 0.75f,
        .SecondarySpawnWeight = 1.0f,
    };
    RoomExtensionOp druzyLinings{
        .kind                 = ExtensionKind::DruzyCrystalLining,
        .targetSubspace       = RoomSubspaceKind::ChildDruzy,
        .symmetry             = {SymmetryGroupKind::Identity, 1, 0.0f, 0.0f},
        .seedOffset           = 0x707ULL,
        .density              = 0.80f,
        .scale                = 0.70f,
        .SecondarySpawnWeight = 1.0f,
    };

    // Pass 3 (D^(3) Micro-Detail): grows on V^(3) child anchors on High tier
    RoomExtensionOp sporeTendrils{
        .kind                 = ExtensionKind::SporeTendrilAndNeedles,
        .targetSubspace       = RoomSubspaceKind::ChildSpore,
        .symmetry             = {SymmetryGroupKind::Identity, 1, 0.0f, 0.0f},
        .seedOffset           = 0x808ULL,
        .density              = 0.85f,
        .scale                = 0.65f,
        .SecondarySpawnWeight = 0.0f,
    };

    const std::uint32_t maxPasses = maxDecorationPassesForTier(tier);
    RoomExtensionProgram prog = zenStones + bambooFlora + alcoveMonoliths + ribCrystals + centerMandala;
    if (maxPasses >= 2U) {
        prog = prog * (epiphyteFerns + druzyLinings);
    }
    if (maxPasses >= 3U) {
        prog = prog * sporeTendrils;
    }
    recipe.extensions = std::move(prog);
    return recipe;
}

DojoRoomRecipe makeCrystalOvergrowthRecipe(
    std::uint64_t seed,
    DojoPerformanceTier tier,
    float featureDensity) {
    DojoRoomRecipe recipe{};
    recipe.baseRoom.seed           = seed;
    recipe.baseRoom.tier           = tier;
    recipe.baseRoom.featureDensity = featureDensity;

    // Stage 0: Zen boulders + tectonic geode cavities
    RoomExtensionOp boulders{
        .kind                 = ExtensionKind::ZenStoneAndLantern,
        .targetSubspace       = RoomSubspaceKind::ZenGardenBasin,
        .symmetry             = {SymmetryGroupKind::BilateralX, 4, 0.0f, 0.0f},
        .seedOffset           = 0xA01ULL,
        .density              = 0.85f,
        .scale                = 1.15f,
        .SecondarySpawnWeight = 1.0f,
    };
    RoomExtensionOp geodes{
        .kind                 = ExtensionKind::TectonicGeodeCavity,
        .targetSubspace       = RoomSubspaceKind::GeodeFracture,
        .symmetry             = {SymmetryGroupKind::BilateralX, 4, 0.0f, 0.0f},
        .seedOffset           = 0xA02ULL,
        .density              = 0.80f,
        .scale                = 1.05f,
        .SecondarySpawnWeight = 1.0f,
    };

    // Stage 1: Primary crystals growing on boulders + druzy linings inside geodes
    RoomExtensionOp primaryCrystals{
        .kind                 = ExtensionKind::CrystalCluster,
        .targetSubspace       = RoomSubspaceKind::DecorationSurface,
        .symmetry             = {SymmetryGroupKind::CyclicAroundAnchor, 3, 0.16f, 0.2f},
        .seedOffset           = 0xB01ULL,
        .density              = 0.90f,
        .scale                = 0.68f,
        .SecondarySpawnWeight = 1.0f,
    };
    RoomExtensionOp druzyCrystals{
        .kind                 = ExtensionKind::DruzyCrystalLining,
        .targetSubspace       = RoomSubspaceKind::ChildDruzy,
        .symmetry             = {SymmetryGroupKind::DihedralAroundAnchor, 2, 0.12f, 0.0f},
        .seedOffset           = 0xB02ULL,
        .density              = 0.90f,
        .scale                = 0.72f,
        .SecondarySpawnWeight = 1.0f,
    };

    // Stage 2: Secondary crystal needles budding on Stage 1 crystal tips
    RoomExtensionOp secondaryNeedles{
        .kind                 = ExtensionKind::SporeTendrilAndNeedles,
        .targetSubspace       = RoomSubspaceKind::ChildSpore,
        .symmetry             = {SymmetryGroupKind::Identity, 1, 0.0f, 0.0f},
        .seedOffset           = 0xC01ULL,
        .density              = 0.95f,
        .scale                = 0.55f,
        .SecondarySpawnWeight = 0.0f,
    };

    recipe.extensions = (boulders + geodes) * (primaryCrystals + druzyCrystals) * secondaryNeedles;
    return recipe;
}

// ─── Part 3: Multi-Room Spaceship Temple Complex (Category of Rooms & Portals)

pbr::Atmosphere makeTempleRoomAtmosphere(TempleRoomModuleKind kind) noexcept {
    pbr::Atmosphere atmos{};
    switch (kind) {
        case TempleRoomModuleKind::EntryAirlock:
            // Crisp deep-space decontamination vestibule with high-contrast starfield
            atmos.zenithTint         = math::vec3(0.03f, 0.06f, 0.14f);
            atmos.horizonTint        = math::vec3(0.10f, 0.18f, 0.30f);
            atmos.groundTint         = math::vec3(0.09f, 0.06f, 0.08f);
            atmos.worldRadiance      = 1.05f;
            atmos.starDensity        = 0.48f;
            atmos.starBrightness     = 1.25f;
            atmos.starTwinkleRate    = 0.35f;
            atmos.auroraStrength     = 0.08f;
            atmos.auroraTint         = math::vec3(0.95f, 0.28f, 0.22f);
            atmos.galacticStrength   = 0.20f;
            atmos.galacticTint       = math::vec3(0.75f, 0.82f, 1.00f);
            break;

        case TempleRoomModuleKind::ZenSanctuaryHall:
            // Serene twilight Kare-sansui meditation hall with soft lavender-cyan galactic band
            atmos.zenithTint         = math::vec3(0.05f, 0.09f, 0.18f);
            atmos.horizonTint        = math::vec3(0.14f, 0.22f, 0.34f);
            atmos.groundTint         = math::vec3(0.08f, 0.07f, 0.09f);
            atmos.worldRadiance      = 1.15f;
            atmos.starDensity        = 0.35f;
            atmos.starBrightness     = 1.05f;
            atmos.starTwinkleRate    = 0.20f;
            atmos.auroraStrength     = 0.18f;
            atmos.auroraTint         = math::vec3(0.25f, 0.85f, 0.75f);
            atmos.galacticStrength   = 0.42f;
            atmos.galacticTint       = math::vec3(0.85f, 0.80f, 1.00f);
            break;

        case TempleRoomModuleKind::OctagonalMeditationRotunda:
            // High-vaulted celestial oculus chamber with golden-emerald aurora & bright galactic core
            atmos.zenithTint         = math::vec3(0.08f, 0.14f, 0.26f);
            atmos.horizonTint        = math::vec3(0.22f, 0.28f, 0.40f);
            atmos.groundTint         = math::vec3(0.11f, 0.09f, 0.12f);
            atmos.worldRadiance      = 1.35f;
            atmos.starDensity        = 0.55f;
            atmos.starBrightness     = 1.35f;
            atmos.starTwinkleRate    = 0.25f;
            atmos.auroraStrength     = 0.45f;
            atmos.auroraTint         = math::vec3(0.40f, 0.95f, 0.65f);
            atmos.galacticStrength   = 0.68f;
            atmos.galacticTint       = math::vec3(0.95f, 0.86f, 0.72f);
            break;

        case TempleRoomModuleKind::BioluminescentArboretum:
            // Lush bioluminescent crystal-and-flora conservatory with emerald-cyan aurora glow
            atmos.zenithTint         = math::vec3(0.04f, 0.14f, 0.16f);
            atmos.horizonTint        = math::vec3(0.10f, 0.32f, 0.28f);
            atmos.groundTint         = math::vec3(0.05f, 0.12f, 0.10f);
            atmos.worldRadiance      = 1.25f;
            atmos.starDensity        = 0.30f;
            atmos.starBrightness     = 1.00f;
            atmos.starTwinkleRate    = 0.40f;
            atmos.auroraStrength     = 0.62f;
            atmos.auroraTint         = math::vec3(0.18f, 1.00f, 0.62f);
            atmos.galacticStrength   = 0.38f;
            atmos.galacticTint       = math::vec3(0.55f, 0.95f, 0.88f);
            break;
    }
    return atmos;
}

pbr::Atmosphere evaluateTempleComplexAtmosphere(
    const ProceduralTempleComplexState& complex,
    const math::vec3& worldPos) noexcept {
    if (complex.placedRooms.empty()) {
        return complex.mergedState.scene.atmosphere;
    }

    const std::size_t curRoomIdx = findContainingTempleRoomIndex(complex, worldPos);
    pbr::Atmosphere blended = complex.placedRooms[curRoomIdx].atmosphere;

    // Smoothly blend across any open portal collar within transitionRadius of worldPos
    constexpr float kTransitionRadius = 7.50f;
    for (const auto& pm : complex.portals) {
        if (pm.openRatio <= 0.05f) continue;
        if (pm.fromNodeIndex >= complex.placedRooms.size() ||
            pm.toNodeIndex   >= complex.placedRooms.size()) {
            continue;
        }
        if (pm.fromNodeIndex != curRoomIdx && pm.toNodeIndex != curRoomIdx) {
            continue;
        }

        const bool isLateralX = (pm.direction == TemplePortalDirection::StarboardPlusX ||
                                 pm.direction == TemplePortalDirection::PortMinusX);
        // Signed coordinate along the portal normal from `fromNode` toward `toNode`
        const math::vec3 rel = worldPos - pm.portalCenterWorld;
        const float axialDist = glm::dot(rel, pm.portalNormalWorld);
        const float lateralDist = isLateralX ? std::abs(rel.z) : std::abs(rel.x);

        if ( std::abs(axialDist) < kTransitionRadius &&
             lateralDist < (pm.apertureHalfSize.x + 6.0f) ) {
            // u = 0 deep inside fromNode, u = 0.5 at portal center, u = 1 deep inside toNode
            const float rawU = std::clamp(0.5f + 0.5f * (axialDist / kTransitionRadius), 0.0f, 1.0f);
            const float smoothU = rawU * rawU * (3.0f - 2.0f * rawU);
            const pbr::Atmosphere& fromAtmos = complex.placedRooms[pm.fromNodeIndex].atmosphere;
            const pbr::Atmosphere& toAtmos   = complex.placedRooms[pm.toNodeIndex].atmosphere;
            blended = pbr::blendAtmosphere(fromAtmos, toAtmos, smoothU);
            break;
        }
    }

    return blended;
}

DojoRoomRecipe makeTempleRoomModuleRecipe(
    TempleRoomModuleKind kind,
    std::uint64_t seed,
    DojoPerformanceTier tier,
    float featureDensity,
    float foreDoorOpenRatio,
    float aftDoorOpenRatio) {
    switch (kind) {
        case TempleRoomModuleKind::EntryAirlock: {
            DojoRoomRecipe r = makeCanonicalRoom01Recipe(seed, tier);
            r.baseRoom.bayCount          = 1U;
            r.baseRoom.bayLength         = 18.0f;
            r.baseRoom.entryMarginZ      = 3.50f;
            r.baseRoom.roomWidth         = 24.0f;
            r.baseRoom.walkwayWidth      = 19.6f;
            r.baseRoom.ceilingY          = 8.60f;
            r.baseRoom.hullTopY          = 8.70f;
            r.baseRoom.featureDensity    = std::clamp(featureDensity, 0.35f, 1.5f);
            r.baseRoom.archProfile       = ArchProfileKind::ChamferedSciFiArch;
            r.baseRoom.louverPattern     = LouverPatternKind::AnodizedSlantedBlades;
            r.baseRoom.foreDoorOpenRatio = foreDoorOpenRatio;
            r.baseRoom.aftDoorOpenRatio  = aftDoorOpenRatio;

            RoomExtensionOp guardMonoliths{
                .kind                 = ExtensionKind::ZenAlcoveMonolith,
                .targetSubspace       = RoomSubspaceKind::CornerAlcove,
                .symmetry             = {SymmetryGroupKind::BilateralX, 2, 0.0f, 0.0f},
                .seedOffset           = 0xE01ULL,
                .density              = 0.85f,
                .scale                = 0.85f,
                .SecondarySpawnWeight = 0.0f,
            };
            r.extensions.stages.push_back(RoomExtensionStage{{guardMonoliths}});
            return r;
        }
        case TempleRoomModuleKind::ZenSanctuaryHall: {
            DojoRoomRecipe r = makeZenSanctuaryDojoRecipe(seed, tier, featureDensity);
            r.baseRoom.bayCount          = 3U;
            r.baseRoom.foreDoorOpenRatio = foreDoorOpenRatio;
            r.baseRoom.aftDoorOpenRatio  = aftDoorOpenRatio;
            return r;
        }
        case TempleRoomModuleKind::OctagonalMeditationRotunda: {
            DojoRoomRecipe r = makeZenSanctuaryDojoRecipe(seed, tier, featureDensity);
            r.baseRoom.bayCount           = 2U;
            r.baseRoom.bayLength          = 21.0f;
            r.baseRoom.entryMarginZ       = 4.50f;
            r.baseRoom.roomWidth          = 38.0f;
            r.baseRoom.walkwayWidth       = 30.8f;
            r.baseRoom.ceilingY           = 12.80f;
            r.baseRoom.hullTopY           = 13.00f;
            r.baseRoom.archProfile        = ArchProfileKind::CyberTorii;
            r.baseRoom.louverPattern      = LouverPatternKind::KumikoShojiGrid;
            r.baseRoom.includeRotundaDome = true;
            r.baseRoom.foreDoorOpenRatio  = foreDoorOpenRatio;
            r.baseRoom.aftDoorOpenRatio   = aftDoorOpenRatio;

            // Boost dihedral mandala & crystal resonance inside the rotunda
            RoomExtensionOp rotundaMandala{
                .kind                 = ExtensionKind::HolographicMandala,
                .targetSubspace       = RoomSubspaceKind::CenterSanctuary,
                .symmetry             = {SymmetryGroupKind::DihedralAroundAnchor, 4, 1.25f, 0.0f},
                .seedOffset           = 0xF08ULL,
                .density              = 1.0f,
                .scale                = 1.35f,
                .SecondarySpawnWeight = 0.0f,
            };
            r.extensions = r.extensions + rotundaMandala;
            return r;
        }
        case TempleRoomModuleKind::BioluminescentArboretum: {
            const float lushDensity = std::clamp(featureDensity * 1.25f, 0.45f, 2.0f);
            DojoRoomRecipe r = makeCrystalOvergrowthRecipe(seed, tier, lushDensity);
            r.baseRoom.bayCount          = 2U;
            r.baseRoom.bayLength         = 20.327f;
            r.baseRoom.roomWidth         = 33.0f;
            r.baseRoom.walkwayWidth      = 26.8f;
            r.baseRoom.ceilingY          = 11.10f;
            r.baseRoom.hullTopY          = 11.20f;
            r.baseRoom.archProfile       = ArchProfileKind::CyberTorii;
            r.baseRoom.louverPattern     = LouverPatternKind::KumikoShojiGrid;
            r.baseRoom.foreDoorOpenRatio = foreDoorOpenRatio;
            r.baseRoom.aftDoorOpenRatio  = aftDoorOpenRatio;

            // Add lush bamboo groves & epiphyte ferns alongside the crystal overgrowth
            RoomExtensionOp arboretumBamboo{
                .kind                 = ExtensionKind::CyberZenFlora,
                .targetSubspace       = RoomSubspaceKind::WalkwayBorder,
                .symmetry             = {SymmetryGroupKind::BilateralX, 4, 0.0f, 0.0f},
                .seedOffset           = 0x991ULL,
                .density              = 0.90f,
                .scale                = 1.15f,
                .SecondarySpawnWeight = 1.0f,
            };
            RoomExtensionOp arboretumFerns{
                .kind                 = ExtensionKind::EpiphyteFernRosette,
                .targetSubspace       = RoomSubspaceKind::ChildEpiphyte,
                .symmetry             = {SymmetryGroupKind::CyclicAroundAnchor, 4, 0.16f, 0.0f},
                .seedOffset           = 0x992ULL,
                .density              = 0.90f,
                .scale                = 0.85f,
                .SecondarySpawnWeight = 1.0f,
            };
            r.extensions = (r.extensions + arboretumBamboo) * arboretumFerns;
            return r;
        }
    }
    return makeZenSanctuaryDojoRecipe(seed, tier, featureDensity);
}

DojoTempleComplexRecipe makeCanonicalTempleComplexRecipe(
    std::uint64_t seed,
    DojoPerformanceTier tier,
    float featureDensity) {
    DojoTempleComplexRecipe complex{};
    complex.seed           = seed;
    complex.tier           = tier;
    complex.featureDensity = featureDensity;

    const std::array<std::pair<TempleRoomModuleKind, const char*>, 4> chainSpecs = {{
        {TempleRoomModuleKind::EntryAirlock,               "EntryAirlock"},
        {TempleRoomModuleKind::ZenSanctuaryHall,           "ZenSanctuaryHall"},
        {TempleRoomModuleKind::OctagonalMeditationRotunda, "OctagonalMeditationRotunda"},
        {TempleRoomModuleKind::BioluminescentArboretum,    "BioluminescentArboretum"},
    }};

    complex.nodes.reserve(chainSpecs.size());
    for (std::uint32_t i = 0; i < static_cast<std::uint32_t>(chainSpecs.size()); ++i) {
        const bool hasForePortal = (i > 0U);
        const bool hasAftPortal  = (i + 1U < static_cast<std::uint32_t>(chainSpecs.size()));
        const std::uint64_t nodeSeed = DojoHash::deriveSeed(seed, 0x7E491E00ULL, i);

        TempleRoomNodeSpec node{};
        node.nodeId = i;
        node.name   = chainSpecs[i].second;
        node.kind   = chainSpecs[i].first;
        node.recipe = makeTempleRoomModuleRecipe(
            node.kind,
            nodeSeed,
            tier,
            featureDensity,
            hasForePortal ? 1.0f : 0.0f,
            hasAftPortal  ? 1.0f : 0.0f);
        complex.nodes.push_back(std::move(node));
    }

    complex.portals.reserve(chainSpecs.size() - 1U);
    for (std::uint32_t i = 0; i + 1U < static_cast<std::uint32_t>(chainSpecs.size()); ++i) {
        TemplePortalMorphism portal{};
        portal.fromNodeIndex    = i;
        portal.toNodeIndex      = i + 1U;
        portal.direction        = TemplePortalDirection::AftPlusZ;
        portal.corridorLength   = 3.60f;
        portal.openRatio        = 1.0f;
        portal.apertureHalfSize = math::vec2(4.20f, 4.175f);
        complex.portals.push_back(portal);
    }

    return complex;
}

DojoTempleComplexRecipe makeCruciformTempleComplexRecipe(
    std::uint64_t seed,
    DojoPerformanceTier tier,
    float featureDensity) {
    DojoTempleComplexRecipe complex = makeCanonicalTempleComplexRecipe(seed, tier, featureDensity);

    // Add Node 4: StarboardCrystalReliquary (+X transept wing off Node 2 Rotunda)
    {
        TempleRoomNodeSpec starboardWing{};
        starboardWing.nodeId = 4U;
        starboardWing.name   = "StarboardCrystalReliquary";
        starboardWing.kind   = TempleRoomModuleKind::BioluminescentArboretum;
        starboardWing.recipe = makeTempleRoomModuleRecipe(
            TempleRoomModuleKind::BioluminescentArboretum,
            DojoHash::deriveSeed(seed, 0x7E491E00ULL, 4U),
            tier,
            featureDensity,
            0.0f,
            0.0f);
        starboardWing.recipe.baseRoom.bayCount  = 1U;
        starboardWing.recipe.baseRoom.roomWidth = 24.0f;
        starboardWing.recipe.baseRoom.walkwayWidth = 19.6f;
        complex.nodes.push_back(std::move(starboardWing));

        TemplePortalMorphism starboardPortal{};
        starboardPortal.fromNodeIndex    = 2U; // OctagonalMeditationRotunda
        starboardPortal.toNodeIndex      = 4U;
        starboardPortal.direction        = TemplePortalDirection::StarboardPlusX;
        starboardPortal.corridorLength   = 4.20f;
        starboardPortal.openRatio        = 1.0f;
        starboardPortal.apertureHalfSize = math::vec2(4.20f, 4.175f);
        complex.portals.push_back(starboardPortal);
    }

    // Add Node 5: PortZenPavilion (-X transept wing off Node 2 Rotunda)
    {
        TempleRoomNodeSpec portWing{};
        portWing.nodeId = 5U;
        portWing.name   = "PortZenPavilion";
        portWing.kind   = TempleRoomModuleKind::ZenSanctuaryHall;
        portWing.recipe = makeTempleRoomModuleRecipe(
            TempleRoomModuleKind::ZenSanctuaryHall,
            DojoHash::deriveSeed(seed, 0x7E491E00ULL, 5U),
            tier,
            featureDensity,
            0.0f,
            0.0f);
        portWing.recipe.baseRoom.bayCount  = 1U;
        portWing.recipe.baseRoom.roomWidth = 24.0f;
        portWing.recipe.baseRoom.walkwayWidth = 19.6f;
        complex.nodes.push_back(std::move(portWing));

        TemplePortalMorphism portPortal{};
        portPortal.fromNodeIndex    = 2U; // OctagonalMeditationRotunda
        portPortal.toNodeIndex      = 5U;
        portPortal.direction        = TemplePortalDirection::PortMinusX;
        portPortal.corridorLength   = 4.20f;
        portPortal.openRatio        = 1.0f;
        portPortal.apertureHalfSize = math::vec2(4.20f, 4.175f);
        complex.portals.push_back(portPortal);
    }

    return complex;
}

namespace {

// Appends an articulated inter-room portal collar tunnel connecting room `fromRoom`
// to room `toRoom` along `ioPortal.direction` (+Z, -Z, +X, or -X).
void appendInterRoomPortalCollar(
    ProceduralRoomState& mergedState,
    TemplePortalMorphism& ioPortal,
    const TempleRoomPlacedNode& fromRoom,
    const TempleRoomPlacedNode& toRoom,
    bool bakeUnlit) {
    const float floorY   = 0.5f * (fromRoom.worldKeepout.floorY + toRoom.worldKeepout.floorY);
    const float halfW    = ioPortal.apertureHalfSize.x;
    const float doorTopY = floorY + 2.0f * ioPortal.apertureHalfSize.y;
    const float midY     = 0.5f * (floorY + doorTopY);

    const bool isLateralX = (ioPortal.direction == TemplePortalDirection::StarboardPlusX ||
                             ioPortal.direction == TemplePortalDirection::PortMinusX);

    math::vec3 collarCenter(0.0f);
    math::vec3 collarHalfExtents(0.0f);

    if (!isLateralX) {
        const float zStart = std::min(fromRoom.worldKeepout.zMax, toRoom.worldKeepout.zMax);
        const float zEnd   = std::max(fromRoom.worldKeepout.zMin, toRoom.worldKeepout.zMin);
        const float zMid   = 0.5f * (zStart + zEnd);
        const float halfLenZ = std::max(0.25f, 0.5f * std::abs(zEnd - zStart) + 0.35f);
        const float centerX  = 0.5f * (fromRoom.worldOffset.x + toRoom.worldOffset.x);

        collarCenter      = math::vec3(centerX, midY, zMid);
        collarHalfExtents = math::vec3(halfW, 0.5f * (doorTopY - floorY), halfLenZ);
        ioPortal.portalCenterWorld = collarCenter;
        ioPortal.portalNormalWorld = (ioPortal.direction == TemplePortalDirection::AftPlusZ)
            ? math::vec3(0.0f, 0.0f, 1.0f)
            : math::vec3(0.0f, 0.0f, -1.0f);
    } else {
        const float xFromEdge = (ioPortal.direction == TemplePortalDirection::StarboardPlusX)
            ? fromRoom.worldBoundsMax.x
            : fromRoom.worldBoundsMin.x;
        const float xToEdge = (ioPortal.direction == TemplePortalDirection::StarboardPlusX)
            ? toRoom.worldBoundsMin.x
            : toRoom.worldBoundsMax.x;
        const float xMid     = 0.5f * (xFromEdge + xToEdge);
        const float halfLenX = std::max(0.25f, 0.5f * std::abs(xToEdge - xFromEdge) + 0.35f);
        const float centerZ  = 0.5f * (fromRoom.worldKeepout.zMin + fromRoom.worldKeepout.zMax);

        collarCenter      = math::vec3(xMid, midY, centerZ);
        collarHalfExtents = math::vec3(halfLenX, 0.5f * (doorTopY - floorY), halfW);
        ioPortal.portalCenterWorld = collarCenter;
        ioPortal.portalNormalWorld = (ioPortal.direction == TemplePortalDirection::StarboardPlusX)
            ? math::vec3(1.0f, 0.0f, 0.0f)
            : math::vec3(-1.0f, 0.0f, 0.0f);
    }

    ioPortal.collarBoundsMin  = collarCenter - collarHalfExtents - math::vec3(0.65f, 0.25f, 0.65f);
    ioPortal.collarBoundsMax  = collarCenter + collarHalfExtents + math::vec3(0.65f, 0.85f, 0.65f);
    ioPortal.firstObjectIndex = static_cast<std::uint32_t>(mergedState.scene.objects.size());

    const std::string tag = "PortalCollar_" + std::to_string(ioPortal.fromNodeIndex)
                          + "_to_" + std::to_string(ioPortal.toNodeIndex);

    // 1. Chamfered titanium airlock collar ribs & soffit
    {
        MeshBuilder hullMb(tag + "_Hull", bakeUnlit);
        for (float side : {-1.0f, 1.0f}) {
            if (!isLateralX) {
                hullMb.addBox(math::vec3(collarCenter.x + side * (halfW + 0.42f), midY, collarCenter.z),
                              math::vec3(0.38f, collarHalfExtents.y, collarHalfExtents.z));
            } else {
                hullMb.addBox(math::vec3(collarCenter.x, midY, collarCenter.z + side * (halfW + 0.42f)),
                              math::vec3(collarHalfExtents.x, collarHalfExtents.y, 0.38f));
            }
        }
        hullMb.addBox(math::vec3(collarCenter.x, doorTopY + 0.35f, collarCenter.z),
                      math::vec3(collarHalfExtents.x + 0.45f, 0.35f, collarHalfExtents.z + 0.45f));
        addSceneSubsystemObject(mergedState, tag + "_Hull", hullMb.build(),
                                DojoMaterialKind::HullTitaniumPlate);
    }

    // 2. Continuous Tatami/basalt bridge deck spanning the portal threshold
    {
        MeshBuilder deckMb(tag + "_Deck", bakeUnlit);
        deckMb.addBox(math::vec3(collarCenter.x, floorY - 0.07f, collarCenter.z),
                      math::vec3(collarHalfExtents.x, 0.07f, collarHalfExtents.z),
                      math::mat4(1.0f), 0.35f);
        addSceneSubsystemObject(mergedState, tag + "_Deck", deckMb.build(),
                                DojoMaterialKind::WalkwayTatamiStone);
    }

    // 3. Crimson plasma threshold beacon strips framing the collar interior
    {
        MeshBuilder lightMb(tag + "_Beacons", bakeUnlit);
        for (float side : {-1.0f, 1.0f}) {
            if (!isLateralX) {
                lightMb.addBox(math::vec3(collarCenter.x + side * (halfW - 0.04f), midY, collarCenter.z),
                               math::vec3(0.06f, 0.84f * collarHalfExtents.y, 0.12f));
            } else {
                lightMb.addBox(math::vec3(collarCenter.x, midY, collarCenter.z + side * (halfW - 0.04f)),
                               math::vec3(0.12f, 0.84f * collarHalfExtents.y, 0.06f));
            }
        }
        lightMb.addBox(math::vec3(collarCenter.x, doorTopY - 0.05f, collarCenter.z),
                       !isLateralX ? math::vec3(halfW * 0.88f, 0.06f, 0.12f)
                                   : math::vec3(0.12f, 0.06f, halfW * 0.88f));
        addSceneSubsystemObject(mergedState, tag + "_Beacons", lightMb.build(),
                                DojoMaterialKind::CrimsonPlasmaLight);
    }

    ioPortal.objectCount = static_cast<std::uint32_t>(mergedState.scene.objects.size())
                         - ioPortal.firstObjectIndex;
}

} // namespace

ProceduralTempleComplexState generateSpaceshipTempleComplex(
    const DojoTempleComplexRecipe& rawRecipe) {
    DojoTempleComplexRecipe recipe = rawRecipe;
    if (recipe.nodes.empty()) {
        recipe = makeCanonicalTempleComplexRecipe(
            rawRecipe.seed, rawRecipe.tier, rawRecipe.featureDensity);
    }

    ProceduralTempleComplexState complex{};
    scene::EmbeddedSceneSourcesGuard sourceGuard(complex.mergedState.scene);
    complex.recipe  = recipe;
    complex.portals = recipe.portals;

    // 1. Initialize the unified `mergedState` and synthesize the 12 shared
    //    procedural PBR material/texture bundles ONCE for the entire complex.
    ProceduralRoomState& merged = complex.mergedState;
    merged.params = recipe.nodes.front().recipe.baseRoom;
    merged.params.seed           = recipe.seed;
    merged.params.tier           = recipe.tier;
    merged.params.featureDensity = std::clamp(recipe.featureDensity, 0.0f, 2.0f);
    merged.scene.sourcePath      = "procedural://SpaceshipTempleComplex";
    merged.scene.sourceFormat    = "PROCEDURAL";

    buildRoomMaterials(merged);

    // 2. Compute 3D world offsets for each room node in the complex graph
    const std::size_t nodeCount = recipe.nodes.size();
    std::vector<float> roomLocalZMin(nodeCount, 0.0f);
    std::vector<float> roomLocalZMax(nodeCount, 0.0f);
    std::vector<float> roomHalfWidthX(nodeCount, 15.25f);
    std::vector<math::vec3> roomWorldOffset(nodeCount, math::vec3(0.0f));
    std::vector<bool> offsetResolved(nodeCount, false);

    for (std::size_t i = 0; i < nodeCount; ++i) {
        const DojoRoomParams& rp = recipe.nodes[i].recipe.baseRoom;
        const std::uint32_t bays = std::clamp(rp.bayCount, 1U, 12U);
        roomLocalZMin[i]  = -rp.entryMarginZ;
        roomLocalZMax[i]  = static_cast<float>(bays) * rp.bayLength - rp.entryMarginZ;
        roomHalfWidthX[i] = 0.5f * rp.roomWidth;
    }

    // Resolve room offsets across the directed portal graph starting from Node 0
    offsetResolved[0] = true;
    for (std::size_t pass = 0; pass < nodeCount; ++pass) {
        for (const auto& pm : complex.portals) {
            const std::size_t u = pm.fromNodeIndex;
            const std::size_t v = pm.toNodeIndex;
            if (u >= nodeCount || v >= nodeCount) continue;
            if (offsetResolved[u] && !offsetResolved[v]) {
                const float collarLen = std::max(0.5f, pm.corridorLength);
                const math::vec3 uOff = roomWorldOffset[u];
                const float uZMid = 0.5f * (roomLocalZMin[u] + roomLocalZMax[u]) + uOff.z;
                const float vLocalZMid = 0.5f * (roomLocalZMin[v] + roomLocalZMax[v]);

                switch (pm.direction) {
                    case TemplePortalDirection::AftPlusZ: {
                        const float nextWorldZMin = (roomLocalZMax[u] + uOff.z) + collarLen;
                        roomWorldOffset[v] = math::vec3(uOff.x, uOff.y, nextWorldZMin - roomLocalZMin[v]);
                        break;
                    }
                    case TemplePortalDirection::ForeMinusZ: {
                        const float nextWorldZMax = (roomLocalZMin[u] + uOff.z) - collarLen;
                        roomWorldOffset[v] = math::vec3(uOff.x, uOff.y, nextWorldZMax - roomLocalZMax[v]);
                        break;
                    }
                    case TemplePortalDirection::StarboardPlusX: {
                        const float nextWorldX = uOff.x + roomHalfWidthX[u] + collarLen + roomHalfWidthX[v];
                        roomWorldOffset[v] = math::vec3(nextWorldX, uOff.y, uZMid - vLocalZMid);
                        break;
                    }
                    case TemplePortalDirection::PortMinusX: {
                        const float nextWorldX = uOff.x - (roomHalfWidthX[u] + collarLen + roomHalfWidthX[v]);
                        roomWorldOffset[v] = math::vec3(nextWorldX, uOff.y, uZMid - vLocalZMid);
                        break;
                    }
                }
                offsetResolved[v] = true;
            }
        }
    }
    // Fallback for any disconnected nodes: chain along +Z
    float cursorWorldZEnd = roomLocalZMax[0] + roomWorldOffset[0].z;
    for (std::size_t i = 0; i < nodeCount; ++i) {
        if (offsetResolved[i]) {
            cursorWorldZEnd = std::max(cursorWorldZEnd, roomLocalZMax[i] + roomWorldOffset[i].z);
        } else {
            const float nextWorldZMin = cursorWorldZEnd + 3.60f;
            roomWorldOffset[i] = math::vec3(0.0f, 0.0f, nextWorldZMin - roomLocalZMin[i]);
            cursorWorldZEnd    = roomLocalZMax[i] + roomWorldOffset[i].z;
            offsetResolved[i]  = true;
        }
    }

    // 3. Generate each room module (without re-synthesizing textures for rooms 1..N-1)
    //    and merge its meshes, objects, lights, obstacles, and anchors into `merged`.
    complex.placedRooms.reserve(nodeCount);
    const std::size_t maxComplexLights = (recipe.tier == DojoPerformanceTier::Low)    ? 4U
                                       : (recipe.tier == DojoPerformanceTier::Medium) ? 10U : 16U;

    for (std::size_t i = 0; i < nodeCount; ++i) {
        DojoRoomRecipe nodeRecipe = recipe.nodes[i].recipe;
        // Ensure longitudinal (±Z) and lateral (±X) portal door open ratios match the complex's portal morphisms
        for (const auto& pm : complex.portals) {
            if (pm.fromNodeIndex == static_cast<std::uint32_t>(i)) {
                if (pm.direction == TemplePortalDirection::AftPlusZ) {
                    nodeRecipe.baseRoom.aftDoorOpenRatio = pm.openRatio;
                } else if (pm.direction == TemplePortalDirection::ForeMinusZ) {
                    nodeRecipe.baseRoom.foreDoorOpenRatio = pm.openRatio;
                } else if (pm.direction == TemplePortalDirection::StarboardPlusX) {
                    nodeRecipe.baseRoom.starboardDoorOpenRatio = pm.openRatio;
                } else if (pm.direction == TemplePortalDirection::PortMinusX) {
                    nodeRecipe.baseRoom.portDoorOpenRatio = pm.openRatio;
                }
            }
            if (pm.toNodeIndex == static_cast<std::uint32_t>(i)) {
                if (pm.direction == TemplePortalDirection::AftPlusZ) {
                    nodeRecipe.baseRoom.foreDoorOpenRatio = pm.openRatio;
                } else if (pm.direction == TemplePortalDirection::ForeMinusZ) {
                    nodeRecipe.baseRoom.aftDoorOpenRatio = pm.openRatio;
                } else if (pm.direction == TemplePortalDirection::StarboardPlusX) {
                    nodeRecipe.baseRoom.portDoorOpenRatio = pm.openRatio;
                } else if (pm.direction == TemplePortalDirection::PortMinusX) {
                    nodeRecipe.baseRoom.starboardDoorOpenRatio = pm.openRatio;
                }
            }
        }
        // Avoid redundant EmbeddedImageStore registrations on secondary rooms
        // since all rooms share the 12 materials synthesized on `merged`.
        nodeRecipe.baseRoom.registerTexturesInEmbeddedStore = false;

        ProceduralRoomState roomState = generateSpaceshipDojoRoom(nodeRecipe);
        const math::vec3 worldOffset = roomWorldOffset[i];
        const math::mat4 worldMat    = glm::translate(math::mat4(1.0f), worldOffset);

        TempleRoomPlacedNode placed{};
        placed.nodeId           = recipe.nodes[i].nodeId;
        placed.name             = recipe.nodes[i].name.empty()
                                ? ("TempleRoom_" + std::to_string(i))
                                : recipe.nodes[i].name;
        placed.kind             = recipe.nodes[i].kind;
        placed.worldOffset      = worldOffset;
        placed.worldTransform   = worldMat;
        placed.worldBoundsMin   = roomState.report.worldBoundsMin + worldOffset;
        placed.worldBoundsMax   = roomState.report.worldBoundsMax + worldOffset;
        placed.worldKeepout     = roomState.keepout;
        placed.worldKeepout.zMin += worldOffset.z;
        placed.worldKeepout.zMax += worldOffset.z;
        placed.atmosphere       = makeTempleRoomAtmosphere(placed.kind);
        placed.firstObjectIndex = static_cast<std::uint32_t>(merged.scene.objects.size());
        placed.vertexCount      = roomState.report.totalVertices;
        placed.triangleCount    = roomState.report.totalTriangles;

        const auto meshBaseIdx = static_cast<scene::MeshIndex>(merged.scene.meshes.size());
        for (auto& mesh : roomState.scene.meshes) {
            mesh.name = placed.name + "_" + mesh.name;
            merged.scene.meshes.push_back(std::move(mesh));
        }

        for (auto& obj : roomState.scene.objects) {
            obj.name = placed.name + "_" + obj.name;
            if (obj.mesh >= 0) {
                obj.mesh += meshBaseIdx;
            }
            // Materials 0..11 map 1-to-1 to the shared 12 materials in `merged`
            obj.transform = worldMat * obj.transform;
            merged.scene.objects.push_back(std::move(obj));
        }
        placed.objectCount = static_cast<std::uint32_t>(merged.scene.objects.size())
                           - placed.firstObjectIndex;

        // Merge subsystems telemetry
        for (auto sub : roomState.report.subsystems) {
            sub.name = placed.name + "::" + sub.name;
            merged.report.subsystems.push_back(std::move(sub));
        }
        merged.report.bayArchetypes.insert(
            merged.report.bayArchetypes.end(),
            roomState.report.bayArchetypes.begin(),
            roomState.report.bayArchetypes.end());
        merged.report.baseSubspaceAnchors    += roomState.report.baseSubspaceAnchors;
        merged.report.spawnedSubspaceAnchors += roomState.report.spawnedSubspaceAnchors;
        merged.report.keepoutRejectedCount   += roomState.report.keepoutRejectedCount;

        // Merge world-offset obstacles & anchors
        for (const auto& obs : roomState.placedObstacles) {
            merged.placedObstacles.push_back(
                math::vec4(obs.x + worldOffset.x, obs.y + worldOffset.y, obs.z + worldOffset.z, obs.w));
        }
        for (auto anchor : roomState.anchors) {
            anchor.position += worldOffset;
            merged.anchors.push_back(anchor);
        }

        // Merge punctual lights (keep only 1 directional sun light across the complex)
        for (auto light : roomState.scene.lights) {
            if (merged.scene.lights.size() >= maxComplexLights) break;
            if (light.kind == pbr::LightKind::Directional) {
                if (!merged.scene.lights.empty()) continue;
            } else {
                light.positionOrDirection += worldOffset;
            }
            merged.scene.lights.push_back(light);
        }

        if (i == 0U) {
            merged.scene.atmosphere         = placed.atmosphere;
            merged.scene.atmosphereAuthored = true;
        }

        complex.placedRooms.push_back(std::move(placed));
    }

    // 4. Synthesize articulated Inter-Room Portal Collar geometry for each portal morphism
    const bool bakeUnlit = (merged.params.shadingMode == DojoShadingMode::LeanBakedUnlit);
    for (auto& pm : complex.portals) {
        if (pm.fromNodeIndex >= complex.placedRooms.size()
            || pm.toNodeIndex >= complex.placedRooms.size()) {
            continue;
        }
        const auto& fromRoom = complex.placedRooms[pm.fromNodeIndex];
        const auto& toRoom   = complex.placedRooms[pm.toNodeIndex];
        appendInterRoomPortalCollar(merged, pm, fromRoom, toRoom, bakeUnlit);
    }

    // 5. Update complex-wide `merged.keepout` envelope & finalize report
    if (!complex.placedRooms.empty()) {
        merged.keepout = complex.placedRooms.front().worldKeepout;
        float minZ = complex.placedRooms.front().worldKeepout.zMin;
        float maxZ = complex.placedRooms.front().worldKeepout.zMax;
        for (const auto& r : complex.placedRooms) {
            minZ = std::min(minZ, r.worldKeepout.zMin);
            maxZ = std::max(maxZ, r.worldKeepout.zMax);
        }
        merged.keepout.zMin = minZ;
        merged.keepout.zMax = maxZ;
    }
    finalizeDojoRoomReport(merged);

    sourceGuard.dismiss();
    return complex;
}

scene::Scene generateSpaceshipTempleComplexScene(
    const DojoTempleComplexRecipe& recipe) {
    ProceduralTempleComplexState complex = generateSpaceshipTempleComplex(recipe);
    return std::move(complex.mergedState.scene);
}

float evaluateComplexKeepoutSdf(
    const ProceduralTempleComplexState& complex,
    const math::vec3& worldPos) noexcept {
    if (complex.placedRooms.empty()) {
        return complex.mergedState.keepout.evaluateSdf(worldPos);
    }

    float dUnion = 1e6f;

    // 1. Smooth-union of each room's longitudinal KeepoutIdeal bounded to its Z span
    for (const auto& room : complex.placedRooms) {
        const KeepoutIdeal& k = room.worldKeepout;
        const math::vec3 localP = worldPos - math::vec3(room.worldOffset.x, room.worldOffset.y, 0.0f);
        const float dRoomInfinite = k.evaluateSdf(localP);
        // Bound the room's corridor to [zMin + 0.50m, zMax - 0.50m] unless an open portal collar bridges across
        const float zPadMin = k.forePortalOpen ? 0.0f : 0.45f;
        const float zPadMax = k.aftPortalOpen  ? 0.0f : 0.45f;
        const float dzRoom  = std::max((k.zMin + zPadMin) - worldPos.z,
                                       worldPos.z - (k.zMax - zPadMax));
        const float dRoom   = std::max(dRoomInfinite, dzRoom);
        dUnion = smoothMinPoly(dUnion, dRoom, 0.40f);
    }

    // 2. Smooth-union of all open (`openRatio > 0.05f`) inter-room portal collars
    //    (including both longitudinal ±Z collars and lateral ±X transept corridors)
    for (const auto& pm : complex.portals) {
        if (pm.openRatio <= 0.05f) continue;
        const float openScale = std::clamp(pm.openRatio, 0.05f, 1.0f);
        const bool isLateralX = (pm.direction == TemplePortalDirection::StarboardPlusX ||
                                 pm.direction == TemplePortalDirection::PortMinusX);
        if (!isLateralX) {
            const float halfW = pm.apertureHalfSize.x * openScale;
            const float halfH = pm.apertureHalfSize.y;
            const float zMin  = pm.collarBoundsMin.z - 0.85f;
            const float zMax  = pm.collarBoundsMax.z + 0.85f;

            const float dx = std::abs(worldPos.x - pm.portalCenterWorld.x) - halfW;
            const float dy = std::abs(worldPos.y - pm.portalCenterWorld.y) - halfH;
            const float dz = std::max(zMin - worldPos.z, worldPos.z - zMax);
            const float dCollar = std::max(dx, std::max(dy, dz));
            dUnion = smoothMinPoly(dUnion, dCollar, 0.45f);
        } else {
            const float halfZ = pm.apertureHalfSize.x * openScale;
            const float halfH = pm.apertureHalfSize.y;
            float xMin = pm.collarBoundsMin.x - 4.50f;
            float xMax = pm.collarBoundsMax.x + 4.50f;
            if (pm.fromNodeIndex < complex.placedRooms.size() &&
                pm.toNodeIndex   < complex.placedRooms.size()) {
                const float fromX = complex.placedRooms[pm.fromNodeIndex].worldOffset.x;
                const float toX   = complex.placedRooms[pm.toNodeIndex].worldOffset.x;
                xMin = std::min(xMin, std::min(fromX, toX));
                xMax = std::max(xMax, std::max(fromX, toX));
            }

            const float dx = std::max(xMin - worldPos.x, worldPos.x - xMax);
            const float dy = std::abs(worldPos.y - pm.portalCenterWorld.y) - halfH;
            const float dz = std::abs(worldPos.z - pm.portalCenterWorld.z) - halfZ;
            const float dCollar = std::max(dx, std::max(dy, dz));
            dUnion = smoothMinPoly(dUnion, dCollar, 0.45f);
        }
    }

    return dUnion;
}

std::size_t findContainingTempleRoomIndex(
    const ProceduralTempleComplexState& complex,
    const math::vec3& worldPos) noexcept {
    if (complex.placedRooms.empty()) return 0U;

    std::size_t bestIdx  = 0U;
    float       bestDist = 1e30f;

    for (std::size_t i = 0; i < complex.placedRooms.size(); ++i) {
        const auto& r = complex.placedRooms[i];
        const bool inX = (worldPos.x >= r.worldBoundsMin.x && worldPos.x <= r.worldBoundsMax.x);
        const bool inZ = (worldPos.z >= r.worldKeepout.zMin && worldPos.z <= r.worldKeepout.zMax);
        if (inX && inZ) {
            return i;
        }
        const float dx = (worldPos.x < r.worldBoundsMin.x)
            ? (r.worldBoundsMin.x - worldPos.x)
            : (worldPos.x > r.worldBoundsMax.x ? (worldPos.x - r.worldBoundsMax.x) : 0.0f);
        const float dz = (worldPos.z < r.worldKeepout.zMin)
            ? (r.worldKeepout.zMin - worldPos.z)
            : (worldPos.z > r.worldKeepout.zMax ? (worldPos.z - r.worldKeepout.zMax) : 0.0f);
        const float dist = std::hypot(dx, dz);
        if (dist < bestDist) {
            bestDist = dist;
            bestIdx  = i;
        }
    }
    return bestIdx;
}

namespace {

struct ScreenRect2D {
    math::vec2 minNDC = math::vec2(-1.0f, -1.0f);
    math::vec2 maxNDC = math::vec2( 1.0f,  1.0f);

    bool valid() const noexcept {
        return minNDC.x <= maxNDC.x && minNDC.y <= maxNDC.y;
    }

    ScreenRect2D intersect(const ScreenRect2D& other) const noexcept {
        return ScreenRect2D{
            glm::max(minNDC, other.minNDC),
            glm::min(maxNDC, other.maxNDC)
        };
    }
};

// Projects a portal aperture into normalized device coordinates [-1, 1]^2
// relative to the camera frame `(eye, right, up, forward)` and returns the
// clipped 2D bounding box if any part of the portal lies in front of or
// straddles the camera plane.
bool projectPortalApertureToScreenRect(
    const TemplePortalMorphism& portal,
    const math::vec3& cameraEye,
    const math::vec3& camRight,
    const math::vec3& camUp,
    const math::vec3& camForward,
    float tanHalfFovY,
    float aspect,
    ScreenRect2D& outRect) noexcept {
    if (portal.openRatio <= 0.05f) return false;

    const float openScale = std::clamp(portal.openRatio, 0.05f, 1.0f);
    const bool isLateralX = (portal.direction == TemplePortalDirection::StarboardPlusX ||
                             portal.direction == TemplePortalDirection::PortMinusX);
    const float halfW = isLateralX
        ? (0.5f * std::max(0.5f, portal.corridorLength))
        : (portal.apertureHalfSize.x * openScale);
    const float halfH = portal.apertureHalfSize.y;
    const float halfZ = isLateralX
        ? (portal.apertureHalfSize.x * openScale)
        : (0.5f * std::max(0.5f, portal.corridorLength));

    // If the camera is physically inside or immediately adjacent to the portal
    // collar, the portal fills the entire viewport.
    const math::vec3 relCenter = portal.portalCenterWorld - cameraEye;
    if (std::abs(relCenter.x) <= halfW + 0.8f
        && std::abs(relCenter.y) <= halfH + 0.8f
        && std::abs(relCenter.z) <= halfZ + 1.5f) {
        outRect = ScreenRect2D{math::vec2(-1.0f, -1.0f), math::vec2(1.0f, 1.0f)};
        return true;
    }

    const float tanHalfFovX = std::max(1e-4f, tanHalfFovY * std::max(0.1f, aspect));
    constexpr float kNearZ  = 0.15f;

    math::vec2 bmin( 1e30f);
    math::vec2 bmax(-1e30f);
    bool anyInFront = false;

    for (float sx : {-1.0f, 1.0f}) {
        for (float sy : {-1.0f, 1.0f}) {
            for (float sz : {-1.0f, 1.0f}) {
                const math::vec3 cornerWorld = portal.portalCenterWorld
                    + math::vec3(sx * halfW, sy * halfH, sz * halfZ);
                const math::vec3 v = cornerWorld - cameraEye;
                const float vz = glm::dot(v, camForward);
                if (vz > kNearZ) {
                    anyInFront = true;
                }
                const float clampedZ = std::max(vz, kNearZ);
                const float vx = glm::dot(v, camRight);
                const float vy = glm::dot(v, camUp);
                const float ndcX = vx / (clampedZ * tanHalfFovX);
                const float ndcY = vy / (clampedZ * tanHalfFovY);
                bmin = glm::min(bmin, math::vec2(ndcX, ndcY));
                bmax = glm::max(bmax, math::vec2(ndcX, ndcY));
            }
        }
    }

    if (!anyInFront) return false;

    outRect = ScreenRect2D{
        glm::max(bmin, math::vec2(-1.0f, -1.0f)),
        glm::min(bmax, math::vec2( 1.0f,  1.0f))
    };
    return outRect.valid();
}

} // namespace

std::vector<bool> evaluateTempleComplexVisibility(
    const ProceduralTempleComplexState& complex,
    const math::vec3& cameraEye,
    const math::vec3& cameraForward,
    float fovYRadians,
    float aspect) noexcept {
    const std::size_t nRooms = complex.placedRooms.size();
    std::vector<bool> visible(nRooms, false);
    if (nRooms == 0U) return visible;

    const std::size_t startRoom = findContainingTempleRoomIndex(complex, cameraEye);
    visible[startRoom] = true;

    const math::vec3 fwd = safeNormalize(cameraForward, math::vec3(0.0f, 0.0f, 1.0f));
    const math::vec3 worldUp = (std::abs(fwd.y) < 0.98f)
        ? math::vec3(0.0f, 1.0f, 0.0f)
        : math::vec3(1.0f, 0.0f, 0.0f);
    const math::vec3 right = safeNormalize(glm::cross(fwd, worldUp), math::vec3(1.0f, 0.0f, 0.0f));
    const math::vec3 up    = safeNormalize(glm::cross(right, fwd), math::vec3(0.0f, 1.0f, 0.0f));
    const float tanHalfFovY = std::tan(0.5f * std::clamp(fovYRadians, 0.15f, 2.8f));

    // General BFS portal-window propagation across arbitrary room graphs
    // (supports linear chains, branching ±X transept wings, and cycles).
    struct QueueEntry {
        std::size_t  roomIdx;
        std::size_t  parentRoomIdx;
        ScreenRect2D window;
    };
    std::vector<QueueEntry> queue;
    queue.reserve(nRooms * 2U);
    queue.push_back(QueueEntry{
        startRoom,
        startRoom,
        ScreenRect2D{math::vec2(-1.0f, -1.0f), math::vec2(1.0f, 1.0f)}
    });

    std::size_t head = 0U;
    while (head < queue.size() && head < nRooms * 4U) {
        const QueueEntry cur = queue[head++];
        for (const auto& pm : complex.portals) {
            std::size_t neighbor = nRooms;
            if (pm.fromNodeIndex == cur.roomIdx) {
                neighbor = pm.toNodeIndex;
            } else if (pm.toNodeIndex == cur.roomIdx) {
                neighbor = pm.fromNodeIndex;
            }
            if (neighbor >= nRooms || neighbor == cur.parentRoomIdx) continue;

            ScreenRect2D portalRect{};
            if (!projectPortalApertureToScreenRect(
                    pm, cameraEye, right, up, fwd, tanHalfFovY, aspect, portalRect)) {
                continue;
            }
            const ScreenRect2D nextWindow = cur.window.intersect(portalRect);
            if (!nextWindow.valid()) continue;

            if (!visible[neighbor]) {
                visible[neighbor] = true;
                queue.push_back(QueueEntry{neighbor, cur.roomIdx, nextWindow});
            }
        }
    }

    return visible;
}

bool isTempleRoomVisibleThroughPortals(
    const ProceduralTempleComplexState& complex,
    std::size_t targetRoomIndex,
    const math::vec3& cameraEye,
    const math::vec3& cameraForward,
    float fovYRadians,
    float aspect) noexcept {
    const std::vector<bool> vis = evaluateTempleComplexVisibility(
        complex, cameraEye, cameraForward, fovYRadians, aspect);
    return (targetRoomIndex < vis.size()) && vis[targetRoomIndex];
}

std::vector<math::vec3> sampleTempleComplexCatmullRomTrack(
    const ProceduralTempleComplexState& complex,
    std::size_t samplesPerRoom) noexcept {
    std::vector<math::vec3> waypoints;
    if (complex.placedRooms.empty()) return waypoints;

    // Build control points through each longitudinal spine room's interior, any
    // open lateral ±X transept wings branching off that room, and each open +Z portal collar.
    for (std::size_t i = 0; i < complex.placedRooms.size(); ++i) {
        const auto& room = complex.placedRooms[i];
        if (std::abs(room.worldOffset.x) > 1.0f) {
            continue; // Lateral ±X transept wings are visited via their parent hub below
        }
        const float zMin = room.worldKeepout.zMin + 2.4f;
        const float zMax = room.worldKeepout.zMax - 2.4f;
        const float zMid = 0.5f * (zMin + zMax);
        const float eyeY = room.worldKeepout.floorY + 1.85f;

        // Gentle lateral S-curve weave strictly inside |x| <= 1.65m (< corridorHalfWidthX = 4.20m)
        const float swaySign = (i % 2U == 0U) ? 1.0f : -1.0f;
        const float swayAmp  = (room.kind == TempleRoomModuleKind::OctagonalMeditationRotunda)
                             ? 1.65f
                             : (room.kind == TempleRoomModuleKind::EntryAirlock ? 0.35f : 1.15f);

        waypoints.push_back(math::vec3(0.0f, eyeY, zMin));
        waypoints.push_back(math::vec3(swaySign * swayAmp, eyeY + 0.35f, zMid));

        // If this room branches into lateral ±X transept wings via open portals,
        // weave out through each lateral portal into the wing's central spine and back.
        for (const auto& pm : complex.portals) {
            const bool isLateralX = (pm.direction == TemplePortalDirection::StarboardPlusX ||
                                     pm.direction == TemplePortalDirection::PortMinusX);
            if (pm.fromNodeIndex == static_cast<std::uint32_t>(i)
                && isLateralX
                && pm.openRatio > 0.05f
                && pm.toNodeIndex < complex.placedRooms.size()) {
                const auto& wing = complex.placedRooms[pm.toNodeIndex];
                const float portalZ = pm.portalCenterWorld.z;
                const float wingX   = wing.worldOffset.x;
                waypoints.push_back(math::vec3(0.0f, eyeY, portalZ));
                waypoints.push_back(math::vec3(pm.portalCenterWorld.x, eyeY, portalZ));
                waypoints.push_back(math::vec3(wingX, eyeY + 0.25f, portalZ));
                waypoints.push_back(math::vec3(pm.portalCenterWorld.x, eyeY, portalZ));
                waypoints.push_back(math::vec3(0.0f, eyeY, portalZ));
            }
        }

        waypoints.push_back(math::vec3(0.0f, eyeY, zMax));

        // Add portal threshold waypoint if connected to next longitudinal room via an open +Z portal
        for (const auto& pm : complex.portals) {
            if (pm.fromNodeIndex == static_cast<std::uint32_t>(i)
                && pm.direction == TemplePortalDirection::AftPlusZ
                && pm.openRatio > 0.05f) {
                waypoints.push_back(math::vec3(0.0f, eyeY, pm.portalCenterWorld.z));
            }
        }
    }

    if (waypoints.size() < 2U) return waypoints;

    const std::size_t totalSegments = waypoints.size() - 1U;
    const std::size_t totalSamples  = std::max<std::size_t>(
        8U, complex.placedRooms.size() * std::max<std::size_t>(4U, samplesPerRoom));

    auto evalCatmullRom = [](const math::vec3& p0,
                             const math::vec3& p1,
                             const math::vec3& p2,
                             const math::vec3& p3,
                             float t) noexcept -> math::vec3 {
        const float t2 = t * t;
        const float t3 = t2 * t;
        return 0.5f * ((2.0f * p1) +
                       (-p0 + p2) * t +
                       (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) * t2 +
                       (-p0 + 3.0f * p1 - 3.0f * p2 + p3) * t3);
    };

    std::vector<math::vec3> trajectory;
    trajectory.reserve(totalSamples);

    for (std::size_t s = 0; s < totalSamples; ++s) {
        const float u = static_cast<float>(s) / static_cast<float>(totalSamples - 1U);
        const float scaled = u * static_cast<float>(totalSegments);
        const std::size_t segIdx = std::min(static_cast<std::size_t>(scaled), totalSegments - 1U);
        const float localT = scaled - static_cast<float>(segIdx);

        const math::vec3& p0 = waypoints[segIdx > 0U ? (segIdx - 1U) : 0U];
        const math::vec3& p1 = waypoints[segIdx];
        const math::vec3& p2 = waypoints[segIdx + 1U];
        const math::vec3& p3 = waypoints[std::min(segIdx + 2U, waypoints.size() - 1U)];

        math::vec3 pos = evalCatmullRom(p0, p1, p2, p3, localT);

        // Enforce strict KeepoutIdeal corridor bounds across both longitudinal and lateral corridors
        if (std::abs(pos.x) <= 4.0f) {
            pos.x = std::clamp(pos.x, -2.85f, 2.85f);
        }
        const float sdf = evaluateComplexKeepoutSdf(complex, pos);
        if (sdf >= -0.20f) {
            // Pull back toward the linear segment chord [p1, p2] which lies strictly inside the corridor
            pos = glm::mix(p1, p2, localT);
        }

        for (const auto& obs : complex.mergedState.placedObstacles) {
            const math::vec3 center(obs.x, obs.y, obs.z);
            const float minDist = obs.w + 0.45f;
            const math::vec3 delta = pos - center;
            const float dist = glm::length(delta);
            if (dist < minDist) {
                const std::size_t rIdx = findContainingTempleRoomIndex(complex, pos);
                const float roomCenterX = complex.placedRooms[rIdx].worldOffset.x;
                pos.x = roomCenterX + std::clamp((pos.x - roomCenterX) * 0.25f, -1.5f, 1.5f);
            }
        }
        trajectory.push_back(pos);
    }

    return trajectory;
}

} // namespace mgfx::procedural
