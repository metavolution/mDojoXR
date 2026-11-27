#pragma once

// ============================================================================
// ProceduralMeshBuilder.h — Universal Parametric & Architectural Mesh Kernel
// ============================================================================
// Provides a fault-tolerant, MikkTSpace-compatible, metric-UV procedural
// geometry builder and analytical lighting/AO field used across both:
//   - Part 1: ProceduralDojoRoom (8 modular sci-fi room sub-parts)
//   - Part 2: ProceduralRoomDecorator (crystals, botanical plants, ornaments)
//
// Mathematical Guarantees:
//   1. Orthonormal Tangent Frames: Every vertex receives a finite unit normal N
//      and a Gram-Schmidt orthonormalized tangent T = (t_x, t_y, t_z, w) with
//      explicit bitangent handedness w in {-1, +1}.
//   2. Outward CCW Winding Enforcement: Every emitted triangle is checked
//      against its vertex normals (dot(cross(p1 - p0, p2 - p0), avgNormal)) so
//      mirrored (left/right wall) or revolved surfaces never invert culling.
//   3. Metric UV Parameterization: Architectural boxes, chamfers, extrusions,
//      and recessed panels map 1 UV unit = 1 world meter for seamless periodic
//      normal/MRAO tiling.
// ============================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include "mgfx/scene/Scene.h"
#include "render/procedural/ProceduralDojoConfig.h"
#include "render/procedural/ProceduralDojoHash.h"

namespace mdojo::procedural {

// ── Analytical Interior Lighting & Cavity AO Field ──────────────────────────
// Evaluates smooth interior ambient occlusion (floor/ceiling/endwall proximity
// + recess cavity darkening) and overhead luminaire + warning-light falloff.
// Used for both LitPbr vertex-color AO modulation and LeanBakedUnlit shading.
struct ProceduralLightField {
    float halfWidth     = 7.5f;
    float halfLength    = 11.0f;
    float floorY        = 0.60f;
    float ceilingY      = 4.80f;
    float forwardZ      = -2.0f;
    ProceduralShadingMode shadingMode = ProceduralShadingMode::LitPbr;

    [[nodiscard]] static ProceduralLightField fromConfig(
        const ProceduralDojoConfig& cfg) noexcept {
        ProceduralLightField f;
        f.halfWidth   = cfg.halfWidth;
        f.halfLength  = 0.5f * static_cast<float>(std::max(1u, cfg.bayCount)) * cfg.bayLength;
        f.floorY      = cfg.floorY;
        f.ceilingY    = cfg.floorY + cfg.ceilingHeight;
        f.forwardZ    = cfg.forwardNudge;
        f.shadingMode = cfg.shadingMode;
        return f;
    }

    [[nodiscard]] mgfx::math::vec4 evaluateVertexColor(
        const mgfx::math::vec3& pos,
        const mgfx::math::vec3& normal,
        const mgfx::math::vec4& baseTint,
        float extraCavityOcclusion = 1.0f) const noexcept {
        const float heightSpan = std::max(0.5f, ceilingY - floorY);
        const float hNorm = std::clamp((pos.y - floorY) / heightSpan, 0.0f, 1.0f);

        // Smooth crease darkening near floor, ceiling, and endwalls
        const float floorCrease = math_field::smoothStep(0.0f, 0.14f, hNorm);
        const float ceilCrease  = math_field::smoothStep(0.0f, 0.14f, 1.0f - hNorm);
        const float wallDistX   = std::max(0.0f, halfWidth - std::abs(pos.x));
        const float wallDistZ   = std::max(0.0f, halfLength - std::abs(pos.z - forwardZ));
        const float cornerCrease =
            0.82f + 0.18f * math_field::smoothStep(0.0f, 0.65f, std::min(wallDistX, wallDistZ));

        const float ao = std::clamp(
            (0.72f + 0.28f * floorCrease * ceilCrease) * cornerCrease * extraCavityOcclusion,
            0.18f, 1.0f);

        if (shadingMode == ProceduralShadingMode::LitPbr) {
            return mgfx::math::vec4(
                baseTint.r * ao,
                baseTint.g * ao,
                baseTint.b * ao,
                baseTint.a);
        }

        // LeanBakedUnlit: analytical overhead luminaire + subtle warm side-beacon bounce
        const float upFacing    = std::max(0.0f, normal.y) * 0.35f + 0.65f;
        const float centerFall  = 1.0f / (1.0f + 0.035f * pos.x * pos.x);
        const float overheadLit = (0.52f + 0.48f * hNorm) * upFacing * centerFall;
        const float bakedGain   = std::clamp(ao * (0.45f + 0.70f * overheadLit), 0.16f, 1.25f);

        return mgfx::math::vec4(
            std::clamp(baseTint.r * bakedGain, 0.0f, 1.0f),
            std::clamp(baseTint.g * bakedGain, 0.0f, 1.0f),
            std::clamp(baseTint.b * bakedGain, 0.0f, 1.0f),
            baseTint.a);
    }
};

// ── Universal Procedural Mesh Builder ───────────────────────────────────────
class ProceduralMeshBuilder {
public:
    [[nodiscard]] static mgfx::scene::MeshData makeEmptyMesh(const char* name) {
        mgfx::scene::MeshData mesh;
        mesh.name              = name;
        mesh.sourceHasNormals  = true;
        mesh.sourceHasUv0      = true;
        mesh.sourceHasTangents = true;
        mesh.sourceHasColors   = true;
        return mesh;
    }

    [[nodiscard]] static mgfx::math::vec3 safeNormalize(
        const mgfx::math::vec3& v,
        const mgfx::math::vec3& fallback = mgfx::math::vec3(0.0f, 1.0f, 0.0f)) noexcept {
        const float len2 = glm::dot(v, v);
        if (len2 > 1e-12f && std::isfinite(len2)) {
            return v * (1.0f / std::sqrt(len2));
        }
        return fallback;
    }

    [[nodiscard]] static mgfx::math::vec4 makeOrthonormalTangent(
        const mgfx::math::vec3& unitNormal,
        const mgfx::math::vec3& tangentHint,
        const mgfx::math::vec3& bitangentHint = mgfx::math::vec3(0.0f, 1.0f, 0.0f)) noexcept {
        mgfx::math::vec3 t = tangentHint - unitNormal * glm::dot(tangentHint, unitNormal);
        float len2 = glm::dot(t, t);
        if (len2 <= 1e-8f || !std::isfinite(len2)) {
            const mgfx::math::vec3 axis =
                std::abs(unitNormal.y) < 0.9f
                    ? mgfx::math::vec3(0.0f, 1.0f, 0.0f)
                    : mgfx::math::vec3(1.0f, 0.0f, 0.0f);
            t = glm::cross(axis, unitNormal);
            len2 = glm::dot(t, t);
        }
        t *= (1.0f / std::sqrt(std::max(1e-12f, len2)));
        const float handedness =
            glm::dot(glm::cross(unitNormal, t), bitangentHint) < 0.0f ? -1.0f : 1.0f;
        return mgfx::math::vec4(t, handedness);
    }

