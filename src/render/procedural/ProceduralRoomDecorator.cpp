#include "render/procedural/ProceduralRoomDecorator.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_inverse.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "render/procedural/ProceduralDojoTextures.h"
#include "render/procedural/ProceduralMeshBuilder.h"

namespace mdojo::procedural {
namespace {

using mgfx::math::mat3;
using mgfx::math::mat4;
using mgfx::math::vec2;
using mgfx::math::vec3;
using mgfx::math::vec4;

constexpr float kPlanterStoneTopHeight = 0.20f;

// Mesh construction and epiphyte placement share the central crown point.
[[nodiscard]] vec3 planterStoneCrown() noexcept {
    return vec3(0.0f, kPlanterStoneTopHeight + 0.03f, 0.0f);
}

// The light anchor and luminous prism share one local geometry contract.
constexpr float kToroCoreTopY = 0.24f;
constexpr float kToroCoreBottomY = 0.50f;
constexpr float kToroCoreCenterY = 0.5f * (kToroCoreTopY + kToroCoreBottomY);

// Use the exact seeded mesh tip for attachments, not its nominal height.
[[nodiscard]] vec3 toroLanternFinialTip(std::uint64_t seed) noexcept {
    ProceduralDojoRng rng(seed ^ 0x3C6EF372FE94F82BULL);
    return vec3(0.0f, 0.66f + rng.nextFloat(-0.01f, 0.01f), 0.0f);
}

constexpr std::uint64_t kConduitVineSeedSalt = 0x9e3779b97f4a7c15ULL;

// One seeded centerline serves mesh construction and dependent attachments.
// Subtracting the line through the endpoint heights keeps both ends at Y=0,
// including asymmetric catenaries whose lowest point is displaced along Z.
struct ConduitVineSpan {
    float spanLz;
    float aCat;
    float z0Cat;
    float bowX;
    float yAvgEnd;
    float ySlope;

    explicit ConduitVineSpan(ProceduralDojoRng& rng) noexcept
        : spanLz(rng.nextFloat(0.98f, 1.22f)),
          aCat(rng.nextFloat(0.44f, 0.62f)),
          z0Cat(rng.nextFloat(-0.06f, 0.06f)),
          bowX(rng.nextFloat(0.055f, 0.085f)) {
        const float halfLz = 0.5f * spanLz;
        const float coshNeg = std::cosh((-halfLz - z0Cat) / aCat);
        const float coshPos = std::cosh(( halfLz - z0Cat) / aCat);
        yAvgEnd = 0.5f * aCat * (coshNeg + coshPos);
        ySlope = (aCat * (coshPos - coshNeg)) / spanLz;
    }

