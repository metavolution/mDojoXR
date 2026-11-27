#include "render/forest/ForestBotanyGeometry.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "assets/style/SurfaceRecipe.h"
#include "render/forest/ForestNoiseField.h"
#include "render/forest/ForestProceduralTextures.h"

namespace mdojo::forest {
namespace {

using namespace mgfx;

constexpr float kPi    = 3.14159265359f;
constexpr float kTwoPi = 6.28318530718f;

[[nodiscard]] math::vec3 safeNormalize(
    const math::vec3& v,
    const math::vec3& fallback = math::vec3(0.0f, 1.0f, 0.0f)) noexcept {
    const float lenSq = glm::dot(v, v);
    if (lenSq > 1e-10f && std::isfinite(lenSq)) {
        return v * (1.0f / std::sqrt(lenSq));
    }
    return fallback;
}

[[nodiscard]] math::vec4 makeValidTangent(
    const math::vec3& unitNormal,
    const math::vec3& tangentHint = math::vec3(1.0f, 0.0f, 0.0f)) noexcept {
    math::vec3 t = tangentHint - unitNormal * glm::dot(unitNormal, tangentHint);
    const float lenSq = glm::dot(t, t);
    if (lenSq > 1e-6f && std::isfinite(lenSq)) {
        t *= (1.0f / std::sqrt(lenSq));
    } else {
        const math::vec3 axis =
            (std::fabs(unitNormal.y) < 0.85f) ? math::vec3(0.0f, 1.0f, 0.0f)
                                              : math::vec3(1.0f, 0.0f, 0.0f);
        t = safeNormalize(glm::cross(axis, unitNormal), math::vec3(1.0f, 0.0f, 0.0f));
    }
    return math::vec4(t.x, t.y, t.z, 1.0f);
}

void pushVertex(scene::MeshData& mesh,
                const math::vec3& pos,
                const math::vec3& rawNormal,
                const math::vec2& uv,
                const math::vec4& color,
                const math::vec3& tangentHint = math::vec3(1.0f, 0.0f, 0.0f)) {
    const math::vec3 n = safeNormalize(rawNormal);
    scene::Vertex v{};
    v.position = pos;
    v.normal   = n;
    v.uv       = uv;
    v.color    = color;
    v.tangent  = makeValidTangent(n, tangentHint);
    mesh.vertices.push_back(v);
}

// Enforces outward-facing CCW winding relative to the vertex normals so
// closed volumes and terrain surfaces never suffer inverted back-face culling.
void pushTriangle(scene::MeshData& mesh,
                  std::uint32_t i0,
                  std::uint32_t i1,
                  std::uint32_t i2) {
    if (i0 == i1 || i1 == i2 || i0 == i2) return;
    if (i0 >= mesh.vertices.size() || i1 >= mesh.vertices.size() || i2 >= mesh.vertices.size()) {
        return;
    }
    const math::vec3& p0 = mesh.vertices[i0].position;
    const math::vec3& p1 = mesh.vertices[i1].position;
    const math::vec3& p2 = mesh.vertices[i2].position;
    const math::vec3 areaVec = glm::cross(p1 - p0, p2 - p0);
    if (glm::dot(areaVec, areaVec) <= 1e-11f) return;

    const math::vec3 avgNormal =
        mesh.vertices[i0].normal + mesh.vertices[i1].normal + mesh.vertices[i2].normal;
    if (glm::dot(areaVec, avgNormal) < 0.0f) {
        std::swap(i1, i2);
    }

    mesh.indices.push_back(i0);
    mesh.indices.push_back(i1);
    mesh.indices.push_back(i2);
}

void pushQuad(scene::MeshData& mesh,
              std::uint32_t i0,
              std::uint32_t i1,
              std::uint32_t i2,
              std::uint32_t i3) {
    pushTriangle(mesh, i0, i1, i2);
    pushTriangle(mesh, i0, i2, i3);
}

scene::MeshData makeEmptyMesh(const char* name) {
    scene::MeshData mesh;
    mesh.name              = name;
    mesh.sourceHasNormals  = true;
    mesh.sourceHasUv0      = true;
    mesh.sourceHasTangents = true;
    mesh.sourceHasColors   = true;
    return mesh;
}

[[nodiscard]] math::mat4 makeScatterInstanceMatrix(
    const ForestScatterInstance& inst) noexcept {
    math::mat4 m = glm::translate(math::mat4(1.0f), inst.position);
    m = glm::rotate(m, inst.rotationY, math::vec3(0.0f, 1.0f, 0.0f));
    if (std::fabs(inst.tiltRadians) > 1e-4f) {
        m = glm::rotate(m, inst.tiltRadians, math::vec3(0.0f, 0.0f, 1.0f));
    }
    m = glm::scale(m, inst.scale);
    return m;
}

// ----------------------------------------------------------------------------
// 1. Spatially Chunked Valley Terrain & Winding Dirt Footpath Sector Mesh
// ----------------------------------------------------------------------------
scene::MeshData buildTerrainSectorMesh(
    const ForestWorldField& field,
    const ForestBounceLightField& bounceField,
    const ForestBotanyBuildConfig& cfg,
    std::uint32_t sectorX,
    std::uint32_t sectorZ,
    std::uint32_t numSectorsX,
    std::uint32_t numSectorsZ,
    const char* meshName) {
    scene::MeshData mesh = makeEmptyMesh(meshName);

    const std::uint32_t totalNx = std::max(8u, cfg.terrainGridX);
    const std::uint32_t totalNz = std::max(8u, cfg.terrainGridZ);

    const std::uint32_t ixStart = (totalNx * sectorX) / numSectorsX;
    const std::uint32_t ixEnd   = (totalNx * (sectorX + 1u)) / numSectorsX;
    const std::uint32_t izStart = (totalNz * sectorZ) / numSectorsZ;
    const std::uint32_t izEnd   = (totalNz * (sectorZ + 1u)) / numSectorsZ;

    const std::uint32_t nx = std::max(1u, ixEnd - ixStart);
    const std::uint32_t nz = std::max(1u, izEnd - izStart);

    mesh.vertices.reserve(static_cast<std::size_t>(nx + 1u) * (nz + 1u));
    mesh.indices.reserve(static_cast<std::size_t>(nx) * nz * 6u);

    const std::uint32_t seed = field.config().seed;

    for (std::uint32_t iz = izStart; iz <= izEnd; ++iz) {
        const float tz = static_cast<float>(iz) / static_cast<float>(totalNz);
        const float z  = cfg.terrainMinZ + tz * (cfg.terrainMaxZ - cfg.terrainMinZ);

        for (std::uint32_t ix = ixStart; ix <= ixEnd; ++ix) {
            const float tx = static_cast<float>(ix) / static_cast<float>(totalNx);
            const float x  = cfg.terrainMinX + tx * (cfg.terrainMaxX - cfg.terrainMinX);

            const ForestWorldCell cell = field.sampleCell(x, z);

            // Micro-scale soil pebble & moss variation
            const float microNoise =
                0.5f + 0.5f * fbm2D(x * 1.9f, z * 1.9f, 3, 2.0f, 0.5f, seed + 401u);
            const float finePebble =
                0.5f + 0.5f * noise2D(x * 5.2f, z * 5.2f, seed + 409u);

            // Palette anchors (linear RGB):
            //  - Worn dirt trail center: warm sienna-ochre earth & mineral grit
            const math::vec3 dirtCenterColor =
                glm::mix(math::vec3(0.30f, 0.18f, 0.10f),
                         math::vec3(0.46f, 0.31f, 0.17f),
                         0.55f * microNoise + 0.45f * finePebble);
            //  - Trail shoulder / verge: golden sandy loam transitioning into clover moss
            const math::vec3 vergeLoamColor(0.28f, 0.26f, 0.12f);
            //  - Sunlit clearing meadow floor: vibrant emerald-clover & chartreuse moss
            const math::vec3 sunlitMeadowColor =
                glm::mix(math::vec3(0.10f, 0.31f, 0.08f),
                         math::vec3(0.24f, 0.50f, 0.13f),
                         microNoise);
            //  - Shaded forest perimeter floor: deep pine/leaf-litter umber & bryophyte green
            const math::vec3 understoryFloorColor =
                glm::mix(math::vec3(0.06f, 0.14f, 0.05f),
                         math::vec3(0.12f, 0.24f, 0.08f),
                         cell.moisture);

            // Blend clearing meadow vs perimeter forest understory
            math::vec3 offPathColor =
                glm::mix(understoryFloorColor, sunlitMeadowColor, cell.clearing);

            // Boost velvety green moss around boulder bases and moist hollows
            const float mossBoost =
                std::clamp(0.55f * cell.boulderProximity + 0.35f * cell.moisture, 0.0f, 1.0f);
            offPathColor = glm::mix(offPathColor, math::vec3(0.14f, 0.44f, 0.13f), mossBoost * 0.65f);

            // Apply canopy shade dappling
            const float sunDapple = 1.0f - 0.42f * cell.canopyShade;
            offPathColor *= sunDapple;

            // Transition smoothly from worn dirt footpath center -> verge loam -> meadow moss
            const float shoulderBand =
                smoothstep01(0.15f, 0.55f, cell.pathMask) * (1.0f - smoothstep01(0.55f, 0.92f, cell.pathMask));
            math::vec3 groundColor = glm::mix(dirtCenterColor, offPathColor, cell.pathMask);
            groundColor = glm::mix(groundColor, vergeLoamColor, shoulderBand * 0.52f);

            // Optional authored color bake. Original Lichtung uses direct colony
            // lighting and leaves this off, so surface reflectance stays bounded.
            if (cfg.terrainFlowerBounceGain > 0.0f) {
                groundColor += bounceField.evalGroundBounce(cell.position, cell.normal) *
                    cfg.terrainFlowerBounceGain;
            }

            // Metric UV coordinates (0.65 UV units per metre for fine soil/moss normal detail)
            const math::vec2 uv(x * 0.65f, z * 0.65f);
            pushVertex(mesh,
                       cell.position,
                       cell.normal,
                       uv,
                       math::vec4(groundColor, 1.0f),
                       math::vec3(1.0f, 0.0f, 0.0f));
        }
    }

    const std::uint32_t stride = nx + 1u;
    for (std::uint32_t iz = 0; iz < nz; ++iz) {
        for (std::uint32_t ix = 0; ix < nx; ++ix) {
            const std::uint32_t i00 = iz * stride + ix;
            const std::uint32_t i10 = i00 + 1u;
            const std::uint32_t i01 = (iz + 1u) * stride + ix;
            const std::uint32_t i11 = i01 + 1u;
            pushTriangle(mesh, i00, i01, i11);
            pushTriangle(mesh, i00, i11, i10);
        }
    }

    return mesh;
}

// ----------------------------------------------------------------------------
// 2. Translucent Horizon Treeline & Valley Mist Skirt (AlphaMode::Blend)
// ----------------------------------------------------------------------------
// Uses AlphaMode::Blend so ShadowPass NEVER renders it into the directional
// shadow cascades. Provides distant forest ridge depth and valley mist haze.
scene::MeshData buildBackdropDomeMesh(const ForestWorldField& field) {
    scene::MeshData mesh = makeEmptyMesh("forest-lichtung-mist-backdrop");

    constexpr std::uint32_t kAzimuthSegments = 48u;
    constexpr std::uint32_t kElevationRings  = 10u;
    constexpr float kDomeRadius              = 34.0f;
    const math::vec3 domeCenter(0.0f, field.config().baseFloorY - 0.8f, -5.0f);
    const math::vec3 sunDir = safeNormalize(math::vec3(-0.36f, 0.68f, 0.64f));
    const std::uint32_t seed = field.config().seed;

    for (std::uint32_t iy = 0; iy <= kElevationRings; ++iy) {
        const float v = static_cast<float>(iy) / static_cast<float>(kElevationRings);
        // Horizon treeline skirt from -0.05 rad to +0.34 rad (~20 deg elevation)
        const float phi = -0.05f + v * 0.39f;
        const float cosPhi = std::cos(phi);
        const float sinPhi = std::sin(phi);

        for (std::uint32_t ix = 0; ix <= kAzimuthSegments; ++ix) {
            const float u = static_cast<float>(ix) / static_cast<float>(kAzimuthSegments);
            const float theta = u * kTwoPi;
            const float cosTheta = std::cos(theta);
            const float sinTheta = std::sin(theta);

            const math::vec3 dir(cosPhi * cosTheta, sinPhi, cosPhi * sinTheta);
            const math::vec3 pos = domeCenter + dir * kDomeRadius;
            const math::vec3 inwardNormal = -dir;
            const math::vec3 tangentHint(-sinTheta, 0.0f, cosTheta);

            // Distant evergreen/deciduous forest ridge silhouette height along azimuth
            const float ridgeNoise =
                0.5f + 0.5f * fbm2D(cosTheta * 3.2f, sinTheta * 3.2f, 4, 2.0f, 0.5f, seed + 809u);
            const float treelineHeight = 0.38f + 0.42f * ridgeNoise;
            const float isTreeline = 1.0f - smoothstep01(treelineHeight - 0.10f, treelineHeight + 0.12f, v);

            // Distant forest ridge silhouette with atmospheric blue-green aerial perspective
            const math::vec3 deepPineSilhouette(0.04f, 0.10f, 0.07f);
            const math::vec3 mistyRidgeCrest(0.11f, 0.22f, 0.18f);
            math::vec3 finalCol =
                glm::mix(deepPineSilhouette, mistyRidgeCrest, smoothstep01(0.0f, treelineHeight, v));

            // Warm golden-amber sun scattering haze filtering through the distant trees
            const float sunDot = std::max(0.0f, glm::dot(dir, sunDir));
            const float sunHaze = std::pow(sunDot, 4.0f) * 0.45f + std::pow(sunDot, 1.6f) * 0.18f;
            finalCol += math::vec3(0.58f, 0.45f, 0.22f) * sunHaze;

            // Ground-hugging valley mist band near the base of the distant treeline
            const float mistBand = std::exp(-std::pow((v - 0.18f) / 0.16f, 2.0f));
            finalCol += math::vec3(0.09f, 0.17f, 0.14f) * mistBand;

            // Smooth alpha fade above the distant treeline so it blends into the sky
            const float alpha = std::clamp(isTreeline * 0.85f + mistBand * 0.35f, 0.0f, 0.88f) *
                                (1.0f - smoothstep01(0.78f, 1.0f, v));

            pushVertex(mesh, pos, inwardNormal, math::vec2(u, v), math::vec4(finalCol, alpha), tangentHint);
        }
    }

    const std::uint32_t ringStride = kAzimuthSegments + 1u;
    for (std::uint32_t iy = 0; iy < kElevationRings; ++iy) {
        for (std::uint32_t ix = 0; ix < kAzimuthSegments; ++ix) {
            const std::uint32_t i00 = iy * ringStride + ix;
            const std::uint32_t i10 = i00 + 1u;
            const std::uint32_t i01 = (iy + 1u) * ringStride + ix;
            const std::uint32_t i11 = i01 + 1u;
            pushTriangle(mesh, i00, i11, i01);
            pushTriangle(mesh, i00, i10, i11);
        }
    }

    return mesh;
}

// ----------------------------------------------------------------------------
// 2b. Translucent Crepuscular Sunbeam Shafts (God-Rays, AlphaMode::Blend)
// ----------------------------------------------------------------------------
// Crossed volumetric light-ribbon fins aligned with the canopy sun vector
// filtering down into the clearing glade.
scene::MeshData buildCrepuscularSunbeamsMesh(
    const ForestWorldField& field,
    std::size_t& outShaftCount) {
    scene::MeshData mesh = makeEmptyMesh("forest-lichtung-sunbeam-shafts");

    // Sun light direction (from sky toward ground): matches dojoForestVisualProfile lights[0]
    const math::vec3 sunRayDir = safeNormalize(math::vec3(0.36f, -0.68f, -0.64f));
    const math::vec3 upRay     = -sunRayDir;

    struct ShaftSpec {
        math::vec2 groundXZ;
        float width;
        float length;
        float alpha;
    };

    const std::array<ShaftSpec, 5> shafts = {{
        {{-1.6f, -5.2f}, 1.45f, 11.5f, 0.11f},
        {{ 1.2f, -6.8f}, 1.75f, 12.2f, 0.12f},
        {{-0.4f, -8.8f}, 2.10f, 13.0f, 0.10f},
        {{ 2.6f, -4.4f}, 1.25f, 10.8f, 0.09f},
        {{-2.9f, -7.5f}, 1.60f, 12.0f, 0.10f},
    }};
    outShaftCount = shafts.size();

    for (std::size_t i = 0; i < shafts.size(); ++i) {
        const auto& s = shafts[i];
        const float groundY = field.terrainHeight(s.groundXZ.x, s.groundXZ.y);
        const math::vec3 basePos(s.groundXZ.x, groundY + 0.15f, s.groundXZ.y);
        const math::vec3 topPos = basePos + upRay * s.length;

        // Two crossed perpendicular ribbon planes per shaft for wide viewing angles
        for (int plane = 0; plane < 2; ++plane) {
            const float angle = (plane == 0) ? 0.25f : (0.25f + 0.5f * kPi);
            const math::vec3 side = safeNormalize(
                glm::cross(upRay, math::vec3(std::cos(angle), 0.0f, std::sin(angle))));
            const math::vec3 normal = safeNormalize(glm::cross(side, upRay));

            constexpr std::uint32_t kSegsU = 4u;
            constexpr std::uint32_t kSegsV = 6u;
            const std::uint32_t vBase = static_cast<std::uint32_t>(mesh.vertices.size());

            for (std::uint32_t iv = 0; iv <= kSegsV; ++iv) {
                const float tv = static_cast<float>(iv) / static_cast<float>(kSegsV);
                const math::vec3 center = glm::mix(basePos, topPos, tv);
                // Cone widens gently as it descends into the clearing
                const float halfW = s.width * glm::mix(1.18f, 0.68f, tv);
                // Soft vertical fade at both ground contact and upper canopy entry
                const float vFade = smoothstep01(0.0f, 0.22f, tv) *
                                    (1.0f - smoothstep01(0.72f, 1.0f, tv));

                for (std::uint32_t iu = 0; iu <= kSegsU; ++iu) {
                    const float tu = static_cast<float>(iu) / static_cast<float>(kSegsU);
                    const float radial = (tu * 2.0f - 1.0f);
                    // Gaussian transverse beam profile
                    const float uFade = std::exp(-radial * radial * 2.6f);
                    const float alpha = s.alpha * uFade * vFade;

                    const math::vec3 pos = center + side * (radial * halfW);
                    // Warm golden-emerald sunlit aerosol scattering tint
                    const math::vec3 beamCol =
                        glm::mix(math::vec3(0.95f, 0.84f, 0.52f),
                                 math::vec3(1.15f, 0.96f, 0.66f),
                                 tv);

                    pushVertex(mesh, pos, normal, math::vec2(tu, tv),
                               math::vec4(beamCol, alpha), side);
                }
            }

            const std::uint32_t stride = kSegsU + 1u;
            for (std::uint32_t iv = 0; iv < kSegsV; ++iv) {
                for (std::uint32_t iu = 0; iu < kSegsU; ++iu) {
                    const std::uint32_t i00 = vBase + iv * stride + iu;
                    const std::uint32_t i10 = i00 + 1u;
                    const std::uint32_t i01 = vBase + (iv + 1u) * stride + iu;
                    const std::uint32_t i11 = i01 + 1u;
                    pushQuad(mesh, i00, i10, i11, i01);
                }
            }
        }
    }

    return mesh;
}

// ----------------------------------------------------------------------------
// 3. Local-Space Weathered Mossy Granite Boulder Prototypes (Outward-Normal Enforced)
// ----------------------------------------------------------------------------
scene::MeshData buildLocalBoulderPrototype(
    const char* meshName,
    std::uint32_t variantId,
    std::uint32_t seed) {
    scene::MeshData mesh = makeEmptyMesh(meshName);
    constexpr std::uint32_t kLatRings = 10u;
    constexpr std::uint32_t kLonSegs  = 14u;

    const std::uint32_t vSeed = seed + 3001u + variantId * 211u;

    auto evalBoulderSurface = [&](float theta, float phi) noexcept -> math::vec3 {
        const float sinPhi = std::sin(phi);
        const float cosPhi = std::cos(phi);
        const math::vec3 unitDir(
            sinPhi * std::cos(theta),
            cosPhi,
            sinPhi * std::sin(theta));

        // Combine 3D fBm + cellular Worley fracture facets for angular granite structure
        const math::vec3 sampleP = unitDir * 1.65f + math::vec3(static_cast<float>(variantId) * 1.37f);
        const float fbmDisp = fbm3D(sampleP, 3, 2.05f, 0.5f, vSeed + 19u);
        const WorleySample cell = worley3D(unitDir * 1.85f, vSeed + 47u);
        const float facetBevel = smoothstep01(0.02f, 0.38f, cell.f2 - cell.f1);

        const float radialScale =
            1.0f + 0.22f * fbmDisp - 0.14f * (1.0f - facetBevel);
        math::vec3 localPos = unitDir * radialScale;

        // Flatten bottom slightly so boulders sit with heavy geological stability
        if (localPos.y < -0.35f) {
            localPos.y = -0.35f + 0.35f * (localPos.y + 0.35f);
        }
        return localPos;
    };

    for (std::uint32_t iLat = 0; iLat <= kLatRings; ++iLat) {
        const float v = static_cast<float>(iLat) / static_cast<float>(kLatRings);
        const float phi = 0.04f + v * (kPi - 0.08f);

        for (std::uint32_t iLon = 0; iLon <= kLonSegs; ++iLon) {
            const float u = static_cast<float>(iLon) / static_cast<float>(kLonSegs);
            const float theta = u * kTwoPi;

            const math::vec3 pos = evalBoulderSurface(theta, phi);
            const math::vec3 posDTheta = evalBoulderSurface(theta + 0.05f, phi);
            const math::vec3 posDPhi   = evalBoulderSurface(theta, std::min(kPi - 0.02f, phi + 0.05f));

            const math::vec3 dU = posDTheta - pos;
            const math::vec3 dV = posDPhi - pos;
            const math::vec3 radialOut = safeNormalize(pos, math::vec3(0.0f, 1.0f, 0.0f));
            // Enforce strict outward-pointing normal: cross(dU, dV) aligned with radialOut
            math::vec3 normal = safeNormalize(glm::cross(dU, dV), radialOut);
            if (glm::dot(normal, radialOut) < 0.0f) {
                normal = -normal;
            }
            const math::vec3 tangentHint = safeNormalize(dU, math::vec3(1.0f, 0.0f, 0.0f));

            // Procedural Moss Blanket Mask M_moss:
            // Top-facing granite surfaces + moist basal collar accumulate thick emerald moss.
            const float hNorm = std::clamp(1.0f - v, 0.0f, 1.0f);
            const float mossNoise =
                fbm3D(pos * 1.9f, 3, 2.0f, 0.5f, vSeed + 91u);
            const float topMoss = std::max(0.0f, normal.y);
            const float basalMoisture = smoothstep01(0.0f, 0.35f, 1.0f - hNorm);
            const float mossMask = smoothstep01(
                0.32f,
                0.64f,
                0.64f * topMoss + 0.34f * basalMoisture + 0.25f * mossNoise);

            const float mineralGrain =
                0.5f + 0.5f * fbm3D(pos * 4.5f, 2, 2.1f, 0.5f, vSeed + 131u);
            const math::vec3 graniteColor =
                glm::mix(math::vec3(0.24f, 0.26f, 0.29f),
                         math::vec3(0.42f, 0.44f, 0.46f),
                         mineralGrain);
            const math::vec3 mossColor =
                glm::mix(math::vec3(0.10f, 0.30f, 0.09f),
                         math::vec3(0.22f, 0.48f, 0.15f),
                         0.5f + 0.5f * mossNoise);

            const math::vec3 vertexCol = glm::mix(graniteColor, mossColor, mossMask);

            pushVertex(mesh, pos, normal, math::vec2(u * 2.0f, v * 2.0f),
                       math::vec4(vertexCol, 1.0f), tangentHint);
        }
    }

    const std::uint32_t stride = kLonSegs + 1u;
    for (std::uint32_t iLat = 0; iLat < kLatRings; ++iLat) {
        for (std::uint32_t iLon = 0; iLon < kLonSegs; ++iLon) {
            const std::uint32_t i00 = iLat * stride + iLon;
            const std::uint32_t i10 = i00 + 1u;
            const std::uint32_t i01 = (iLat + 1u) * stride + iLon;
            const std::uint32_t i11 = i01 + 1u;
            pushTriangle(mesh, i00, i01, i11);
            pushTriangle(mesh, i00, i11, i10);
        }
    }
    return mesh;
}

// ----------------------------------------------------------------------------
// 4. Local-Space Perimeter Tree Prototype Builders (Root Anchored at (0,0,0))
// ----------------------------------------------------------------------------
// Authored in local space with root at (0,0,0) so `Engine::adopt()` compacts
// all instances into spatially zoned GPU batches and `inPosition.y` equals exact
// height above the root pivot for native GPU wind sway!
void appendCanopyFoliageLobe(
    scene::MeshData& canopyMesh,
    const math::vec3& center,
    const math::vec3& radii,
    std::uint32_t seed) {
    constexpr std::uint32_t kLat = 7u;
    constexpr std::uint32_t kLon = 10u;
    const std::uint32_t baseVertex = static_cast<std::uint32_t>(canopyMesh.vertices.size());

    auto evalPoint = [&](float theta, float phi) noexcept -> math::vec3 {
        const float sinPhi = std::sin(phi);
        const float cosPhi = std::cos(phi);
        const math::vec3 dir(sinPhi * std::cos(theta), cosPhi, sinPhi * std::sin(theta));
        const float billow =
            1.0f + 0.24f * fbm3D(dir * 2.1f, 3, 2.0f, 0.5f, seed + 313u);
        return center + dir * radii * billow;
    };

    for (std::uint32_t iLat = 0; iLat <= kLat; ++iLat) {
        const float v = static_cast<float>(iLat) / static_cast<float>(kLat);
        const float phi = 0.06f + v * (kPi - 0.12f);
        for (std::uint32_t iLon = 0; iLon <= kLon; ++iLon) {
            const float u = static_cast<float>(iLon) / static_cast<float>(kLon);
            const float theta = u * kTwoPi;

            const math::vec3 pos = evalPoint(theta, phi);
            const math::vec3 dU  = evalPoint(theta + 0.08f, phi) - pos;
            const math::vec3 dV  = evalPoint(theta, std::min(kPi - 0.03f, phi + 0.08f)) - pos;
            const math::vec3 radialOut = safeNormalize(pos - center, math::vec3(0.0f, 1.0f, 0.0f));
            math::vec3 normal = safeNormalize(glm::cross(dU, dV), radialOut);
            if (glm::dot(normal, radialOut) < 0.0f) {
                normal = -normal;
            }
            const math::vec3 tangentHint = safeNormalize(dU, math::vec3(1.0f, 0.0f, 0.0f));

            const float sunExposure = std::clamp(0.55f + 0.45f * normal.y - 0.20f * normal.z, 0.0f, 1.0f);
            const float leafNoise   = 0.5f + 0.5f * noise3D(pos * 1.8f, seed + 521u);
            const math::vec3 deepLeafColor(0.06f, 0.19f, 0.07f);
            const math::vec3 sunlitLeafColor(0.24f, 0.52f, 0.16f);
            const math::vec3 col =
                glm::mix(deepLeafColor, sunlitLeafColor, sunExposure * (0.75f + 0.25f * leafNoise));

            pushVertex(canopyMesh, pos, normal, math::vec2(u * 3.0f, v * 3.0f),
                       math::vec4(col, 1.0f), tangentHint);
        }
    }

    const std::uint32_t stride = kLon + 1u;
    for (std::uint32_t iLat = 0; iLat < kLat; ++iLat) {
        for (std::uint32_t iLon = 0; iLon < kLon; ++iLon) {
            const std::uint32_t i00 = baseVertex + iLat * stride + iLon;
            const std::uint32_t i10 = i00 + 1u;
            const std::uint32_t i01 = baseVertex + (iLat + 1u) * stride + iLon;
            const std::uint32_t i11 = i01 + 1u;
            pushTriangle(canopyMesh, i00, i01, i11);
            pushTriangle(canopyMesh, i00, i11, i10);
        }
    }
}

void appendBranchTube(
    scene::MeshData& trunkMesh,
    const math::vec3& pStart,
    const math::vec3& pMid,
    const math::vec3& pEnd,
    float rStart,
    float rEnd,
    std::uint32_t seed) {
    constexpr std::uint32_t kRings = 5u;
    constexpr std::uint32_t kSegs  = 7u;
    const std::uint32_t baseVertex = static_cast<std::uint32_t>(trunkMesh.vertices.size());

    auto evalSpine = [&](float t) noexcept -> math::vec3 {
        const float omt = 1.0f - t;
        return omt * omt * pStart + 2.0f * omt * t * pMid + t * t * pEnd;
    };

    for (std::uint32_t ir = 0; ir <= kRings; ++ir) {
        const float v = static_cast<float>(ir) / static_cast<float>(kRings);
        const math::vec3 center = evalSpine(v);
        const math::vec3 tangentSpine = safeNormalize(
            evalSpine(std::min(1.0f, v + 0.04f)) - evalSpine(std::max(0.0f, v - 0.04f)),
            math::vec3(0.0f, 1.0f, 0.0f));
        const math::vec3 refAxis =
            (std::fabs(tangentSpine.y) < 0.9f) ? math::vec3(0.0f, 1.0f, 0.0f)
                                               : math::vec3(1.0f, 0.0f, 0.0f);
        const math::vec3 sideX = safeNormalize(glm::cross(refAxis, tangentSpine));
        const math::vec3 sideZ = safeNormalize(glm::cross(tangentSpine, sideX));

        const float baseRadius = glm::mix(rStart, rEnd, std::pow(v, 0.78f));
        // Root buttress fluting near v = 0
        const float rootFlare = 1.0f + 0.42f * std::exp(-v * 5.5f);

        for (std::uint32_t is = 0; is <= kSegs; ++is) {
            const float u = static_cast<float>(is) / static_cast<float>(kSegs);
            const float theta = u * kTwoPi;
            const float cosT = std::cos(theta);
            const float sinT = std::sin(theta);

            const float flute = 1.0f + 0.14f * std::exp(-v * 4.0f) * std::cos(5.0f * theta);
            const float r = baseRadius * rootFlare * flute;
            const math::vec3 radialDir = sideX * cosT + sideZ * sinT;
            const math::vec3 pos = center + radialDir * r;
            const math::vec3 ringTangent = -sideX * sinT + sideZ * cosT;

            // Furrowed bark color with mossy basal skirt
            const float barkFurrow =
                0.5f + 0.5f * std::sin(theta * 14.0f + fbm2D(u * 4.0f, v * 6.0f, 2, 2.0f, 0.5f, seed) * 3.5f);
            const math::vec3 barkCol =
                glm::mix(math::vec3(0.15f, 0.10f, 0.06f),
                         math::vec3(0.30f, 0.21f, 0.14f),
                         barkFurrow);
            const float basalMoss = std::exp(-v * 3.8f) * (0.5f + 0.5f * cosT);
            const math::vec3 finalCol =
                glm::mix(barkCol, math::vec3(0.12f, 0.33f, 0.11f), std::clamp(basalMoss, 0.0f, 0.85f));

            pushVertex(trunkMesh, pos, radialDir, math::vec2(u * 2.0f, v * 4.0f),
                       math::vec4(finalCol, 1.0f), ringTangent);
        }
    }

    const std::uint32_t stride = kSegs + 1u;
    for (std::uint32_t ir = 0; ir < kRings; ++ir) {
        for (std::uint32_t is = 0; is < kSegs; ++is) {
            const std::uint32_t i00 = baseVertex + ir * stride + is;
            const std::uint32_t i10 = i00 + 1u;
            const std::uint32_t i01 = baseVertex + (ir + 1u) * stride + is;
            const std::uint32_t i11 = i01 + 1u;
            pushTriangle(trunkMesh, i00, i11, i01);
            pushTriangle(trunkMesh, i00, i10, i11);
        }
    }
}

void buildLocalTreePrototype(
    scene::MeshData& trunkMesh,
    scene::MeshData& canopyMesh,
    std::uint32_t variantId,
    std::uint32_t baseSeed) {
    const std::uint32_t vSeed = hashU32(baseSeed + variantId * 4099u + 73u);
    const float trunkHeight = 5.5f + 0.35f * static_cast<float>(variantId);
    const float trunkRadius = 0.33f + 0.03f * static_cast<float>(variantId % 2u);

    const float bendAngle = static_cast<float>(variantId) * 2.094f + 0.4f;
    const float bendX = std::cos(bendAngle) * 0.38f;
    const float bendZ = std::sin(bendAngle) * 0.38f;

    const math::vec3 pBase(0.0f, 0.0f, 0.0f);
    const math::vec3 pMid(bendX * 0.55f, trunkHeight * 0.52f, bendZ * 0.55f);
    const math::vec3 pTop(bendX, trunkHeight, bendZ);

    // Primary trunk rooted at (0, 0, 0)
    appendBranchTube(trunkMesh, pBase, pMid, pTop, trunkRadius, trunkRadius * 0.32f, vSeed);

    // Main crown foliage lobe at trunk apex
    appendCanopyFoliageLobe(
        canopyMesh,
        pTop + math::vec3(0.0f, 0.45f, 0.0f),
        math::vec3(2.15f, 1.55f, 2.15f),
        vSeed + 101u);

    // 3 secondary boughs + foliage lobes
    for (std::uint32_t b = 0; b < 3u; ++b) {
        const float bAngle = bendAngle + static_cast<float>(b) * (kTwoPi / 3.0f) + 0.35f;
        const float tAttach = 0.56f + 0.14f * static_cast<float>(b);
        const math::vec3 attachPos =
            glm::mix(pMid, pTop, (tAttach - 0.5f) * 2.0f);
        const float boughLen = 1.55f + 0.35f * static_cast<float>((b + variantId) % 2u);
        const math::vec3 bDir(std::cos(bAngle), 0.48f, std::sin(bAngle));
        const math::vec3 bEnd = attachPos + safeNormalize(bDir) * boughLen;
        const math::vec3 bMid = 0.5f * (attachPos + bEnd) + math::vec3(0.0f, 0.22f, 0.0f);

        appendBranchTube(
            trunkMesh,
            attachPos,
            bMid,
            bEnd,
            trunkRadius * 0.38f,
            trunkRadius * 0.14f,
            vSeed + 211u + b * 37u);

        appendCanopyFoliageLobe(
            canopyMesh,
            bEnd + math::vec3(0.0f, 0.20f, 0.0f),
            math::vec3(1.45f, 1.08f, 1.45f),
            vSeed + 307u + b * 53u);
    }
}

// ----------------------------------------------------------------------------
// 5. Local-Space Fern Rosette & Meadow Grass Prototype Builders (Root at (0,0,0))
// ----------------------------------------------------------------------------
scene::MeshData buildLocalFernPrototype(
    const char* meshName,
    std::uint32_t variantId,
    std::uint32_t baseSeed) {
    scene::MeshData mesh = makeEmptyMesh(meshName);
    constexpr std::uint32_t kFrondCount = 8u;
    constexpr std::uint32_t kSpineSegs  = 4u;
    constexpr float kGoldenAngle        = 2.39996323f;

    const float variantRot = static_cast<float>(variantId) * 1.15f;
    const math::vec3 warmBounceHint =
        (variantId == 0u) ? math::vec3(0.06f, 0.03f, 0.05f) : math::vec3(0.03f, 0.06f, 0.04f);

    for (std::uint32_t f = 0; f < kFrondCount; ++f) {
        const float azimuth = variantRot + static_cast<float>(f) * kGoldenAngle;
        const float frondLen = 0.52f + 0.16f * static_cast<float>((f + variantId) % 3u);
        const float archHeight = 0.26f + 0.07f * static_cast<float>((f + variantId) % 2u);
        const float maxHalfWidth = 0.11f;

        const math::vec3 radialDir(std::cos(azimuth), 0.0f, std::sin(azimuth));
        const math::vec3 sideDir(-std::sin(azimuth), 0.0f, std::cos(azimuth));

        const std::uint32_t baseVertex = static_cast<std::uint32_t>(mesh.vertices.size());

        for (std::uint32_t is = 0; is <= kSpineSegs; ++is) {
            const float s = static_cast<float>(is) / static_cast<float>(kSpineSegs);
            const float rDist = s * frondLen;
            const float yOff  = archHeight * (1.85f * s - 1.35f * s * s);
            const math::vec3 spinePos = radialDir * rDist + math::vec3(0.0f, yOff + 0.02f, 0.0f);

            const float pinnaProfile =
                std::max(0.14f, std::sin(kPi * std::pow(std::clamp(s, 0.04f, 0.96f), 0.65f)));
            const float halfW = maxHalfWidth * pinnaProfile;

            const math::vec3 spineTangent = safeNormalize(
                radialDir * frondLen + math::vec3(0.0f, archHeight * (1.85f - 2.70f * s), 0.0f));
            const math::vec3 frondNormal = safeNormalize(glm::cross(sideDir, spineTangent));

            const math::vec3 baseCol(0.07f, 0.24f, 0.07f);
            const math::vec3 tipCol(0.25f, 0.56f, 0.15f);
            const math::vec3 col = glm::mix(baseCol, tipCol, s) + warmBounceHint;

            pushVertex(mesh, spinePos - sideDir * halfW, frondNormal,
                       math::vec2(0.0f, s), math::vec4(col, 1.0f), sideDir);
            pushVertex(mesh, spinePos + sideDir * halfW, frondNormal,
                       math::vec2(1.0f, s), math::vec4(col, 1.0f), sideDir);
        }

        for (std::uint32_t is = 0; is < kSpineSegs; ++is) {
            const std::uint32_t i0 = baseVertex + is * 2u;
            pushQuad(mesh, i0, i0 + 1u, i0 + 3u, i0 + 2u);
        }
    }
    (void)baseSeed;
    return mesh;
}

scene::MeshData buildLocalGrassPrototype(
    const char* meshName,
    std::uint32_t variantId,
    std::uint32_t baseSeed) {
    scene::MeshData mesh = makeEmptyMesh(meshName);
    constexpr std::uint32_t kBlades = 7u;
    const std::uint32_t vSeed = hashU32(baseSeed + variantId * 6151u + 99u);

    for (std::uint32_t b = 0; b < kBlades; ++b) {
        const std::uint32_t bSeed = hashU32(vSeed + b * 2749u + 13u);
        const float angle = static_cast<float>(b) * (kTwoPi / static_cast<float>(kBlades)) +
                            0.25f * (hash01(bSeed) - 0.5f);
        const float offsetR = 0.04f + 0.09f * hash01(bSeed ^ 0x112233u);
        const float bladeH  = 0.20f + 0.16f * hash01(bSeed ^ 0x445566u);
        const float bladeW  = 0.019f;

        const math::vec3 dir(std::cos(angle), 0.0f, std::sin(angle));
        const math::vec3 side(-std::sin(angle), 0.0f, std::cos(angle));
        const math::vec3 root = dir * offsetR;
        const math::vec3 mid  = root + dir * (bladeH * 0.22f) + math::vec3(0.0f, bladeH * 0.55f, 0.0f);
        const math::vec3 tip  = root + dir * (bladeH * 0.52f) + math::vec3(0.0f, bladeH, 0.0f);

        const math::vec3 normal = safeNormalize(glm::cross(side, tip - root));
        const math::vec3 colRoot(0.09f, 0.26f, 0.08f);
        const math::vec3 colMid(0.18f, 0.42f, 0.12f);
        const math::vec3 colTip(0.30f, 0.58f, 0.17f);

        const std::uint32_t base = static_cast<std::uint32_t>(mesh.vertices.size());
        pushVertex(mesh, root - side * bladeW, normal, math::vec2(0.0f, 0.0f), math::vec4(colRoot, 1.0f), side);
        pushVertex(mesh, root + side * bladeW, normal, math::vec2(1.0f, 0.0f), math::vec4(colRoot, 1.0f), side);
        pushVertex(mesh, mid - side * (bladeW * 0.65f), normal, math::vec2(0.15f, 0.55f), math::vec4(colMid, 1.0f), side);
        pushVertex(mesh, mid + side * (bladeW * 0.65f), normal, math::vec2(0.85f, 0.55f), math::vec4(colMid, 1.0f), side);
        pushVertex(mesh, tip, normal, math::vec2(0.5f, 1.0f), math::vec4(colTip, 1.0f), side);

        pushQuad(mesh, base + 0u, base + 1u, base + 3u, base + 2u);
        pushTriangle(mesh, base + 2u, base + 3u, base + 4u);
    }
    return mesh;
}

// ----------------------------------------------------------------------------
// 6. Local-Space Rooted Bell-Flower Prototypes (GPU-Instanced Colonies)
//    - Slender cantilevered green stem rooted directly at local (0,0,0)
//    - Basal lance leaves at the soil collar
//    - 5-lobed cupped bell corolla modulated by per-instance spectral tint + emission
// ----------------------------------------------------------------------------
void buildLocalBellFlowerPrototype(
    scene::MeshData& stemMesh,
    scene::MeshData& corollaMesh,
    std::uint32_t variantId) {
    const float stemHeight = 0.42f * (1.0f + 0.08f * static_cast<float>(variantId));
    const float archReach  = 0.13f * (1.0f + 0.10f * static_cast<float>(variantId));

    const math::vec3 leanDir(1.0f, 0.0f, 0.0f);
    const math::vec3 sideDir(0.0f, 0.0f, 1.0f);

    // Cantilevered stem spine with graceful nodding pedicel at s -> 1
    auto evalStemSpine = [&](float s) noexcept -> math::vec3 {
        const float r = archReach * std::sin(s * kPi * 0.68f);
        const float y = stemHeight * (s - 0.16f * s * s * s);
        return leanDir * r + math::vec3(0.0f, y, 0.0f);
    };

    // 6a. Rooted cylindrical stem (5 height stations x 5 radial sides)
    constexpr std::uint32_t kStemRings = 5u;
    constexpr std::uint32_t kStemSides = 5u;
    const std::uint32_t stemBase = static_cast<std::uint32_t>(stemMesh.vertices.size());

    for (std::uint32_t ir = 0; ir <= kStemRings; ++ir) {
        const float s = static_cast<float>(ir) / static_cast<float>(kStemRings);
        const math::vec3 center = evalStemSpine(s);
        const math::vec3 spineTan = safeNormalize(
            evalStemSpine(std::min(1.0f, s + 0.05f)) - evalStemSpine(std::max(0.0f, s - 0.05f)),
            math::vec3(0.0f, 1.0f, 0.0f));
        const math::vec3 frameX = safeNormalize(glm::cross(sideDir, spineTan), leanDir);
        const float radius = glm::mix(0.012f, 0.0065f, s);

        const math::vec3 stemCol =
            glm::mix(math::vec3(0.08f, 0.30f, 0.08f),
                     math::vec3(0.24f, 0.56f, 0.18f),
                     s * s);

        for (std::uint32_t is = 0; is <= kStemSides; ++is) {
            const float u = static_cast<float>(is) / static_cast<float>(kStemSides);
            const float theta = u * kTwoPi;
            const math::vec3 normal = frameX * std::cos(theta) + sideDir * std::sin(theta);
            const math::vec3 ringTan = -frameX * std::sin(theta) + sideDir * std::cos(theta);
            pushVertex(stemMesh, center + normal * radius, normal,
                       math::vec2(u, s), math::vec4(stemCol, 1.0f), ringTan);
        }
    }

    const std::uint32_t stemStride = kStemSides + 1u;
    for (std::uint32_t ir = 0; ir < kStemRings; ++ir) {
        for (std::uint32_t is = 0; is < kStemSides; ++is) {
            const std::uint32_t i00 = stemBase + ir * stemStride + is;
            const std::uint32_t i10 = i00 + 1u;
            const std::uint32_t i01 = stemBase + (ir + 1u) * stemStride + is;
            const std::uint32_t i11 = i01 + 1u;
            pushTriangle(stemMesh, i00, i11, i01);
            pushTriangle(stemMesh, i00, i10, i11);
        }
    }

    // 6b. Two basal lance-leaves at the ground root so the stem visibly emerges from foliage
    for (int leafIdx = 0; leafIdx < 2; ++leafIdx) {
        const float sign = (leafIdx == 0) ? -1.0f : 1.0f;
        const math::vec3 leafDir = safeNormalize(sideDir * sign + leanDir * 0.35f);
        const math::vec3 leafOrtho(-leafDir.z, 0.0f, leafDir.x);
        const float leafLen = 0.15f;
        const float leafW   = 0.026f;

        const math::vec3 p0 = math::vec3(0.0f, 0.01f, 0.0f);
        const math::vec3 p1 = p0 + leafDir * (leafLen * 0.5f) + math::vec3(0.0f, leafLen * 0.48f, 0.0f);
        const math::vec3 p2 = p0 + leafDir * leafLen + math::vec3(0.0f, leafLen * 0.32f, 0.0f);
        const math::vec3 leafN = safeNormalize(glm::cross(leafOrtho, p2 - p0));

        const std::uint32_t lb = static_cast<std::uint32_t>(stemMesh.vertices.size());
        pushVertex(stemMesh, p0 - leafOrtho * (leafW * 0.5f), leafN, math::vec2(0.0f, 0.0f),
                   math::vec4(0.08f, 0.28f, 0.08f, 1.0f), leafOrtho);
        pushVertex(stemMesh, p0 + leafOrtho * (leafW * 0.5f), leafN, math::vec2(1.0f, 0.0f),
                   math::vec4(0.08f, 0.28f, 0.08f, 1.0f), leafOrtho);
        pushVertex(stemMesh, p1 - leafOrtho * leafW, leafN, math::vec2(0.0f, 0.55f),
                   math::vec4(0.14f, 0.42f, 0.12f, 1.0f), leafOrtho);
        pushVertex(stemMesh, p1 + leafOrtho * leafW, leafN, math::vec2(1.0f, 0.55f),
                   math::vec4(0.14f, 0.42f, 0.12f, 1.0f), leafOrtho);
        pushVertex(stemMesh, p2, leafN, math::vec2(0.5f, 1.0f),
                   math::vec4(0.20f, 0.50f, 0.16f, 1.0f), leafOrtho);

        pushQuad(stemMesh, lb + 0u, lb + 1u, lb + 3u, lb + 2u);
        pushTriangle(stemMesh, lb + 2u, lb + 3u, lb + 4u);
    }

    // 6c. 5-Fold Symmetric Cupped Bell Corolla attached to the stem apex
    const math::vec3 calyxApex = evalStemSpine(1.0f);
    const math::vec3 bellAxis = safeNormalize(leanDir * 0.62f + math::vec3(0.0f, -0.78f, 0.0f));
    const math::vec3 bellU    = safeNormalize(sideDir);
    const math::vec3 bellV    = safeNormalize(glm::cross(bellAxis, bellU));

    constexpr std::uint32_t kBellRings = 5u;
    constexpr std::uint32_t kBellSegs  = 15u; // 3 segments per each of the 5 petal lobes
    const float bellLength = 0.135f * (1.0f + 0.06f * static_cast<float>(variantId));
    const float bellMaxR   = 0.082f * (1.0f + 0.08f * static_cast<float>(variantId));

    const std::uint32_t corollaBase = static_cast<std::uint32_t>(corollaMesh.vertices.size());

    for (std::uint32_t ir = 0; ir <= kBellRings; ++ir) {
        const float v = static_cast<float>(ir) / static_cast<float>(kBellRings);
        const float cupProfile =
            0.14f * (1.0f - v) + 0.86f * std::sin(v * kPi * 0.58f) + 0.18f * v * v;

        for (std::uint32_t is = 0; is <= kBellSegs; ++is) {
            const float u = static_cast<float>(is) / static_cast<float>(kBellSegs);
            const float theta = u * kTwoPi;

            const float lobeWave = std::cos(5.0f * theta);
            const float radius = bellMaxR * cupProfile * (1.0f + 0.24f * v * v * lobeWave);
            const float axialDist = bellLength * v * (1.0f + 0.12f * v * lobeWave);

            const math::vec3 radialVec = bellU * std::cos(theta) + bellV * std::sin(theta);
            const math::vec3 pos = calyxApex + bellAxis * axialDist + radialVec * radius;
            const math::vec3 ringTan = -bellU * std::sin(theta) + bellV * std::cos(theta);
            const math::vec3 normal = safeNormalize(radialVec * 0.85f + bellAxis * (0.35f * v));

            // Neutral longitudinal venation + nectar core gradient; per-instance spectral hue
            // and HDR glow are supplied via SceneObject::instanceTints + instancePbrOverrides!
            const math::vec3 warmNectarCore(0.95f, 0.82f, 0.55f);
            const float venation = 0.58f + 0.14f * std::cos(15.0f * theta);
            const float tipGlow  = glm::mix(1.05f, 0.78f, v);
            const math::vec3 baseBellGrad =
                glm::mix(warmNectarCore, math::vec3(venation), smoothstep01(0.05f, 0.48f, v)) *
                tipGlow;

            pushVertex(corollaMesh, pos, normal, math::vec2(u, v),
                       math::vec4(baseBellGrad, 1.0f), ringTan);
        }
    }

    const std::uint32_t bellStride = kBellSegs + 1u;
    for (std::uint32_t ir = 0; ir < kBellRings; ++ir) {
        for (std::uint32_t is = 0; is < kBellSegs; ++is) {
            const std::uint32_t i00 = corollaBase + ir * bellStride + is;
            const std::uint32_t i10 = i00 + 1u;
            const std::uint32_t i01 = corollaBase + (ir + 1u) * bellStride + is;
            const std::uint32_t i11 = i01 + 1u;
            pushTriangle(corollaMesh, i00, i01, i11);
            pushTriangle(corollaMesh, i00, i11, i10);
        }
    }
}

}  // namespace

ForestBotanyBuildResult buildForestBotanyScene(
    const ForestWorldField& field,
    const ForestEcologyScatterResult& scatter,
    const ForestBotanyBuildConfig& cfg) {
    using namespace mgfx;

    ForestBotanyBuildResult out;
    scene::Scene& scene = out.scene;
    scene.sourceFormat  = "PROCEDURAL";

    const std::uint32_t seed = field.config().seed;
    const bool allowExt = cfg.allowExtendedPbrLobes;

    // Synthesize or retrieve cached procedural normal + MRAO TexturePayloads if enabled
    ForestProceduralTextureIndices texIndices{};
    if (cfg.enableProceduralTextures) {
        texIndices = appendForestProceduralTextures(scene, seed, cfg.textureEdge);
    }

    auto addMaterial = [&](scene::MaterialDef&& mat) -> scene::MaterialIndex {
        const auto idx = static_cast<scene::MaterialIndex>(scene.materials.size());
        mat.sourceFormat = "PROCEDURAL";
        scene.materials.push_back(std::move(mat));
        return idx;
    };

    auto addMeshObject = [&](scene::MeshData&& mesh,
                             scene::MaterialIndex matIdx,
                             const char* objectName,
                             const char* surfaceTag,
                             std::vector<math::mat4>&& instances = {},
                             bool windSway = false,
                             bool castShadows = true,
                             std::vector<math::vec4>&& instanceTints = {},
                             std::vector<math::vec4>&& instancePbrOverrides = {}) {
        if (mesh.vertices.empty() || mesh.indices.empty()) return;
        const auto meshIdx = static_cast<scene::MeshIndex>(scene.meshes.size());
        scene.meshes.push_back(std::move(mesh));

        scene::SceneObject obj;
        obj.name                 = objectName;
        obj.mesh                 = meshIdx;
        obj.material             = matIdx;
        obj.transform            = math::mat4(1.0f);
        obj.instanceTransforms   = std::move(instances);
        obj.instanceTints        = std::move(instanceTints);
        obj.instancePbrOverrides = std::move(instancePbrOverrides);
        obj.windSway             = windSway;
        obj.castShadows          = castShadows;
        if (surfaceTag && *surfaceTag) {
            obj.metadata.emplace("mdojo:surface", surfaceTag);
        }
        if (windSway) {
            obj.metadata.emplace("mgfx:wind_sway", "true");
        }
        if (!obj.instanceTransforms.empty()) {
            out.stats.instancedObjects += obj.instanceTransforms.size();
        }
        scene.objects.push_back(std::move(obj));
    };

    // ── 1. Spatially Chunked Valley Terrain Sectors ──────────────────────────
    {
        scene::MaterialDef terrainMat;
        terrainMat.name            = "forest-terrain-soil-moss";
        terrainMat.baseColorFactor = math::vec4(1.0f);
        style::applySurfaceResponse(terrainMat, forestTerrainSoilMossRecipe());
        terrainMat.normal            = texIndices.soilMossNormal;
        terrainMat.metallicRoughness = texIndices.soilMossMrao;
        terrainMat.occlusion         = texIndices.soilMossMrao;
        terrainMat.doubleSided       = true;
        const scene::MaterialIndex terrainMatIdx = addMaterial(std::move(terrainMat));

        const std::uint32_t secX = std::clamp(cfg.terrainSectorsX, 1u, 4u);
        const std::uint32_t secZ = std::clamp(cfg.terrainSectorsZ, 1u, 4u);
        for (std::uint32_t sz = 0; sz < secZ; ++sz) {
            for (std::uint32_t sx = 0; sx < secX; ++sx) {
                const std::string sectorMeshName =
                    "forest-lichtung-terrain-s" + std::to_string(sx) + "_" + std::to_string(sz);
                const std::string sectorObjName =
                    "forest-lichtung/terrain-s" + std::to_string(sx) + "_" + std::to_string(sz);
                scene::MeshData sectorMesh = buildTerrainSectorMesh(
                    field, scatter.bounceField, cfg, sx, sz, secX, secZ, sectorMeshName.c_str());
                addMeshObject(std::move(sectorMesh), terrainMatIdx,
                              sectorObjName.c_str(), "forest.terrain");
            }
        }
    }

    // ── 2. GPU-Instanced Weathered Mossy Granite Boulders (3 Archetype Variants)
    if (!scatter.boulders.empty()) {
        scene::MaterialDef mat;
        mat.name            = "forest-granite-moss-boulder";
        mat.baseColorFactor = math::vec4(1.0f);
        style::applySurfaceResponse(mat, forestGraniteMossBoulderRecipe());
        mat.normal            = texIndices.graniteNormal;
        mat.metallicRoughness = texIndices.graniteMrao;
        mat.occlusion         = texIndices.graniteMrao;
        const scene::MaterialIndex matIdx = addMaterial(std::move(mat));

        constexpr std::uint32_t kBoulderVariants = 3u;
        std::array<std::vector<math::mat4>, kBoulderVariants> boulderInstances;
        std::array<std::vector<math::vec4>, kBoulderVariants> boulderTints;
        std::array<std::vector<math::vec4>, kBoulderVariants> boulderPbr;

        for (const auto& boulder : scatter.boulders) {
            const std::uint32_t v = boulder.variantId % kBoulderVariants;
            boulderInstances[v].push_back(makeScatterInstanceMatrix(boulder));

            const math::vec3 bounce = cfg.bakeBoulderFlowerBounce
                ? scatter.bounceField.evalGroundBounce(
                    boulder.position + math::vec3(0.0f, 0.25f * boulder.scale.y, 0.0f),
                    math::vec3(0.0f, 1.0f, 0.0f))
                : math::vec3(0.0f);
            const float moistureShade = 0.88f + 0.20f * boulder.moisture;
            const math::vec3 tintRgb =
                math::vec3(moistureShade) + bounce * 1.45f;
            boulderTints[v].push_back(math::vec4(tintRgb, 1.0f));
            boulderPbr[v].push_back(math::vec4(-1.0f, -1.0f, 0.0f, glm::length(bounce) * 0.25f));
        }

        for (std::uint32_t v = 0; v < kBoulderVariants; ++v) {
            if (boulderInstances[v].empty()) continue;
            const std::string meshName = "forest-boulder-proto-" + std::to_string(v);
            const std::string objName  = "forest-lichtung/boulders-v" + std::to_string(v);
            scene::MeshData boulderProto = buildLocalBoulderPrototype(meshName.c_str(), v, seed);
            addMeshObject(std::move(boulderProto), matIdx,
                          objName.c_str(), "forest.boulder",
                          std::move(boulderInstances[v]), false, true,
                          std::move(boulderTints[v]), std::move(boulderPbr[v]));
        }
    }

    // ── 3 & 4. GPU-Instanced Local-Space Perimeter Trees (3 Archetype Variants)
    if (!scatter.trees.empty()) {
        scene::MaterialDef trunkMat;
        trunkMat.name            = "forest-bark-trunk";
        trunkMat.baseColorFactor = math::vec4(1.0f);
        style::applySurfaceResponse(trunkMat, forestFurrowedBarkRecipe());
        trunkMat.normal            = texIndices.barkNormal;
        trunkMat.metallicRoughness = texIndices.barkMrao;
        trunkMat.occlusion         = texIndices.barkMrao;
        const scene::MaterialIndex trunkMatIdx = addMaterial(std::move(trunkMat));

        scene::MaterialDef canopyMat;
        canopyMat.name            = "forest-canopy-foliage";
        canopyMat.baseColorFactor = math::vec4(1.0f);
        style::applySurfaceResponse(canopyMat, forestCanopyFoliageRecipe(allowExt));
        // Crown lobes read through their shape; leaf-scale veins become stripes here.
        // An absent map also lets CorePbr skip the normal fetch and tangent frame.
        canopyMat.normal            = scene::kNoTexture;
        canopyMat.metallicRoughness = texIndices.foliageVeinMrao;
        canopyMat.occlusion         = texIndices.foliageVeinMrao;
        canopyMat.doubleSided       = true;
        const scene::MaterialIndex canopyMatIdx = addMaterial(std::move(canopyMat));

        constexpr std::uint32_t kTreeVariants = 3u;
        std::array<std::vector<math::mat4>, kTreeVariants> treeInstances;
        for (const auto& tree : scatter.trees) {
            const std::uint32_t v = tree.variantId % kTreeVariants;
            treeInstances[v].push_back(makeScatterInstanceMatrix(tree));
        }

        for (std::uint32_t v = 0; v < kTreeVariants; ++v) {
            if (treeInstances[v].empty()) continue;
            const std::string trunkMeshName  = "forest-tree-trunk-proto-" + std::to_string(v);
            const std::string canopyMeshName = "forest-tree-canopy-proto-" + std::to_string(v);
            scene::MeshData trunkProto  = makeEmptyMesh(trunkMeshName.c_str());
            scene::MeshData canopyProto = makeEmptyMesh(canopyMeshName.c_str());
            buildLocalTreePrototype(trunkProto, canopyProto, v, seed);

            std::vector<math::mat4> canopyInstCopy = treeInstances[v];
            const std::string trunkObjName  = "forest-lichtung/tree-trunks-v" + std::to_string(v);
            const std::string canopyObjName = "forest-lichtung/tree-canopy-v" + std::to_string(v);

            addMeshObject(std::move(trunkProto), trunkMatIdx,
                          trunkObjName.c_str(), "forest.trunk",
                          std::move(treeInstances[v]), false, true);
            addMeshObject(std::move(canopyProto), canopyMatIdx,
                          canopyObjName.c_str(), "forest.canopy",
                          std::move(canopyInstCopy), true, true);
        }
    }

    // ── 5. GPU-Instanced Local-Space Ferns & Meadow Grass Tufts ──────────────
    if (!scatter.ferns.empty() || !scatter.grass.empty()) {
        scene::MaterialDef foliageMat;
        foliageMat.name            = "forest-fern-grass-foliage";
        foliageMat.baseColorFactor = math::vec4(1.0f);
        style::applySurfaceResponse(foliageMat, forestUnderstoryFernGrassRecipe(allowExt));
        foliageMat.normal            = texIndices.foliageVeinNormal;
        foliageMat.metallicRoughness = texIndices.foliageVeinMrao;
        foliageMat.occlusion         = texIndices.foliageVeinMrao;
        foliageMat.doubleSided       = true;
        const scene::MaterialIndex foliageMatIdx = addMaterial(std::move(foliageMat));

        // 2 Fern Archetype Prototypes (castShadows = true for rich understory self-shadowing)
        constexpr std::uint32_t kFernVariants = 2u;
        std::array<std::vector<math::mat4>, kFernVariants> fernInstances;
        for (const auto& fern : scatter.ferns) {
            fernInstances[fern.variantId % kFernVariants].push_back(makeScatterInstanceMatrix(fern));
        }
        for (std::uint32_t v = 0; v < kFernVariants; ++v) {
            if (fernInstances[v].empty()) continue;
            const std::string meshName = "forest-fern-proto-" + std::to_string(v);
            const std::string objName  = "forest-lichtung/ferns-v" + std::to_string(v);
            scene::MeshData fernProto = buildLocalFernPrototype(meshName.c_str(), v, seed);
            addMeshObject(std::move(fernProto), foliageMatIdx,
                          objName.c_str(), "forest.foliage",
                          std::move(fernInstances[v]), true, true);
        }

        // 3 Meadow Grass Archetype Prototypes (castShadows = false: sub-texel micro-blades)
        constexpr std::uint32_t kGrassVariants = 3u;
        std::array<std::vector<math::mat4>, kGrassVariants> grassInstances;
        for (const auto& tuft : scatter.grass) {
            grassInstances[tuft.variantId % kGrassVariants].push_back(makeScatterInstanceMatrix(tuft));
        }
        for (std::uint32_t v = 0; v < kGrassVariants; ++v) {
            if (grassInstances[v].empty()) continue;
            const std::string meshName = "forest-grass-proto-" + std::to_string(v);
            const std::string objName  = "forest-lichtung/grass-v" + std::to_string(v);
            scene::MeshData grassProto = buildLocalGrassPrototype(meshName.c_str(), v, seed);
            addMeshObject(std::move(grassProto), foliageMatIdx,
                          objName.c_str(), "forest.foliage",
                          std::move(grassInstances[v]), true, false);
        }
    }

    // ── 6 & 7. GPU-Instanced Rooted Glowing Bell-Flowers (Stems + HDR Corollas)
    if (!scatter.flowers.empty()) {
        scene::MaterialDef stemMat;
        stemMat.name            = "forest-flower-stem-calyx";
        stemMat.baseColorFactor = math::vec4(1.0f);
        style::applySurfaceResponse(stemMat, forestUnderstoryFernGrassRecipe(allowExt));
        stemMat.normal            = texIndices.foliageVeinNormal;
        stemMat.metallicRoughness = texIndices.foliageVeinMrao;
        stemMat.occlusion         = texIndices.foliageVeinMrao;
        stemMat.doubleSided       = true;
        const scene::MaterialIndex stemMatIdx = addMaterial(std::move(stemMat));

        scene::MaterialDef corollaMat;
        corollaMat.name            = "forest-flower-corolla-emissive";
        corollaMat.baseColorFactor = math::vec4(1.0f);
        style::applySurfaceResponse(corollaMat, forestBellFlowerCorollaRecipe(allowExt));
        corollaMat.normal            = texIndices.foliageVeinNormal;
        corollaMat.metallicRoughness = texIndices.foliageVeinMrao;
        corollaMat.occlusion         = texIndices.foliageVeinMrao;
        corollaMat.doubleSided       = true;
        corollaMat.unlit             = false;
        const scene::MaterialIndex corollaMatIdx = addMaterial(std::move(corollaMat));

        constexpr std::uint32_t kFlowerVariants = 2u;
        std::array<std::vector<math::mat4>, kFlowerVariants> flowerInstances;
        std::array<std::vector<math::vec4>, kFlowerVariants> stemTints;
        std::array<std::vector<math::vec4>, kFlowerVariants> corollaTints;
        std::array<std::vector<math::vec4>, kFlowerVariants> corollaPbr;

        for (const auto& flower : scatter.flowers) {
            const std::uint32_t v = flower.variantId % kFlowerVariants;
            flowerInstances[v].push_back(makeScatterInstanceMatrix(flower));

            const math::vec3 spectral = evalFlowerSpectralColor(flower.spectralPhase, 0.28f);
            const math::vec3 stemTint = glm::mix(math::vec3(1.0f), spectral, 0.22f);
            stemTints[v].push_back(math::vec4(stemTint, 1.0f));
            corollaTints[v].push_back(math::vec4(spectral, 1.0f));
            corollaPbr[v].push_back(math::vec4(-1.0f, -1.0f, 0.0f, 0.72f));
        }

        for (std::uint32_t v = 0; v < kFlowerVariants; ++v) {
            if (flowerInstances[v].empty()) continue;
            const std::string stemMeshName    = "forest-flower-stem-proto-" + std::to_string(v);
            const std::string corollaMeshName = "forest-flower-corolla-proto-" + std::to_string(v);
            scene::MeshData stemProto    = makeEmptyMesh(stemMeshName.c_str());
            scene::MeshData corollaProto = makeEmptyMesh(corollaMeshName.c_str());
            buildLocalBellFlowerPrototype(stemProto, corollaProto, v);

            std::vector<math::mat4> corollaInstCopy = flowerInstances[v];
            const std::string stemObjName    = "forest-lichtung/flower-stems-v" + std::to_string(v);
            const std::string corollaObjName = "forest-lichtung/flower-corollas-v" + std::to_string(v);

            addMeshObject(std::move(stemProto), stemMatIdx,
                          stemObjName.c_str(), "forest.flower.stem",
                          std::move(flowerInstances[v]), true, false,
                          std::move(stemTints[v]));
            addMeshObject(std::move(corollaProto), corollaMatIdx,
                          corollaObjName.c_str(), "forest.flower.corolla",
                          std::move(corollaInstCopy), true, false,
                          std::move(corollaTints[v]), std::move(corollaPbr[v]));
        }
    }

    // ── 8. Translucent Horizon Treeline & Valley Mist Skirt (AlphaMode::Blend)
    if (cfg.includeBackdropDome) {
        scene::MeshData backdropMesh = buildBackdropDomeMesh(field);
        scene::MaterialDef mat;
        mat.name             = "forest-atmosphere-backdrop";
        mat.baseColorFactor  = math::vec4(1.0f);
        mat.metallicFactor   = 0.0f;
        mat.roughnessFactor  = 1.0f;
        mat.emissiveFactor   = math::vec3(0.04f, 0.07f, 0.07f);
        mat.emissiveStrength = 1.0f;
        mat.alphaMode        = scene::AlphaMode::Blend;
        mat.doubleSided      = true;
        mat.unlit            = true;
        const scene::MaterialIndex matIdx = addMaterial(std::move(mat));
        addMeshObject(std::move(backdropMesh), matIdx,
                      "forest-lichtung/backdrop-dome", "forest.backdrop",
                      {}, false, false);
    }

    // ── 9. Translucent Crepuscular Sunbeam Shafts (AlphaMode::Blend) ─────────
    if (cfg.includeSunbeamShafts) {
        std::size_t shaftCount = 0u;
        scene::MeshData beamsMesh = buildCrepuscularSunbeamsMesh(field, shaftCount);
        out.stats.sunbeamCount = shaftCount;

        scene::MaterialDef mat;
        mat.name             = "forest-crepuscular-sunbeams";
        mat.baseColorFactor  = math::vec4(1.0f);
        mat.metallicFactor   = 0.0f;
        mat.roughnessFactor  = 1.0f;
        mat.emissiveFactor   = math::vec3(0.32f, 0.28f, 0.16f);
        mat.emissiveStrength = 1.15f;
        mat.alphaMode        = scene::AlphaMode::Blend;
        mat.doubleSided      = true;
        mat.unlit            = true;
        const scene::MaterialIndex matIdx = addMaterial(std::move(mat));
        addMeshObject(std::move(beamsMesh), matIdx,
                      "forest-lichtung/sunbeam-shafts", "forest.sunbeams",
                      {}, false, false);
    }

    // Populate summary statistics (counting effective instanced vertices & triangles)
    out.stats.treeCount    = scatter.trees.size();
    out.stats.boulderCount = scatter.boulders.size();
    out.stats.fernCount    = scatter.ferns.size();
    out.stats.grassCount   = scatter.grass.size();
    out.stats.flowerCount  = scatter.flowers.size();
    for (const auto& obj : scene.objects) {
        if (obj.mesh < 0 || static_cast<std::size_t>(obj.mesh) >= scene.meshes.size()) continue;
        const auto& m = scene.meshes[static_cast<std::size_t>(obj.mesh)];
        const std::size_t mult = std::max<std::size_t>(1u, obj.instanceTransforms.size());
        out.stats.totalVertices  += m.vertices.size() * mult;
        out.stats.totalTriangles += (m.indices.size() / 3u) * mult;
    }

    return out;
}

}  // namespace mdojo::forest