    static std::uint32_t pushVertex(
        mgfx::scene::MeshData& mesh,
        const mgfx::math::vec3& pos,
        const mgfx::math::vec3& rawNormal,
        const mgfx::math::vec2& uv,
        const mgfx::math::vec4& color,
        const mgfx::math::vec3& tangentHint = mgfx::math::vec3(1.0f, 0.0f, 0.0f),
        const mgfx::math::vec3& bitangentHint = mgfx::math::vec3(0.0f, 1.0f, 0.0f)) {
        const mgfx::math::vec3 n = safeNormalize(rawNormal);
        mgfx::scene::Vertex v{};
        v.position = pos;
        v.normal   = n;
        v.uv       = uv;
        v.color    = color;
        v.tangent  = makeOrthonormalTangent(n, tangentHint, bitangentHint);
        const auto idx = static_cast<std::uint32_t>(mesh.vertices.size());
        mesh.vertices.push_back(v);
        return idx;
    }

    static void pushTriangle(
        mgfx::scene::MeshData& mesh,
        std::uint32_t i0,
        std::uint32_t i1,
        std::uint32_t i2) {
        if (i0 == i1 || i1 == i2 || i0 == i2) return;
        if (i0 >= mesh.vertices.size() ||
            i1 >= mesh.vertices.size() ||
            i2 >= mesh.vertices.size()) {
            return;
        }
        const auto& p0 = mesh.vertices[i0].position;
        const auto& p1 = mesh.vertices[i1].position;
        const auto& p2 = mesh.vertices[i2].position;
        const mgfx::math::vec3 areaVec = glm::cross(p1 - p0, p2 - p0);
        if (glm::dot(areaVec, areaVec) <= 1e-12f) return;

        const mgfx::math::vec3 avgNormal =
            mesh.vertices[i0].normal + mesh.vertices[i1].normal + mesh.vertices[i2].normal;
        if (glm::dot(areaVec, avgNormal) < 0.0f) {
            std::swap(i1, i2);
        }
        mesh.indices.push_back(i0);
        mesh.indices.push_back(i1);
        mesh.indices.push_back(i2);
    }

    static void pushQuad(
        mgfx::scene::MeshData& mesh,
        std::uint32_t i0,
        std::uint32_t i1,
        std::uint32_t i2,
        std::uint32_t i3) {
        pushTriangle(mesh, i0, i1, i2);
        pushTriangle(mesh, i0, i2, i3);
    }

    // Emits a 4-vertex quad with automatic metric UVs (1 unit = 1 meter),
    // orthonormal tangent frame, outward CCW winding, and light-field vertex AO.
    static void appendMetricQuad(
        mgfx::scene::MeshData& mesh,
        const mgfx::math::vec3& p0,
        const mgfx::math::vec3& p1,
        const mgfx::math::vec3& p2,
        const mgfx::math::vec3& p3,
        const mgfx::math::vec3& normal,
        const mgfx::math::vec4& baseTint,
        const ProceduralLightField& lightField,
        float uvScale = 1.0f,
        float extraCavityAo = 1.0f) {
        const mgfx::math::vec3 edgeU = p1 - p0;
        const mgfx::math::vec3 edgeV = p3 - p0;
        const float uLen = glm::length(edgeU) * uvScale;
        const float vLen = glm::length(edgeV) * uvScale;
        const mgfx::math::vec3 n = safeNormalize(normal, safeNormalize(glm::cross(edgeU, edgeV)));
        const mgfx::math::vec3 tHint = safeNormalize(edgeU, mgfx::math::vec3(1.0f, 0.0f, 0.0f));
        const mgfx::math::vec3 bHint = safeNormalize(edgeV, mgfx::math::vec3(0.0f, 1.0f, 0.0f));

        const std::uint32_t i0 = pushVertex(
            mesh, p0, n, {0.0f, 0.0f},
            lightField.evaluateVertexColor(p0, n, baseTint, extraCavityAo), tHint, bHint);
        const std::uint32_t i1 = pushVertex(
            mesh, p1, n, {uLen, 0.0f},
            lightField.evaluateVertexColor(p1, n, baseTint, extraCavityAo), tHint, bHint);
        const std::uint32_t i2 = pushVertex(
            mesh, p2, n, {uLen, vLen},
            lightField.evaluateVertexColor(p2, n, baseTint, extraCavityAo), tHint, bHint);
        const std::uint32_t i3 = pushVertex(
            mesh, p3, n, {0.0f, vLen},
            lightField.evaluateVertexColor(p3, n, baseTint, extraCavityAo), tHint, bHint);
        pushQuad(mesh, i0, i1, i2, i3);
    }

    // Emits a beveled recessed or raised panel quad: outer frame + 4 angled
    // chamfer skirts + inner recessed/raised plate.
    static void appendBeveledPanelQuad(
        mgfx::scene::MeshData& mesh,
        const mgfx::math::vec3& p0,
        const mgfx::math::vec3& p1,
        const mgfx::math::vec3& p2,
        const mgfx::math::vec3& p3,
        const mgfx::math::vec3& normal,
        float insetMargin,
        float recessDepth,
        const mgfx::math::vec4& frameTint,
        const mgfx::math::vec4& innerTint,
        const ProceduralLightField& lightField,
        float uvScale = 1.0f) {
        const mgfx::math::vec3 edgeU = p1 - p0;
        const mgfx::math::vec3 edgeV = p3 - p0;
        const float lenU = glm::length(edgeU);
        const float lenV = glm::length(edgeV);
        if (lenU <= 2.2f * insetMargin || lenV <= 2.2f * insetMargin) {
            appendMetricQuad(mesh, p0, p1, p2, p3, normal, innerTint, lightField, uvScale);
            return;
        }

        const mgfx::math::vec3 dirU = edgeU / lenU;
        const mgfx::math::vec3 dirV = edgeV / lenV;
        const mgfx::math::vec3 n    = safeNormalize(normal);
        const mgfx::math::vec3 offsetN = -n * recessDepth;

        const mgfx::math::vec3 q0 = p0 + dirU * insetMargin + dirV * insetMargin + offsetN;
        const mgfx::math::vec3 q1 = p1 - dirU * insetMargin + dirV * insetMargin + offsetN;
        const mgfx::math::vec3 q2 = p2 - dirU * insetMargin - dirV * insetMargin + offsetN;
        const mgfx::math::vec3 q3 = p3 + dirU * insetMargin - dirV * insetMargin + offsetN;

        const float cavityAo = recessDepth > 0.0f ? 0.84f : 0.96f;
        // 4 angled bevel skirts connecting outer loop (p0..p3) to inner loop (q0..q3)
        appendMetricQuad(mesh, p0, p1, q1, q0, safeNormalize(n + dirV * 0.6f), frameTint, lightField, uvScale, cavityAo);
        appendMetricQuad(mesh, p1, p2, q2, q1, safeNormalize(n - dirU * 0.6f), frameTint, lightField, uvScale, cavityAo);
        appendMetricQuad(mesh, p2, p3, q3, q2, safeNormalize(n - dirV * 0.6f), frameTint, lightField, uvScale, cavityAo);
        appendMetricQuad(mesh, p3, p0, q0, q3, safeNormalize(n + dirU * 0.6f), frameTint, lightField, uvScale, cavityAo);
        // Inner plate
        appendMetricQuad(mesh, q0, q1, q2, q3, n, innerTint, lightField, uvScale, cavityAo);
    }