    [[nodiscard]] vec3 position(float t) const noexcept {
        const float z = (t - 0.5f) * spanLz;
        const float y = aCat * std::cosh((z - z0Cat) / aCat) - yAvgEnd - ySlope * z;
        const float x = -bowX * std::sin(t * glm::pi<float>())
                      + 0.014f * std::sin(t * glm::two_pi<float>());
        return vec3(x, y, z);
    }
};

float safeLen(const vec3& v) noexcept {
    const float l2 = glm::dot(v, v);
    return (l2 > 1e-12f && std::isfinite(l2)) ? std::sqrt(l2) : 0.0f;
}

vec3 safeNorm(const vec3& v, const vec3& fallback = {0.0f, 1.0f, 0.0f}) noexcept {
    return ProceduralMeshBuilder::safeNormalize(v, fallback);
}

bool isFiniteDecorationTransform(const mat4& transform) noexcept {
    for (int column = 0; column < 4; ++column) {
        for (int row = 0; row < 4; ++row) {
            if (!std::isfinite(transform[column][row])) return false;
        }
    }
    return true;
}

void pushTriangle(
    mgfx::scene::MeshData& mesh,
    const vec3& p0, const vec3& p1, const vec3& p2,
    const vec2& uv0, const vec2& uv1, const vec2& uv2,
    const vec4& c0, const vec4& c1, const vec4& c2,
    const vec3& hintNormal) {
    const vec3 e1 = p1 - p0;
    const vec3 e2 = p2 - p0;
    const vec3 crossVec = glm::cross(e1, e2);
    if (safeLen(crossVec) <= 1e-6f) return;

    vec3 n = safeNorm(crossVec, hintNormal);
    if (glm::dot(n, hintNormal) < 0.0f) {
        n = -n;
    }

    const vec3 tHint = safeNorm(e1, vec3(1.0f, 0.0f, 0.0f));
    const vec3 bHint = safeNorm(e2, vec3(0.0f, 1.0f, 0.0f));

    const std::uint32_t i0 = ProceduralMeshBuilder::pushVertex(mesh, p0, n, uv0, c0, tHint, bHint);
    const std::uint32_t i1 = ProceduralMeshBuilder::pushVertex(mesh, p1, n, uv1, c1, tHint, bHint);
    const std::uint32_t i2 = ProceduralMeshBuilder::pushVertex(mesh, p2, n, uv2, c2, tHint, bHint);
    ProceduralMeshBuilder::pushTriangle(mesh, i0, i1, i2);
}

void pushQuad(
    mgfx::scene::MeshData& mesh,
    const vec3& p0, const vec3& p1, const vec3& p2, const vec3& p3,
    const vec4& c0, const vec4& c1, const vec4& c2, const vec4& c3,
    const vec3& hintNormal,
    const vec2& uvMin = {0.0f, 0.0f},
    const vec2& uvMax = {1.0f, 1.0f}) {
    pushTriangle(mesh, p0, p1, p2,
                 {uvMin.x, uvMin.y}, {uvMax.x, uvMin.y}, {uvMax.x, uvMax.y},
                 c0, c1, c2, hintNormal);
    pushTriangle(mesh, p0, p2, p3,
                 {uvMin.x, uvMin.y}, {uvMax.x, uvMax.y}, {uvMin.x, uvMax.y},
                 c0, c2, c3, hintNormal);
}

// Orthonormal basis where +Y aligns with `mountNormal` and -Z aligns with `mountTangent`
mat4 makeMountBasisTransform(const vec3& pos, const vec3& mountNormal, const vec3& mountTangent) {
    const vec3 up = safeNorm(mountNormal, vec3(0.0f, 1.0f, 0.0f));
    vec3 fwd = mountTangent - up * glm::dot(mountTangent, up);
    if (safeLen(fwd) < 1e-4f) {
        const vec3 ref = (std::abs(up.y) < 0.9f) ? vec3(0.0f, 1.0f, 0.0f) : vec3(1.0f, 0.0f, 0.0f);
        fwd = glm::cross(ref, up);
    }
    fwd = safeNorm(fwd, vec3(0.0f, 0.0f, -1.0f));
    const vec3 right = safeNorm(glm::cross(fwd, up), vec3(1.0f, 0.0f, 0.0f));

    mat4 m(1.0f);
    m[0] = vec4(right, 0.0f);
    m[1] = vec4(up, 0.0f);
    m[2] = vec4(-fwd, 0.0f);
    m[3] = vec4(pos, 1.0f);
    return m;
}

mgfx::scene::MeshData buildStructuralBoxMesh() {
    mgfx::scene::MeshData mesh;
    mesh.name = "procedural-ornament-box";
    mesh.sourceHasNormals  = true;
    mesh.sourceHasUv0      = true;
    mesh.sourceHasTangents = true;
    mesh.sourceHasColors   = true;

    const vec4 white(1.0f);
    const vec3 minP(-0.5f);
    const vec3 maxP(0.5f);

    pushQuad(mesh, {minP.x, minP.y, maxP.z}, {maxP.x, minP.y, maxP.z},
             {maxP.x, maxP.y, maxP.z}, {minP.x, maxP.y, maxP.z},
             white, white, white, white, {0.0f, 0.0f, 1.0f});
    pushQuad(mesh, {maxP.x, minP.y, minP.z}, {minP.x, minP.y, minP.z},
             {minP.x, maxP.y, minP.z}, {maxP.x, maxP.y, minP.z},
             white, white, white, white, {0.0f, 0.0f, -1.0f});
    pushQuad(mesh, {minP.x, minP.y, minP.z}, {minP.x, minP.y, maxP.z},
             {minP.x, maxP.y, maxP.z}, {minP.x, maxP.y, minP.z},
             white, white, white, white, {-1.0f, 0.0f, 0.0f});
    pushQuad(mesh, {maxP.x, minP.y, maxP.z}, {maxP.x, minP.y, minP.z},
             {maxP.x, maxP.y, minP.z}, {maxP.x, maxP.y, maxP.z},
             white, white, white, white, {1.0f, 0.0f, 0.0f});
    pushQuad(mesh, {minP.x, maxP.y, maxP.z}, {maxP.x, maxP.y, maxP.z},
             {maxP.x, maxP.y, minP.z}, {minP.x, maxP.y, minP.z},
             white, white, white, white, {0.0f, 1.0f, 0.0f});
    pushQuad(mesh, {minP.x, minP.y, minP.z}, {maxP.x, minP.y, minP.z},
             {maxP.x, minP.y, maxP.z}, {minP.x, minP.y, maxP.z},
             white, white, white, white, {0.0f, -1.0f, 0.0f});
    return mesh;
}

}  // namespace

bool isPositionInDecorationKeepout(
    const mgfx::math::vec3& worldPos,
    const DojoRoomEnvelope& envelope,
    const ProceduralRoomDecorationConfig& config) noexcept {
    // 1. Central player & target combat corridor keepout
    if (std::abs(worldPos.x) < config.combatKeepoutHalfX &&
        worldPos.z >= config.combatKeepoutMinZ &&
        worldPos.z <= config.combatKeepoutMaxZ) {
        return true;
    }
    // 2. Endwall portal doorway keepout (both front and back portals)
    const float minZ = envelope.forwardZ - envelope.halfZ;
    const float maxZ = envelope.forwardZ + envelope.halfZ;
    if (std::abs(worldPos.x) < config.portalKeepoutHalfX) {
        if (std::abs(worldPos.z - minZ) < 1.8f || std::abs(worldPos.z - maxZ) < 1.8f) {
            return true;
        }
    }
    return false;
}

mgfx::scene::MeshData buildIndoorCrystalShardMesh(
    std::uint64_t seed,
    std::uint32_t radialSides) {
    mgfx::scene::MeshData mesh;
    mesh.name = "procedural-indoor-crystal-shard";
    mesh.sourceHasNormals  = true;
    mesh.sourceHasUv0      = true;
    mesh.sourceHasTangents = true;
    mesh.sourceHasColors   = true;

    ProceduralDojoRng rng(seed ^ 0x517cc1b727220a95ULL);
    const std::size_t nSides = std::clamp<std::size_t>(radialSides, 4u, 12u);

    // Periodic C_N dihedral symmetry modulated by harmonic habit perturbation:
    // R(theta) = R_0 * (1 + a2*cos(2*theta + phi2) + a3*cos(3*theta + phi3)) + jitter
    const float a2   = rng.nextFloat(0.03f, 0.09f);
    const float phi2 = rng.nextFloat(0.0f, glm::two_pi<float>());
    const float a3   = rng.nextFloat(0.02f, 0.06f);
    const float phi3 = rng.nextFloat(0.0f, glm::two_pi<float>());

    const float yWaist    = rng.nextFloat(0.18f, 0.28f);
    const float yShoulder = rng.nextFloat(0.68f, 0.80f);
    const vec3 apex(
        rng.nextFloat(-0.07f, 0.07f),
        1.0f,
        rng.nextFloat(-0.07f, 0.07f));

    std::vector<vec3> ring0(nSides);
    std::vector<vec3> ring1(nSides);
    std::vector<vec3> ring2(nSides);

    for (std::size_t i = 0; i < nSides; ++i) {
        const float theta = (static_cast<float>(i) / static_cast<float>(nSides)) * glm::two_pi<float>();
        const float harmonic = 1.0f
            + a2 * std::cos(2.0f * theta + phi2)
            + a3 * std::cos(3.0f * theta + phi3)
            + rng.nextFloat(-0.03f, 0.03f);
        const float c = std::cos(theta);
        const float s = std::sin(theta);

        const float r0 = 0.78f * harmonic;
        const float r1 = 1.00f * harmonic;
        const float r2 = 0.72f * harmonic;
        const float shoulderStep = rng.nextFloat(-0.035f, 0.035f);

        ring0[i] = vec3(c * r0, 0.0f, s * r0);
        ring1[i] = vec3(c * r1, yWaist, s * r1);
        ring2[i] = vec3(c * r2, yShoulder + shoulderStep, s * r2);
    }

    const vec4 rootCol(0.42f, 0.56f, 0.68f, 1.0f);
    const vec4 waistCol(0.76f, 0.88f, 0.96f, 1.0f);
    const vec4 shoulderCol(0.92f, 0.97f, 1.00f, 1.0f);
    const vec4 apexCol(1.00f, 1.00f, 1.00f, 1.0f);

    for (std::size_t i = 0; i < nSides; ++i) {
        const std::size_t next = (i + 1u) % nSides;
        const vec3 outDir = safeNorm(ring1[i] + ring1[next], vec3(1.0f, 0.0f, 0.0f));

        // 1. Basal root taper facet
        pushQuad(mesh, ring0[i], ring0[next], ring1[next], ring1[i],
                 rootCol, rootCol, waistCol, waistCol,
                 safeNorm(outDir - vec3(0.0f, 0.2f, 0.0f)),
                 {0.0f, 0.0f}, {1.0f, yWaist});

        // 2. Main prismatic shaft facet (c-axis striations align along V)
        pushQuad(mesh, ring1[i], ring1[next], ring2[next], ring2[i],
                 waistCol, waistCol, shoulderCol, shoulderCol,
                 outDir,
                 {0.0f, yWaist}, {1.0f, yShoulder});

        // 3. Rhombohedral pyramidal termination facet
        pushTriangle(mesh, ring2[i], ring2[next], apex,
                     {0.0f, yShoulder}, {1.0f, yShoulder}, {0.5f, 1.0f},
                     shoulderCol, shoulderCol, apexCol,
                     safeNorm(outDir + vec3(0.0f, 0.65f, 0.0f)));
        // Note: basal root cap at y=0 is embedded inside the host mount surface
        // and omitted to save hidden interior triangles and vertex transform work.
    }

    return mesh;
}

mgfx::scene::MeshData buildIndoorPlanterStoneMesh(std::uint64_t seed) {
    mgfx::scene::MeshData mesh;
    mesh.name = "procedural-indoor-planter-stone";
    mesh.sourceHasNormals  = true;
    mesh.sourceHasUv0      = true;
    mesh.sourceHasTangents = true;
    mesh.sourceHasColors   = true;

    ProceduralDojoRng rng(seed ^ 0x6a09e667f3bcc908ULL);
    constexpr int kSides = 10;
    const float baseRadius = 0.42f;
    const float midRadius  = 0.37f;
    const float topRadius  = 0.24f;
    const float midHeight  = 0.12f;
    const float topHeight  = kPlanterStoneTopHeight;

    const vec4 rockDark(0.22f, 0.25f, 0.28f, 1.0f);
    const vec4 rockMid(0.28f, 0.34f, 0.30f, 1.0f);
    const vec4 mossCrown(0.18f, 0.46f, 0.22f, 1.0f);

    std::array<vec3, kSides> ring0{};
    std::array<vec3, kSides> ring1{};
    std::array<vec3, kSides> ring2{};

    for (int i = 0; i < kSides; ++i) {
        const float angle = (static_cast<float>(i) / static_cast<float>(kSides)) * glm::two_pi<float>();
        const float radialJitter = rng.nextFloat(0.88f, 1.14f);
        const float c = std::cos(angle);
        const float s = std::sin(angle);
        ring0[i] = vec3(c * baseRadius * radialJitter, 0.0f, s * baseRadius * radialJitter);
        ring1[i] = vec3(c * midRadius * radialJitter, midHeight * rng.nextFloat(0.90f, 1.10f), s * midRadius * radialJitter);
        ring2[i] = vec3(c * topRadius * radialJitter, topHeight * rng.nextFloat(0.92f, 1.08f), s * topRadius * radialJitter);
    }

    const vec3 topCenter = planterStoneCrown();

    for (int i = 0; i < kSides; ++i) {
        const int next = (i + 1) % kSides;
        const vec3 outDir = safeNorm(ring1[i] + ring1[next], vec3(1.0f, 0.2f, 0.0f));

        // Lower basalt facet ring
        pushQuad(mesh, ring0[i], ring0[next], ring1[next], ring1[i],
                 rockDark, rockDark, rockMid, rockMid, outDir);

        // Upper mossy shoulder ring
        pushQuad(mesh, ring1[i], ring1[next], ring2[next], ring2[i],
                 rockMid, rockMid, mossCrown, mossCrown, safeNorm(outDir + vec3(0.0f, 0.6f, 0.0f)));

        // Mossy crown cap
        pushTriangle(mesh, ring2[i], ring2[next], topCenter,
                     {0.0f, 0.0f}, {1.0f, 0.0f}, {0.5f, 1.0f},
                     mossCrown, mossCrown, mossCrown, vec3(0.0f, 1.0f, 0.0f));
        // Note: bottom seal at y=0 rests flat on the floor/alcove/basin mount
        // and is omitted to eliminate hidden underside triangles.
    }

    return mesh;
}

mgfx::scene::MeshData buildIndoorFernRosetteMesh(std::uint64_t seed) {
    mgfx::scene::MeshData mesh;
    mesh.name = "procedural-indoor-fern-rosette";
    mesh.sourceHasNormals  = true;
    mesh.sourceHasUv0      = true;
    mesh.sourceHasTangents = true;
    mesh.sourceHasColors   = true;

    ProceduralDojoRng rng(seed ^ 0xbb67ae8584caa73bULL);
    constexpr int kFronds = 9;
    constexpr int kSegments = 4;
    constexpr float kGoldenAngle = 2.39996323f; // 137.508 degrees

    const vec4 baseCol(0.12f, 0.34f, 0.16f, 1.0f);
    const vec4 tipCol(0.32f, 0.68f, 0.28f, 1.0f);

    for (int f = 0; f < kFronds; ++f) {
        const float azimuth = static_cast<float>(f) * kGoldenAngle + rng.nextFloat(-0.08f, 0.08f);
        const float frondLen = rng.nextFloat(0.42f, 0.62f);
        const float archHeight = rng.nextFloat(0.22f, 0.36f);
        const float maxHalfWidth = rng.nextFloat(0.065f, 0.095f);

        const vec3 radialDir(std::cos(azimuth), 0.0f, std::sin(azimuth));
        const vec3 sideDir(-radialDir.z, 0.0f, radialDir.x);

        auto evalSpine = [&](float t) {
            const float r = t * frondLen;
            const float y = 0.06f + archHeight * std::sin(t * 2.25f) * (1.0f - 0.22f * t);
            return radialDir * r + vec3(0.0f, y, 0.0f);
        };

        for (int s = 0; s < kSegments; ++s) {
            const float t0 = static_cast<float>(s) / static_cast<float>(kSegments);
            const float t1 = static_cast<float>(s + 1) / static_cast<float>(kSegments);

            const vec3 c0 = evalSpine(t0);
            const vec3 c1 = evalSpine(t1);

            const float w0 = maxHalfWidth * std::sin(std::clamp(t0 * 2.6f, 0.15f, 3.0f)) * (1.0f - 0.75f * t0);
            const float w1 = (s + 1 == kSegments)
                ? 0.008f
                : maxHalfWidth * std::sin(std::clamp(t1 * 2.6f, 0.15f, 3.0f)) * (1.0f - 0.75f * t1);

            const vec4 col0 = glm::mix(baseCol, tipCol, t0);
            const vec4 col1 = glm::mix(baseCol, tipCol, t1);

            const vec3 lift(0.0f, 0.018f, 0.0f);
            const vec3 l0 = c0 - sideDir * w0 + lift;
            const vec3 r0 = c0 + sideDir * w0 + lift;
            const vec3 l1 = c1 - sideDir * w1 + lift;
            const vec3 r1 = c1 + sideDir * w1 + lift;

            // Left pinna V-fold wing (top & underside for clean single-sided or double-sided normals)
            const vec3 nLeft = safeNorm(vec3(0.0f, 1.0f, 0.0f) - sideDir * 0.35f);
            pushQuad(mesh, c0, r0, r1, c1, col0, col0, col1, col1, nLeft,
                     {0.5f, t0}, {1.0f, t1});
            const vec3 nRight = safeNorm(vec3(0.0f, 1.0f, 0.0f) + sideDir * 0.35f);
            pushQuad(mesh, l0, c0, c1, l1, col0, col0, col1, col1, nRight,
                     {0.0f, t0}, {0.5f, t1});
        }
    }

    return mesh;
}

void buildIndoorGlowFlowerMeshes(
    std::uint64_t seed,
    mgfx::scene::MeshData& outStemMesh,
    mgfx::scene::MeshData& outCorollaMesh) {
    outStemMesh = {};
    outStemMesh.name = "procedural-indoor-flower-stem";
    outStemMesh.sourceHasNormals  = true;
    outStemMesh.sourceHasUv0      = true;
    outStemMesh.sourceHasTangents = true;
    outStemMesh.sourceHasColors   = true;

    outCorollaMesh = {};
    outCorollaMesh.name = "procedural-indoor-flower-corolla";
    outCorollaMesh.sourceHasNormals  = true;
    outCorollaMesh.sourceHasUv0      = true;
    outCorollaMesh.sourceHasTangents = true;
    outCorollaMesh.sourceHasColors   = true;

    ProceduralDojoRng rng(seed ^ 0x3c6ef372fe94f82bULL);
    const vec4 stemDark(0.10f, 0.32f, 0.14f, 1.0f);
    const vec4 stemLight(0.24f, 0.56f, 0.24f, 1.0f);

    // 1. Cantilevered 6-sided stem with 3 segments
    constexpr int kStemSides = 6;
    constexpr int kStemSegs  = 3;
    const std::array<vec3, kStemSegs + 1> centers{{
        {0.00f, 0.00f, 0.00f},
        {0.01f, 0.14f, 0.02f},
        {0.02f, 0.28f, 0.06f},
        {0.03f, 0.38f, 0.11f},
    }};
    const std::array<float, kStemSegs + 1> radii{{0.018f, 0.014f, 0.011f, 0.008f}};

    for (int s = 0; s < kStemSegs; ++s) {
        const float t0 = static_cast<float>(s) / static_cast<float>(kStemSegs);
        const float t1 = static_cast<float>(s + 1) / static_cast<float>(kStemSegs);
        const vec4 c0 = glm::mix(stemDark, stemLight, t0);
        const vec4 c1 = glm::mix(stemDark, stemLight, t1);

        for (int i = 0; i < kStemSides; ++i) {
            const float a0 = (static_cast<float>(i) / static_cast<float>(kStemSides)) * glm::two_pi<float>();
            const float a1 = (static_cast<float>(i + 1) / static_cast<float>(kStemSides)) * glm::two_pi<float>();
            const vec3 d0(std::cos(a0), 0.0f, std::sin(a0));
            const vec3 d1(std::cos(a1), 0.0f, std::sin(a1));

            const vec3 p00 = centers[s] + d0 * radii[s];
            const vec3 p10 = centers[s] + d1 * radii[s];
            const vec3 p11 = centers[s + 1] + d1 * radii[s + 1];
            const vec3 p01 = centers[s + 1] + d0 * radii[s + 1];

            pushQuad(outStemMesh, p00, p10, p11, p01, c0, c0, c1, c1, safeNorm(d0 + d1));
        }
    }

    // 3 basal lanceolate leaves at stem base
    for (int l = 0; l < 3; ++l) {
        const float ang = static_cast<float>(l) * (glm::two_pi<float>() / 3.0f) + 0.3f;
        const vec3 dir(std::cos(ang), 0.35f, std::sin(ang));
        const vec3 side(-std::sin(ang), 0.0f, std::cos(ang));
        const vec3 root(0.0f, 0.03f, 0.0f);
        const vec3 mid = root + dir * 0.11f;
        const vec3 tip = root + dir * 0.22f - vec3(0.0f, 0.04f, 0.0f);
        const vec3 nLeaf = safeNorm(vec3(0.0f, 1.0f, 0.0f));
        pushTriangle(outStemMesh, root, mid + side * 0.035f, tip,
                     {0.5f, 0.0f}, {1.0f, 0.5f}, {0.5f, 1.0f},
                     stemDark, stemLight, stemLight, nLeaf);
        pushTriangle(outStemMesh, root, tip, mid - side * 0.035f,
                     {0.5f, 0.0f}, {0.5f, 1.0f}, {0.0f, 0.5f},
                     stemDark, stemLight, stemLight, nLeaf);
    }

    // 2. 5-lobed cupped bell-flower corolla at stem apex
    const vec3 apex = centers.back();
    constexpr int kPetals = 5;
    const vec4 coreCol(1.00f, 0.98f, 0.92f, 1.0f);
    const vec4 rimCol(0.75f, 0.94f, 1.00f, 1.0f);
    const float cupR = 0.065f + rng.nextFloat(-0.008f, 0.010f);
    const float flareR = 0.105f + rng.nextFloat(-0.010f, 0.012f);

    for (int p = 0; p < kPetals; ++p) {
        const float a0 = (static_cast<float>(p) / static_cast<float>(kPetals)) * glm::two_pi<float>();
        const float a1 = (static_cast<float>(p + 1) / static_cast<float>(kPetals)) * glm::two_pi<float>();
        const float aMid = 0.5f * (a0 + a1);

        const vec3 d0(std::cos(a0), 0.0f, std::sin(a0));
        const vec3 d1(std::cos(a1), 0.0f, std::sin(a1));
        const vec3 dMid(std::cos(aMid), 0.0f, std::sin(aMid));

        const vec3 ring0 = apex + d0 * cupR + vec3(0.0f, 0.035f, 0.0f);
        const vec3 ring1 = apex + d1 * cupR + vec3(0.0f, 0.035f, 0.0f);
        const vec3 petalTip = apex + dMid * flareR + vec3(0.0f, 0.065f, 0.0f);

        const vec3 nOut = safeNorm(dMid + vec3(0.0f, 0.65f, 0.0f));
        pushTriangle(outCorollaMesh, apex, ring0, ring1,
                     {0.5f, 0.0f}, {0.0f, 0.6f}, {1.0f, 0.6f},
                     coreCol, rimCol, rimCol, nOut);
        pushTriangle(outCorollaMesh, ring0, petalTip, ring1,
                     {0.0f, 0.6f}, {0.5f, 1.0f}, {1.0f, 0.6f},
                     rimCol, coreCol, rimCol, nOut);
    }
}

mgfx::scene::MeshData buildEpiphyticConduitVineMesh(std::uint64_t seed) {
    mgfx::scene::MeshData mesh;
    mesh.name = "procedural-epiphytic-conduit-vine";
    mesh.sourceHasNormals  = true;
    mesh.sourceHasUv0      = true;
    mesh.sourceHasTangents = true;
    mesh.sourceHasColors   = true;

    ProceduralDojoRng rng(seed ^ kConduitVineSeedSalt);
    const vec4 stemDark(0.11f, 0.30f, 0.14f, 1.0f);
    const vec4 stemMid(0.18f, 0.46f, 0.21f, 1.0f);
    const vec4 leafBase(0.14f, 0.40f, 0.18f, 1.0f);
    const vec4 leafTip(0.36f, 0.72f, 0.30f, 1.0f);

    // Preserve the four-draw shape prefix before consuming leaf/tendril RNG.
    const ConduitVineSpan span(rng);

    auto appendLeafBlade = [&](const vec3& rootPos,
                               const vec3& leafOutDir,
                               const vec3& stemTangent,
                               float leafLen,
                               float leafHalfW) {
        const vec3 fwd = safeNorm(leafOutDir, vec3(-1.0f, -0.35f, 0.0f));
        const vec3 side = safeNorm(glm::cross(fwd, vec3(0.0f, 1.0f, 0.0f)), stemTangent);
        const vec3 up   = safeNorm(glm::cross(side, fwd), vec3(0.0f, 1.0f, 0.0f));

        const vec3 mid = rootPos + fwd * (0.48f * leafLen) + up * (0.012f * leafLen);
        const vec3 tip = rootPos + fwd * leafLen - vec3(0.0f, 0.025f * leafLen, 0.0f);

        const vec3 lWing = mid - side * leafHalfW + up * 0.008f;
        const vec3 rWing = mid + side * leafHalfW + up * 0.008f;

        const vec3 nLeft  = safeNorm(up - side * 0.28f);
        const vec3 nRight = safeNorm(up + side * 0.28f);
        pushTriangle(mesh, rootPos, rWing, tip,
                     {0.5f, 0.0f}, {1.0f, 0.5f}, {0.5f, 1.0f},
                     leafBase, leafTip, leafTip, nRight);
        pushTriangle(mesh, rootPos, tip, lWing,
                     {0.5f, 0.0f}, {0.5f, 1.0f}, {0.0f, 0.5f},
                     leafBase, leafTip, leafTip, nLeft);
    };

    constexpr int kSpanSegs  = 10;
    constexpr int kVineSides = 5;
    std::array<vec3, kSpanSegs + 1> spanPts{};
    for (int s = 0; s <= kSpanSegs; ++s) {
        const float t = static_cast<float>(s) / static_cast<float>(kSpanSegs);
        spanPts[s] = span.position(t);
    }

    for (int s = 0; s < kSpanSegs; ++s) {
        const float t0 = static_cast<float>(s) / static_cast<float>(kSpanSegs);
        const float t1 = static_cast<float>(s + 1) / static_cast<float>(kSpanSegs);
        const vec3 p0 = spanPts[s];
        const vec3 p1 = spanPts[s + 1];
        const vec3 tang = safeNorm(p1 - p0, vec3(0.0f, 0.0f, 1.0f));
        const vec3 nrm  = safeNorm(glm::cross(tang, vec3(1.0f, 0.0f, 0.0f)), vec3(0.0f, 1.0f, 0.0f));
        const vec3 bin  = safeNorm(glm::cross(tang, nrm), vec3(1.0f, 0.0f, 0.0f));

        const float r0 = 0.014f * (1.0f - 0.18f * std::sin(t0 * glm::pi<float>()));
        const float r1 = 0.014f * (1.0f - 0.18f * std::sin(t1 * glm::pi<float>()));
        const vec4 c0 = glm::mix(stemDark, stemMid, std::sin(t0 * glm::pi<float>()));
        const vec4 c1 = glm::mix(stemDark, stemMid, std::sin(t1 * glm::pi<float>()));

        for (int i = 0; i < kVineSides; ++i) {
            const float a0 = (static_cast<float>(i) / static_cast<float>(kVineSides)) * glm::two_pi<float>();
            const float a1 = (static_cast<float>(i + 1) / static_cast<float>(kVineSides)) * glm::two_pi<float>();
            const vec3 d0 = nrm * std::cos(a0) + bin * std::sin(a0);
            const vec3 d1 = nrm * std::cos(a1) + bin * std::sin(a1);
            pushQuad(mesh, p0 + d0 * r0, p0 + d1 * r0, p1 + d1 * r1, p1 + d0 * r1,
                     c0, c0, c1, c1, safeNorm(d0 + d1),
                     {0.0f, t0}, {1.0f, t1});
        }

        // Opposite/alternating cordate-lanceolate epiphytic leaves along the catenary arc
        if (s >= 1 && s <= kSpanSegs - 1) {
            const vec3 nodeP = 0.5f * (p0 + p1);
            const float sideSign = (s % 2 == 0) ? 1.0f : -1.0f;
            const vec3 leafOut1 = safeNorm(vec3(-0.65f, -0.45f, sideSign * 0.42f));
            appendLeafBlade(nodeP, leafOut1, tang,
                            rng.nextFloat(0.13f, 0.18f), rng.nextFloat(0.036f, 0.052f));
            if (s % 2 == 1) {
                const vec3 leafOut2 = safeNorm(vec3(-0.45f, -0.58f, -sideSign * 0.48f));
                appendLeafBlade(nodeP, leafOut2, tang,
                                rng.nextFloat(0.11f, 0.16f), rng.nextFloat(0.032f, 0.046f));
            }
        }
    }

    // 2. Secondary Pendulous Hanging Tendrils dropping from the catenary belly
    const std::array<float, 2> dropRoots{{0.36f, 0.66f}};
    for (int d = 0; d < 2; ++d) {
        const vec3 rootP = span.position(dropRoots[d]);
        const float dropLen = rng.nextFloat(0.34f, 0.52f);
        const float phase   = rng.nextFloat(0.0f, glm::two_pi<float>());
        constexpr int kDropSegs = 5;

        auto evalDrop = [&](float u) -> vec3 {
            const float helixR = 0.024f * u * (1.0f - 0.35f * u);
            const float ang    = phase + u * 4.2f;
            return rootP + vec3(
                -0.02f * u + helixR * std::cos(ang),
                -u * dropLen,
                helixR * std::sin(ang));
        };

        for (int s = 0; s < kDropSegs; ++s) {
            const float u0 = static_cast<float>(s) / static_cast<float>(kDropSegs);
            const float u1 = static_cast<float>(s + 1) / static_cast<float>(kDropSegs);
            const vec3 p0 = evalDrop(u0);
            const vec3 p1 = evalDrop(u1);
            const float r0 = glm::mix(0.011f, 0.004f, u0);
            const float r1 = glm::mix(0.011f, 0.004f, u1);
            const vec4 c0  = glm::mix(stemMid, leafTip, u0);
            const vec4 c1  = glm::mix(stemMid, leafTip, u1);

            for (int i = 0; i < kVineSides; ++i) {
                const float a0 = (static_cast<float>(i) / static_cast<float>(kVineSides)) * glm::two_pi<float>();
                const float a1 = (static_cast<float>(i + 1) / static_cast<float>(kVineSides)) * glm::two_pi<float>();
                const vec3 d0(std::cos(a0), 0.0f, std::sin(a0));
                const vec3 d1(std::cos(a1), 0.0f, std::sin(a1));
                pushQuad(mesh, p0 + d0 * r0, p0 + d1 * r0, p1 + d1 * r1, p1 + d0 * r1,
                         c0, c0, c1, c1, safeNorm(d0 + d1),
                         {0.0f, u0}, {1.0f, u1});
            }

            if (s >= 1) {
                const float leafAz = phase + static_cast<float>(s) * 2.39996323f;
                const vec3 leafDir = safeNorm(vec3(
                    -0.35f + 0.55f * std::cos(leafAz),
                    -0.62f,
                    0.65f * std::sin(leafAz)));
                appendLeafBlade(0.5f * (p0 + p1), leafDir, vec3(0.0f, -1.0f, 0.0f),
                                rng.nextFloat(0.10f, 0.15f) * (1.0f - 0.25f * u0),
                                rng.nextFloat(0.028f, 0.042f) * (1.0f - 0.20f * u0));
            }
        }
    }

    return mesh;
}

namespace {

// The cavity is pass-one content; the optional lining belongs to pass two.
// Keep the shared cavity/RNG prefix identical for both compositions.
void buildGeodeFractureMeshes(
    std::uint64_t seed,
    mgfx::scene::MeshData& outBasaltCavityMesh,
    mgfx::scene::MeshData* druzyClusterMesh) {
    outBasaltCavityMesh = {};
    outBasaltCavityMesh.name = "procedural-geode-fracture-cavity";
    outBasaltCavityMesh.sourceHasNormals  = true;
    outBasaltCavityMesh.sourceHasUv0      = true;
    outBasaltCavityMesh.sourceHasTangents = true;
    outBasaltCavityMesh.sourceHasColors   = true;

    ProceduralDojoRng rng(seed ^ 0xbf58476d1ce4e5b9ULL);

    // Local mount frame: +Y = outward wall normal into room, Z = vertical along backplate, X = horizontal
    constexpr int kRimSides = 10;
    const float rx = 0.27f;
    const float rz = 0.50f;
    const float c2 = rng.nextFloat(0.06f, 0.14f);
    const float p2 = rng.nextFloat(0.0f, glm::two_pi<float>());
    const float c3 = rng.nextFloat(0.05f, 0.11f);
    const float p3 = rng.nextFloat(0.0f, glm::two_pi<float>());
    const float c5 = rng.nextFloat(0.03f, 0.08f);
    const float p5 = rng.nextFloat(0.0f, glm::two_pi<float>());

    std::array<vec3, kRimSides> outerRing{};
    std::array<vec3, kRimSides> lipRing{};
    std::array<vec3, kRimSides> vugRing{};
    std::array<vec3, kRimSides> radialOut{};

    for (int k = 0; k < kRimSides; ++k) {
        const float theta = (static_cast<float>(k) / static_cast<float>(kRimSides)) * glm::two_pi<float>();
        const float mod = 1.0f
            + c2 * std::cos(2.0f * theta + p2)
            + c3 * std::cos(3.0f * theta + p3)
            + c5 * std::cos(5.0f * theta + p5);
        const float ct = std::cos(theta);
        const float st = std::sin(theta);

        radialOut[k] = safeNorm(vec3(ct, 0.0f, st), vec3(1.0f, 0.0f, 0.0f));
        outerRing[k] = vec3(ct * rx * 1.18f * mod,  0.004f, st * rz * 1.18f * mod);
        lipRing[k]   = vec3(ct * rx * 0.92f * mod,  0.044f + rng.nextFloat(-0.006f, 0.008f), st * rz * 0.92f * mod);
        vugRing[k]   = vec3(ct * rx * 0.54f * mod, -0.024f, st * rz * 0.54f * mod);
    }

    const vec3 vugCenter(0.0f, -0.038f, 0.0f);
    const vec4 basaltOuterCol(0.24f, 0.27f, 0.31f, 1.0f);
    const vec4 basaltLipCol(0.34f, 0.36f, 0.42f, 1.0f);
    const vec4 vugWallCol(0.14f, 0.12f, 0.20f, 1.0f);
    const vec4 vugDeepCol(0.07f, 0.06f, 0.12f, 1.0f);

    for (int k = 0; k < kRimSides; ++k) {
        const int next = (k + 1) % kRimSides;
        const vec3 outDir = safeNorm(radialOut[k] + radialOut[next], vec3(1.0f, 0.0f, 0.0f));

        // 1. Upthrusted outer basalt spall bezel
        pushQuad(outBasaltCavityMesh,
                 outerRing[k], outerRing[next], lipRing[next], lipRing[k],
                 basaltOuterCol, basaltOuterCol, basaltLipCol, basaltLipCol,
                 safeNorm(outDir * 0.55f + vec3(0.0f, 0.85f, 0.0f)));

        // 2. Inner fracture plunge wall into the mineral vug
        pushQuad(outBasaltCavityMesh,
                 lipRing[k], lipRing[next], vugRing[next], vugRing[k],
                 basaltLipCol, basaltLipCol, vugWallCol, vugWallCol,
                 safeNorm(-outDir * 0.70f + vec3(0.0f, 0.70f, 0.0f)));

        // 3. Recessed vug cavity floor fan with baked cavity AO
        pushTriangle(outBasaltCavityMesh,
                     vugRing[k], vugRing[next], vugCenter,
                     {0.0f, 0.0f}, {1.0f, 0.0f}, {0.5f, 1.0f},
                     vugWallCol, vugWallCol, vugDeepCol,
                     vec3(0.0f, 1.0f, 0.0f));
    }

    // A lower pass must not allocate or synthesize a lining it cannot emit.
    if (!druzyClusterMesh) return;
    auto& outDruzyClusterMesh = *druzyClusterMesh;
    outDruzyClusterMesh = {};
    outDruzyClusterMesh.name = "procedural-geode-druzy-crystals";
    outDruzyClusterMesh.sourceHasNormals  = true;
    outDruzyClusterMesh.sourceHasUv0      = true;
    outDruzyClusterMesh.sourceHasTangents = true;
    outDruzyClusterMesh.sourceHasColors   = true;

    // 4. Radial inward-pointing druzy crystal lining (10 rim shards + 5 deep vug shards)
    auto appendDruzyPrism = [&](const vec3& baseCenter,
                                const vec3& axisDir,
                                float radius,
                                float length) {
        const vec3 up = safeNorm(axisDir, vec3(0.0f, 1.0f, 0.0f));
        const vec3 ref = (std::abs(up.y) < 0.9f) ? vec3(0.0f, 1.0f, 0.0f) : vec3(1.0f, 0.0f, 0.0f);
        const vec3 right = safeNorm(glm::cross(ref, up), vec3(1.0f, 0.0f, 0.0f));
        const vec3 fwd   = safeNorm(glm::cross(up, right), vec3(0.0f, 0.0f, 1.0f));

        constexpr int kPrismSides = 5;
        const float shoulderLen = 0.72f * length;
        const vec3 apex = baseCenter + up * length;

        std::array<vec3, kPrismSides> r0{};
        std::array<vec3, kPrismSides> r1{};
        for (int i = 0; i < kPrismSides; ++i) {
            const float ang = (static_cast<float>(i) / static_cast<float>(kPrismSides)) * glm::two_pi<float>();
            const vec3 radial = right * std::cos(ang) + fwd * std::sin(ang);
            r0[i] = baseCenter + radial * radius;
            r1[i] = baseCenter + up * shoulderLen + radial * (radius * 0.78f);
        }

        const vec4 rootC(0.38f, 0.52f, 0.68f, 1.0f);
        const vec4 midC(0.84f, 0.94f, 0.99f, 1.0f);
        const vec4 tipC(1.00f, 1.00f, 1.00f, 1.0f);

        for (int i = 0; i < kPrismSides; ++i) {
            const int next = (i + 1) % kPrismSides;
            const vec3 facetOut = safeNorm((r0[i] - baseCenter) + (r0[next] - baseCenter), right);
            pushQuad(outDruzyClusterMesh, r0[i], r0[next], r1[next], r1[i],
                     rootC, rootC, midC, midC, facetOut,
                     {0.0f, 0.0f}, {1.0f, 0.72f});
            pushTriangle(outDruzyClusterMesh, r1[i], r1[next], apex,
                         {0.0f, 0.72f}, {1.0f, 0.72f}, {0.5f, 1.0f},
                         midC, midC, tipC, safeNorm(facetOut + up * 0.55f));
        }
    };

    for (int k = 0; k < kRimSides; ++k) {
        const int next = (k + 1) % kRimSides;
        const vec3 wallAnchor = 0.28f * (lipRing[k] + lipRing[next]) + 0.22f * (vugRing[k] + vugRing[next]);
        const vec3 inwardDir  = safeNorm(-0.58f * (radialOut[k] + radialOut[next]) + vec3(0.0f, 0.82f, 0.0f));
        appendDruzyPrism(
            wallAnchor,
            inwardDir,
            rng.nextFloat(0.024f, 0.036f),
            rng.nextFloat(0.11f, 0.17f));
    }

    for (int c = 0; c < 5; ++c) {
        const float ang = static_cast<float>(c) * (glm::two_pi<float>() / 5.0f) + 0.35f;
        const vec3 floorAnchor = vugCenter + vec3(std::cos(ang) * 0.06f, 0.005f, std::sin(ang) * 0.11f);
        const vec3 upSplay = safeNorm(vec3(std::cos(ang) * 0.22f, 0.96f, std::sin(ang) * 0.22f));
        appendDruzyPrism(
            floorAnchor,
            upSplay,
            rng.nextFloat(0.028f, 0.042f),
            rng.nextFloat(0.13f, 0.19f));
    }
}

}  // namespace

void buildCrystallineGeodeFractureMeshes(
    std::uint64_t seed,
    mgfx::scene::MeshData& outBasaltCavityMesh,
    mgfx::scene::MeshData& outDruzyClusterMesh) {
    buildGeodeFractureMeshes(seed, outBasaltCavityMesh, &outDruzyClusterMesh);
}

mgfx::scene::MeshData buildZenAlcoveMonolithMesh(std::uint64_t seed) {
    mgfx::scene::MeshData mesh;
    mesh.name = "procedural-zen-alcove-monolith";
    mesh.sourceHasNormals  = true;
    mesh.sourceHasUv0      = true;
    mesh.sourceHasTangents = true;
    mesh.sourceHasColors   = true;

    ProceduralDojoRng rng(seed ^ 0xA4093822299F31D0ULL);
    constexpr int kSides = 6;
    const float yBottomTip = 0.0f;
    const float yBase      = 0.18f;
    const float yGroove0   = 0.44f;
    const float yGroove1   = 0.54f;
    const float yShoulder  = 0.84f;
    const float yApex      = 1.08f;

    std::array<vec3, kSides> rBase{};
    std::array<vec3, kSides> rGrooveOuter0{};
    std::array<vec3, kSides> rGrooveInner{};
    std::array<vec3, kSides> rGrooveOuter1{};
    std::array<vec3, kSides> rShoulder{};

    for (int i = 0; i < kSides; ++i) {
        const float ang = (static_cast<float>(i) / static_cast<float>(kSides)) * glm::two_pi<float>();
        const float mod = 1.0f + 0.06f * std::cos(2.0f * ang) + rng.nextFloat(-0.02f, 0.02f);
        const float c = std::cos(ang);
        const float s = std::sin(ang);
        rBase[i]         = vec3(c * 0.16f * mod, yBase,    s * 0.16f * mod);
        rGrooveOuter0[i] = vec3(c * 0.19f * mod, yGroove0, s * 0.19f * mod);
        rGrooveInner[i]  = vec3(c * 0.14f * mod, 0.5f * (yGroove0 + yGroove1), s * 0.14f * mod);
        rGrooveOuter1[i] = vec3(c * 0.18f * mod, yGroove1, s * 0.18f * mod);
        rShoulder[i]     = vec3(c * 0.13f * mod, yShoulder, s * 0.13f * mod);
    }

    const vec3 botTip(0.0f, yBottomTip, 0.0f);
    const vec3 topApex(rng.nextFloat(-0.02f, 0.02f), yApex, rng.nextFloat(-0.02f, 0.02f));
    const vec4 obsidianCol(0.32f, 0.42f, 0.52f, 1.0f);
    const vec4 runeGlowCol(0.95f, 0.99f, 1.00f, 1.0f);
    const vec4 crownCol(0.68f, 0.84f, 0.95f, 1.0f);

    for (int i = 0; i < kSides; ++i) {
        const int next = (i + 1) % kSides;
        const vec3 outDir = safeNorm(rBase[i] + rBase[next], vec3(1.0f, 0.0f, 0.0f));

        // 1. Inverted diamagnetic lower pyramid
        pushTriangle(mesh, botTip, rBase[next], rBase[i],
                     {0.5f, 0.0f}, {1.0f, 0.18f}, {0.0f, 0.18f},
                     obsidianCol, obsidianCol, obsidianCol,
                     safeNorm(outDir - vec3(0.0f, 0.65f, 0.0f)));
        // 2. Lower obelisk body
        pushQuad(mesh, rBase[i], rBase[next], rGrooveOuter0[next], rGrooveOuter0[i],
                 obsidianCol, obsidianCol, crownCol, crownCol, outDir,
                 {0.0f, 0.18f}, {1.0f, 0.44f});
        // 3. Carved equatorial harmonic rune channel
        pushQuad(mesh, rGrooveOuter0[i], rGrooveOuter0[next], rGrooveInner[next], rGrooveInner[i],
                 crownCol, crownCol, runeGlowCol, runeGlowCol,
                 safeNorm(outDir - vec3(0.0f, 0.5f, 0.0f)),
                 {0.0f, 0.44f}, {1.0f, 0.49f});
        pushQuad(mesh, rGrooveInner[i], rGrooveInner[next], rGrooveOuter1[next], rGrooveOuter1[i],
                 runeGlowCol, runeGlowCol, crownCol, crownCol,
                 safeNorm(outDir + vec3(0.0f, 0.5f, 0.0f)),
                 {0.0f, 0.49f}, {1.0f, 0.54f});
        // 4. Upper obelisk shaft
        pushQuad(mesh, rGrooveOuter1[i], rGrooveOuter1[next], rShoulder[next], rShoulder[i],
                 crownCol, crownCol, crownCol, crownCol, outDir,
                 {0.0f, 0.54f}, {1.0f, 0.84f});
        // 5. Crown termination pyramid
        pushTriangle(mesh, rShoulder[i], rShoulder[next], topApex,
                     {0.0f, 0.84f}, {1.0f, 0.84f}, {0.5f, 1.0f},
                     crownCol, crownCol, runeGlowCol,
                     safeNorm(outDir + vec3(0.0f, 0.65f, 0.0f)));
    }
    return mesh;
}

mgfx::scene::MeshData buildBioluminescentSporeTendrilMesh(std::uint64_t seed) {
    mgfx::scene::MeshData mesh;
    mesh.name = "procedural-bioluminescent-spore-tendril";
    mesh.sourceHasNormals  = true;
    mesh.sourceHasUv0      = true;
    mesh.sourceHasTangents = true;
    mesh.sourceHasColors   = true;

    ProceduralDojoRng rng(seed ^ 0x13198A2E03707344ULL);
    const vec4 filamentCol(0.45f, 0.88f, 0.96f, 1.0f);
    const vec4 sporeCol(0.96f, 0.99f, 1.00f, 1.0f);

    // 3 hanging filaments along +Y of local mount frame (mount normal points downward or outward)
    for (int f = 0; f < 3; ++f) {
        const float az = static_cast<float>(f) * (glm::two_pi<float>() / 3.0f) + rng.nextFloat(-0.25f, 0.25f);
        const float radOff = (f == 0) ? 0.0f : rng.nextFloat(0.04f, 0.08f);
        const float len = rng.nextFloat(0.26f, 0.44f);
        const vec3 root(std::cos(az) * radOff, 0.0f, std::sin(az) * radOff);

        constexpr int kSegs = 4;
        constexpr int kSides = 4;
        for (int s = 0; s < kSegs; ++s) {
            const float u0 = static_cast<float>(s) / static_cast<float>(kSegs);
            const float u1 = static_cast<float>(s + 1) / static_cast<float>(kSegs);
            const vec3 p0 = root + vec3(0.012f * std::sin(u0 * 6.28f + az), u0 * len, 0.012f * std::cos(u0 * 6.28f + az));
            const vec3 p1 = root + vec3(0.012f * std::sin(u1 * 6.28f + az), u1 * len, 0.012f * std::cos(u1 * 6.28f + az));
            const float r0 = glm::mix(0.008f, 0.003f, u0);
            const float r1 = glm::mix(0.008f, 0.003f, u1);

            for (int i = 0; i < kSides; ++i) {
                const float a0 = (static_cast<float>(i) / static_cast<float>(kSides)) * glm::two_pi<float>();
                const float a1 = (static_cast<float>(i + 1) / static_cast<float>(kSides)) * glm::two_pi<float>();
                const vec3 d0(std::cos(a0), 0.0f, std::sin(a0));
                const vec3 d1(std::cos(a1), 0.0f, std::sin(a1));
                pushQuad(mesh, p0 + d0 * r0, p0 + d1 * r0, p1 + d1 * r1, p1 + d0 * r1,
                         filamentCol, filamentCol, sporeCol, sporeCol, safeNorm(d0 + d1));
            }
        }

        // Terminal octahedral glowing spore droplet
        const vec3 tipCenter = root + vec3(0.0f, len + 0.025f, 0.0f);
        const float sr = 0.024f;
        const vec3 topP = tipCenter + vec3(0.0f, sr * 1.3f, 0.0f);
        const vec3 botP = tipCenter - vec3(0.0f, sr * 1.1f, 0.0f);
        const std::array<vec3, 4> eq{{
            tipCenter + vec3( sr, 0.0f,  0.0f),
            tipCenter + vec3( 0.0f, 0.0f,  sr),
            tipCenter + vec3(-sr, 0.0f,  0.0f),
            tipCenter + vec3( 0.0f, 0.0f, -sr),
        }};
        for (int i = 0; i < 4; ++i) {
            const int next = (i + 1) % 4;
            const vec3 outN = safeNorm((eq[i] - tipCenter) + (eq[next] - tipCenter));
            pushTriangle(mesh, eq[i], eq[next], topP,
                         {0.0f, 0.5f}, {1.0f, 0.5f}, {0.5f, 1.0f},
                         sporeCol, sporeCol, sporeCol, safeNorm(outN + vec3(0.0f, 0.6f, 0.0f)));
            pushTriangle(mesh, eq[next], eq[i], botP,
                         {1.0f, 0.5f}, {0.0f, 0.5f}, {0.5f, 0.0f},
                         sporeCol, sporeCol, sporeCol, safeNorm(outN - vec3(0.0f, 0.6f, 0.0f)));
        }
    }
    return mesh;
}

void buildCyberToroLanternMeshes(
    std::uint64_t seed,
    mgfx::scene::MeshData& outFrameMesh,
    mgfx::scene::MeshData& outCoreMesh) {
    outFrameMesh.name = "procedural-cyber-toro-lantern-frame";
    outFrameMesh.sourceHasNormals  = true;
    outFrameMesh.sourceHasUv0      = true;
    outFrameMesh.sourceHasTangents = true;
    outFrameMesh.sourceHasColors   = true;

    outCoreMesh.name = "procedural-cyber-toro-lantern-core";
    outCoreMesh.sourceHasNormals  = true;
    outCoreMesh.sourceHasUv0      = true;
    outCoreMesh.sourceHasTangents = true;
    outCoreMesh.sourceHasColors   = true;

    constexpr int kSides = 6;
    const vec4 bronzeCol(0.76f, 0.58f, 0.36f, 1.0f);
    const vec4 darkTrimCol(0.32f, 0.28f, 0.26f, 1.0f);
    const vec4 coreGlowCol(1.00f, 0.94f, 0.78f, 1.0f);

    // Local mount frame: +Y points along mount normal (downward from ceiling/arch cantilever)
    const float yMount      = 0.0f;
    const float yHoodTop    = 0.14f;
    const float yHoodEave   = kToroCoreTopY;
    const float yCageBot    = kToroCoreBottomY;
    const float yBaseLip    = 0.56f;

    std::array<vec3, kSides> rRod0{};
    std::array<vec3, kSides> rRod1{};
    std::array<vec3, kSides> rEave{};
    std::array<vec3, kSides> rCoreTop{};
    std::array<vec3, kSides> rCoreBot{};
    std::array<vec3, kSides> rBase{};

    for (int i = 0; i < kSides; ++i) {
        const float ang = (static_cast<float>(i) / static_cast<float>(kSides)) * glm::two_pi<float>();
        const float c = std::cos(ang);
        const float s = std::sin(ang);
        rRod0[i]    = vec3(c * 0.022f, yMount,    s * 0.022f);
        rRod1[i]    = vec3(c * 0.048f, yHoodTop,  s * 0.048f);
        rEave[i]    = vec3(c * 0.220f, yHoodEave, s * 0.220f);
        rCoreTop[i] = vec3(c * 0.115f, yHoodEave, s * 0.115f);
        rCoreBot[i] = vec3(c * 0.100f, yCageBot,  s * 0.100f);
        rBase[i]    = vec3(c * 0.145f, yBaseLip,  s * 0.145f);
    }

    const vec3 finialTip = toroLanternFinialTip(seed);

    for (int i = 0; i < kSides; ++i) {
        const int next = (i + 1) % kSides;
        const vec3 outDir = safeNorm(rEave[i] + rEave[next], vec3(1.0f, 0.0f, 0.0f));

        // 1. Suspension rod & flared hexagonal Kasa (pagoda hood)
        pushQuad(outFrameMesh, rRod0[i], rRod0[next], rRod1[next], rRod1[i],
                 darkTrimCol, darkTrimCol, bronzeCol, bronzeCol, outDir);
        pushQuad(outFrameMesh, rRod1[i], rRod1[next], rEave[next], rEave[i],
                 bronzeCol, bronzeCol, bronzeCol, bronzeCol,
                 safeNorm(outDir - vec3(0.0f, 0.65f, 0.0f)));
        // Hood underside soffit connecting eave to core top
        pushQuad(outFrameMesh, rEave[i], rEave[next], rCoreTop[next], rCoreTop[i],
                 bronzeCol, bronzeCol, darkTrimCol, darkTrimCol,
                 vec3(0.0f, 1.0f, 0.0f));

        // 2. Corner lattice pillar strut along each of the 6 vertices
        const vec3 tang = safeNorm(vec3(-rCoreTop[i].z, 0.0f, rCoreTop[i].x), vec3(0.0f, 0.0f, 1.0f));
        const vec3 pA = rCoreTop[i] * 1.12f - tang * 0.012f;
        const vec3 pB = rCoreTop[i] * 1.12f + tang * 0.012f;
        const vec3 pC = rCoreBot[i] * 1.12f + tang * 0.012f;
        const vec3 pD = rCoreBot[i] * 1.12f - tang * 0.012f;
        pushQuad(outFrameMesh, pA, pB, pC, pD,
                 darkTrimCol, darkTrimCol, darkTrimCol, darkTrimCol,
                 safeNorm(rCoreTop[i]));

        // 3. Recessed hexagonal bioluminescent lantern core prism (`outCoreMesh`)
        pushQuad(outCoreMesh, rCoreTop[i], rCoreTop[next], rCoreBot[next], rCoreBot[i],
                 coreGlowCol, coreGlowCol, coreGlowCol, coreGlowCol, outDir);

        // 4. Lower hexagonal pedestal collar (Kiso) & inverted finial pyramid
        pushQuad(outFrameMesh, rCoreBot[i], rCoreBot[next], rBase[next], rBase[i],
                 darkTrimCol, darkTrimCol, bronzeCol, bronzeCol,
                 safeNorm(outDir - vec3(0.0f, 0.45f, 0.0f)));
        pushTriangle(outFrameMesh, rBase[i], rBase[next], finialTip,
                     {0.0f, 0.8f}, {1.0f, 0.8f}, {0.5f, 1.0f},
                     bronzeCol, bronzeCol, darkTrimCol,
                     safeNorm(outDir + vec3(0.0f, 0.55f, 0.0f)));
    }
}

void buildCyberTsukubaiBasinMeshes(
    std::uint64_t seed,
    mgfx::scene::MeshData& outBasaltBasinMesh,
    mgfx::scene::MeshData& outPlasmaMirrorMesh,
    mgfx::scene::MeshData& outKakehiConduitMesh) {
    outBasaltBasinMesh = {};
    outBasaltBasinMesh.name = "procedural-cyber-tsukubai-basin";
    outBasaltBasinMesh.sourceHasNormals  = true;
    outBasaltBasinMesh.sourceHasUv0      = true;
    outBasaltBasinMesh.sourceHasTangents = true;
    outBasaltBasinMesh.sourceHasColors   = true;

    outPlasmaMirrorMesh = {};
    outPlasmaMirrorMesh.name = "procedural-cyber-tsukubai-plasma-mirror";
    outPlasmaMirrorMesh.sourceHasNormals  = true;
    outPlasmaMirrorMesh.sourceHasUv0      = true;
    outPlasmaMirrorMesh.sourceHasTangents = true;
    outPlasmaMirrorMesh.sourceHasColors   = true;

    outKakehiConduitMesh = {};
    outKakehiConduitMesh.name = "procedural-cyber-tsukubai-kakehi-conduit";
    outKakehiConduitMesh.sourceHasNormals  = true;
    outKakehiConduitMesh.sourceHasUv0      = true;
    outKakehiConduitMesh.sourceHasTangents = true;
    outKakehiConduitMesh.sourceHasColors   = true;

    ProceduralDojoRng rng(seed ^ 0x7F4A7C159E3779B9ULL);

    // ── 1. Carved Octagonal Basalt Chōzubachi Basin & Yaku-ishi Helper Stones ─
    constexpr int kBasinSides = 8;
    const float c2 = rng.nextFloat(0.03f, 0.07f);
    const float p2 = rng.nextFloat(0.0f, glm::two_pi<float>());
    const float c3 = rng.nextFloat(0.02f, 0.05f);
    const float p3 = rng.nextFloat(0.0f, glm::two_pi<float>());

    const float yFoot      = 0.00f;
    const float yBelly     = 0.22f;
    const float yRim       = 0.42f;
    const float yWellFloor = 0.31f;

    std::array<vec3, kBasinSides> rFoot{};
    std::array<vec3, kBasinSides> rBelly{};
    std::array<vec3, kBasinSides> rOuterRim{};
    std::array<vec3, kBasinSides> rInnerRim{};
    std::array<vec3, kBasinSides> rWell{};

    for (int i = 0; i < kBasinSides; ++i) {
        const float ang = (static_cast<float>(i) / static_cast<float>(kBasinSides)) * glm::two_pi<float>();
        const float mod = 1.0f + c2 * std::cos(2.0f * ang + p2) + c3 * std::cos(3.0f * ang + p3);
        const float c = std::cos(ang);
        const float s = std::sin(ang);
        rFoot[i]     = vec3(c * 0.210f * mod, yFoot,      s * 0.210f * mod);
        rBelly[i]    = vec3(c * 0.280f * mod, yBelly,     s * 0.280f * mod);
        rOuterRim[i] = vec3(c * 0.255f * mod, yRim,       s * 0.255f * mod);
        rInnerRim[i] = vec3(c * 0.172f,       yRim,       s * 0.172f);
        rWell[i]     = vec3(c * 0.145f,       yWellFloor, s * 0.145f);
    }

    const vec4 mossyFootCol(0.30f, 0.38f, 0.32f, 1.0f);
    const vec4 basaltBellyCol(0.45f, 0.49f, 0.52f, 1.0f);
    const vec4 wetRimCol(0.56f, 0.62f, 0.66f, 1.0f);
    const vec4 wellInteriorCol(0.22f, 0.28f, 0.34f, 1.0f);

    for (int i = 0; i < kBasinSides; ++i) {
        const int next = (i + 1) % kBasinSides;
        const vec3 outDir = safeNorm(rBelly[i] + rBelly[next], vec3(1.0f, 0.0f, 0.0f));

        // Lower chiseled pedestal-to-belly slope
        pushQuad(outBasaltBasinMesh, rFoot[i], rFoot[next], rBelly[next], rBelly[i],
                 mossyFootCol, mossyFootCol, basaltBellyCol, basaltBellyCol,
                 safeNorm(outDir - vec3(0.0f, 0.32f, 0.0f)),
                 {0.0f, 0.0f}, {1.0f, 0.52f});
        // Upper chiseled belly-to-rim bevel
        pushQuad(outBasaltBasinMesh, rBelly[i], rBelly[next], rOuterRim[next], rOuterRim[i],
                 basaltBellyCol, basaltBellyCol, wetRimCol, wetRimCol,
                 safeNorm(outDir + vec3(0.0f, 0.28f, 0.0f)),
                 {0.0f, 0.52f}, {1.0f, 1.0f});
        // Flat top rim bezel around the water well
        pushQuad(outBasaltBasinMesh, rOuterRim[i], rOuterRim[next], rInnerRim[next], rInnerRim[i],
                 wetRimCol, wetRimCol, wetRimCol, wetRimCol,
                 vec3(0.0f, 1.0f, 0.0f));
        // Interior carved stone well wall plunging to the plasma pool floor
        pushQuad(outBasaltBasinMesh, rInnerRim[i], rInnerRim[next], rWell[next], rWell[i],
                 wetRimCol, wetRimCol, wellInteriorCol, wellInteriorCol,
                 safeNorm(-outDir + vec3(0.0f, 0.25f, 0.0f)));
    }

    // Helper lambda for flanking Yaku-ishi ritual stones (Yuoke-ishi, Teshoku-ishi, Mae-ishi)
    auto appendYakuIshiStone = [&](const vec3& centerXZ, float rx, float rz, float height) {
        constexpr int kStoneSides = 6;
        std::array<vec3, kStoneSides> bRing{};
        std::array<vec3, kStoneSides> tRing{};
        for (int i = 0; i < kStoneSides; ++i) {
            const float ang = (static_cast<float>(i) / static_cast<float>(kStoneSides)) * glm::two_pi<float>();
            const float c = std::cos(ang);
            const float s = std::sin(ang);
            bRing[i] = centerXZ + vec3(c * rx, 0.0f, s * rz);
            tRing[i] = centerXZ + vec3(c * rx * 0.78f, height, s * rz * 0.78f);
        }
        const vec3 topCenter = centerXZ + vec3(0.0f, height + 0.012f, 0.0f);
        for (int i = 0; i < kStoneSides; ++i) {
            const int next = (i + 1) % kStoneSides;
            const vec3 outN = safeNorm((bRing[i] - centerXZ) + (bRing[next] - centerXZ), vec3(1.0f, 0.0f, 0.0f));
            pushQuad(outBasaltBasinMesh, bRing[i], bRing[next], tRing[next], tRing[i],
                     mossyFootCol, mossyFootCol, basaltBellyCol, basaltBellyCol,
                     safeNorm(outN + vec3(0.0f, 0.35f, 0.0f)));
            pushTriangle(outBasaltBasinMesh, tRing[i], tRing[next], topCenter,
                         {0.0f, 0.0f}, {1.0f, 0.0f}, {0.5f, 1.0f},
                         basaltBellyCol, basaltBellyCol, wetRimCol,
                         vec3(0.0f, 1.0f, 0.0f));
        }
    };
    // Yuoke-ishi (left ewer stone), Teshoku-ishi (right candle-lantern stone), Mae-ishi (front step stone)
    appendYakuIshiStone(vec3(-0.28f, 0.0f,  0.05f), 0.115f, 0.105f, 0.155f);
    appendYakuIshiStone(vec3( 0.27f, 0.0f, -0.03f), 0.110f, 0.100f, 0.140f);
    appendYakuIshiStone(vec3( 0.00f, 0.0f,  0.31f), 0.165f, 0.105f, 0.075f);

    // ── 2. Glowing Liquid-Plasma Mirror Surface & Laminar Spill Stream ───────
    constexpr int kMirrorSectors = 12;
    const float yPool = 0.382f;
    const vec3 splashCenter(0.0f, yPool + 0.008f, -0.025f);
    const vec4 splashCol(1.00f, 1.00f, 1.00f, 1.0f);
    const vec4 rippleCol(0.62f, 0.96f, 1.00f, 1.0f);
    const vec4 meniscusCol(0.28f, 0.78f, 0.94f, 1.0f);

    std::array<vec3, kMirrorSectors> ringInner{};
    std::array<vec3, kMirrorSectors> ringMid{};
    std::array<vec3, kMirrorSectors> ringOuter{};
    for (int i = 0; i < kMirrorSectors; ++i) {
        const float ang = (static_cast<float>(i) / static_cast<float>(kMirrorSectors)) * glm::two_pi<float>();
        const float c = std::cos(ang);
        const float s = std::sin(ang);
        ringInner[i] = vec3(c * 0.055f, yPool + 0.005f, -0.015f + s * 0.055f);
        ringMid[i]   = vec3(c * 0.112f, yPool - 0.003f, -0.008f + s * 0.112f);
        ringOuter[i] = vec3(c * 0.170f, yPool + 0.003f,  s * 0.170f);
    }

    for (int i = 0; i < kMirrorSectors; ++i) {
        const int next = (i + 1) % kMirrorSectors;
        // Inner splash crest fan
        pushTriangle(outPlasmaMirrorMesh, splashCenter, ringInner[next], ringInner[i],
                     {0.5f, 0.5f}, {1.0f, 0.5f}, {0.0f, 0.5f},
                     splashCol, rippleCol, rippleCol,
                     vec3(0.0f, 1.0f, 0.0f));
        // Mid capillary ripple ring
        pushQuad(outPlasmaMirrorMesh, ringInner[i], ringInner[next], ringMid[next], ringMid[i],
                 rippleCol, rippleCol, meniscusCol, meniscusCol,
                 vec3(0.0f, 1.0f, 0.0f));
        // Outer basin meniscus ring
        pushQuad(outPlasmaMirrorMesh, ringMid[i], ringMid[next], ringOuter[next], ringOuter[i],
                 meniscusCol, meniscusCol, rippleCol, rippleCol,
                 vec3(0.0f, 1.0f, 0.0f));
    }

    // Laminar liquid-plasma stream falling from the Kakehi bamboo spout into the pool
    constexpr int kStreamSides = 6;
    const vec3 streamTop(0.0f, 0.545f, -0.038f);
    const vec3 streamBot(0.0f, yPool,  -0.025f);
    for (int i = 0; i < kStreamSides; ++i) {
        const float a0 = (static_cast<float>(i) / static_cast<float>(kStreamSides)) * glm::two_pi<float>();
        const float a1 = (static_cast<float>(i + 1) / static_cast<float>(kStreamSides)) * glm::two_pi<float>();
        const vec3 d0(std::cos(a0), 0.0f, std::sin(a0));
        const vec3 d1(std::cos(a1), 0.0f, std::sin(a1));
        pushQuad(outPlasmaMirrorMesh,
                 streamTop + d0 * 0.011f, streamTop + d1 * 0.011f,
                 streamBot + d1 * 0.016f, streamBot + d0 * 0.016f,
                 rippleCol, rippleCol, splashCol, splashCol,
                 safeNorm(d0 + d1));
    }

    // ── 3. Angled Cyber-Bamboo Kakehi Feed Pipe & Segmented Rest Post ────────
    constexpr int kBambooSides = 8;
    const vec4 bambooCulmCol(0.68f, 0.62f, 0.42f, 1.0f);
    const vec4 bambooNodeCol(0.48f, 0.42f, 0.28f, 1.0f);
    const vec4 bambooCutCol(0.84f, 0.78f, 0.58f, 1.0f);

    // 3a. Upright Kakehi-basira support post at z = -0.30m with two nodal culm rings
    const vec3 postBase(0.0f, 0.00f, -0.30f);
    const std::array<float, 5> postY{{0.00f, 0.20f, 0.23f, 0.43f, 0.60f}};
    const std::array<float, 5> postR{{0.032f, 0.030f, 0.037f, 0.036f, 0.029f}};
    for (std::size_t seg = 0; seg + 1 < postY.size(); ++seg) {
        const vec4 c0 = (seg == 1 || seg == 2) ? bambooNodeCol : bambooCulmCol;
        const vec4 c1 = (seg == 1 || seg == 2) ? bambooNodeCol : bambooCulmCol;
        for (int i = 0; i < kBambooSides; ++i) {
            const float a0 = (static_cast<float>(i) / static_cast<float>(kBambooSides)) * glm::two_pi<float>();
            const float a1 = (static_cast<float>(i + 1) / static_cast<float>(kBambooSides)) * glm::two_pi<float>();
            const vec3 d0(std::cos(a0), 0.0f, std::sin(a0));
            const vec3 d1(std::cos(a1), 0.0f, std::sin(a1));
            const vec3 p00 = postBase + vec3(0.0f, postY[seg],     0.0f) + d0 * postR[seg];
            const vec3 p01 = postBase + vec3(0.0f, postY[seg],     0.0f) + d1 * postR[seg];
            const vec3 p11 = postBase + vec3(0.0f, postY[seg + 1], 0.0f) + d1 * postR[seg + 1];
            const vec3 p10 = postBase + vec3(0.0f, postY[seg + 1], 0.0f) + d0 * postR[seg + 1];
            pushQuad(outKakehiConduitMesh, p00, p01, p11, p10,
                     c0, c0, c1, c1, safeNorm(d0 + d1));
        }
    }

    // 3b. Angled cantilevered Kakehi spout pipe with diagonal Hasu-guchi bevel cut at tip
    const vec3 pipeRear(0.0f, 0.585f, -0.345f);
    const vec3 pipeMid(0.0f,  0.566f, -0.190f);
    const vec3 pipeTip(0.0f,  0.545f, -0.032f);
    constexpr float kPipeR = 0.022f;

    for (int i = 0; i < kBambooSides; ++i) {
        const float a0 = (static_cast<float>(i) / static_cast<float>(kBambooSides)) * glm::two_pi<float>();
        const float a1 = (static_cast<float>(i + 1) / static_cast<float>(kBambooSides)) * glm::two_pi<float>();
        const vec3 d0(std::cos(a0), std::sin(a0), 0.0f);
        const vec3 d1(std::cos(a1), std::sin(a1), 0.0f);

        // Diagonal Hasu-guchi bamboo bevel cut: upper lip extends further forward (+Z) than lower lip
        const vec3 tip0 = pipeTip + d0 * kPipeR + vec3(0.0f, 0.0f, 0.018f * std::sin(a0));
        const vec3 tip1 = pipeTip + d1 * kPipeR + vec3(0.0f, 0.0f, 0.018f * std::sin(a1));

        pushQuad(outKakehiConduitMesh,
                 pipeRear + d0 * kPipeR, pipeRear + d1 * kPipeR,
                 pipeMid  + d1 * (kPipeR * 1.15f), pipeMid + d0 * (kPipeR * 1.15f),
                 bambooCulmCol, bambooCulmCol, bambooNodeCol, bambooNodeCol,
                 safeNorm(d0 + d1));
        pushQuad(outKakehiConduitMesh,
                 pipeMid + d0 * kPipeR, pipeMid + d1 * kPipeR,
                 tip1, tip0,
                 bambooNodeCol, bambooNodeCol, bambooCutCol, bambooCutCol,
                 safeNorm(d0 + d1));
    }
}

void applyPerformanceTierAndDensity(
    ProceduralDojoConfig& roomCfg,
    ProceduralRoomDecorationConfig& decoCfg,
    ProceduralPerformanceTier tier,
    float featureDensity,
    ProceduralThemePreset theme) {
    const float clampedDensity = std::isfinite(featureDensity)
        ? std::clamp(featureDensity, 0.0f, 2.0f) : 1.0f;
    const ProceduralThemePreset effectiveTheme =
        theme != ProceduralThemePreset::Auto ? theme : roomCfg.themePreset;
    if (effectiveTheme != ProceduralThemePreset::Auto) {
        // A parsed room already has this preset. Applying it again would
        // overwrite later explicit URI options and duplicate the Hangar label.
        if (effectiveTheme != roomCfg.themePreset) {
            roomCfg.applyThemePreset(effectiveTheme);
        }
        decoCfg.themePreset = effectiveTheme;
    }

    roomCfg.featureDensity = clampedDensity;
    decoCfg.featureDensity = clampedDensity;
    const auto boundedFraction = [](float value) noexcept {
        return std::isfinite(value) ? std::clamp(value, 0.0f, 1.0f) : 1.0f;
    };
    roomCfg.crystalMountDensity = boundedFraction(roomCfg.crystalMountDensity);
    roomCfg.planterMountDensity = boundedFraction(roomCfg.planterMountDensity);
    decoCfg.crystalMountDensity = roomCfg.crystalMountDensity;
    decoCfg.planterMountDensity = roomCfg.planterMountDensity;
    decoCfg.placementSeed = roomCfg.decorationPlacementSeed;

    const ProceduralPerformanceTier effectiveTier =
        (tier != ProceduralPerformanceTier::Auto) ? tier :
        (roomCfg.performanceTier != ProceduralPerformanceTier::Auto) ? roomCfg.performanceTier :
        ProceduralPerformanceTier::Med;

    roomCfg.applyPerformanceTier(effectiveTier);
    if (roomCfg.shadingModeOverride) {
        roomCfg.shadingMode = *roomCfg.shadingModeOverride;
    }
    if (roomCfg.punctualLightsOverride) {
        roomCfg.synthesizePunctualLights = *roomCfg.punctualLightsOverride;
    }
    if (roomCfg.shadingMode == ProceduralShadingMode::LeanBakedUnlit) {
        roomCfg.generateProceduralTextures = false;
    }
    decoCfg.performanceTier = effectiveTier;

    auto scaleCap = [clampedDensity](std::uint32_t baseCap, std::uint32_t hardMax) noexcept -> std::uint32_t {
        if (clampedDensity <= 0.0f) return 0u;
        const float scaled = std::ceil(static_cast<float>(baseCap) * std::max(0.35f, clampedDensity));
        return std::clamp(static_cast<std::uint32_t>(scaled), 1u, hardMax);
    };

    if (effectiveTier == ProceduralPerformanceTier::Low) {
        decoCfg.maxIterativePasses           = 1u;
        decoCfg.generateProceduralTextures   = false;
        decoCfg.textureResolution            = 64u;
        decoCfg.synthesizeBioluminescentLights = false;
        decoCfg.maxBioluminescentLights      = 0u;
        decoCfg.crystalRadialSides           = 4u;
        decoCfg.shardsPerCluster             = 3u;
        decoCfg.fernsPerCluster              = 1u;
        decoCfg.flowersPerCluster            = 1u;
        decoCfg.maxCrystalClusters           = scaleCap(5u, 8u);
        decoCfg.maxBotanyClusters            = scaleCap(4u, 6u);
        decoCfg.maxZenBasinClusters          = scaleCap(3u, 4u);
        decoCfg.enableConduitVines           = false;
        decoCfg.enableGeodeFractures         = false;
        decoCfg.enableToriiLanterns          = false;
        decoCfg.enableZenAlcoveMonoliths     = false;
        decoCfg.enableZenTsukubaiBasins      = false;
        decoCfg.enableSporeTendrils          = false;
        decoCfg.structuralStations           = 2u;
    } else if (effectiveTier == ProceduralPerformanceTier::Med) {
        decoCfg.maxIterativePasses           = 2u;
        decoCfg.generateProceduralTextures   = roomCfg.generateProceduralTextures &&
            (roomCfg.shadingMode == ProceduralShadingMode::LitPbr);
        decoCfg.textureResolution            = 128u;
        decoCfg.synthesizeBioluminescentLights = true;
        decoCfg.maxBioluminescentLights      = 2u;
        decoCfg.crystalRadialSides           = 6u;
        decoCfg.shardsPerCluster             = 5u;
        decoCfg.fernsPerCluster              = 2u;
        decoCfg.flowersPerCluster            = 3u;
        decoCfg.maxCrystalClusters           = scaleCap(8u, 14u);
        decoCfg.maxBotanyClusters            = scaleCap(6u, 10u);
        decoCfg.maxZenBasinClusters          = scaleCap(4u, 8u);
        decoCfg.maxZenTsukubaiBasins         = scaleCap(2u, 4u);
        decoCfg.maxConduitVineSpans          = scaleCap(4u, 8u);
        decoCfg.maxGeodeFractures            = scaleCap(3u, 6u);
        decoCfg.maxToriiLanterns             = scaleCap(4u, 8u);
        decoCfg.enableConduitVines           = true;
        decoCfg.enableGeodeFractures         = true;
        decoCfg.enableToriiLanterns          = true;
        decoCfg.enableZenAlcoveMonoliths     = true;
        decoCfg.enableZenTsukubaiBasins      = true;
        decoCfg.enableSporeTendrils          = (clampedDensity >= 1.35f);
        decoCfg.maxSporeTendrilClusters      = scaleCap(4u, 6u);
        decoCfg.structuralStations           = 4u;
    } else {
        decoCfg.maxIterativePasses           = 3u;
        decoCfg.generateProceduralTextures   = roomCfg.generateProceduralTextures &&
            (roomCfg.shadingMode == ProceduralShadingMode::LitPbr);
        decoCfg.textureResolution            = 256u;
        decoCfg.synthesizeBioluminescentLights = true;
        decoCfg.maxBioluminescentLights      = 4u;
        decoCfg.crystalRadialSides           = 8u;
        decoCfg.shardsPerCluster             = 6u;
        decoCfg.fernsPerCluster              = 3u;
        decoCfg.flowersPerCluster            = 4u;
        decoCfg.maxCrystalClusters           = scaleCap(12u, 20u);
        decoCfg.maxBotanyClusters            = scaleCap(8u, 14u);
        decoCfg.maxZenBasinClusters          = scaleCap(6u, 10u);
        decoCfg.maxZenTsukubaiBasins         = scaleCap(4u, 6u);
        decoCfg.maxConduitVineSpans          = scaleCap(8u, 12u);
        decoCfg.maxGeodeFractures            = scaleCap(6u, 8u);
        decoCfg.maxToriiLanterns             = scaleCap(6u, 10u);
        decoCfg.maxSporeTendrilClusters      = scaleCap(8u, 12u);
        decoCfg.enableConduitVines           = true;
        decoCfg.enableGeodeFractures         = true;
        decoCfg.enableToriiLanterns          = true;
        decoCfg.enableZenAlcoveMonoliths     = true;
        decoCfg.enableZenTsukubaiBasins      = true;
        decoCfg.enableSporeTendrils          = true;
        decoCfg.structuralStations           = 6u;
    }
    if (roomCfg.punctualLightsOverride && !*roomCfg.punctualLightsOverride) {
        decoCfg.synthesizeBioluminescentLights = false;
    }
    if (roomCfg.decorationLightBudget) {
        // Resolve from the fresh tier cap each time; retaining intent separately
        // prevents later tier resolution from losing a requested zero or limit.
        decoCfg.maxBioluminescentLights = std::min(
            decoCfg.maxBioluminescentLights, *roomCfg.decorationLightBudget);
    }
    if (roomCfg.decorationPassBudget) {
        // Keep author intent separate from the resolved tier so a later
        // reconstruction can change tiers without losing zero or the ceiling.
        decoCfg.maxIterativePasses = std::min(
            decoCfg.maxIterativePasses, *roomCfg.decorationPassBudget);
    }
}

ProceduralRoomMountDiscoveryResult discoverRoomDecorationMounts(
    const mgfx::scene::Scene& roomScene,
    const mgfx::math::mat4& roomFromScene,
    const DojoRoomEnvelope& envelope,
    const style::SourceAnchorSet* explicitAnchors,
    const ProceduralRoomDecorationConfig& config) {
    ProceduralRoomMountDiscoveryResult out;
    const mat3 directionMat(roomFromScene);
    const mat3 normalMat = glm::transpose(glm::inverse(directionMat));

    auto tryAddMount = [&](std::vector<ProceduralDecorationMount>& target,
                           ProceduralDecorationMount candidate,
                           std::size_t maxCount,
                           float minSpacing) {
        if (target.size() >= maxCount) return;
        // NaN comparisons can bypass keepouts and poison later spacing checks.
        // This shared gate also catches overflow after homogeneous division and
        // invalid derived/probed/fallback positions before they become mounts.
        if (!std::isfinite(candidate.position.x) ||
            !std::isfinite(candidate.position.y) ||
            !std::isfinite(candidate.position.z)) return;
        if (isPositionInDecorationKeepout(candidate.position, envelope, config)) {
            ++out.keepoutRejectedMounts;
            return;
        }
        candidate.densityRank01 = ProceduralDojoRng::anchorActivationRank01(
            config.seed, candidate.stableId);
        if (!ProceduralDojoRng::isAnchorActiveForDensity(
                config.seed, candidate.stableId, config.featureDensity, 1.0f)) {
            ++out.densityFilteredMounts;
            return;
        }
        for (const auto& existing : target) {
            if (safeLen(existing.position - candidate.position) < minSpacing) {
                return;
            }
        }
        target.push_back(candidate);
    };

    // 1. Ingest explicit semantic anchors (`alcove.specimen`, `zen.basin`, `crystal.mount`, and `botany.mount`)
    if (explicitAnchors) {
        for (const auto& anchor : explicitAnchors->anchors) {
            const vec4 worldP = roomFromScene * vec4(anchor.position, 1.0f);
            if (!std::isfinite(worldP.w) || std::abs(worldP.w) < 1e-6f) continue;

            ProceduralDecorationMount m{};
            m.stableId = anchor.stableId;
            m.position = vec3(worldP) / worldP.w;
            m.normal   = safeNorm(normalMat * anchor.up, vec3(0.0f, 1.0f, 0.0f));
            // Tangents follow the linear placement; only surface normals use
            // its inverse transpose. They differ under nonuniform scaling.
            m.tangent  = safeNorm(directionMat * anchor.forward, vec3(0.0f, 0.0f, -1.0f));
            m.fromExplicitAnchor = true;

            if (anchor.semantic == "alcove.specimen") {
                m.isSpecimenAlcove = true;
                tryAddMount(out.alcoveSpecimenMounts, m, 8u, 1.80f);
            } else if (anchor.semantic == "zen.basin") {
                m.isZenBasin = true;
                tryAddMount(out.zenBasinMounts, m, config.maxZenBasinClusters, 1.80f);
            } else if (anchor.semantic == "crystal.mount") {
                tryAddMount(out.crystalMounts, m, config.maxCrystalClusters, 1.35f);
            } else if (anchor.semantic == "botany.mount") {
                tryAddMount(out.botanyMounts, m, config.maxBotanyClusters, 1.60f);
            } else if (anchor.semantic == "conduit.vine") {
                m.isConduitVine = true;
                tryAddMount(out.conduitVineMounts, m, config.maxConduitVineSpans, 1.80f);
            } else if (anchor.semantic == "geode.fracture") {
                m.isGeodeFracture = true;
                tryAddMount(out.geodeFractureMounts, m, config.maxGeodeFractures, 1.80f);
            } else if (anchor.semantic == "torii.lantern") {
                m.isToriiLantern = true;
                tryAddMount(out.toriiLanternMounts, m, config.maxToriiLanterns, 1.60f);
            }
        }
    }

    // 1.5. Derive recessed alcove backplate `geodeFractureMounts` from `alcoveSpecimenMounts`
    //      if explicit `geode.fracture` anchors were not authored separately.
    if (out.geodeFractureMounts.size() < config.maxGeodeFractures &&
        !out.alcoveSpecimenMounts.empty()) {
        std::uint32_t derivedGeodeId = 480u;
        for (const auto& alcove : out.alcoveSpecimenMounts) {
            if (out.geodeFractureMounts.size() >= config.maxGeodeFractures) break;
            const vec3 inwardWallNormal = safeNorm(
                vec3(-alcove.position.x, 0.0f, 0.0f), vec3(1.0f, 0.0f, 0.0f));
            ProceduralDecorationMount gm{};
            gm.stableId        = derivedGeodeId++;
            gm.position        = alcove.position - inwardWallNormal * 0.22f + vec3(0.0f, 1.35f, 0.0f);
            gm.normal          = inwardWallNormal;
            gm.tangent         = vec3(0.0f, -1.0f, 0.0f);
            gm.fromExplicitAnchor = alcove.fromExplicitAnchor;
            gm.isGeodeFracture = true;
            tryAddMount(out.geodeFractureMounts, gm, config.maxGeodeFractures, 1.80f);
        }
    }

    // 2. Run `style::probeRoomSurfaces` BVH raycasting to discover additional
    //    surface mounts on arbitrary/imported room geometries (`room01-complete.glb`, etc.)
    if (!roomScene.objects.empty() &&
        (out.crystalMounts.size() < config.maxCrystalClusters ||
         out.botanyMounts.size() < config.maxBotanyClusters ||
         out.conduitVineMounts.size() < config.maxConduitVineSpans ||
         out.geodeFractureMounts.size() < config.maxGeodeFractures)) {
        style::RoomSurfaceProbeConfig probeCfg;
        probeCfg.origin = vec3(0.0f, envelope.floorY + 1.6f, envelope.forwardZ);
        probeCfg.roomFromScene = roomFromScene;
        probeCfg.rayCount = 1024u;
        probeCfg.minDistance = 0.5f;
        probeCfg.maxDistance = 45.0f;

        const style::RoomSurfaceProbeResult probe = style::probeRoomSurfaces(roomScene, probeCfg);
        if (probe.applied) {
            out.probedSurfaceHits = probe.hits.size();
            std::uint32_t nextProbeId = 500u;

            for (const auto& hit : probe.hits) {
                // Wall hits at mid/upper height -> candidate crystal, conduit vine, and geode mounts
                if (hit.kind == style::RoomSurfaceKind::Wall) {
                    if (hit.position.y >= envelope.floorY + 0.45f &&
                        hit.position.y <= envelope.ceilingY - 0.45f &&
                        std::abs(hit.position.x) >= config.combatKeepoutHalfX + 0.6f) {
                        if (out.crystalMounts.size() < config.maxCrystalClusters) {
                            ProceduralDecorationMount m{};
                            m.stableId = nextProbeId++;
                            m.position = hit.position;
                            m.normal   = safeNorm(vec3(0.0f, 1.0f, 0.0f) + hit.inwardNormal * 0.35f);
                            m.tangent  = vec3(0.0f, 0.0f, -1.0f);
                            m.fromSurfaceProbe = true;
                            tryAddMount(out.crystalMounts, m, config.maxCrystalClusters, 2.20f);
                        }
                        if (out.conduitVineMounts.size() < config.maxConduitVineSpans &&
                            hit.position.y >= envelope.floorY + 1.50f &&
                            hit.position.y <= envelope.floorY + 2.65f) {
                            const float sideSign = (hit.position.x < 0.0f) ? -1.0f : 1.0f;
                            ProceduralDecorationMount vm{};
                            vm.stableId = nextProbeId++;
                            vm.position = hit.position + hit.inwardNormal * 0.06f;
                            vm.normal   = vec3(0.0f, 1.0f, 0.0f);
                            vm.tangent  = vec3(0.0f, 0.0f, -sideSign);
                            vm.fromSurfaceProbe = true;
                            vm.isConduitVine = true;
                            tryAddMount(out.conduitVineMounts, vm, config.maxConduitVineSpans, 2.20f);
                        }
                        if (out.geodeFractureMounts.size() < config.maxGeodeFractures &&
                            hit.position.y >= envelope.floorY + 1.15f &&
                            hit.position.y <= envelope.ceilingY - 1.15f) {
                            ProceduralDecorationMount gm{};
                            gm.stableId = nextProbeId++;
                            gm.position = hit.position;
                            gm.normal   = safeNorm(vec3(hit.inwardNormal.x, 0.0f, hit.inwardNormal.z),
                                                   vec3(hit.position.x < 0.0f ? 1.0f : -1.0f, 0.0f, 0.0f));
                            gm.tangent  = vec3(0.0f, -1.0f, 0.0f);
                            gm.fromSurfaceProbe = true;
                            gm.isGeodeFracture = true;
                            tryAddMount(out.geodeFractureMounts, gm, config.maxGeodeFractures, 2.60f);
                        }
                    }
                }
                // Peripheral Floor hits -> candidate botanical planter mounts
                if (hit.kind == style::RoomSurfaceKind::Floor &&
                    out.botanyMounts.size() < config.maxBotanyClusters) {
                    if (std::abs(hit.position.y - envelope.floorY) < 0.45f &&
                        std::abs(hit.position.x) >= config.combatKeepoutHalfX + 0.55f &&
                        std::abs(hit.position.x) <= envelope.halfX - 0.55f) {
                        ProceduralDecorationMount m{};
                        m.stableId = nextProbeId++;
                        m.position = vec3(hit.position.x, envelope.floorY, hit.position.z);
                        m.normal   = vec3(0.0f, 1.0f, 0.0f);
                        m.tangent  = safeNorm(vec3(-hit.position.x, 0.0f, 0.0f));
                        m.fromSurfaceProbe = true;
                        tryAddMount(out.botanyMounts, m, config.maxBotanyClusters, 2.40f);
                    }
                }
            }
        }
    }

    // 3. Deterministic peripheral envelope fallback mounts if still below target count
    //    (e.g. when extending a room whose floor is supplied separately by `m_hexFloor`)
    {
        const float sideX = std::max(config.combatKeepoutHalfX + 0.85f, envelope.halfX - 0.85f);
        const float minZ  = envelope.forwardZ - envelope.halfZ + 1.4f;
        const float maxZ  = envelope.forwardZ + envelope.halfZ - 1.4f;

        std::uint32_t fallbackCrystalId = 701u;
        const std::array<float, 5> zFracs{{0.12f, 0.32f, 0.50f, 0.68f, 0.88f}};
        for (float f : zFracs) {
            if (out.crystalMounts.size() >= config.maxCrystalClusters) break;
            const float z = minZ + f * (maxZ - minZ);
            for (const float side : {-1.0f, 1.0f}) {
                ProceduralDecorationMount m{};
                m.stableId = fallbackCrystalId++;
                m.position = vec3(side * sideX, envelope.floorY + 0.45f, z);
                m.normal   = vec3(0.0f, 1.0f, 0.0f);
                m.tangent  = vec3(0.0f, 0.0f, -1.0f);
                tryAddMount(out.crystalMounts, m, config.maxCrystalClusters, 1.80f);
            }
        }

        std::uint32_t fallbackBotanyId = 801u;
        const float botanyX = std::max(config.combatKeepoutHalfX + 0.75f, envelope.halfX - 1.15f);
        const std::array<float, 4> botanyFracs{{0.18f, 0.40f, 0.62f, 0.84f}};
        for (float f : botanyFracs) {
            if (out.botanyMounts.size() >= config.maxBotanyClusters) break;
            const float z = minZ + f * (maxZ - minZ);
            for (const float side : {-1.0f, 1.0f}) {
                ProceduralDecorationMount m{};
                m.stableId = fallbackBotanyId++;
                m.position = vec3(side * botanyX, envelope.floorY, z);
                m.normal   = vec3(0.0f, 1.0f, 0.0f);
                m.tangent  = vec3(-side, 0.0f, 0.0f);
                tryAddMount(out.botanyMounts, m, config.maxBotanyClusters, 2.10f);
            }
        }

        std::uint32_t fallbackVineId = 851u;
        const std::array<float, 3> vineFracs{{0.22f, 0.50f, 0.78f}};
        for (float f : vineFracs) {
            if (out.conduitVineMounts.size() >= config.maxConduitVineSpans) break;
            const float z = minZ + f * (maxZ - minZ);
            for (const float side : {-1.0f, 1.0f}) {
                ProceduralDecorationMount vm{};
                vm.stableId = fallbackVineId++;
                vm.position = vec3(side * sideX, envelope.floorY + 2.02f, z);
                vm.normal   = vec3(0.0f, 1.0f, 0.0f);
                vm.tangent  = vec3(0.0f, 0.0f, -side);
                vm.isConduitVine = true;
                tryAddMount(out.conduitVineMounts, vm, config.maxConduitVineSpans, 2.00f);
            }
        }

        std::uint32_t fallbackGeodeId = 881u;
        const std::array<float, 2> geodeFracs{{0.35f, 0.65f}};
        for (float f : geodeFracs) {
            if (out.geodeFractureMounts.size() >= config.maxGeodeFractures) break;
            const float z = minZ + f * (maxZ - minZ);
            for (const float side : {-1.0f, 1.0f}) {
                ProceduralDecorationMount gm{};
                gm.stableId = fallbackGeodeId++;
                gm.position = vec3(side * sideX, envelope.floorY + 1.65f, z);
                gm.normal   = vec3(-side, 0.0f, 0.0f);
                gm.tangent  = vec3(0.0f, -1.0f, 0.0f);
                gm.isGeodeFracture = true;
                tryAddMount(out.geodeFractureMounts, gm, config.maxGeodeFractures, 2.20f);
            }
        }
    }

    // Thin after discovery: changing one family's density must not perturb
    // shared probe-ID allocation, fallback placement or other family admission.
    const auto thinPrimaryMounts = [&](std::vector<ProceduralDecorationMount>& mounts,
                                       float requested, std::string_view domain) {
        const float fraction = std::isfinite(requested) ? std::clamp(requested, 0.0f, 1.0f) : 1.0f;
        if (fraction == 1.0f) return; // Preserve the original default path exactly.
        const auto familySeed = ProceduralDojoRng::combineSeed(config.seed, domain);
        const auto before = mounts.size();
        std::erase_if(mounts, [&](const auto& mount) {
            return !ProceduralDojoRng::isAnchorActiveForDensity(
                familySeed, mount.stableId, fraction, 1.0f);
        });
        out.densityFilteredMounts += before - mounts.size();
    };
    thinPrimaryMounts(out.crystalMounts, config.crystalMountDensity, "density.primary-crystals");
    thinPrimaryMounts(out.botanyMounts, config.planterMountDensity, "density.primary-planters");
    return out;
}

ProceduralRoomDecorationBuildResult buildProceduralRoomDecorations(
    const mgfx::scene::Scene& roomScene,
    const mgfx::math::mat4& roomFromScene,
    const DojoRoomEnvelope& envelope,
    const style::SourceAnchorSet* explicitAnchors,
    const ProceduralRoomDecorationConfig& config) {
    using namespace mgfx;

    ProceduralRoomDecorationBuildResult result;
    if (config.maxIterativePasses == 0u) {
        // No discovery, geometry, textures or dependent light synthesis for an
        // explicitly absent layer. Existing publication skips the empty scene.
        result.scene.sourceFormat = "PROCEDURAL";
        return result;
    }
    result.mounts = discoverRoomDecorationMounts(
        roomScene, roomFromScene, envelope, explicitAnchors, config);
    const std::uint32_t kPasses = std::clamp(config.maxIterativePasses, 1u, 3u);
    result.stats.activeIterativePasses = kPasses;
    result.stats.probedSurfaceHits     = result.mounts.probedSurfaceHits;
    result.stats.keepoutRejectedMounts = result.mounts.keepoutRejectedMounts;
    result.stats.densityFilteredMounts = result.mounts.densityFilteredMounts;

    scene::Scene& scene = result.scene;
    ProceduralDojoRng masterRng(config.seed);
    // Instance variation has its own optional seed. Discovery, material choices,
    // prototype RNG consumption and texture seeds continue to use config.seed.
    const std::uint64_t placementSeed = config.placementSeed.value_or(config.seed);

    // Retain indices, not references into the growing material table. Texture
    // demand is resolved after nonempty instanced objects have been emitted.
    scene::MaterialIndex crystalMaterial = -1;
    scene::MaterialIndex foliageMaterial = -1;
    // A numeric index survives later object-vector growth. Consume it before
    // the final material sort; the registered core owns light count/placement.
    std::optional<std::size_t> lanternCoreObjectIndex;
    // Ordinary roots emit in discovery-prefix order. These private counts are
    // confirmed by successful registration before light selection consumes them.
    std::size_t emittedCrystalMountCount = 0;
    std::size_t emittedBotanyMountCount = 0;
    std::size_t emittedAlcoveCrystalCount = 0;
    std::size_t emittedAlcoveFlowerCount = 0;

    scene::MaterialIndex sharedWarmBronzeMat = -1;
    auto getOrCreateWarmBronzeMaterial = [&]() -> scene::MaterialIndex {
        if (sharedWarmBronzeMat >= 0) return sharedWarmBronzeMat;
        sharedWarmBronzeMat = static_cast<scene::MaterialIndex>(scene.materials.size());
        scene.materials.emplace_back();
        auto& m = scene.materials.back();
        m.name            = "procedural-ornament-bronze-bracket";
        m.baseColorFactor = vec4(0.70f, 0.54f, 0.33f, 1.0f);
        m.metallicFactor  = 0.80f;
        m.roughnessFactor = 0.35f;
        m.sourceFormat    = "PROCEDURAL";
        return sharedWarmBronzeMat;
    };

    auto registerInstancedObject = [&](scene::MeshData&& meshData,
                                       scene::MaterialIndex matIdx,
                                       std::string_view objName,
                                       std::string_view surfaceTag,
                                       std::vector<mat4>&& transforms,
                                       std::vector<vec4>&& tints = {},
                                       bool castShadows = true) -> std::size_t {
        if (meshData.vertices.empty() || meshData.indices.empty() || transforms.empty()) return 0;
        ProceduralMeshBuilder::finalizeMeshChunks(meshData);
        const std::size_t trisPerInst = meshData.indices.size() / 3u;
        const std::size_t instCount   = transforms.size();
        const std::size_t submittedTris = trisPerInst * instCount;
        result.stats.totalVertices += meshData.vertices.size();
        result.stats.totalSubmittedTriangles += submittedTris;

        const bool isUnlitMat =
            (matIdx >= 0 && static_cast<std::size_t>(matIdx) < scene.materials.size() &&
             scene.materials[static_cast<std::size_t>(matIdx)].unlit);
        const bool effectiveCastShadows = castShadows && !isUnlitMat;
        if (effectiveCastShadows) {
            result.stats.shadowCasterTriangles += submittedTris;
        }

        const scene::MeshIndex meshIdx = static_cast<scene::MeshIndex>(scene.meshes.size());
        scene.meshes.push_back(std::move(meshData));

        scene::SceneObject obj{};
        obj.name = std::string(objName);
        obj.mesh = meshIdx;
        obj.material = matIdx;
        obj.transform = mat4(1.0f);
        obj.castShadows = effectiveCastShadows;
        obj.instanceTransforms = std::move(transforms);
        obj.instanceTints = std::move(tints);
        obj.metadata.emplace("mdojo:surface", std::string(surfaceTag));
        scene.objects.push_back(std::move(obj));
        return instCount;
    };

    // ── 1. Faceted Crystal Shard Clusters, Alcove Monoliths & Spore Tendrils ─
    vec3 activeCrystalEmissive(0.10f, 0.52f, 0.78f);
    // Geodes have independent admitted mounts. Primary crystal thinning must
    // not suppress their cavity/druzy work or alter the shared material stream.
    if (config.enableCrystals &&
        (!result.mounts.crystalMounts.empty() || !result.mounts.alcoveSpecimenMounts.empty() ||
         (config.enableGeodeFractures && !result.mounts.geodeFractureMounts.empty()))) {
        ProceduralDojoRng crystalRng(masterRng.subSeed("decor.crystals"));

        // Seeded spectral crystal palette
        const int paletteIdx = crystalRng.nextInt(0, 3);
        vec4 crystalBase(0.20f, 0.78f, 0.96f, 1.0f);
        vec3 crystalEmissive(0.10f, 0.52f, 0.78f);
        if (paletteIdx == 1) {
            crystalBase     = vec4(0.76f, 0.28f, 0.96f, 1.0f);
            crystalEmissive = vec3(0.48f, 0.12f, 0.74f);
        } else if (paletteIdx == 2) {
            crystalBase     = vec4(0.96f, 0.68f, 0.18f, 1.0f);
            crystalEmissive = vec3(0.72f, 0.42f, 0.06f);
        } else if (paletteIdx == 3) {
            crystalBase     = vec4(0.18f, 0.92f, 0.56f, 1.0f);
            crystalEmissive = vec3(0.08f, 0.64f, 0.34f);
        }
        activeCrystalEmissive = crystalEmissive;

        // A pass-one geode consumes only basalt. Keep crystal material demand
        // tied to admitted primary/hero shards or the pass-two geode lining;
        // native adoption otherwise allocates an unreferenced material slot.
        const bool needsCrystalMaterial =
            std::min<std::size_t>(config.maxCrystalClusters, result.mounts.crystalMounts.size()) > 0 ||
            !result.mounts.alcoveSpecimenMounts.empty() ||
            (kPasses >= 2u && config.enableGeodeFractures &&
             std::min<std::size_t>(config.maxGeodeFractures, result.mounts.geodeFractureMounts.size()) > 0);
        scene::MaterialIndex matCrystal = scene::kInvalidIndex;
        if (needsCrystalMaterial) {
            matCrystal = static_cast<scene::MaterialIndex>(scene.materials.size());
            crystalMaterial = matCrystal;
            scene.materials.emplace_back();
            auto& mCrys = scene.materials.back();
            mCrys.name = "procedural-decoration-crystal";
            mCrys.baseColorFactor = crystalBase;
            mCrys.metallicFactor  = 0.08f;
            mCrys.roughnessFactor = 0.16f;
            mCrys.emissiveFactor  = crystalEmissive;
            mCrys.emissiveStrength = 1.0f;
            mCrys.iridescenceFactor = 0.68f;
            mCrys.iridescenceIor = 1.38f;
            mCrys.iridescenceThicknessMin = 120.0f;
            mCrys.iridescenceThicknessMax = 380.0f;
            mCrys.sourceFormat = "PROCEDURAL";
        }

        // Reserve this seed even when no shards survive admission: monolith
        // and geode prototypes consume the subsequent stream positions.
        const std::uint64_t shardSeed = crystalRng.nextU64();
        std::vector<mat4> shardTransforms;
        std::vector<vec4> shardTints;

        const std::size_t clusterCount = std::min<std::size_t>(
            config.maxCrystalClusters, result.mounts.crystalMounts.size());
        result.stats.crystalClusterCount = clusterCount + result.mounts.alcoveSpecimenMounts.size();

        std::uint32_t nextPass3Id = 2001u;
        for (std::size_t c = 0; c < clusterCount; ++c) {
            const auto& mount = result.mounts.crystalMounts[c];
            const mat4 basis = makeMountBasisTransform(mount.position, mount.normal, mount.tangent);
            const std::uint32_t shards = std::max(1u, config.shardsPerCluster);

            for (std::uint32_t s = 0; s < shards; ++s) {
                ProceduralDojoRng sRng(ProceduralDojoRng::mix64(
                    placementSeed ^ (static_cast<std::uint64_t>(mount.stableId) << 16u) ^ s));
                const float angle = (static_cast<float>(s) / static_cast<float>(shards)) * glm::two_pi<float>()
                                  + sRng.nextFloat(-0.25f, 0.25f);
                const float radialDist = (s == 0u) ? 0.0f : sRng.nextFloat(0.06f, 0.18f);
                const float tiltAngle  = (s == 0u) ? sRng.nextFloat(0.02f, 0.12f) : sRng.nextFloat(0.18f, 0.52f);
                const float radiusScale = (s == 0u) ? sRng.nextFloat(0.11f, 0.16f) : sRng.nextFloat(0.06f, 0.11f);
                const float heightScale = (s == 0u) ? sRng.nextFloat(0.55f, 0.85f) : sRng.nextFloat(0.28f, 0.58f);

                const vec3 localOffset(std::cos(angle) * radialDist, 0.0f, std::sin(angle) * radialDist);
                const vec3 tiltAxis(-std::sin(angle), 0.0f, std::cos(angle));

                mat4 localM = glm::translate(mat4(1.0f), localOffset);
                localM = glm::rotate(localM, tiltAngle, tiltAxis);
                localM = glm::rotate(localM, sRng.nextFloat(0.0f, glm::two_pi<float>()), vec3(0.0f, 1.0f, 0.0f));
                localM = glm::scale(localM, vec3(radiusScale, heightScale, radiusScale));

                const mat4 worldShardM = basis * localM;
                shardTransforms.push_back(worldShardM);
                const vec3 tintRgb = sRng.jitterColor(vec3(1.0f, 1.0f, 1.0f), 0.12f);
                shardTints.emplace_back(tintRgb, 1.0f);

                // Pass 1 -> Pass 3 Operator Emission: overhead/hanging primary shards emit
                // tertiary child anchors at their apex for hanging bioluminescent spore tendrils.
                if (s == 0u && kPasses >= 3u && mount.normal.y < -0.15f &&
                    result.mounts.pass3MicroMounts.size() < config.maxSporeTendrilClusters) {
                    const vec3 apexWorld = vec3(worldShardM * vec4(0.0f, 1.0f, 0.0f, 1.0f));
                    ProceduralDecorationMount childSpore{};
                    childSpore.stableId = nextPass3Id++;
                    childSpore.position = apexWorld;
                    childSpore.normal   = vec3(0.0f, -1.0f, 0.0f);
                    childSpore.tangent  = mount.tangent;
                    childSpore.passTier = 3u;
                    result.mounts.pass3MicroMounts.push_back(childSpore);
                }
            }
            ++emittedCrystalMountCount;
        }

        // Hero Alcove Specimen Monolith (even alcoves) or Tsukubai Centerpiece (odd alcoves) + Corona Shards
        std::vector<mat4> monolithTransforms;
        for (std::size_t aIdx = 0; aIdx < result.mounts.alcoveSpecimenMounts.size(); ++aIdx) {
            const std::size_t firstShard = shardTransforms.size();
            const auto& alcoveMount = result.mounts.alcoveSpecimenMounts[aIdx];
            const bool useTsukubaiCenterpiece =
                (kPasses >= 2u) && config.enableZenTsukubaiBasins &&
                ((aIdx % 2u == 1u) || !config.enableZenAlcoveMonoliths) &&
                (aIdx / 2u < config.maxZenTsukubaiBasins);
            const mat4 basis = makeMountBasisTransform(
                alcoveMount.position + vec3(0.0f, 0.18f, 0.0f), alcoveMount.normal, alcoveMount.tangent);
            const std::uint32_t heroShards = std::max(5u, config.shardsPerCluster + 2u);
            for (std::uint32_t s = 0; s < heroShards; ++s) {
                if (s == 0u && useTsukubaiCenterpiece) {
                    // Central slot reserved for the Procedural Tsukubai & Kakehi bamboo spillway in Section 2
                    continue;
                }
                if (s == 0u && kPasses >= 2u && config.enableZenAlcoveMonoliths) {
                    // Pass 2: Replace central hero shard with a levitating Zen alcove monolith!
                    ProceduralDojoRng mRng(ProceduralDojoRng::mix64(
                        placementSeed ^ (static_cast<std::uint64_t>(alcoveMount.stableId) << 21u)));
                    mat4 monoM = glm::translate(basis, vec3(0.0f, 0.42f, 0.0f));
                    monoM = glm::rotate(monoM, mRng.nextFloat(0.0f, glm::two_pi<float>()), vec3(0.0f, 1.0f, 0.0f));
                    monoM = glm::scale(monoM, vec3(1.15f, 1.05f, 1.15f));
                    monolithTransforms.push_back(monoM);
                    continue;
                }
                ProceduralDojoRng sRng(ProceduralDojoRng::mix64(
                    placementSeed ^ (static_cast<std::uint64_t>(alcoveMount.stableId) << 20u) ^ s));
                const float angle = (static_cast<float>(s) / static_cast<float>(heroShards)) * glm::two_pi<float>()
                                  + sRng.nextFloat(-0.18f, 0.18f);
                const float radialDist  = (s == 0u) ? 0.0f : (useTsukubaiCenterpiece ? sRng.nextFloat(0.28f, 0.36f) : sRng.nextFloat(0.08f, 0.18f));
                const float tiltAngle   = (s == 0u) ? sRng.nextFloat(0.01f, 0.06f) : sRng.nextFloat(0.24f, 0.58f);
                const float radiusScale = (s == 0u) ? sRng.nextFloat(0.15f, 0.21f) : sRng.nextFloat(0.07f, 0.12f);
                const float heightScale = (s == 0u) ? sRng.nextFloat(0.92f, 1.25f) : sRng.nextFloat(0.38f, 0.72f);

                const vec3 localOffset(std::cos(angle) * radialDist, 0.0f, std::sin(angle) * radialDist);
                const vec3 tiltAxis(-std::sin(angle), 0.0f, std::cos(angle));

                mat4 localM = glm::translate(mat4(1.0f), localOffset);
                localM = glm::rotate(localM, tiltAngle, tiltAxis);
                localM = glm::rotate(localM, sRng.nextFloat(0.0f, glm::two_pi<float>()), vec3(0.0f, 1.0f, 0.0f));
                localM = glm::scale(localM, vec3(radiusScale, heightScale, radiusScale));

                shardTransforms.push_back(basis * localM);
                const vec3 tintRgb = sRng.jitterColor(vec3(1.05f, 1.05f, 1.08f), 0.10f);
                shardTints.emplace_back(tintRgb, 1.0f);
            }
            if (shardTransforms.size() > firstShard) ++emittedAlcoveCrystalCount;
        }

        result.stats.crystalShardInstances = shardTransforms.size();
        if (!shardTransforms.empty()) {
            if (registerInstancedObject(
                buildIndoorCrystalShardMesh(
                    shardSeed, std::clamp(config.crystalRadialSides, 4u, 12u)), matCrystal,
                "procedural-decorations/crystal-clusters", "crystal.decorative",
                std::move(shardTransforms), std::move(shardTints)) == 0) {
                emittedCrystalMountCount = 0;
                emittedAlcoveCrystalCount = 0;
            }
        }

        if (!monolithTransforms.empty()) {
            result.stats.zenMonolithInstances = monolithTransforms.size();
            registerInstancedObject(
                buildZenAlcoveMonolithMesh(crystalRng.nextU64()), matCrystal,
                "procedural-decorations/zen-alcove-monoliths", "zen.monolith",
                std::move(monolithTransforms));
        }

        // 1.5. Crystalline Geode Wall Fractures in `SpecimenAlcoveBay` backplates & probed walls
        // Pass 1 places the basalt fracture cavity; Pass 2 ($k >= 2$) populates the inward druzy crystal lining!
        if (config.enableGeodeFractures && !result.mounts.geodeFractureMounts.empty()) {
            const scene::MaterialIndex matGeodeCavity =
                static_cast<scene::MaterialIndex>(scene.materials.size());
            scene.materials.emplace_back();
            {
                auto& m = scene.materials.back();
                m.name = "procedural-geode-fracture-cavity";
                m.baseColorFactor = vec4(0.68f, 0.72f, 0.78f, 1.0f);
                m.metallicFactor  = 0.14f;
                m.roughnessFactor = 0.82f;
                m.sourceFormat    = "PROCEDURAL";
            }

            scene::MeshData geodeCavityMesh;
            scene::MeshData geodeDruzyMesh;
            buildGeodeFractureMeshes(
                crystalRng.nextU64(), geodeCavityMesh,
                kPasses >= 2u ? &geodeDruzyMesh : nullptr);

            const std::size_t geodeCount = std::min<std::size_t>(
                config.maxGeodeFractures, result.mounts.geodeFractureMounts.size());
            std::vector<mat4> geodeCavityTransforms;
            std::vector<mat4> geodeDruzyTransforms;
            std::vector<vec4> geodeDruzyTints;

            for (std::size_t g = 0; g < geodeCount; ++g) {
                const auto& gm = result.mounts.geodeFractureMounts[g];
                ProceduralDojoRng gRng(ProceduralDojoRng::mix64(
                    placementSeed ^ (static_cast<std::uint64_t>(gm.stableId) << 18u) ^ g));
                const mat4 basis = makeMountBasisTransform(gm.position, gm.normal, gm.tangent);
                // Slight oblique tectonic strike rotation around the wall normal (+Y in mount basis)
                const float strikeAngle = gRng.nextFloat(-0.26f, 0.26f);
                const float scaleXZ     = gRng.nextFloat(0.92f, 1.16f);
                mat4 m = glm::rotate(basis, strikeAngle, vec3(0.0f, 1.0f, 0.0f));
                m = glm::scale(m, vec3(scaleXZ, 1.0f, scaleXZ));

                geodeCavityTransforms.push_back(m);
                if (kPasses >= 2u) {
                    geodeDruzyTransforms.push_back(m);
                    const vec3 tintRgb = gRng.jitterColor(vec3(1.02f, 1.04f, 1.08f), 0.10f);
                    geodeDruzyTints.emplace_back(tintRgb, 1.0f);
                }
            }

            result.stats.geodeFractureCavityCount = geodeCavityTransforms.size();
            result.stats.geodeDruzyShardInstances = geodeDruzyTransforms.size() * 15u;
            result.stats.crystalShardInstances   += result.stats.geodeDruzyShardInstances;

            registerInstancedObject(
                std::move(geodeCavityMesh), matGeodeCavity,
                "procedural-decorations/geode-fracture-cavities", "geode.cavity",
                std::move(geodeCavityTransforms), {}, false);

            if (!geodeDruzyTransforms.empty()) {
                registerInstancedObject(
                    std::move(geodeDruzyMesh), matCrystal,
                    "procedural-decorations/geode-druzy-crystals", "crystal.geode.druzy",
                    std::move(geodeDruzyTransforms), std::move(geodeDruzyTints), false);
            }
        }
    }

    // ── 2. Indoor Botanical Plants, Zen Rock Triads & Multi-Pass Epiphytes ──
    if (config.enableBotany &&
        (!result.mounts.botanyMounts.empty() ||
         !result.mounts.zenBasinMounts.empty() ||
         !result.mounts.alcoveSpecimenMounts.empty() ||
         !result.mounts.conduitVineMounts.empty() ||
         !result.mounts.toriiLanternMounts.empty())) {
        const std::uint64_t botanySeed = masterRng.subSeed("decor.botany");
        const std::uint64_t botanyPlacementSeed =
            ProceduralDojoRng(placementSeed).subSeed("decor.botany");
        ProceduralDojoRng botanyRng(botanySeed);

        // Cache indices, never references into the growing material vector.
        // Each concrete consumer requests its material only with real instances;
        // a lantern-only layer therefore retains no unrelated botanical slots.
        scene::MaterialIndex matStone = scene::kInvalidIndex;
        const auto getOrCreateStoneMaterial = [&]() -> scene::MaterialIndex {
            if (matStone >= 0) return matStone;
            scene.materials.emplace_back();
            auto& m = scene.materials.back();
            m.name = "procedural-botany-planter-stone";
            m.baseColorFactor = vec4(0.78f, 0.84f, 0.78f, 1.0f);
            m.metallicFactor  = 0.04f;
            m.roughnessFactor = 0.78f;
            m.sourceFormat    = "PROCEDURAL";
            matStone = static_cast<scene::MaterialIndex>(scene.materials.size() - 1);
            return matStone;
        };

        // Ferns, flower stems and vines share this same texture-demand owner.
        const auto getOrCreateFoliageMaterial = [&]() -> scene::MaterialIndex {
            if (foliageMaterial >= 0) return foliageMaterial;
            scene.materials.emplace_back();
            auto& m = scene.materials.back();
            m.name = "procedural-botany-foliage";
            m.baseColorFactor = vec4(0.85f, 0.95f, 0.82f, 1.0f);
            m.metallicFactor  = 0.02f;
            m.roughnessFactor = 0.48f;
            m.doubleSided     = true;
            m.sourceFormat    = "PROCEDURAL";
            foliageMaterial = static_cast<scene::MaterialIndex>(scene.materials.size() - 1);
            return foliageMaterial;
        };

        // Spore-only content may request this after optional lantern publication.
        scene::MaterialIndex matCorolla = scene::kInvalidIndex;
        const auto getOrCreateCorollaMaterial = [&]() -> scene::MaterialIndex {
            if (matCorolla >= 0) return matCorolla;
            scene.materials.emplace_back();
            auto& m = scene.materials.back();
            m.name = "procedural-botany-glow-flower";
            m.baseColorFactor  = vec4(0.88f, 0.96f, 1.00f, 1.0f);
            m.metallicFactor   = 0.02f;
            m.roughnessFactor  = 0.24f;
            m.emissiveFactor   = vec3(0.45f, 1.35f, 1.65f);
            m.emissiveStrength = 1.0f;
            m.unlit            = true;
            m.doubleSided      = true;
            m.sourceFormat     = "PROCEDURAL";
            matCorolla = static_cast<scene::MaterialIndex>(scene.materials.size() - 1);
            return matCorolla;
        };

        std::vector<mat4> stoneTransforms;
        std::vector<mat4> fernTransforms;
        std::vector<mat4> flowerTransforms;
        std::vector<vec4> flowerTints;
        std::vector<mat4> tsukubaiTransforms;

        const std::size_t clusterCount = std::min<std::size_t>(
            config.maxBotanyClusters, result.mounts.botanyMounts.size());
        result.stats.botanyClusterCount =
            clusterCount + result.mounts.alcoveSpecimenMounts.size() + result.mounts.zenBasinMounts.size();
        result.stats.alcoveSpecimenClusterCount = result.mounts.alcoveSpecimenMounts.size();

        std::uint32_t nextPass2Id = 1201u;

        // Helper to place a Procedural Tsukubai & Kakehi bamboo spillway centerpiece and emit
        // Pass 2 epiphyte child mounts (at the Kakehi post base) + Pass 3 hanging dew/spore mounts
        auto emitTsukubaiAndChildAnchors = [&](const ProceduralDecorationMount& mount, bool isHeroAlcove) {
            const mat4 basis = makeMountBasisTransform(mount.position, mount.normal, mount.tangent);
            const float scale = isHeroAlcove ? 0.95f : 1.08f;
            mat4 m = glm::scale(basis, vec3(scale));
            tsukubaiTransforms.push_back(m);

            // Emit Pass 2 child anchor around the Kakehi bamboo post base (`z = -0.26 * scale`)
            const vec3 postWorldPos = vec3(m * vec4(0.0f, 0.06f, -0.26f, 1.0f));
            ProceduralDecorationMount child{};
            child.stableId         = nextPass2Id++;
            child.position         = postWorldPos;
            child.normal           = mount.normal;
            child.tangent          = mount.tangent;
            child.isSpecimenAlcove = isHeroAlcove;
            child.isZenBasin       = mount.isZenBasin;
            child.passTier         = 2u;
            result.mounts.pass2EpiphyteMounts.push_back(child);

            // Pass 2 -> Pass 3 Operator Emission: hang bioluminescent dew/spore tendrils under Kakehi bamboo spout
            if (kPasses >= 3u && config.enableSporeTendrils &&
                result.mounts.pass3MicroMounts.size() < config.maxSporeTendrilClusters) {
                const vec3 spoutUndersideWorld = vec3(m * vec4(0.0f, 0.53f, -0.09f, 1.0f));
                ProceduralDecorationMount spoutSpore{};
                spoutSpore.stableId = 2650u + static_cast<std::uint32_t>(tsukubaiTransforms.size());
                spoutSpore.position = spoutUndersideWorld;
                spoutSpore.normal   = vec3(0.0f, -1.0f, 0.0f);
                spoutSpore.tangent  = mount.tangent;
                spoutSpore.passTier = 3u;
                result.mounts.pass3MicroMounts.push_back(spoutSpore);
            }
        };

        // Pass 1 ($D^{(1)}$): Place primary nurse boulders & emit Pass 2 child epiphyte anchors on their crowns
        auto emitNurseBoulderAndChildAnchor = [&](const ProceduralDecorationMount& mount, bool isHeroAlcove) {
            const mat4 basis = makeMountBasisTransform(mount.position, mount.normal, mount.tangent);
            ProceduralDojoRng cRng(ProceduralDojoRng::mix64(botanyPlacementSeed ^ mount.stableId));

            const float yaw = cRng.nextFloat(0.0f, glm::two_pi<float>());
            const float sXZ = isHeroAlcove ? cRng.nextFloat(0.62f, 0.78f) : cRng.nextFloat(0.88f, 1.18f);
            const float sY  = isHeroAlcove ? cRng.nextFloat(0.95f, 1.18f) : cRng.nextFloat(0.85f, 1.15f);
            mat4 m = glm::rotate(basis, yaw, vec3(0.0f, 1.0f, 0.0f));
            m = glm::scale(m, vec3(sXZ, sY, sXZ));
            stoneTransforms.push_back(m);

            // Transform the same local crown used by the mesh, including scale and tilt.
            ProceduralDecorationMount child{};
            child.stableId         = nextPass2Id++;
            child.position         = vec3(m * vec4(planterStoneCrown(), 1.0f));
            child.normal           = mount.normal;
            child.tangent          = mount.tangent;
            child.isSpecimenAlcove = isHeroAlcove;
            child.passTier         = 2u;
            result.mounts.pass2EpiphyteMounts.push_back(child);
        };

        for (std::size_t c = 0; c < clusterCount; ++c) {
            emitNurseBoulderAndChildAnchor(result.mounts.botanyMounts[c], false);
        }
        for (std::size_t aIdx = 0; aIdx < result.mounts.alcoveSpecimenMounts.size(); ++aIdx) {
            const auto& alcoveMount = result.mounts.alcoveSpecimenMounts[aIdx];
            const bool useTsukubaiCenterpiece =
                (kPasses >= 2u) && config.enableZenTsukubaiBasins &&
                ((aIdx % 2u == 1u) || !config.enableZenAlcoveMonoliths) &&
                (tsukubaiTransforms.size() < config.maxZenTsukubaiBasins);
            if (useTsukubaiCenterpiece) {
                emitTsukubaiAndChildAnchors(alcoveMount, true);
            } else {
                emitNurseBoulderAndChildAnchor(alcoveMount, true);
            }
        }

        // Pass 1/2: Sanzon-ishi (3-stone Buddhist/Zen triad) & Cyber-Tsukubai basins in Kare-sansui Zen gravel basins
        if ((config.enableZenGardenStones || config.enableZenTsukubaiBasins) &&
            !result.mounts.zenBasinMounts.empty()) {
            const std::size_t zenCount = std::min<std::size_t>(
                config.maxZenBasinClusters, result.mounts.zenBasinMounts.size());
            for (std::size_t z = 0; z < zenCount; ++z) {
                const auto& zm = result.mounts.zenBasinMounts[z];
                const bool placeZenTsukubai =
                    (kPasses >= 2u) && config.enableZenTsukubaiBasins &&
                    (tsukubaiTransforms.size() < config.maxZenTsukubaiBasins) &&
                    ((z % 2u == 1u) || !config.enableZenGardenStones || tsukubaiTransforms.empty());
                if (placeZenTsukubai) {
                    emitTsukubaiAndChildAnchors(zm, false);
                    if (!config.enableZenGardenStones) continue;
                }
                if (!config.enableZenGardenStones) continue;

                // When co-located with a Tsukubai in the same Kare-sansui basin, offset the Sanzon-ishi triad along Z
                const vec3 triadOrigin = placeZenTsukubai ? (zm.position + zm.tangent * 0.62f) : zm.position;
                const mat4 basis = makeMountBasisTransform(triadOrigin, zm.normal, zm.tangent);
                ProceduralDojoRng zRng(ProceduralDojoRng::mix64(botanyPlacementSeed ^ (zm.stableId << 8u)));

                // 1. Central tall Honzon (principal stone)
                {
                    mat4 m0 = glm::rotate(basis, zRng.nextFloat(0.0f, glm::two_pi<float>()), vec3(0.0f, 1.0f, 0.0f));
                    m0 = glm::scale(m0, vec3(0.68f, 1.65f, 0.62f));
                    stoneTransforms.push_back(m0);
                }
                // 2. Left & right Waki-ishi (attendant stones)
                for (const float zOff : {-0.38f, 0.36f}) {
                    const float xOff = zRng.nextFloat(-0.14f, 0.14f);
                    mat4 mSide = glm::translate(basis, vec3(xOff, 0.0f, zOff));
                    mSide = glm::rotate(mSide, zRng.nextFloat(0.0f, glm::two_pi<float>()), vec3(0.0f, 1.0f, 0.0f));
                    mSide = glm::scale(mSide, vec3(0.52f, zRng.nextFloat(0.85f, 1.15f), 0.48f));
                    stoneTransforms.push_back(mSide);
                }
                result.stats.zenStoneTriadInstances += 3u;

                if (!placeZenTsukubai) {
                    // Emit a Pass 2 child anchor at the base of the Honzon stone for bonsai fern & lotus glow-flowers
                    ProceduralDecorationMount zenChild{};
                    zenChild.stableId = nextPass2Id++;
                    zenChild.position = zm.position + zm.normal * 0.08f;
                    zenChild.normal   = zm.normal;
                    zenChild.tangent  = zm.tangent;
                    zenChild.isZenBasin = true;
                    zenChild.passTier = 2u;
                    result.mounts.pass2EpiphyteMounts.push_back(zenChild);
                }
            }
        }

        // Pass 2 ($D^{(2)} \circ D^{(1)}$) (or minimal basal ferns on Pass 1 Low tier):
        // Consume `pass2EpiphyteMounts` to synthesize golden-angle fern rosettes & bioluminescent bell-flowers
        // Ordinary nurse boulders created the first clusterCount children, one
        // per root, before any alcove/basin children. Preserve that parent prefix;
        // unrelated hero flowers must not authorize ordinary botany lights.
        for (std::size_t childIndex = 0; childIndex < result.mounts.pass2EpiphyteMounts.size(); ++childIndex) {
            const auto& childMount = result.mounts.pass2EpiphyteMounts[childIndex];
            const std::size_t firstFlower = flowerTransforms.size();
            const mat4 basis = makeMountBasisTransform(childMount.position, childMount.normal, childMount.tangent);
            ProceduralDojoRng cRng(ProceduralDojoRng::mix64(botanyPlacementSeed ^ childMount.stableId));
            const bool isHero = childMount.isSpecimenAlcove;

            const std::uint32_t ferns = isHero ? std::max(3u, config.fernsPerCluster + 1u) : config.fernsPerCluster;
            for (std::uint32_t f = 0; f < ferns; ++f) {
                const float ang = (static_cast<float>(f) / static_cast<float>(std::max(1u, ferns))) * glm::two_pi<float>()
                                + cRng.nextFloat(-0.35f, 0.35f);
                const float dist = (f == 0u && !isHero) ? 0.04f : cRng.nextFloat(0.10f, 0.20f);
                const float scale = isHero ? cRng.nextFloat(0.85f, 1.18f) : cRng.nextFloat(0.78f, 1.12f);
                mat4 m = glm::translate(basis, vec3(std::cos(ang) * dist, 0.0f, std::sin(ang) * dist));
                m = glm::rotate(m, cRng.nextFloat(0.0f, glm::two_pi<float>()), vec3(0.0f, 1.0f, 0.0f));
                m = glm::scale(m, vec3(scale));
                fernTransforms.push_back(m);
            }

            if (kPasses >= 2u) {
                const std::uint32_t flowers = isHero ? std::max(4u, config.flowersPerCluster + 1u) : config.flowersPerCluster;
                for (std::uint32_t fl = 0; fl < flowers; ++fl) {
                    const float ang = (static_cast<float>(fl) / static_cast<float>(std::max(1u, flowers))) * glm::two_pi<float>()
                                    + cRng.nextFloat(-0.30f, 0.30f);
                    const float dist = isHero ? cRng.nextFloat(0.11f, 0.19f) : cRng.nextFloat(0.05f, 0.16f);
                    const float scale = isHero ? cRng.nextFloat(0.95f, 1.32f) : cRng.nextFloat(0.85f, 1.22f);
                    mat4 m = glm::translate(basis, vec3(std::cos(ang) * dist, 0.02f, std::sin(ang) * dist));
                    m = glm::rotate(m, ang, vec3(0.0f, 1.0f, 0.0f));
                    m = glm::scale(m, vec3(scale));
                    flowerTransforms.push_back(m);

                    const int hue = cRng.nextInt(0, 2);
                    if (hue == 0) {
                        flowerTints.emplace_back(0.65f, 0.96f, 1.00f, 1.0f);
                    } else if (hue == 1) {
                        flowerTints.emplace_back(0.98f, 0.72f, 1.00f, 1.0f);
                    } else {
                        flowerTints.emplace_back(0.75f, 1.00f, 0.82f, 1.0f);
                    }
                }
            }
            if (flowerTransforms.size() > firstFlower) {
                if (childIndex < clusterCount) {
                    ++emittedBotanyMountCount;
                } else if (childIndex - clusterCount < result.mounts.alcoveSpecimenMounts.size()) {
                    // Alcove children follow ordinary roots and precede basins.
                    ++emittedAlcoveFlowerCount;
                }
            }
        }

        result.stats.planterStoneInstances = stoneTransforms.size();
        result.stats.fernRosetteInstances  = fernTransforms.size();
        result.stats.glowFlowerInstances   = flowerTransforms.size();

        if (!stoneTransforms.empty()) {
            registerInstancedObject(
                buildIndoorPlanterStoneMesh(botanySeed), getOrCreateStoneMaterial(),
                "procedural-decorations/planter-stones", "botany.stone",
                std::move(stoneTransforms));
        }

        const bool fernShadows = (config.performanceTier == ProceduralPerformanceTier::High);
        if (!fernTransforms.empty()) {
            registerInstancedObject(
                buildIndoorFernRosetteMesh(botanySeed), getOrCreateFoliageMaterial(),
                "procedural-decorations/fern-rosettes", "botany.fern",
                std::move(fernTransforms), {}, fernShadows);
        }

        if (!flowerTransforms.empty()) {
            scene::MeshData stemMesh;
            scene::MeshData corollaMesh;
            buildIndoorGlowFlowerMeshes(botanySeed, stemMesh, corollaMesh);

            std::vector<mat4> stemTransformsCopy = flowerTransforms;
            registerInstancedObject(
                std::move(stemMesh), getOrCreateFoliageMaterial(),
                "procedural-decorations/flower-stems", "botany.stem",
                std::move(stemTransformsCopy), {}, false);

            if (registerInstancedObject(
                std::move(corollaMesh), getOrCreateCorollaMaterial(),
                "procedural-decorations/flower-corollas", "botany.blossom",
                std::move(flowerTransforms), std::move(flowerTints), false) == 0) {
                emittedBotanyMountCount = 0;
                emittedAlcoveFlowerCount = 0;
            }
        }

        // 2.4. Procedural Tsukubai (Cyber-Stone Water/Plasma Purification Basin) & Kakehi Bamboo Spillway
        if (!tsukubaiTransforms.empty()) {
            const scene::MaterialIndex matPlasmaMirror =
                static_cast<scene::MaterialIndex>(scene.materials.size());
            scene.materials.emplace_back();
            {
                auto& m = scene.materials.back();
                m.name = "procedural-tsukubai-plasma-mirror";
                m.baseColorFactor          = vec4(0.42f, 0.94f, 1.00f, 1.0f);
                m.metallicFactor           = 0.14f;
                m.roughnessFactor          = 0.06f;
                m.emissiveFactor           = vec3(0.38f, 1.45f, 1.82f);
                m.emissiveStrength         = 1.0f;
                m.iridescenceFactor        = 0.48f;
                m.iridescenceIor           = 1.34f;
                m.iridescenceThicknessMin  = 140.0f;
                m.iridescenceThicknessMax  = 340.0f;
                m.sourceFormat             = "PROCEDURAL";
            }

            const scene::MaterialIndex matKakehiBamboo =
                static_cast<scene::MaterialIndex>(scene.materials.size());
            scene.materials.emplace_back();
            {
                auto& m = scene.materials.back();
                m.name = "procedural-tsukubai-kakehi-bamboo";
                m.baseColorFactor = vec4(0.72f, 0.66f, 0.44f, 1.0f);
                m.metallicFactor  = 0.16f;
                m.roughnessFactor = 0.42f;
                m.sourceFormat    = "PROCEDURAL";
            }

            scene::MeshData tsukubaiBasinMesh;
            scene::MeshData tsukubaiPlasmaMesh;
            scene::MeshData tsukubaiKakehiMesh;
            buildCyberTsukubaiBasinMeshes(
                botanySeed ^ 0xB7E151628AED2A6AULL,
                tsukubaiBasinMesh,
                tsukubaiPlasmaMesh,
                tsukubaiKakehiMesh);

            result.stats.zenTsukubaiInstances = tsukubaiTransforms.size();
            std::vector<mat4> plasmaTransforms = tsukubaiTransforms;
            std::vector<mat4> kakehiTransforms = tsukubaiTransforms;

            registerInstancedObject(
                std::move(tsukubaiBasinMesh), getOrCreateStoneMaterial(),
                "procedural-decorations/tsukubai-basalt-basins", "zen.tsukubai.stone",
                std::move(tsukubaiTransforms));
            registerInstancedObject(
                std::move(tsukubaiPlasmaMesh), matPlasmaMirror,
                "procedural-decorations/tsukubai-plasma-mirrors", "zen.tsukubai.plasma",
                std::move(plasmaTransforms), {}, false);
            registerInstancedObject(
                std::move(tsukubaiKakehiMesh), matKakehiBamboo,
                "procedural-decorations/tsukubai-kakehi-conduits", "zen.tsukubai.kakehi",
                std::move(kakehiTransforms));
        }

        // 2.5. Epiphytic Conduit Vines hanging along longitudinal `WallConduit` rails (Pass 2: k >= 2)
        if (kPasses >= 2u && config.enableConduitVines && !result.mounts.conduitVineMounts.empty()) {
            const std::uint64_t vineSeed = botanySeed ^ kConduitVineSeedSalt;
            const std::size_t vineCount = std::min<std::size_t>(
                config.maxConduitVineSpans, result.mounts.conduitVineMounts.size());
            std::vector<mat4> vineTransforms;

            for (std::size_t v = 0; v < vineCount; ++v) {
                const auto& vm = result.mounts.conduitVineMounts[v];
                ProceduralDojoRng vRng(ProceduralDojoRng::mix64(
                    botanyPlacementSeed ^ (static_cast<std::uint64_t>(vm.stableId) << 14u) ^ v));
                const mat4 basis = makeMountBasisTransform(vm.position, vm.normal, vm.tangent);
                const float scaleY = vRng.nextFloat(0.88f, 1.18f);
                const float scaleZ = vRng.nextFloat(0.92f, 1.14f);
                mat4 m = glm::scale(basis, vec3(1.0f, scaleY, scaleZ));
                vineTransforms.push_back(m);
            }

            result.stats.conduitVineInstances = registerInstancedObject(
                buildEpiphyticConduitVineMesh(vineSeed),
                getOrCreateFoliageMaterial(),
                "procedural-decorations/epiphytic-conduit-vines", "botany.vine",
                std::move(vineTransforms), {}, false);

            if (result.stats.conduitVineInstances != 0 && kPasses >= 3u && config.enableSporeTendrils &&
                result.mounts.pass3MicroMounts.size() < config.maxSporeTendrilClusters) {
                ProceduralDojoRng shapeRng(vineSeed ^ kConduitVineSeedSalt);
                const vec3 localBelly = ConduitVineSpan(shapeRng).position(0.5f);
                // Registration appended this parent. Only the mount vector grows
                // below, so the scene-object reference remains valid in this scope.
                const auto& parent = scene.objects.back();
                for (std::size_t v = 0; v < parent.instanceTransforms.size(); ++v) {
                    if (result.mounts.pass3MicroMounts.size() >= config.maxSporeTendrilClusters) break;
                    ProceduralDecorationMount vineSpore{};
                    vineSpore.stableId = 2500u + static_cast<std::uint32_t>(v);
                    vineSpore.position = vec3(parent.transform * parent.instanceTransforms[v] * vec4(localBelly, 1.0f));
                    vineSpore.normal = vec3(0.0f, -1.0f, 0.0f);
                    vineSpore.tangent = result.mounts.conduitVineMounts[v].tangent;
                    vineSpore.passTier = 3u;
                    result.mounts.pass3MicroMounts.push_back(vineSpore);
                }
            }
        }

        // 2.55. Suspended Cyber-Toro Shrine Lantern Pendants under CyberTorii Arches (Pass 2: k >= 2)
        if (kPasses >= 2u && config.enableToriiLanterns && !result.mounts.toriiLanternMounts.empty()) {
            const scene::MaterialIndex matLanternFrame = getOrCreateWarmBronzeMaterial();

            const scene::MaterialIndex matLanternCore =
                static_cast<scene::MaterialIndex>(scene.materials.size());
            scene.materials.emplace_back();
            {
                auto& m = scene.materials.back();
                m.name = "procedural-cyber-toro-lantern-core";
                m.baseColorFactor  = vec4(1.00f, 0.92f, 0.72f, 1.0f);
                m.metallicFactor   = 0.04f;
                m.roughnessFactor  = 0.22f;
                m.emissiveFactor   = vec3(2.20f, 1.55f, 0.48f);
                m.emissiveStrength = 1.0f;
                m.unlit            = true;
                m.sourceFormat     = "PROCEDURAL";
            }

            scene::MeshData lanternFrameMesh;
            scene::MeshData lanternCoreMesh;
            const std::uint64_t lanternSeed = botanySeed ^ 0x6A09E667F3BCC908ULL;
            buildCyberToroLanternMeshes(
                lanternSeed, lanternFrameMesh, lanternCoreMesh);

            const std::size_t lanternCount = std::min<std::size_t>(
                config.maxToriiLanterns, result.mounts.toriiLanternMounts.size());
            std::vector<mat4> lanternTransforms;
            std::vector<vec4> lanternCoreTints;

            for (std::size_t l = 0; l < lanternCount; ++l) {
                const auto& lm = result.mounts.toriiLanternMounts[l];
                ProceduralDojoRng lRng(ProceduralDojoRng::mix64(
                    botanyPlacementSeed ^ (static_cast<std::uint64_t>(lm.stableId) << 12u) ^ l));
                const mat4 basis = makeMountBasisTransform(lm.position, lm.normal, lm.tangent);
                const float scale = lRng.nextFloat(0.92f, 1.12f);
                mat4 m = glm::rotate(basis, lRng.nextFloat(0.0f, glm::two_pi<float>()), vec3(0.0f, 1.0f, 0.0f));
                m = glm::scale(m, vec3(scale));
                lanternTransforms.push_back(m);
                lanternCoreTints.emplace_back(1.0f, lRng.nextFloat(0.92f, 1.0f), lRng.nextFloat(0.84f, 1.0f), 1.0f);
            }

            std::vector<mat4> lanternCoreTransforms = lanternTransforms;
            const std::size_t registeredFrames = registerInstancedObject(
                std::move(lanternFrameMesh), matLanternFrame,
                "procedural-decorations/toro-lantern-frames", "metal.accent.warm",
                std::move(lanternTransforms));

            if (registeredFrames != 0 && kPasses >= 3u && config.enableSporeTendrils &&
                result.mounts.pass3MicroMounts.size() < config.maxSporeTendrilClusters) {
                const vec3 localTip = toroLanternFinialTip(lanternSeed);
                // The frame owns the finial. Consume this reference now, before
                // core registration can append/reallocate the scene-object table.
                const auto& frame = scene.objects.back();
                for (std::size_t l = 0; l < frame.instanceTransforms.size(); ++l) {
                    if (result.mounts.pass3MicroMounts.size() >= config.maxSporeTendrilClusters) break;
                    ProceduralDecorationMount finialSpore{};
                    finialSpore.stableId = 2800u + static_cast<std::uint32_t>(l);
                    finialSpore.position = vec3(frame.transform * frame.instanceTransforms[l] * vec4(localTip, 1.0f));
                    finialSpore.normal = vec3(0.0f, -1.0f, 0.0f);
                    finialSpore.tangent = result.mounts.toriiLanternMounts[l].tangent;
                    finialSpore.passTier = 3u;
                    result.mounts.pass3MicroMounts.push_back(finialSpore);
                }
            }

            result.stats.toriiLanternInstances = registerInstancedObject(
                std::move(lanternCoreMesh), matLanternCore,
                "procedural-decorations/toro-lantern-cores", "luminaire.lantern",
                std::move(lanternCoreTransforms), std::move(lanternCoreTints));
            if (result.stats.toriiLanternInstances != 0) {
                lanternCoreObjectIndex = scene.objects.size() - 1;
            }
        }

        // 2.6. Pass 3 ($D^{(3)} \circ D^{(2)} \circ D^{(1)}$): Hanging Bioluminescent Spore Tendrils
        if (kPasses >= 3u && config.enableSporeTendrils && !result.mounts.pass3MicroMounts.empty()) {
            const std::size_t sporeCount = std::min<std::size_t>(
                config.maxSporeTendrilClusters, result.mounts.pass3MicroMounts.size());
            std::vector<mat4> sporeTransforms;
            std::vector<vec4> sporeTints;
            for (std::size_t sp = 0; sp < sporeCount; ++sp) {
                const auto& sm = result.mounts.pass3MicroMounts[sp];
                const mat4 basis = makeMountBasisTransform(sm.position, sm.normal, sm.tangent);
                sporeTransforms.push_back(basis);
                sporeTints.emplace_back(0.72f, 0.98f, 1.00f, 1.0f);
            }
            result.stats.sporeTendrilInstances = sporeTransforms.size();
            registerInstancedObject(
                buildBioluminescentSporeTendrilMesh(botanySeed ^ 0x517CC1B727220A95ULL),
                getOrCreateCorollaMaterial(),
                "procedural-decorations/bioluminescent-spore-tendrils", "botany.spore",
                std::move(sporeTransforms), std::move(sporeTints));
        }
    }

    // ── 3. Structural Rib & Bracket Ornaments ───────────────────────────────
    if (config.enableStructuralOrnaments && config.structuralStations > 0u) {
        const scene::MaterialIndex matWood = static_cast<scene::MaterialIndex>(scene.materials.size());
        scene.materials.emplace_back();
        {
            auto& m = scene.materials.back();
            m.name = "procedural-ornament-wood-rib";
            m.baseColorFactor = vec4(0.46f, 0.32f, 0.20f, 1.0f);
            m.metallicFactor  = 0.08f;
            m.roughnessFactor = 0.62f;
            m.sourceFormat    = "PROCEDURAL";
        }

        const scene::MaterialIndex matBronze = getOrCreateWarmBronzeMaterial();

        std::vector<mat4> ribTransforms;
        std::vector<mat4> bracketTransforms;

        const float sideX = std::max(config.combatKeepoutHalfX + 0.65f, envelope.halfX - 0.38f);
        const float roomH = std::max(2.4f, envelope.ceilingY - envelope.floorY);
        const float ribH  = roomH * 0.72f;
        const float ribY  = envelope.floorY + 0.5f * ribH;
        constexpr float capH = 0.16f;
        const float capY  = envelope.floorY + ribH + 0.5f * capH;

        const std::uint32_t stations = std::min(config.structuralStations, 6u);
        const std::array<float, 6> zFracs{{-0.62f, 0.60f, -0.20f, 0.22f, -0.82f, 0.80f}};

        for (std::uint32_t s = 0; s < stations; ++s) {
            const float z = envelope.forwardZ + zFracs[s] * envelope.halfZ;
            for (const float side : {-1.0f, 1.0f}) {
                const vec3 postPos(side * sideX, ribY, z);
                if (isPositionInDecorationKeepout(postPos, envelope, config)) continue;

                ribTransforms.push_back(glm::scale(
                    glm::translate(mat4(1.0f), postPos),
                    vec3(0.18f, ribH, 0.28f)));
                bracketTransforms.push_back(glm::scale(
                    glm::translate(mat4(1.0f), vec3(side * sideX, capY, z)),
                    vec3(0.62f, capH, 0.34f)));
            }
        }

        result.stats.structuralRibInstances = ribTransforms.size() + bracketTransforms.size();
        registerInstancedObject(
            buildStructuralBoxMesh(), matWood,
            "procedural-decorations/structural-wood-ribs", "structural.trim.wood",
            std::move(ribTransforms));
        registerInstancedObject(
            buildStructuralBoxMesh(), matBronze,
            "procedural-decorations/structural-bronze-brackets", "metal.accent.warm",
            std::move(bracketTransforms));
    }

    if (config.generateProceduralTextures) {
        // Feature flags and discovered mounts express intent. Only emitted
        // objects consume textures: empty transforms/meshes never get registered.
        const auto usesMaterial = [&](scene::MaterialIndex material) {
            return material >= 0 &&
                std::any_of(scene.objects.begin(), scene.objects.end(),
                    [material](const auto& object) { return object.material == material; });
        };
        const ProceduralDecorationTextureDemand demand{
            .crystals = usesMaterial(crystalMaterial),
            .foliage = usesMaterial(foliageMaterial),
        };
        const auto texSet = attachProceduralDecorationTextures(
            scene, config.textureResolution, masterRng.subSeed("decor.textures"), demand);
        if (demand.crystals) {
            auto& material = scene.materials[static_cast<std::size_t>(crystalMaterial)];
            material.normal = texSet.crystalNormal;
            material.metallicRoughness = texSet.crystalMrao;
            material.iridescenceTex = texSet.crystalIridescenceThickness;
            material.iridescenceThicknessTex = texSet.crystalIridescenceThickness;
        }
        if (demand.foliage) {
            auto& material = scene.materials[static_cast<std::size_t>(foliageMaterial)];
            material.normal = texSet.foliageNormal;
            material.metallicRoughness = texSet.foliageMrao;
        }
    }

    // ── 4. Bioluminescent Point Light Synthesis (Option D) ──────────────────
    if (config.synthesizeBioluminescentLights && config.maxBioluminescentLights > 0u) {
        const float crysPeak = std::max({activeCrystalEmissive.r, activeCrystalEmissive.g, activeCrystalEmissive.b, 0.01f});
        const vec3 crysNormCol = activeCrystalEmissive / crysPeak;
        const vec3 bioFlowerCol(0.45f, 0.92f, 1.00f);

        // Priority 1: Either registered emitter prefix can support an alcove.
        // Both families emit in discovery order without per-root filtering;
        // ordinary/basin flowers and bare stones cannot authorize this accent.
        const std::size_t emittedAlcoveCount =
            std::max(emittedAlcoveCrystalCount, emittedAlcoveFlowerCount);
        for (std::size_t a = 0; a < emittedAlcoveCount; ++a) {
            if (scene.lights.size() >= config.maxBioluminescentLights) break;
            const auto& m = result.mounts.alcoveSpecimenMounts[a];
            pbr::LightDescriptor ld{};
            ld.kind                = pbr::LightKind::Point;
            ld.positionOrDirection = m.position + m.normal * 0.55f;
            ld.color               = glm::mix(crysNormCol, bioFlowerCol, 0.40f);
            ld.radiance            = 1.45f;
            ld.rangeMeters         = 4.2f;
            ld.falloffExponent     = 2.0f;
            ld.isStatic            = true;
            ld.label               = "procedural-decor-alcove-glow-" + std::to_string(m.stableId);
            scene.lights.push_back(std::move(ld));
        }

        // Priority 2: Read actual registered instances, not a parallel count or
        // unscaled source offsets. Mounts supply identity in the same prefix.
        if (lanternCoreObjectIndex) {
            const auto& core = scene.objects[*lanternCoreObjectIndex];
            for (std::size_t l = 0; l < core.instanceTransforms.size(); ++l) {
                if (scene.lights.size() >= config.maxBioluminescentLights) break;
                const auto& lm = result.mounts.toriiLanternMounts[l];
                pbr::LightDescriptor ld{};
                ld.kind                = pbr::LightKind::Point;
                ld.positionOrDirection = vec3(core.transform * core.instanceTransforms[l] *
                    vec4(0.0f, kToroCoreCenterY, 0.0f, 1.0f));
                ld.color               = vec3(1.00f, 0.78f, 0.36f);
                ld.radiance            = 1.25f;
                ld.rangeMeters         = 4.0f;
                ld.falloffExponent     = 2.0f;
                ld.isStatic            = true;
                ld.label               = "procedural-decor-toro-lantern-" + std::to_string(lm.stableId);
                scene.lights.push_back(std::move(ld));
            }
        }

        // Priority 3: Only registered ordinary crystal clusters, in root order.
        for (std::size_t c = 0; c < emittedCrystalMountCount; ++c) {
            if (scene.lights.size() >= config.maxBioluminescentLights) break;
            const auto& m = result.mounts.crystalMounts[c];
            pbr::LightDescriptor ld{};
            ld.kind                = pbr::LightKind::Point;
            ld.positionOrDirection = m.position + m.normal * 0.35f;
            ld.color               = crysNormCol;
            ld.radiance            = 1.10f;
            ld.rangeMeters         = 3.6f;
            ld.falloffExponent     = 2.0f;
            ld.isStatic            = true;
            ld.label               = "procedural-decor-crystal-glow-" + std::to_string(m.stableId);
            scene.lights.push_back(std::move(ld));
        }

        // Priority 3: Only ordinary parents with registered flower corollas.
        for (std::size_t b = 0; b < emittedBotanyMountCount; ++b) {
            if (scene.lights.size() >= config.maxBioluminescentLights) break;
            const auto& m = result.mounts.botanyMounts[b];
            pbr::LightDescriptor ld{};
            ld.kind                = pbr::LightKind::Point;
            ld.positionOrDirection = m.position + vec3(0.0f, 0.45f, 0.0f);
            ld.color               = bioFlowerCol;
            ld.radiance            = 0.95f;
            ld.rangeMeters         = 3.2f;
            ld.falloffExponent     = 2.0f;
            ld.isStatic            = true;
            ld.label               = "procedural-decor-botany-glow-" + std::to_string(m.stableId);
            scene.lights.push_back(std::move(ld));
        }

        result.stats.emittedBioluminescentLights = scene.lights.size();
    }

    // Keep decoration objects in monotonic material order so standalone adoption
    // (`Engine::adopt(built.scene)`) triggers `FrameDrawIndex` $O(N)$ fast-path.
    std::stable_sort(scene.objects.begin(), scene.objects.end(),
                     [](const mgfx::scene::SceneObject& a, const mgfx::scene::SceneObject& b) noexcept {
                         return a.material < b.material;
                     });

    return result;
}

ProceduralRoomDecorationStats extendRoomSceneWithDecorations(
    mgfx::scene::Scene& targetRoomScene,
    const mgfx::math::mat4& roomFromScene,
    const DojoRoomEnvelope& envelope,
    const style::SourceAnchorSet* explicitAnchors,
    const ProceduralRoomDecorationConfig& config) {
    // An omitted layer has no placement demand, just as in standalone generation.
    if (config.maxIterativePasses == 0u) return {};

    // Surface probing already requires affine placement. Enforce that contract
    // here too: probe rejection can fall back to room-space envelope mounts, but
    // those mounts still need a usable inverse before appending to the source.
    if (!isFiniteDecorationTransform(roomFromScene) ||
        roomFromScene[0][3] != 0.0f || roomFromScene[1][3] != 0.0f ||
        roomFromScene[2][3] != 0.0f || roomFromScene[3][3] != 1.0f) {
        throw std::invalid_argument("decoration append requires finite affine room placement");
    }
    const mat4 sceneFromRoom = glm::inverse(roomFromScene);
    if (!isFiniteDecorationTransform(sceneFromRoom)) {
        throw std::invalid_argument("decoration append requires a finite inverse room placement");
    }

    ProceduralRoomDecorationBuildResult built = buildProceduralRoomDecorations(
        targetRoomScene, roomFromScene, envelope, explicitAnchors, config);

    const std::int32_t texOffset  = static_cast<std::int32_t>(targetRoomScene.textures.size());
    const std::int32_t matOffset  = static_cast<std::int32_t>(targetRoomScene.materials.size());
    const std::int32_t meshOffset = static_cast<std::int32_t>(targetRoomScene.meshes.size());

    // Prepare references and placement privately. A failed preparation/reserve
    // must leave the caller's logical scene intact, even if capacities changed.
    auto remapTex = [texOffset](mgfx::scene::TextureIndex idx) noexcept -> mgfx::scene::TextureIndex {
        return (idx >= 0) ? (idx + texOffset) : mgfx::scene::kNoTexture;
    };

    for (auto& mat : built.scene.materials) {
        mat.baseColor               = remapTex(mat.baseColor);
        mat.normal                  = remapTex(mat.normal);
        mat.metallicRoughness       = remapTex(mat.metallicRoughness);
        mat.emissive                = remapTex(mat.emissive);
        mat.occlusion               = remapTex(mat.occlusion);
        mat.anisotropyTex           = remapTex(mat.anisotropyTex);
        mat.iridescenceTex          = remapTex(mat.iridescenceTex);
        mat.iridescenceThicknessTex = remapTex(mat.iridescenceThicknessTex);
    }

    for (auto& obj : built.scene.objects) {
        if (obj.mesh >= 0)     obj.mesh += meshOffset;
        if (obj.material >= 0) obj.material += matOffset;
        if (!obj.instanceTransforms.empty()) {
            for (auto& instM : obj.instanceTransforms) {
                instM = sceneFromRoom * instM;
                if (!isFiniteDecorationTransform(instM)) {
                    throw std::invalid_argument("decoration append produced a nonfinite instance placement");
                }
            }
        } else {
            obj.transform = sceneFromRoom * obj.transform;
            if (!isFiniteDecorationTransform(obj.transform)) {
                throw std::invalid_argument("decoration append produced a nonfinite object placement");
            }
        }
    }

    constexpr std::size_t kMaxTotalSceneLights = 16u;
    const std::size_t availableLights = targetRoomScene.lights.size() < kMaxTotalSceneLights
        ? kMaxTotalSceneLights - targetRoomScene.lights.size() : 0;
    built.scene.lights.resize(std::min(built.scene.lights.size(), availableLights));
    for (auto& light : built.scene.lights) {
        const vec4 localPos = sceneFromRoom * vec4(light.positionOrDirection, 1.0f);
        if (!std::isfinite(localPos.w) || std::abs(localPos.w) <= 1e-6f) {
            throw std::invalid_argument("decoration append produced an invalid light placement");
        }
        const vec3 localPosition = vec3(localPos) / localPos.w;
        if (!std::isfinite(localPosition.x) || !std::isfinite(localPosition.y) ||
            !std::isfinite(localPosition.z)) {
            throw std::invalid_argument("decoration append produced a nonfinite light placement");
        }
        light.positionOrDirection = localPosition;
    }

    // All potentially allocating growth precedes commit. The admitted scene
    // records have noexcept moves, so reserved appends cannot fail halfway.
    static_assert(std::is_nothrow_move_constructible_v<mgfx::scene::TextureSource> &&
                  std::is_nothrow_move_constructible_v<mgfx::scene::MaterialDef> &&
                  std::is_nothrow_move_constructible_v<mgfx::scene::MeshData> &&
                  std::is_nothrow_move_constructible_v<mgfx::scene::SceneObject> &&
                  std::is_nothrow_move_constructible_v<mgfx::pbr::LightDescriptor>);
    const auto reserveAppend = [](auto& destination, std::size_t count) {
        if (count > destination.max_size() - destination.size()) {
            throw std::length_error("procedural decoration append exceeds scene table capacity");
        }
        destination.reserve(destination.size() + count);
    };
    reserveAppend(targetRoomScene.textures, built.scene.textures.size());
    reserveAppend(targetRoomScene.materials, built.scene.materials.size());
    reserveAppend(targetRoomScene.meshes, built.scene.meshes.size());
    reserveAppend(targetRoomScene.objects, built.scene.objects.size());
    reserveAppend(targetRoomScene.lights, built.scene.lights.size());

    for (auto& texture : built.scene.textures) targetRoomScene.textures.push_back(std::move(texture));
    for (auto& material : built.scene.materials) targetRoomScene.materials.push_back(std::move(material));
    for (auto& mesh : built.scene.meshes) targetRoomScene.meshes.push_back(std::move(mesh));
    // The sole producer already sorts by material. A uniform index offset
    // preserves that order; appending leaves existing object indices stable.
    for (auto& object : built.scene.objects) targetRoomScene.objects.push_back(std::move(object));
    for (auto& light : built.scene.lights) targetRoomScene.lights.push_back(std::move(light));

    return built.stats;
}

CompleteProceduralDojoRoomResult buildCompleteProceduralDojoRoom(
    const ProceduralDojoConfig& roomConfig,
    const ProceduralRoomDecorationConfig& decorationConfig) {
    ProceduralDojoRoomBuildResult builtRoom = buildProceduralDojoRoomResult(roomConfig);

    ProceduralRoomDecorationConfig resolvedDeco = decorationConfig;
    if (roomConfig.decorationPlacementSeed) {
        resolvedDeco.placementSeed = roomConfig.decorationPlacementSeed;
    }
    if (roomConfig.shadingMode == ProceduralShadingMode::LeanBakedUnlit) {
        resolvedDeco.generateProceduralTextures = false;
    }

    const ProceduralRoomDecorationStats decoStats = extendRoomSceneWithDecorations(
        builtRoom.scene,
        mgfx::math::mat4(1.0f),
        builtRoom.envelope,
        &builtRoom.sourceAnchors,
        resolvedDeco);

    CompleteProceduralDojoRoomResult out;
    out.scene            = std::move(builtRoom.scene);
    out.envelope         = builtRoom.envelope;
    out.sourceAnchors    = std::move(builtRoom.sourceAnchors);
    out.roomConfig       = std::move(builtRoom.config);
    out.decorationConfig = resolvedDeco;
    out.roomStats        = builtRoom.stats;
    out.decorationStats  = decoStats;
    out.irradiance       = builtRoom.irradiance;
    out.irradiance.totalAccentLuminance +=
        static_cast<float>(decoStats.emittedBioluminescentLights) * 1.15f;
    return out;
}

CompleteProceduralDojoRoomResult buildCompleteProceduralDojoRoom(
    std::uint64_t masterSeed) {
    const ProceduralDojoConfig roomCfg = ProceduralDojoConfig::generate(masterSeed);
    ProceduralRoomDecorationConfig decoCfg;
    decoCfg.seed = ProceduralDojoRng::combineSeed(masterSeed, "room.decorations");
    return buildCompleteProceduralDojoRoom(roomCfg, decoCfg);
}

CompleteProceduralDojoRoomResult buildCompleteProceduralDojoRoomFromUri(
    std::string_view uri) {
    ProceduralDojoConfig roomCfg = parseProceduralDojoUri(uri);
    ProceduralRoomDecorationConfig decoCfg;
    decoCfg.seed = roomCfg.decorationSeed.value_or(
        ProceduralDojoRng::combineSeed(roomCfg.seed, "room.decorations"));
    applyPerformanceTierAndDensity(
        roomCfg, decoCfg, roomCfg.performanceTier, roomCfg.featureDensity, roomCfg.themePreset);
    return buildCompleteProceduralDojoRoom(roomCfg, decoCfg);
}

}  // namespace mdojo::procedural
