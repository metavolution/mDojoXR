#include "render/DojoDecorationGeometry.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "render/DojoDecorationLayout.h"

#include <glm/gtc/constants.hpp>

namespace mdojo {
namespace {

using mgfx::math::vec3;
using mgfx::math::vec4;
using mgfx::scene::MeshData;
using mgfx::scene::SceneObject;
using mgfx::scene::Vertex;

void appendFlatTriangle(MeshData& mesh, const vec3& a, const vec3& b, const vec3& c) {
    vec3 normal = glm::cross(b - a, c - a);
    const float length2 = glm::dot(normal, normal);
    if (!std::isfinite(length2) || length2 <= 1.0e-12f) return;
    normal *= 1.0f / std::sqrt(length2);

    const std::uint32_t base = static_cast<std::uint32_t>(mesh.vertices.size());
    for (const vec3& position : {a, b, c}) {
        Vertex v{};
        v.position = position;
        v.normal = normal;
        v.color = vec4(1.0f);
        mesh.vertices.push_back(v);
    }
    mesh.indices.insert(mesh.indices.end(), {base, base + 1u, base + 2u});
}

[[nodiscard]] MeshData makeCrystalShardMesh(std::uint32_t radialSides) {
    MeshData mesh;
    mesh.name = "dojo-crystal-shard";
    mesh.sourceHasNormals = true;
    mesh.sourceHasColors = true;

    // A tiny deterministic faceted family. Increasing radial sides changes real
    // silhouette detail while preserving the same material/anchor semantics.
    // No runtime LOD state exists: the resolved profile chooses one mesh before
    // adoption, then static batching treats it as ordinary immutable geometry.
    radialSides = std::clamp(radialSides, 4u, 12u);
    const vec3 top(0.0f, 0.62f, 0.0f);
    const vec3 bottom(0.0f, -0.38f, 0.0f);
    constexpr float ringY = -0.12f;
    constexpr float radiusX = 0.30f;
    constexpr float radiusZ = 0.24f;

    std::vector<vec3> ring;
    ring.reserve(radialSides);
    for (std::uint32_t side = 0; side < radialSides; ++side) {
        const float angle = glm::two_pi<float>() *
            static_cast<float>(side) / static_cast<float>(radialSides);
        ring.emplace_back(std::cos(angle) * radiusX, ringY, std::sin(angle) * radiusZ);
    }

    for (std::uint32_t side = 0; side < radialSides; ++side) {
        const vec3& a = ring[side];
        const vec3& b = ring[(side + 1u) % radialSides];
        appendFlatTriangle(mesh, top, a, b);
        appendFlatTriangle(mesh, bottom, b, a);
    }
    return mesh;
}



void appendTexturedQuad(MeshData& mesh,
                        const vec3& a, const vec3& b,
                        const vec3& c, const vec3& d) {
    vec3 normal = glm::cross(b - a, c - a);
    const float normalLength2 = glm::dot(normal, normal);
    vec3 tangent = b - a;
    const float tangentLength2 = glm::dot(tangent, tangent);
    if (!std::isfinite(normalLength2) || normalLength2 <= 1.0e-12f ||
        !std::isfinite(tangentLength2) || tangentLength2 <= 1.0e-12f) {
        return;
    }
    normal *= 1.0f / std::sqrt(normalLength2);
    tangent *= 1.0f / std::sqrt(tangentLength2);

    const std::uint32_t base = static_cast<std::uint32_t>(mesh.vertices.size());
    const std::array<vec3, 4> positions{a, b, c, d};
    const std::array<mgfx::math::vec2, 4> uvs{{
        {0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f},
    }};
    for (std::size_t i = 0; i < positions.size(); ++i) {
        Vertex v{};
        v.position = positions[i];
        v.normal = normal;
        v.uv = uvs[i];
        v.color = vec4(1.0f);
        v.tangent = vec4(tangent, 1.0f);
        mesh.vertices.push_back(v);
    }
    mesh.indices.insert(mesh.indices.end(), {
        base, base + 1u, base + 2u,
        base, base + 2u, base + 3u,
    });
}

void appendTexturedTriangle(MeshData& mesh,
                            const vec3& a, const vec3& b, const vec3& c,
                            const mgfx::math::vec2& uvA,
                            const mgfx::math::vec2& uvB,
                            const mgfx::math::vec2& uvC) {
    const vec3 edge1 = b - a;
    const vec3 edge2 = c - a;
    const auto deltaUv1 = uvB - uvA;
    const auto deltaUv2 = uvC - uvA;
    const float determinant = deltaUv1.x * deltaUv2.y - deltaUv1.y * deltaUv2.x;
    if (!std::isfinite(determinant) || std::abs(determinant) <= 1.0e-8f) return;
    vec3 normal = glm::cross(edge1, edge2);
    const float normalLength2 = glm::dot(normal, normal);
    // Cap UVs use mesh X/Z, so an arbitrary radial edge is not their U basis.
    // Derive both chart directions and retain mirrored-UV handedness explicitly.
    vec3 tangent = (edge1 * deltaUv2.y - edge2 * deltaUv1.y) / determinant;
    const vec3 bitangent = (edge2 * deltaUv1.x - edge1 * deltaUv2.x) / determinant;
    const float tangentLength2 = glm::dot(tangent, tangent);
    if (!std::isfinite(normalLength2) || normalLength2 <= 1.0e-12f ||
        !std::isfinite(tangentLength2) || tangentLength2 <= 1.0e-12f) {
        return;
    }
    normal *= 1.0f / std::sqrt(normalLength2);
    tangent *= 1.0f / std::sqrt(tangentLength2);
    const float handedness = glm::dot(glm::cross(normal, tangent), bitangent) < 0.0f
        ? -1.0f : 1.0f;

    const std::uint32_t base = static_cast<std::uint32_t>(mesh.vertices.size());
    const std::array<vec3, 3> positions{a, b, c};
    const std::array<mgfx::math::vec2, 3> uvs{uvA, uvB, uvC};
    for (std::size_t i = 0; i < positions.size(); ++i) {
        Vertex v{};
        v.position = positions[i];
        v.normal = normal;
        v.uv = uvs[i];
        v.color = vec4(1.0f);
        v.tangent = vec4(tangent, handedness);
        mesh.vertices.push_back(v);
    }
    mesh.indices.insert(mesh.indices.end(), {base, base + 1u, base + 2u});
}

[[nodiscard]] MeshData makeArchitecturalBeamMesh(bool chamfered) {
    MeshData mesh;
    mesh.name = "dojo-architectural-beam";
    mesh.sourceHasNormals = true;
    mesh.sourceHasUv0 = true;
    mesh.sourceHasTangents = true;
    mesh.sourceHasColors = true;

    // Unit beam centered at the origin. Low-cost profiles keep the original box.
    // Refined profiles use one chamfered octagonal cross-section, providing real
    // silhouette highlights without creating a general bevel/tessellation system.
    // Every face owns stable UV/tangent data at construction time.
    constexpr float h = 0.5f;
    if (!chamfered) {
        const vec3 p000(-h, -h, -h);
        const vec3 p001(-h, -h,  h);
        const vec3 p010(-h,  h, -h);
        const vec3 p011(-h,  h,  h);
        const vec3 p100( h, -h, -h);
        const vec3 p101( h, -h,  h);
        const vec3 p110( h,  h, -h);
        const vec3 p111( h,  h,  h);

        appendTexturedQuad(mesh, p001, p101, p111, p011); // +Z
        appendTexturedQuad(mesh, p100, p000, p010, p110); // -Z
        appendTexturedQuad(mesh, p101, p100, p110, p111); // +X
        appendTexturedQuad(mesh, p000, p001, p011, p010); // -X
        appendTexturedQuad(mesh, p011, p111, p110, p010); // +Y
        appendTexturedQuad(mesh, p000, p100, p101, p001); // -Y
        return mesh;
    }

    constexpr float c = 0.14f;
    const std::array<mgfx::math::vec2, 8> ring2d{{
        {-h + c, -h}, { h - c, -h}, { h, -h + c}, { h,  h - c},
        { h - c,  h}, {-h + c,  h}, {-h,  h - c}, {-h, -h + c},
    }};
    std::array<vec3, 8> bottom{};
    std::array<vec3, 8> top{};
    for (std::size_t i = 0; i < ring2d.size(); ++i) {
        bottom[i] = vec3(ring2d[i].x, -h, ring2d[i].y);
        top[i] = vec3(ring2d[i].x, h, ring2d[i].y);
    }

    for (std::size_t i = 0; i < ring2d.size(); ++i) {
        const std::size_t next = (i + 1u) % ring2d.size();
        // Reverse the ring edge so the outward side normal follows the winding.
        appendTexturedQuad(mesh, bottom[next], bottom[i], top[i], top[next]);
    }

    const vec3 topCenter(0.0f, h, 0.0f);
    const vec3 bottomCenter(0.0f, -h, 0.0f);
    const mgfx::math::vec2 uvCenter(0.5f, 0.5f);
    const auto capUv = [](const mgfx::math::vec2& p) {
        return mgfx::math::vec2(p.x + 0.5f, p.y + 0.5f);
    };
    for (std::size_t i = 0; i < ring2d.size(); ++i) {
        const std::size_t next = (i + 1u) % ring2d.size();
        appendTexturedTriangle(mesh, topCenter, top[next], top[i],
                               uvCenter, capUv(ring2d[next]), capUv(ring2d[i]));
        appendTexturedTriangle(mesh, bottomCenter, bottom[i], bottom[next],
                               uvCenter, capUv(ring2d[i]), capUv(ring2d[next]));
    }
    return mesh;
}


}  // namespace

mgfx::scene::MeshData buildDojoCrystalShardMesh(std::uint32_t radialSides) {
    return makeCrystalShardMesh(radialSides);
}

namespace {

DojoDecorationScene buildDecorationScene(
    const DojoRoomEnvelope& envelope,
    const DojoSceneProfile& profile,
    const style::SourceAnchorSet* sourceAnchors,
    const mgfx::math::mat4* sourcePlacement,
    const style::CrystalClusterDecorationRequest* request,
    bool allowProceduralAnchors) {
    DojoDecorationScene out;
    out.scene.sourcePath = "procedural://dojo-decorations";
    out.scene.sourceFormat = "PROCEDURAL";

    const DojoDecorationLayout layout =
        sourceAnchors && sourcePlacement
            ? compileDojoDecorationLayout(
                  envelope, profile, *sourceAnchors, *sourcePlacement,
                  request, allowProceduralAnchors)
            : compileDojoDecorationLayout(envelope, profile, request);

    out.scene.metadata.emplace("mdojo:generatorId", layout.generatorId);
    out.scene.metadata.emplace("mdojo:generatorVersion",
                               std::to_string(layout.generatorVersion));
    out.scene.metadata.emplace("mdojo:generatorConfigSha256",
                               layout.generatorConfigSha256);

    out.report.structuralStations = layout.structuralStations;
    out.report.crystalAnchors = layout.crystalAnchors;
    out.report.crystalRadialSides = layout.crystalRadialSides;
    out.report.chamferedStructuralGeometry =
        layout.chamferedStructuralGeometry;
    out.report.usedSourceCrystalAnchors = layout.usedSourceCrystalAnchors;
    out.report.sourceAnchorSelectionSha256 = layout.sourceAnchorSelectionSha256;
    out.report.generatorId = layout.generatorId;
    out.report.generatorVersion = layout.generatorVersion;
    out.report.generatorConfigSha256 = layout.generatorConfigSha256;

    MeshData crystalMesh = buildDojoCrystalShardMesh(layout.crystalRadialSides);
    MeshData structuralMesh = makeArchitecturalBeamMesh(
        layout.chamferedStructuralGeometry);
    const std::size_t crystalTriangles = crystalMesh.indices.size() / 3u;
    const std::size_t structuralTriangles = structuralMesh.indices.size() / 3u;
    out.report.crystalTrianglesPerInstance = crystalTriangles;
    out.report.structuralTrianglesPerInstance = structuralTriangles;

    const auto& woodRibs = layout.woodRibTransforms;
    const auto& bronzeBrackets = layout.bronzeBracketTransforms;
    const std::size_t candidateCrystals = layout.crystalPlacements.size();
    out.report.candidateInstances =
        candidateCrystals + woodRibs.size() + bronzeBrackets.size();

    if (crystalTriangles == 0 || structuralTriangles == 0 ||
        profile.maxDecorationBatches == 0 || profile.maxDecorationInstances == 0 ||
        profile.maxDecorationTriangles == 0) {
        out.report.rejectedByBatchBudget = profile.maxDecorationBatches == 0;
        return out;
    }

    std::size_t remainingInstances = profile.maxDecorationInstances;
    std::size_t remainingTriangles = profile.maxDecorationTriangles;
    std::size_t remainingBatches = profile.maxDecorationBatches;

    const auto admitOpaqueFamily = [&](std::size_t candidates,
                                       std::size_t trianglesPerInstance) -> std::size_t {
        if (candidates == 0 || trianglesPerInstance == 0) return 0;
        if (remainingBatches == 0) {
            out.report.truncatedByBatchBudget = true;
            return 0;
        }
        if (remainingInstances == 0) {
            out.report.truncatedByInstanceBudget = true;
            return 0;
        }

        const std::size_t maxByTriangles = remainingTriangles / trianglesPerInstance;
        if (maxByTriangles == 0) {
            out.report.truncatedByTriangleBudget = true;
            return 0;
        }

        const std::size_t admitted = std::min({candidates, remainingInstances, maxByTriangles});
        if (admitted < candidates) {
            if (remainingInstances < candidates) {
                out.report.truncatedByInstanceBudget = true;
            }
            if (maxByTriangles < candidates) {
                out.report.truncatedByTriangleBudget = true;
            }
        }
        remainingInstances -= admitted;
        remainingTriangles -= admitted * trianglesPerInstance;
        --remainingBatches; // one instanced opaque SceneObject / material family
        return admitted;
    };

    // A post and its capital form one assembly, carried by two material
    // batches. Budget them together so reduction cannot publish half a pier.
    const std::size_t candidatePiers = std::min(woodRibs.size(), bronzeBrackets.size());
    std::size_t admittedPiers = 0;
    if (candidatePiers > 0) {
        const auto maxByInstances = remainingInstances / 2;
        const auto maxByTriangles = remainingTriangles / (2 * structuralTriangles);
        if (remainingBatches >= 2)
            admittedPiers = std::min({candidatePiers, maxByInstances, maxByTriangles});
        out.report.truncatedByBatchBudget |= remainingBatches < 2;
        out.report.truncatedByInstanceBudget |= maxByInstances < candidatePiers;
        out.report.truncatedByTriangleBudget |= maxByTriangles < candidatePiers;
        if (admittedPiers > 0) {
            remainingInstances -= 2 * admittedPiers;
            remainingTriangles -= 2 * admittedPiers * structuralTriangles;
            remainingBatches -= 2;
        }
    }
    const std::size_t admittedWood = admittedPiers;
    const std::size_t admittedBronze = admittedPiers;
    const std::size_t admittedCrystals =
        admitOpaqueFamily(candidateCrystals, crystalTriangles);

    out.report.structuralRibInstances = admittedWood;
    out.report.structuralBracketInstances = admittedBronze;
    out.report.crystalInstances = admittedCrystals;
    out.report.admittedInstances = admittedWood + admittedBronze + admittedCrystals;
    out.report.submittedTriangles =
        (admittedWood + admittedBronze) * structuralTriangles +
        admittedCrystals * crystalTriangles;
    out.report.rejectedByBatchBudget =
        out.report.admittedInstances == 0 && profile.maxDecorationBatches == 0;

    if (out.report.admittedInstances == 0) return out;

    // Source mesh 0 = crystal, mesh 1 = shared structural beam. Keeping the two
    // structural material families on one mesh lets Engine::adopt compact them
    // into two persistent static batches without duplicating geometry.
    out.scene.meshes.push_back(std::move(crystalMesh));
    out.scene.meshes.push_back(std::move(structuralMesh));

    // Material 0: robust opaque crystal fallback.
    out.scene.materials.emplace_back();
    auto& crystalFallback = out.scene.materials.back();
    crystalFallback.name = "procedural-crystal-fallback";
    crystalFallback.baseColorFactor = vec4(0.08f, 0.42f, 0.46f, 1.0f);
    crystalFallback.metallicFactor = 0.0f;
    crystalFallback.roughnessFactor = 0.22f;
    crystalFallback.ior = 1.48f;
    crystalFallback.emissiveFactor = vec3(0.01f, 0.08f, 0.10f);
    crystalFallback.emissiveStrength = 1.0f;
    crystalFallback.sourceFormat = "PROCEDURAL";

    // Material 1: optical-hero fallback. It remains opaque until the external
    // Desktop-High transmission assignment is successfully compiled.
    out.scene.materials.push_back(crystalFallback);
    out.scene.materials.back().name = "procedural-crystal-hero-fallback";

    // Material 2/3 are intentionally simple dielectric/metal fallbacks. The
    // external theme remains the appearance authority; these keep the room
    // valid if cosmetic style preparation is rejected.
    out.scene.materials.emplace_back();
    auto& woodFallback = out.scene.materials.back();
    woodFallback.name = "procedural-wood-rib-fallback";
    woodFallback.baseColorFactor = vec4(0.20f, 0.085f, 0.035f, 1.0f);
    woodFallback.metallicFactor = 0.0f;
    woodFallback.roughnessFactor = 0.52f;
    woodFallback.sourceFormat = "PROCEDURAL";

    out.scene.materials.emplace_back();
    auto& bronzeFallback = out.scene.materials.back();
    bronzeFallback.name = "procedural-bronze-bracket-fallback";
    bronzeFallback.baseColorFactor = vec4(0.30f, 0.16f, 0.065f, 1.0f);
    bronzeFallback.metallicFactor = 0.82f;
    bronzeFallback.roughnessFactor = 0.34f;
    bronzeFallback.sourceFormat = "PROCEDURAL";

    if (admittedWood > 0) {
        SceneObject ribs;
        ribs.name = "procedural-room/structural-wood-ribs";
        ribs.mesh = 1;
        ribs.material = 2;
        ribs.metadata.emplace("mdojo:surface", "structural.rib.wood");
        ribs.instanceTransforms.assign(
            woodRibs.begin(), woodRibs.begin() + static_cast<std::ptrdiff_t>(admittedWood));
        out.scene.objects.push_back(std::move(ribs));
    }

    if (admittedBronze > 0) {
        SceneObject brackets;
        brackets.name = "procedural-room/structural-bronze-brackets";
        brackets.mesh = 1;
        brackets.material = 3;
        brackets.metadata.emplace("mdojo:surface", "structural.bracket.bronze");
        brackets.instanceTransforms.assign(
            bronzeBrackets.begin(),
            bronzeBrackets.begin() + static_cast<std::ptrdiff_t>(admittedBronze));
        out.scene.objects.push_back(std::move(brackets));
    }

    if (admittedCrystals > 0) {
        // Promote only a bounded subset of the already-admitted crystal prefix
        // to individually sortable transmission objects. Structural families
        // have already consumed their one-batch reservations above.
        const std::size_t heroLimit = std::min({
            static_cast<std::size_t>(profile.maxTransmissiveCrystalInstances),
            admittedCrystals,
            remainingBatches,
            layout.crystalAnchors,
        });

        SceneObject opaqueCrystals;
        opaqueCrystals.name = "procedural-room/decorative-crystals";
        opaqueCrystals.mesh = 0;
        opaqueCrystals.material = 0;
        opaqueCrystals.metadata.emplace("mdojo:surface", "crystal.decorative");
        opaqueCrystals.instanceTransforms.reserve(admittedCrystals - heroLimit);

        std::size_t emitted = 0;
        std::size_t heroesEmitted = 0;
        for (const DojoCrystalPlacement& placement : layout.crystalPlacements) {
            if (emitted >= admittedCrystals) break;
            const bool hero = placement.primaryAtAnchor && heroesEmitted < heroLimit;
            if (hero) {
                SceneObject crystal;
                crystal.name = "procedural-room/hero-crystal-" +
                    std::to_string(heroesEmitted);
                crystal.mesh = 0;
                crystal.material = 1;
                crystal.transform = placement.transform;
                crystal.metadata.emplace(
                    "mdojo:surface", "crystal.decorative.hero");
                crystal.metadata.emplace(
                    "mdojo:anchor", std::to_string(placement.anchorId));
                out.scene.objects.push_back(std::move(crystal));
                ++heroesEmitted;
            } else {
                opaqueCrystals.instanceTransforms.push_back(placement.transform);
            }
            ++emitted;
        }

        if (!opaqueCrystals.instanceTransforms.empty()) {
            out.scene.objects.push_back(std::move(opaqueCrystals));
        }
        out.report.transmissiveInstances = heroesEmitted;
    }

    // Count what the CPU Scene actually submits after hero promotion rather
    // than inferring from budget reservations.
    out.report.addedBatches = out.scene.objects.size();
    return out;
}

}  // namespace

DojoDecorationScene buildDojoDecorationScene(
    const DojoRoomEnvelope& envelope,
    const DojoSceneProfile& profile,
    const style::CrystalClusterDecorationRequest* request) {
    return buildDecorationScene(envelope, profile, nullptr, nullptr, request, true);
}

DojoDecorationScene buildDojoDecorationScene(
    const DojoRoomEnvelope& envelope,
    const DojoSceneProfile& profile,
    const style::SourceAnchorSet& sourceAnchors,
    const mgfx::math::mat4& sourcePlacement,
    const style::CrystalClusterDecorationRequest* request,
    bool allowProceduralAnchors) {
    return buildDecorationScene(
        envelope, profile, &sourceAnchors, &sourcePlacement,
        request, allowProceduralAnchors);
}

}  // namespace mdojo