    // Emits an axis-aligned box [bMin, bMax] with metric UVs and optional face mask.
    static void appendBox(
        mgfx::scene::MeshData& mesh,
        const mgfx::math::vec3& bMin,
        const mgfx::math::vec3& bMax,
        const mgfx::math::vec4& baseTint,
        const ProceduralLightField& lightField,
        float uvScale = 1.0f,
        bool includeBottom = true,
        bool includeTop = true) {
        const mgfx::math::vec3 p000(bMin.x, bMin.y, bMin.z);
        const mgfx::math::vec3 p100(bMax.x, bMin.y, bMin.z);
        const mgfx::math::vec3 p110(bMax.x, bMax.y, bMin.z);
        const mgfx::math::vec3 p010(bMin.x, bMax.y, bMin.z);
        const mgfx::math::vec3 p001(bMin.x, bMin.y, bMax.z);
        const mgfx::math::vec3 p101(bMax.x, bMin.y, bMax.z);
        const mgfx::math::vec3 p111(bMax.x, bMax.y, bMax.z);
        const mgfx::math::vec3 p011(bMin.x, bMax.y, bMax.z);

        // +X, -X, +Z, -Z faces
        appendMetricQuad(mesh, p101, p100, p110, p111, { 1.0f,  0.0f,  0.0f}, baseTint, lightField, uvScale);
        appendMetricQuad(mesh, p000, p001, p011, p010, {-1.0f,  0.0f,  0.0f}, baseTint, lightField, uvScale);
        appendMetricQuad(mesh, p001, p101, p111, p011, { 0.0f,  0.0f,  1.0f}, baseTint, lightField, uvScale);
        appendMetricQuad(mesh, p100, p000, p010, p110, { 0.0f,  0.0f, -1.0f}, baseTint, lightField, uvScale);
        if (includeTop) {
            appendMetricQuad(mesh, p011, p111, p110, p010, {0.0f,  1.0f, 0.0f}, baseTint, lightField, uvScale);
        }
        if (includeBottom) {
            appendMetricQuad(mesh, p000, p100, p101, p001, {0.0f, -1.0f, 0.0f}, baseTint, lightField, uvScale);
        }
    }

    // Extrudes a 2D XY polygon profile along [z0, z1] with front/back caps and
    // outward side walls.
    static void appendExtrudedPolygonZ(
        mgfx::scene::MeshData& mesh,
        std::span<const mgfx::math::vec2> polyXY,
        float z0,
        float z1,
        const mgfx::math::vec4& baseTint,
        const ProceduralLightField& lightField,
        float uvScale = 1.0f,
        bool capEnds = true) {
        const std::size_t n = polyXY.size();
        if (n < 3u) return;

        // Compute signed area to orient side normals outward
        float signedArea2 = 0.0f;
        for (std::size_t i = 0; i < n; ++i) {
            const auto& a = polyXY[i];
            const auto& b = polyXY[(i + 1u) % n];
            signedArea2 += (a.x * b.y - b.x * a.y);
        }
        const float windingSign = signedArea2 >= 0.0f ? 1.0f : -1.0f;

        for (std::size_t i = 0; i < n; ++i) {
            const mgfx::math::vec2 a = polyXY[i];
            const mgfx::math::vec2 b = polyXY[(i + 1u) % n];
            const mgfx::math::vec2 edge = b - a;
            if (glm::dot(edge, edge) <= 1e-10f) continue;

            const mgfx::math::vec2 out2D = glm::normalize(
                mgfx::math::vec2(edge.y * windingSign, -edge.x * windingSign));
            const mgfx::math::vec3 sideNormal(out2D.x, out2D.y, 0.0f);

            const mgfx::math::vec3 p0(a.x, a.y, z0);
            const mgfx::math::vec3 p1(b.x, b.y, z0);
            const mgfx::math::vec3 p2(b.x, b.y, z1);
            const mgfx::math::vec3 p3(a.x, a.y, z1);
            appendMetricQuad(mesh, p0, p1, p2, p3, sideNormal, baseTint, lightField, uvScale);
        }

        if (capEnds) {
            for (const float zCap : {z0, z1}) {
                const mgfx::math::vec3 capNormal(0.0f, 0.0f, zCap == z0 ? -1.0f : 1.0f);
                const std::uint32_t baseIdx = static_cast<std::uint32_t>(mesh.vertices.size());
                for (std::size_t i = 0; i < n; ++i) {
                    const mgfx::math::vec3 p(polyXY[i].x, polyXY[i].y, zCap);
                    pushVertex(
                        mesh, p, capNormal,
                        {polyXY[i].x * uvScale, polyXY[i].y * uvScale},
                        lightField.evaluateVertexColor(p, capNormal, baseTint),
                        {1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f});
                }
                for (std::size_t i = 1; i + 1u < n; ++i) {
                    pushTriangle(
                        mesh,
                        baseIdx,
                        baseIdx + static_cast<std::uint32_t>(i),
                        baseIdx + static_cast<std::uint32_t>(i + 1u));
                }
            }
        }
    }

    // Emits an N-sided polygonal prism/pipe along the Z axis [z0, z1] centered at
    // (centerX, centerY) with cross-section radius `radius`. Used for chamfered
    // conduit pipes, vertical service risers, and cylindrical warning light tubes.
    static void appendPrismPipeZ(
        mgfx::scene::MeshData& mesh,
        float centerX,
        float centerY,
        float radius,
        float z0,
        float z1,
        std::uint32_t sides,
        const mgfx::math::vec4& baseTint,
        const ProceduralLightField& lightField,
        float phaseRadians = 0.3926991f, // pi/8 default for flat-top octagon
        float uvScale = 1.0f,
        bool capEnds = false) {
        if (sides < 3u || radius <= 1e-5f || z1 <= z0) return;
        const std::uint32_t clampedSides = std::min(sides, 24u);
        std::vector<mgfx::math::vec2> poly(clampedSides);
        const float step = glm::two_pi<float>() / static_cast<float>(clampedSides);
        for (std::uint32_t i = 0; i < clampedSides; ++i) {
            const float angle = phaseRadians + static_cast<float>(i) * step;
            poly[i] = mgfx::math::vec2(
                centerX + radius * std::cos(angle),
                centerY + radius * std::sin(angle));
        }
        appendExtrudedPolygonZ(mesh, poly, z0, z1, baseTint, lightField, uvScale, capEnds);
    }

