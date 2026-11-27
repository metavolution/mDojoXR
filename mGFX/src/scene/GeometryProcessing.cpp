#include "mgfx/scene/GeometryProcessing.h"

#include <cmath>
#include <vector>

#include <glm/geometric.hpp>

#include "mgfx/core/Log.h"
#include "mgfx/scene/TangentSpace.h"

namespace mgfx::scene {

namespace {

constexpr float kLen2Eps = 1.0e-12f;
constexpr float kUvDetEps = 1.0e-8f;

bool finite(float v) noexcept {
    return std::isfinite(v);
}

bool finite(const math::vec2& v) noexcept {
    return finite(v.x) && finite(v.y);
}

bool finite(const math::vec3& v) noexcept {
    return finite(v.x) && finite(v.y) && finite(v.z);
}

bool finite(const math::vec4& v) noexcept {
    return finite(v.x) && finite(v.y) && finite(v.z) && finite(v.w);
}

float len2(const math::vec3& v) noexcept {
    return glm::dot(v, v);
}

math::vec3 normalizeOr(const math::vec3& v, const math::vec3& fallback) {
    if (!finite(v)) return fallback;
    const float l2 = len2(v);
    return l2 > kLen2Eps ? v * glm::inversesqrt(l2) : fallback;
}

math::vec3 fallbackTangent(const math::vec3& n) {
    const math::vec3 axis =
        (std::abs(n.z) < 0.999f) ? math::vec3(0.0f, 0.0f, 1.0f)
                                 : math::vec3(0.0f, 1.0f, 0.0f);
    return normalizeOr(glm::cross(axis, n), math::vec3(1.0f, 0.0f, 0.0f));
}

bool materialNeedsTangents(const MaterialDef& mat) noexcept {
    return mat.normal != kNoTexture ||
           mat.clearcoatNormalTex != kNoTexture ||
           mat.anisotropyTex != kNoTexture ||
           std::abs(mat.anisotropyStrength) > 0.0f;
}

bool meshHasUsableReferencedTangents(const MeshData& mesh) noexcept {
    if (!mesh.sourceHasTangents || mesh.sourceTangentsRepaired ||
        mesh.indices.empty()) {
        return false;
    }
    for (const std::uint32_t index : mesh.indices) {
        if (index >= mesh.vertices.size()) return false;
        const auto& tangent = mesh.vertices[index].tangent;
        const auto& normal = mesh.vertices[index].normal;
        if (!finite(tangent) || !finite(normal)) return false;
        const math::vec3 t(tangent);
        if (len2(t) <= kLen2Eps || len2(normal) <= kLen2Eps ||
            std::abs(tangent.w) < 0.5f) {
            return false;
        }
        const math::vec3 tn = t * glm::inversesqrt(len2(t));
        const math::vec3 nn = normal * glm::inversesqrt(len2(normal));
        if (std::abs(glm::dot(tn, nn)) >= 0.999f) return false;
    }
    return true;
}

std::vector<bool> computeTangentNeeds(const Scene& scene) {
    std::vector<bool> needs(scene.meshes.size(), false);
    for (const auto& object : scene.objects) {
        if (object.mesh < 0 || object.material < 0) continue;
        const auto meshIdx = static_cast<std::size_t>(object.mesh);
        const auto matIdx = static_cast<std::size_t>(object.material);
        if (meshIdx >= scene.meshes.size() || matIdx >= scene.materials.size()) continue;
        if (materialNeedsTangents(scene.materials[matIdx])) needs[meshIdx] = true;
    }
    return needs;
}

void accumulateFaceNormals(const MeshData& mesh, std::vector<math::vec3>& normals) {
    normals.assign(mesh.vertices.size(), math::vec3(0.0f));
    for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
        const auto ia = mesh.indices[i + 0];
        const auto ib = mesh.indices[i + 1];
        const auto ic = mesh.indices[i + 2];
        if (ia >= mesh.vertices.size() || ib >= mesh.vertices.size() || ic >= mesh.vertices.size()) {
            continue;
        }
        const math::vec3 p0 = mesh.vertices[ia].position;
        const math::vec3 p1 = mesh.vertices[ib].position;
        const math::vec3 p2 = mesh.vertices[ic].position;
        if (!finite(p0) || !finite(p1) || !finite(p2)) continue;
        const math::vec3 face = glm::cross(p1 - p0, p2 - p0);
        if (finite(face) && len2(face) > kLen2Eps) {
            normals[ia] += face;
            normals[ib] += face;
            normals[ic] += face;
        }
    }
}

std::size_t repairNormals(MeshData& mesh) {
    std::vector<math::vec3> accumulated;
    accumulateFaceNormals(mesh, accumulated);

    std::size_t repaired = 0;
    for (std::size_t i = 0; i < mesh.vertices.size(); ++i) {
        auto& normal = mesh.vertices[i].normal;
        if (finite(normal) && len2(normal) > kLen2Eps) {
            normal = glm::normalize(normal);
            continue;
        }
        normal = normalizeOr(accumulated[i], math::vec3(0.0f, 1.0f, 0.0f));
        ++repaired;
    }
    return repaired;
}

void accumulateTangents(const MeshData& mesh,
                        std::vector<math::vec3>& tangents,
                        std::vector<math::vec3>& bitangents) {
    tangents.assign(mesh.vertices.size(), math::vec3(0.0f));
    bitangents.assign(mesh.vertices.size(), math::vec3(0.0f));

    for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
        const auto ia = mesh.indices[i + 0];
        const auto ib = mesh.indices[i + 1];
        const auto ic = mesh.indices[i + 2];
        if (ia >= mesh.vertices.size() || ib >= mesh.vertices.size() || ic >= mesh.vertices.size()) {
            continue;
        }

        const auto& a = mesh.vertices[ia];
        const auto& b = mesh.vertices[ib];
        const auto& c = mesh.vertices[ic];
        if (!finite(a.position) || !finite(b.position) || !finite(c.position) ||
            !finite(a.uv) || !finite(b.uv) || !finite(c.uv)) {
            continue;
        }

        const math::vec3 e1 = b.position - a.position;
        const math::vec3 e2 = c.position - a.position;
        const math::vec2 d1 = b.uv - a.uv;
        const math::vec2 d2 = c.uv - a.uv;
        const float det = d1.x * d2.y - d1.y * d2.x;
        if (std::abs(det) <= kUvDetEps) continue;

        const float r = 1.0f / det;
        const math::vec3 tangent = (e1 * d2.y - e2 * d1.y) * r;
        const math::vec3 bitangent = (e2 * d1.x - e1 * d2.x) * r;
        if (!finite(tangent) || !finite(bitangent) ||
            len2(tangent) <= kLen2Eps || len2(bitangent) <= kLen2Eps) {
            continue;
        }

        tangents[ia] += tangent;
        tangents[ib] += tangent;
        tangents[ic] += tangent;
        bitangents[ia] += bitangent;
        bitangents[ib] += bitangent;
        bitangents[ic] += bitangent;
    }
}