    // Emits a chamfered 8-gon horizontal tactical pad or pedestal plate spanning
    // [centerX - halfX, centerX + halfX] x [centerZ - halfZ, centerZ + halfZ]
    // from y0 (floor base) to y1 (top deck surface) with corner chamfer `chamfer`
    // and outward-sloped bevel skirts (`room01-complete.glb` M0P6 counterpart).
    static void appendChamferedPadY(
        mgfx::scene::MeshData& mesh,
        float centerX,
        float centerZ,
        float halfX,
        float halfZ,
        float y0,
        float y1,
        float chamfer,
        const mgfx::math::vec4& baseTint,
        const ProceduralLightField& lightField,
        float skirtBevel = 0.015f,
        float uvScale = 0.5f) {
        if (halfX <= 1e-4f || halfZ <= 1e-4f || y1 <= y0) return;
        const float c = std::clamp(chamfer, 0.005f, 0.92f * std::min(halfX, halfZ));

        // 8 CCW vertices in XZ (viewed from +Y looking down, so cross(e1, e2) points +Y)
        const std::array<mgfx::math::vec2, 8> topXZ = {{
            {centerX - halfX + c, centerZ + halfZ},
            {centerX + halfX - c, centerZ + halfZ},
            {centerX + halfX,     centerZ + halfZ - c},
            {centerX + halfX,     centerZ - halfZ + c},
            {centerX + halfX - c, centerZ - halfZ},
            {centerX - halfX + c, centerZ - halfZ},
            {centerX - halfX,     centerZ - halfZ + c},
            {centerX - halfX,     centerZ + halfZ - c},
        }};

        // Top 8-gon cap (triangle fan around vertex 0)
        const mgfx::math::vec3 upNormal(0.0f, 1.0f, 0.0f);
        const std::uint32_t baseIdx = static_cast<std::uint32_t>(mesh.vertices.size());
        for (std::size_t i = 0; i < 8u; ++i) {
            const mgfx::math::vec3 p(topXZ[i].x, y1, topXZ[i].y);
            pushVertex(
                mesh, p, upNormal,
                {(topXZ[i].x - centerX) * uvScale, (topXZ[i].y - centerZ) * uvScale},
                lightField.evaluateVertexColor(p, upNormal, baseTint),
                {1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f});
        }
        for (std::uint32_t i = 1; i + 1u < 8u; ++i) {
            pushTriangle(mesh, baseIdx, baseIdx + i, baseIdx + i + 1u);
        }

        // 8 beveled side skirts connecting base (y0, expanded by skirtBevel) to top (y1)
        for (std::size_t i = 0; i < 8u; ++i) {
            const mgfx::math::vec2 a = topXZ[i];
            const mgfx::math::vec2 b = topXZ[(i + 1u) % 8u];
            const mgfx::math::vec2 edge = b - a;
            const float len = glm::length(edge);
            if (len <= 1e-6f) continue;
            // Outward 2D normal in XZ for our CCW loop
            const mgfx::math::vec2 outXZ(edge.y / len, -edge.x / len);
            const mgfx::math::vec2 aBot = a + outXZ * skirtBevel;
            const mgfx::math::vec2 bBot = b + outXZ * skirtBevel;
            const mgfx::math::vec3 skirtNormal = safeNormalize(
                mgfx::math::vec3(outXZ.x, 0.45f, outXZ.y));

            appendMetricQuad(
                mesh,
                {aBot.x, y0, aBot.y},
                {bBot.x, y0, bBot.y},
                {b.x,    y1, b.y},
                {a.x,    y1, a.y},
                skirtNormal,
                baseTint,
                lightField,
                uvScale);
        }
    }

    // Emits a parametric chamfered blast-door leaf (`Door.001` M0P2 counterpart)
    // spanning [xOuter, xInnerSeam] x [y0, y1] x [zCenter - halfThick, zCenter + halfThick]
    // with interlocking stepped seam teeth along `xInnerSeam` and horizontal
    // embossed stiffener ribs on both interior and exterior faces.
    // `leafSideSign`: -1 for left door leaf (xOuter < xInnerSeam), +1 for right door leaf (xInnerSeam < xOuter).
    static void appendRibbedBlastDoorLeafZ(
        mgfx::scene::MeshData& mesh,
        float xOuter,
        float xInnerSeam,
        float y0,
        float y1,
        float zCenter,
        float halfThick,
        int leafSideSign,
        std::uint32_t ribCount,
        const mgfx::math::vec4& baseTint,
        const ProceduralLightField& lightField,
        float uvScale = 0.75f) {
        const float xMin = std::min(xOuter, xInnerSeam);
        const float xMax = std::max(xOuter, xInnerSeam);
        const float width = xMax - xMin;
        const float height = y1 - y0;
        if (width <= 0.12f || height <= 0.25f || halfThick <= 1e-4f) return;

        const float z0 = zCenter - halfThick;
        const float z1 = zCenter + halfThick;

        // 1. Main blast door core slab
        appendBox(mesh, {xMin, y0, z0}, {xMax, y1, z1}, baseTint, lightField, uvScale);

        // 2. Interlocking trapezoidal lock teeth along the central parting seam
        const float toothExtension = std::min(0.045f, 0.15f * width);
        const float toothHalfThick = 0.62f * halfThick;
        const std::uint32_t teeth = 3u;
        const float segH = height / static_cast<float>(teeth);
        for (std::uint32_t t = 0; t < teeth; ++t) {
            // Left and right leaves alternate tooth height slots so they interlock when closed
            const float slotOffset = (leafSideSign < 0) ? 0.14f : 0.52f;
            const float ty0 = y0 + (static_cast<float>(t) + slotOffset) * segH;
            const float ty1 = ty0 + 0.32f * segH;
            if (ty1 >= y1 - 0.05f) continue;

            const float tx0 = (leafSideSign < 0) ? xMax : (xMin - toothExtension);
            const float tx1 = (leafSideSign < 0) ? (xMax + toothExtension) : xMin;
            appendBox(
                mesh,
                {tx0, ty0, zCenter - toothHalfThick},
                {tx1, ty1, zCenter + toothHalfThick},
                baseTint * mgfx::math::vec4(0.90f, 0.90f, 0.92f, 1.0f),
                lightField,
                uvScale,
                true,
                true);
        }

        // 3. Embossed horizontal structural stiffener ribs on both -Z and +Z faces
        const std::uint32_t clampedRibs = std::clamp(ribCount, 2u, 8u);
        const float ribMarginX = std::min(0.14f, 0.20f * width);
        const float rx0 = xMin + ribMarginX;
        const float rx1 = xMax - ribMarginX;
        if (rx1 <= rx0 + 0.05f) return;

        const float ribDepth = 0.022f;
        const float ribHalfH = std::min(0.045f, 0.18f * (height / static_cast<float>(clampedRibs)));
        const mgfx::math::vec4 ribTint(
            std::clamp(baseTint.r * 1.12f, 0.0f, 1.0f),
            std::clamp(baseTint.g * 1.12f, 0.0f, 1.0f),
            std::clamp(baseTint.b * 1.14f, 0.0f, 1.0f),
            baseTint.a);

        for (std::uint32_t r = 0; r < clampedRibs; ++r) {
            const float frac = (static_cast<float>(r) + 0.5f) / static_cast<float>(clampedRibs);
            const float ry = y0 + frac * height;
            // -Z face stiffener bar
            appendBox(
                mesh,
                {rx0, ry - ribHalfH, z0 - ribDepth},
                {rx1, ry + ribHalfH, z0},
                ribTint,
                lightField,
                uvScale);
            // +Z face stiffener bar
            appendBox(
                mesh,
                {rx0, ry - ribHalfH, z1},
                {rx1, ry + ribHalfH, z1 + ribDepth},
                ribTint,
                lightField,
                uvScale);
        }
    }

    // Emits a multi-segment overhead ceiling luminaire cassette with a beveled
    // structural housing collar (`outFrameMesh`), recessed emissive diffuser
    // panels (`outEmissiveMesh`), and transverse anti-glare louver baffles.
    static void appendLouveredLuminaireCassetteY(
        mgfx::scene::MeshData& outFrameMesh,
        mgfx::scene::MeshData& outEmissiveMesh,
        float xMin,
        float xMax,
        float yCeiling,
        float cassetteDrop,
        float zMin,
        float zMax,
        std::uint32_t baffleCount,
        const mgfx::math::vec4& frameTint,
        const mgfx::math::vec4& emissiveTint,
        const ProceduralLightField& lightField,
        float uvScale = 0.5f) {
        if (xMax <= xMin + 0.08f || zMax <= zMin + 0.12f || cassetteDrop <= 1e-4f) return;

        const float yBot = yCeiling - cassetteDrop;
        const float rimW = std::min(0.065f, 0.18f * (xMax - xMin));
        const float ix0  = xMin + rimW;
        const float ix1  = xMax - rimW;
        const float iz0  = zMin + rimW;
        const float iz1  = zMax - rimW;

        // 1. Outer structural cassette frame rails (port, starboard, fore, aft)
        appendBox(outFrameMesh, {xMin, yBot, zMin}, {ix0,  yCeiling, zMax}, frameTint, lightField, uvScale, true, false);
        appendBox(outFrameMesh, {ix1,  yBot, zMin}, {xMax, yCeiling, zMax}, frameTint, lightField, uvScale, true, false);
        appendBox(outFrameMesh, {ix0,  yBot, zMin}, {ix1,  yCeiling, iz0},  frameTint, lightField, uvScale, true, false);
        appendBox(outFrameMesh, {ix0,  yBot, iz1},  {ix1,  yCeiling, zMax}, frameTint, lightField, uvScale, true, false);

        // 2. Recessed emissive diffuser panel facing downward (-Y)
        const float yDiffuser = yBot + 0.35f * cassetteDrop;
        const mgfx::math::vec3 downNormal(0.0f, -1.0f, 0.0f);
        const std::uint32_t v0 = pushVertex(outEmissiveMesh, {ix0, yDiffuser, iz0}, downNormal, {0.0f, 0.0f}, emissiveTint, {1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f});
        const std::uint32_t v1 = pushVertex(outEmissiveMesh, {ix1, yDiffuser, iz0}, downNormal, {1.0f, 0.0f}, emissiveTint, {1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f});
        const std::uint32_t v2 = pushVertex(outEmissiveMesh, {ix1, yDiffuser, iz1}, downNormal, {1.0f, 1.0f}, emissiveTint, {1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f});
        const std::uint32_t v3 = pushVertex(outEmissiveMesh, {ix0, yDiffuser, iz1}, downNormal, {0.0f, 1.0f}, emissiveTint, {1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f});
        pushQuad(outEmissiveMesh, v0, v1, v2, v3);

        // 3. Transverse anti-glare louver baffles spanning [ix0, ix1]
        const std::uint32_t clampedBaffles = std::min(baffleCount, 8u);
        const float zSpan = iz1 - iz0;
        const float baffleHalfThick = 0.012f;
        for (std::uint32_t b = 1; b <= clampedBaffles; ++b) {
            const float frac = static_cast<float>(b) / static_cast<float>(clampedBaffles + 1u);
            const float bz = iz0 + frac * zSpan;
            appendBox(
                outFrameMesh,
                {ix0, yBot - 0.008f, bz - baffleHalfThick},
                {ix1, yDiffuser,     bz + baffleHalfThick},
                frameTint,
                lightField,
                uvScale,
                true,
                false);
        }
    }

    // Emits a recessed airlock vestibule chamber extending outward beyond an
    // endwall doorway `[zInner, zOuter]` (`outwardSign = -1` for aft minZ portal,
    // `+1` for fore maxZ portal). Synthesizes the vestibule deck plate, threshold
    // caution rail, ribbed side bulkheads, sloped ceiling soffit, and outer
    // containment collar framing the exterior space backdrop.
    static void appendAirlockVestibuleZ(
        mgfx::scene::MeshData& mesh,
        float doorHalfWidth,
        float floorY,
        float doorTopY,
        float zInner,
        float vestibuleDepth,
        int outwardSign,
        const mgfx::math::vec4& wallTint,
        const mgfx::math::vec4& deckTint,
        const ProceduralLightField& lightField,
        float uvScale = 0.75f) {
        if (doorHalfWidth <= 0.25f || doorTopY <= floorY + 0.5f || vestibuleDepth <= 0.15f) return;

        const float s = (outwardSign < 0) ? -1.0f : 1.0f;
        const float zOuter = zInner + s * vestibuleDepth;
        const float zMin   = std::min(zInner, zOuter);
        const float zMax   = std::max(zInner, zOuter);
        const float vestHW = doorHalfWidth + 0.28f;
        const float vestTop = doorTopY + 0.18f;
        const float wallThick = 0.14f;

        // 1. Vestibule floor deck slab
        appendBox(
            mesh,
            {-vestHW, floorY - 0.10f, zMin},
            { vestHW, floorY + 0.012f, zMax},
            deckTint,
            lightField,
            uvScale,
            false,
            true);

        // 2. Port & starboard vestibule side walls with recessed mid-height rib pocket
        appendBox(
            mesh,
            {-vestHW - wallThick, floorY, zMin},
            {-vestHW,             vestTop, zMax},
            wallTint,
            lightField,
            uvScale);
        appendBox(
            mesh,
            { vestHW,             floorY, zMin},
            { vestHW + wallThick, vestTop, zMax},
            wallTint,
            lightField,
            uvScale);

        // 3. Vestibule ceiling soffit slab
        appendBox(
            mesh,
            {-vestHW - wallThick, vestTop,         zMin},
            { vestHW + wallThick, vestTop + 0.16f, zMax},
            wallTint,
            lightField,
            uvScale);

        // 4. Outer containment ring collar at zOuter
        const float cZ0 = (s < 0.0f) ? zOuter : (zOuter - 0.18f);
        const float cZ1 = (s < 0.0f) ? (zOuter + 0.18f) : zOuter;
        appendBox(mesh, {-vestHW, floorY, cZ0}, {-doorHalfWidth + 0.06f, vestTop, cZ1}, deckTint, lightField, uvScale);
        appendBox(mesh, { doorHalfWidth - 0.06f, floorY, cZ0}, { vestHW, vestTop, cZ1}, deckTint, lightField, uvScale);
        appendBox(mesh, {-doorHalfWidth + 0.06f, doorTopY - 0.08f, cZ0}, {doorHalfWidth - 0.06f, vestTop, cZ1}, deckTint, lightField, uvScale);
    }