void repairTangents(MeshData& mesh,
                    bool meshNeedsGeneratedTangents,
                    bool preserveValidInputTangents,
                    GeometryProcessingReport& report) {
    // If an authored accessor exists but any vertex has to leave that frame,
    // authoring-grade provenance is lost for the mesh. Keep this monotonic
    // across the loader's generic preparation passes; only explicit Mikk
    // preparation on a private candidate can restore a bake-compatible frame.
    bool repairedAuthoredFrame = false;
    std::vector<math::vec3> generatedTangents;
    std::vector<math::vec3> generatedBitangents;
    if (meshNeedsGeneratedTangents) {
        accumulateTangents(mesh, generatedTangents, generatedBitangents);
    }

    for (std::size_t i = 0; i < mesh.vertices.size(); ++i) {
        auto& vertex = mesh.vertices[i];
        const math::vec3 n = normalizeOr(vertex.normal, math::vec3(0.0f, 1.0f, 0.0f));
        vertex.normal = n;

        const bool haveGenerated =
            meshNeedsGeneratedTangents &&
            i < generatedTangents.size() &&
            finite(generatedTangents[i]) &&
            len2(generatedTangents[i]) > kLen2Eps;
        const bool haveInput =
            finite(vertex.tangent) && len2(math::vec3(vertex.tangent)) > kLen2Eps;

        math::vec3 sourceT(0.0f);
        bool usedGenerated = false;
        if (haveGenerated && (!haveInput || !preserveValidInputTangents)) {
            sourceT = generatedTangents[i];
            usedGenerated = true;
            if (mesh.sourceHasTangents) repairedAuthoredFrame = true;
        } else if (haveInput) {
            sourceT = math::vec3(vertex.tangent);
        } else {
            sourceT = fallbackTangent(n);
            ++report.fallbackTangents;
            if (mesh.sourceHasTangents) repairedAuthoredFrame = true;
        }

        math::vec3 t = sourceT - n * glm::dot(n, sourceT);
        if (!finite(t) || len2(t) <= kLen2Eps) {
            t = fallbackTangent(n);
            ++report.fallbackTangents;
            usedGenerated = false;
            if (mesh.sourceHasTangents) repairedAuthoredFrame = true;
        } else {
            t = glm::normalize(t);
        }

        float handedness = finite(vertex.tangent.w) && std::abs(vertex.tangent.w) > 0.5f
            ? (vertex.tangent.w < 0.0f ? -1.0f : 1.0f)
            : 1.0f;

        if (usedGenerated && i < generatedBitangents.size() &&
            finite(generatedBitangents[i]) && len2(generatedBitangents[i]) > kLen2Eps) {
            handedness = glm::dot(glm::cross(n, t), generatedBitangents[i]) < 0.0f ? -1.0f : 1.0f;
            ++report.tangentsGenerated;
        }

        vertex.tangent = math::vec4(t, handedness);
    }
    if (repairedAuthoredFrame) mesh.sourceTangentsRepaired = true;
}

}  // namespace