    // Emits a recessed 8-gon (chamfered octagonal) overhead orbital observation
    // oculus / skylight coffer well rising from `yCeiling` to `yCeiling + wellHeight`.
    // Synthesizes 8 inward-sloped armored bevel coffer walls (`outFrameMesh`),
    // an inner *Kumiko* octagonal collar + cruciform mullion ribs (`outWarmMesh`),
    // and a top downward-facing (-Y) 8-gon starfield/nebula viewport pane (`outBackdropMesh`).
    static void appendOrbitalOculusWellY(
        mgfx::scene::MeshData& outFrameMesh,
        mgfx::scene::MeshData& outWarmMesh,
        mgfx::scene::MeshData& outBackdropMesh,
        float centerX,
        float centerZ,
        float halfSpanX,
        float halfSpanZ,
        float yCeiling,
        float wellHeight,
        float chamfer,
        const mgfx::math::vec4& frameTint,
        const mgfx::math::vec4& warmTint,
        const mgfx::math::vec4& backdropTint,
        const ProceduralLightField& lightField,
        float uvScale = 0.5f) {
        if (halfSpanX <= 0.25f || halfSpanZ <= 0.25f || wellHeight <= 0.05f) return;

        const float cOuter = std::clamp(chamfer, 0.08f, 0.85f * std::min(halfSpanX, halfSpanZ));
        const float inset  = std::min(0.32f, 0.22f * std::min(halfSpanX, halfSpanZ));
        const float inHX   = halfSpanX - inset;
        const float inHZ   = halfSpanZ - inset;
        const float cInner = std::clamp(cOuter * 0.82f, 0.05f, 0.85f * std::min(inHX, inHZ));
        const float yTop   = yCeiling + wellHeight;

        // 8 CCW vertices in XZ (when viewed from +Y looking down)
        const std::array<mgfx::math::vec2, 8> botXZ = {{
            {centerX - halfSpanX + cOuter, centerZ + halfSpanZ},
            {centerX + halfSpanX - cOuter, centerZ + halfSpanZ},
            {centerX + halfSpanX,          centerZ + halfSpanZ - cOuter},
            {centerX + halfSpanX,          centerZ - halfSpanZ + cOuter},
            {centerX + halfSpanX - cOuter, centerZ - halfSpanZ},
            {centerX - halfSpanX + cOuter, centerZ - halfSpanZ},
            {centerX - halfSpanX,          centerZ - halfSpanZ + cOuter},
            {centerX - halfSpanX,          centerZ + halfSpanZ - cOuter},
        }};

        const std::array<mgfx::math::vec2, 8> topXZ = {{
            {centerX - inHX + cInner, centerZ + inHZ},
            {centerX + inHX - cInner, centerZ + inHZ},
            {centerX + inHX,          centerZ + inHZ - cInner},
            {centerX + inHX,          centerZ - inHZ + cInner},
            {centerX + inHX - cInner, centerZ - inHZ},
            {centerX - inHX + cInner, centerZ - inHZ},
            {centerX - inHX,          centerZ - inHZ + cInner},
            {centerX - inHX,          centerZ + inHZ - cInner},
        }};

        // 1. 8 inward-facing sloped coffer walls rising from yCeiling to yTop
        for (std::size_t i = 0; i < 8u; ++i) {
            const std::size_t next = (i + 1u) % 8u;
            const mgfx::math::vec2 edge = botXZ[next] - botXZ[i];
            const float len = glm::length(edge);
            if (len <= 1e-5f) continue;
            // Inward-and-downward normal facing into the dojo hall
            const mgfx::math::vec2 inXZ(-edge.y / len, edge.x / len);
            const mgfx::math::vec3 wallNormal = safeNormalize(
                mgfx::math::vec3(inXZ.x, -0.42f, inXZ.y));

            // Winding viewed from inside the room looking up: bot[next] -> bot[i] -> top[i] -> top[next]
            appendMetricQuad(
                outFrameMesh,
                {botXZ[next].x, yCeiling, botXZ[next].y},
                {botXZ[i].x,    yCeiling, botXZ[i].y},
                {topXZ[i].x,    yTop,     topXZ[i].y},
                {topXZ[next].x, yTop,     topXZ[next].y},
                wallNormal,
                frameTint,
                lightField,
                uvScale);
        }

        // 2. Top downward-facing (-Y) 8-gon orbital space backdrop pane
        const mgfx::math::vec3 downNormal(0.0f, -1.0f, 0.0f);
        const std::uint32_t baseIdx = static_cast<std::uint32_t>(outBackdropMesh.vertices.size());
        for (std::size_t i = 0; i < 8u; ++i) {
            const float u = 0.5f + 0.5f * ((topXZ[i].x - centerX) / std::max(inHX, 1e-3f));
            const float v = 0.5f + 0.5f * ((topXZ[i].y - centerZ) / std::max(inHZ, 1e-3f));
            pushVertex(
                outBackdropMesh,
                {topXZ[i].x, yTop - 0.01f, topXZ[i].y},
                downNormal,
                {u, v},
                backdropTint,
                {1.0f, 0.0f, 0.0f},
                {0.0f, 0.0f, 1.0f});
        }
        // Reverse fan order (0, i+1, i) so normal points -Y (downward into room)
        for (std::uint32_t i = 1; i + 1u < 8u; ++i) {
            pushTriangle(outBackdropMesh, baseIdx, baseIdx + i + 1u, baseIdx + i);
        }

        // 3. *Kumiko* cruciform & octagonal skylight mullion bars just below yTop
        const float mullionY0 = yTop - 0.08f;
        const float mullionY1 = yTop - 0.015f;
        const float barHW     = 0.038f;
        appendBox(
            outWarmMesh,
            {centerX - inHX, mullionY0, centerZ - barHW},
            {centerX + inHX, mullionY1, centerZ + barHW},
            warmTint,
            lightField,
            uvScale,
            true,
            false);
        appendBox(
            outWarmMesh,
            {centerX - barHW, mullionY0, centerZ - inHZ},
            {centerX + barHW, mullionY1, centerZ + inHZ},
            warmTint,
            lightField,
            uvScale,
            true,
            false);
        // Inner rectangular shoji frame collar inside the oculus well
        const float ringX = 0.52f * inHX;
        const float ringZ = 0.52f * inHZ;
        appendBox(outWarmMesh, {centerX - ringX, mullionY0, centerZ - ringZ - barHW}, {centerX + ringX, mullionY1, centerZ - ringZ + barHW}, warmTint, lightField, uvScale, true, false);
        appendBox(outWarmMesh, {centerX - ringX, mullionY0, centerZ + ringZ - barHW}, {centerX + ringX, mullionY1, centerZ + ringZ + barHW}, warmTint, lightField, uvScale, true, false);
        appendBox(outWarmMesh, {centerX - ringX - barHW, mullionY0, centerZ - ringZ}, {centerX - ringX + barHW, mullionY1, centerZ + ringZ}, warmTint, lightField, uvScale, true, false);
        appendBox(outWarmMesh, {centerX + ringX - barHW, mullionY0, centerZ - ringZ}, {centerX + ringX + barHW, mullionY1, centerZ + ringZ}, warmTint, lightField, uvScale, true, false);
    }

    // Emits a low cambered Zen footbridge (`Soribashi` / cyber-timber walkway)
    // spanning laterally along X in `[xMin, xMax]` centered at `zCenter` across a
    // peripheral *Kare-sansui* raked Zen gravel basin.
    // Parabolic arch profile: y(u) = yBase + archRise * (1 - (2u - 1)^2), u in [0, 1].
    static void appendCamberedZenBridgeX(
        mgfx::scene::MeshData& outFrameMesh,
        mgfx::scene::MeshData& outPlankMesh,
        float xMin,
        float xMax,
        float zCenter,
        float bridgeWidth,
        float yBase,
        float archRise,
        std::uint32_t plankCount,
        const mgfx::math::vec4& frameTint,
        const mgfx::math::vec4& plankTint,
        const ProceduralLightField& lightField,
        float uvScale = 0.5f) {
        if (xMax <= xMin + 0.18f || bridgeWidth <= 0.18f) return;

        const std::uint32_t clampedPlanks = std::clamp(plankCount, 3u, 16u);
        const float spanX = xMax - xMin;
        const float halfW = 0.5f * bridgeWidth;
        const float z0    = zCenter - halfW;
        const float z1    = zCenter + halfW;

        // 1. Two longitudinal stringer beams + low side curb rails (`outFrameMesh`)
        const float stringerW = std::min(0.055f, 0.14f * bridgeWidth);
        const std::uint32_t archSegs = 4u;
        for (std::uint32_t s = 0; s < archSegs; ++s) {
            const float u0 = static_cast<float>(s) / static_cast<float>(archSegs);
            const float u1 = static_cast<float>(s + 1u) / static_cast<float>(archSegs);
            const float um = 0.5f * (u0 + u1);
            const float sx0 = xMin + u0 * spanX;
            const float sx1 = xMin + u1 * spanX;
            const float archY = yBase + archRise * (1.0f - (2.0f * um - 1.0f) * (2.0f * um - 1.0f));
            // Fore & aft stringer segments
            appendBox(
                outFrameMesh,
                {sx0, yBase - 0.01f, z0},
                {sx1, archY + 0.045f, z0 + stringerW},
                frameTint,
                lightField,
                uvScale,
                false,
                true);
            appendBox(
                outFrameMesh,
                {sx0, yBase - 0.01f, z1 - stringerW},
                {sx1, archY + 0.045f, z1},
                frameTint,
                lightField,
                uvScale,
                false,
                true);
        }

        // 2. Discrete cambered transverse deck planks (`outPlankMesh`)
        const float slotSpanX = spanX / static_cast<float>(clampedPlanks);
        const float plankHalfX = 0.39f * slotSpanX;
        const float plankThick = 0.024f;
        for (std::uint32_t p = 0; p < clampedPlanks; ++p) {
            const float u = (static_cast<float>(p) + 0.5f) / static_cast<float>(clampedPlanks);
            const float px = xMin + u * spanX;
            const float py = yBase + archRise * (1.0f - (2.0f * u - 1.0f) * (2.0f * u - 1.0f));
            appendBox(
                outPlankMesh,
                {px - plankHalfX, py,              z0 + 0.5f * stringerW},
                {px + plankHalfX, py + plankThick, z1 - 0.5f * stringerW},
                plankTint,
                lightField,
                uvScale,
                false,
                true);
        }
    }

    // Computes an exact AABB-seeded minimal bounding sphere over `mesh.indices[firstIndex .. endIndex)`
    // and appends a `mgfx::scene::MeshChunk` for per-bay static frustum culling.
    static void appendIndexedRangeChunk(
        mgfx::scene::MeshData& mesh,
        std::uint32_t firstIndex,
        std::uint32_t endIndex) {
        if (endIndex <= firstIndex || endIndex > mesh.indices.size()) return;
        const std::uint32_t count = endIndex - firstIndex;
        if (count < 3u || (count % 3u) != 0u) return;

        mgfx::math::vec3 bMin(1e30f);
        mgfx::math::vec3 bMax(-1e30f);
        bool anyValid = false;

        for (std::uint32_t i = firstIndex; i < endIndex; ++i) {
            const std::uint32_t vIdx = mesh.indices[i];
            if (vIdx >= mesh.vertices.size()) continue;
            const mgfx::math::vec3& p = mesh.vertices[vIdx].position;
            bMin = glm::min(bMin, p);
            bMax = glm::max(bMax, p);
            anyValid = true;
        }
        if (!anyValid) return;

        const mgfx::math::vec3 center = 0.5f * (bMin + bMax);
        float maxRadiusSq = 0.0f;
        for (std::uint32_t i = firstIndex; i < endIndex; ++i) {
            const std::uint32_t vIdx = mesh.indices[i];
            if (vIdx >= mesh.vertices.size()) continue;
            const mgfx::math::vec3 d = mesh.vertices[vIdx].position - center;
            maxRadiusSq = std::max(maxRadiusSq, glm::dot(d, d));
        }

        mgfx::scene::MeshChunk chunk{};
        chunk.firstIndex = firstIndex;
        chunk.indexCount = count;
        chunk.bounds.center = center;
        chunk.bounds.radius = std::sqrt(std::max(0.0f, maxRadiusSq)) + 1e-4f;
        mesh.chunks.push_back(chunk);
    }

    // Ensures `mesh.chunks` covers the entire index buffer if no sub-chunks
    // were explicitly recorded, or closes any trailing un-chunked index suffix.
    static void finalizeMeshChunks(mgfx::scene::MeshData& mesh) {
        if (mesh.indices.empty()) return;
        std::uint32_t coveredEnd = 0u;
        if (!mesh.chunks.empty()) {
            const auto& last = mesh.chunks.back();
            coveredEnd = last.firstIndex + last.indexCount;
        }
        if (coveredEnd < static_cast<std::uint32_t>(mesh.indices.size())) {
            appendIndexedRangeChunk(
                mesh, coveredEnd, static_cast<std::uint32_t>(mesh.indices.size()));
        }
    }

    // Appends `src` into `dst`, rebasing `src.indices` by `dst.vertices.size()`
    // and `src.chunks` by `dst.indices.size()` so `dst.chunks` remains a complete,
    // gap-free triangle partition (`vk::Mesh::hasCompleteTriangleChunkPartition()`).
    static void appendMeshData(
        mgfx::scene::MeshData& dst,
        const mgfx::scene::MeshData& src) {
        if (src.vertices.empty() || src.indices.empty()) return;
        finalizeMeshChunks(dst);

        const auto vertexOffset = static_cast<std::uint32_t>(dst.vertices.size());
        const auto indexOffset  = static_cast<std::uint32_t>(dst.indices.size());

        dst.vertices.insert(dst.vertices.end(), src.vertices.begin(), src.vertices.end());
        dst.indices.reserve(dst.indices.size() + src.indices.size());
        for (const std::uint32_t idx : src.indices) {
            dst.indices.push_back(idx + vertexOffset);
        }

        if (!src.chunks.empty()) {
            dst.chunks.reserve(dst.chunks.size() + src.chunks.size());
            for (auto chunk : src.chunks) {
                chunk.firstIndex += indexOffset;
                dst.chunks.push_back(chunk);
            }
            finalizeMeshChunks(dst);
        } else {
            appendIndexedRangeChunk(
                dst, indexOffset, static_cast<std::uint32_t>(dst.indices.size()));
        }
    }