GeometryProcessingReport prepareSceneGeometryForRendering(Scene& scene,
                                                          AssetCapabilityReport* caps) {
    GeometryProcessingReport report;
    const std::vector<bool> tangentNeeds = computeTangentNeeds(scene);

    for (std::size_t meshIdx = 0; meshIdx < scene.meshes.size(); ++meshIdx) {
        auto& mesh = scene.meshes[meshIdx];
        if (mesh.vertices.empty()) continue;
        report.normalsRepaired += repairNormals(mesh);

        const bool needsTangents =
            meshIdx < tangentNeeds.size() && tangentNeeds[meshIdx];
        const bool authoredTangentsUsable =
            !mesh.preparedHasUv0 && meshHasUsableReferencedTangents(mesh);
        if (needsTangents && !authoredTangentsUsable &&
            !mesh.preparedHasMikkTangents && (mesh.sourceHasUv0 || mesh.preparedHasUv0)) {
            const MikkTangentPreparationReport mikk = prepareMikkTangents(mesh);
            if (mikk.success) {
                ++report.mikkTangentMeshes;
                report.mikkSplitVertices += mikk.splitVertices;
            } else {
                log::warn("GEOMETRY",
                          "MikkTSpace preparation failed for mesh '%s'; using render-safety tangent fallback: %s",
                          mesh.name.c_str(), mikk.diagnostic.c_str());
            }
        }

        // A successful MikkTSpace result is already the canonical per-corner
        // tangent frame. Do not run the lightweight safety repair over it:
        // even a benign Gram-Schmidt pass would make the published result no
        // longer byte-for-byte the reference generator's output.
        if (!mesh.preparedHasMikkTangents) {
            repairTangents(mesh,
                           needsTangents,
                           authoredTangentsUsable,
                           report);
        }

        // Sub-mesh Chunking
        if (!mesh.indices.empty() && mesh.chunks.empty()) {
            constexpr std::uint32_t kMaxIndicesPerChunk = 3072; // 1024 triangles
            for (std::uint32_t first = 0; first < mesh.indices.size(); first += kMaxIndicesPerChunk) {
                std::uint32_t count = std::min(kMaxIndicesPerChunk, static_cast<std::uint32_t>(mesh.indices.size() - first));
                
                math::vec3 minExt(1e30f), maxExt(-1e30f);
                for (std::uint32_t i = 0; i < count; ++i) {
                    const auto& v = mesh.vertices[mesh.indices[first + i]];
                    minExt = glm::min(minExt, v.position);
                    maxExt = glm::max(maxExt, v.position);
                }
                math::vec3 center = (minExt + maxExt) * 0.5f;
                float radius = glm::length(maxExt - center);
                mesh.chunks.push_back({first, count, {center, radius}});
            }
        }
    }

    if (caps) {
        if (report.normalsRepaired > 0) caps->hasVertexNormals = true;
        if (report.tangentsGenerated > 0 || report.fallbackTangents > 0 ||
            report.mikkTangentMeshes > 0) {
            caps->hasVertexTangents = true;
        }
    }

    if (report.normalsRepaired > 0 ||
        report.tangentsGenerated > 0 ||
        report.fallbackTangents > 0 ||
        report.mikkTangentMeshes > 0) {
        log::info("GEOMETRY",
                  "prepared render geometry: %zu normal(s) repaired, %zu MikkTSpace mesh(es) / %zu split vertex(es), %zu local tangent(s), %zu tangent fallback(s)",
                  report.normalsRepaired,
                  report.mikkTangentMeshes,
                  report.mikkSplitVertices,
                  report.tangentsGenerated,
                  report.fallbackTangents);
    }

    return report;
}

}  // namespace mgfx::scene