    // ── 9. Tapered Braided Cyber-Shimenawa Rope & Zigzag Shide Streamers ────
    // Synthesizes a catenary-draped Shinto/Zen sacred rope (`ropeMesh`) across
    // `x in [-spanHalfX, +spanHalfX]` at `(anchorY, zCenter)` with a parabolic
    // Shinto thickness taper `r(u) = midRadius * (0.36 + 0.64 * sin(pi * u))`,
    // 3-strand helical braid modulation, twin haunch clamp collars, and `shideCount`
    // suspended 4-fold geometric zigzag *Shide* purification streamers (`shideMesh`).
    static void appendCyberShimenawaSpanX(
        mgfx::scene::MeshData& ropeMesh,
        mgfx::scene::MeshData& shideMesh,
        float spanHalfX,
        float anchorY,
        float zCenter,
        float sagDepth,
        float midRadius,
        std::uint32_t shideCount,
        const mgfx::math::vec4& ropeColor,
        const mgfx::math::vec4& shideColor,
        const ProceduralLightField& lightField = {},
        float uvScale = 1.0f) {
        if (spanHalfX <= 0.25f || midRadius <= 1e-4f) return;

        constexpr float kPi = 3.14159265358979323846f;
        constexpr std::uint32_t kAxialSegments = 12u;
        constexpr std::uint32_t kRadialSides   = 6u;

        auto evalCatenaryY = [&](float u) noexcept -> float {
            return anchorY - sagDepth * 4.0f * u * (1.0f - u);
        };
        auto evalTaperRadius = [&](float u) noexcept -> float {
            return midRadius * (0.36f + 0.64f * std::sin(kPi * std::clamp(u, 0.0f, 1.0f)));
        };

        // 1. Braided tapered catenary rope tube along X
        for (std::uint32_t seg = 0; seg < kAxialSegments; ++seg) {
            const float u0 = static_cast<float>(seg) / static_cast<float>(kAxialSegments);
            const float u1 = static_cast<float>(seg + 1u) / static_cast<float>(kAxialSegments);
            const float x0 = -spanHalfX + (2.0f * spanHalfX) * u0;
            const float x1 = -spanHalfX + (2.0f * spanHalfX) * u1;
            const float y0 = evalCatenaryY(u0);
            const float y1 = evalCatenaryY(u1);
            const float r0 = evalTaperRadius(u0);
            const float r1 = evalTaperRadius(u1);
            const float twist0 = 6.0f * kPi * u0;
            const float twist1 = 6.0f * kPi * u1;

            for (std::uint32_t s = 0; s < kRadialSides; ++s) {
                const float a0 = (static_cast<float>(s) / static_cast<float>(kRadialSides)) * (2.0f * kPi);
                const float a1 = (static_cast<float>(s + 1u) / static_cast<float>(kRadialSides)) * (2.0f * kPi);

                const float braid00 = 1.0f + 0.10f * std::cos(3.0f * a0 - twist0);
                const float braid01 = 1.0f + 0.10f * std::cos(3.0f * a1 - twist0);
                const float braid11 = 1.0f + 0.10f * std::cos(3.0f * a1 - twist1);
                const float braid10 = 1.0f + 0.10f * std::cos(3.0f * a0 - twist1);

                const mgfx::math::vec3 n0(0.0f, std::cos(a0), std::sin(a0));
                const mgfx::math::vec3 n1(0.0f, std::cos(a1), std::sin(a1));
                const mgfx::math::vec3 nMid = safeNormalize(0.5f * (n0 + n1));

                const mgfx::math::vec3 p00 = mgfx::math::vec3(x0, y0, zCenter) + n0 * (r0 * braid00);
                const mgfx::math::vec3 p01 = mgfx::math::vec3(x0, y0, zCenter) + n1 * (r0 * braid01);
                const mgfx::math::vec3 p11 = mgfx::math::vec3(x1, y1, zCenter) + n1 * (r1 * braid11);
                const mgfx::math::vec3 p10 = mgfx::math::vec3(x1, y1, zCenter) + n0 * (r1 * braid10);

                appendMetricQuad(ropeMesh, p00, p01, p11, p10, nMid, ropeColor, lightField, uvScale);
            }
        }

        // 2. Twin Shimenawa-musubi haunch clamp collars at u = 0.05 and u = 0.95
        for (const float uClamp : {0.05f, 0.95f}) {
            const float xC = -spanHalfX + (2.0f * spanHalfX) * uClamp;
            const float yC = evalCatenaryY(uClamp);
            const float rC = evalTaperRadius(uClamp) * 1.45f;
            appendBox(
                ropeMesh,
                {xC - 0.045f, yC - rC, zCenter - rC},
                {xC + 0.045f, yC + rC + 0.08f, zCenter + rC},
                ropeColor, lightField, uvScale);
        }

        // 3. Suspended 4-fold geometric zigzag Shide purification streamers
        const std::uint32_t clampedShide = std::min(shideCount, 9u);
        for (std::uint32_t k = 0; k < clampedShide; ++k) {
            const float u = 0.18f + 0.64f * (static_cast<float>(k) + 0.5f) /
                                        static_cast<float>(std::max(1u, clampedShide));
            const float xTop = -spanHalfX + (2.0f * spanHalfX) * u;
            const float yTop = evalCatenaryY(u) - evalTaperRadius(u) * 0.85f;

            constexpr std::uint32_t kFolds = 4u;
            constexpr float kFoldStepY = 0.095f;
            constexpr float kRibbonHalfW = 0.028f;

            float curX = xTop;
            float curY = yTop;
            float curZ = zCenter;
            for (std::uint32_t f = 0; f < kFolds; ++f) {
                const float dirSign = (f % 2u == 0u) ? 1.0f : -1.0f;
                const float nextX = curX + dirSign * 0.052f;
                const float nextY = curY - kFoldStepY;
                const float nextZ = zCenter + dirSign * 0.012f;
                const float wScale = 1.0f - 0.12f * static_cast<float>(f);
                const float halfW = kRibbonHalfW * wScale;

                const mgfx::math::vec3 topL(curX - halfW, curY, curZ);
                const mgfx::math::vec3 topR(curX + halfW, curY, curZ);
                const mgfx::math::vec3 botR(nextX + halfW, nextY, nextZ);
                const mgfx::math::vec3 botL(nextX - halfW, nextY, nextZ);

                // Emit both +Z and -Z faces so the Shide streamer is visible from both directions
                appendMetricQuad(
                    shideMesh, topL, botL, botR, topR,
                    {0.0f, 0.0f, 1.0f}, shideColor, lightField, uvScale);
                appendMetricQuad(
                    shideMesh, topR, botR, botL, topL,
                    {0.0f, 0.0f, -1.0f}, shideColor, lightField, uvScale);

                curX = nextX;
                curY = nextY;
                curZ = nextZ;
            }
        }
    }
};

}  // namespace mdojo::procedural
