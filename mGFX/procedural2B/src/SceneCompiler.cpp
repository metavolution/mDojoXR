#include "mgfx/procedural2B/core/SceneCompiler.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

#include "mgfx/scene/StaticMeshPartition.h"
#include "mgfx/procedural2B/core/ContentIdentity.h"
#include "mgfx/scene/TangentSpace.h"

namespace mgfx::procedural2B {
namespace {

[[nodiscard]] bool isFiniteVec3Local(const math::vec3& v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

[[nodiscard]] bool isFiniteVec2Local(const math::vec2& v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y);
}

[[nodiscard]] bool isFiniteVec4Local(const math::vec4& v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) && std::isfinite(v.w);
}

[[nodiscard]] bool isFiniteMat4Local(const math::mat4& m) noexcept {
    for (int column = 0; column < 4; ++column)
        if (!isFiniteVec4Local(m[column])) return false;
    return true;
}

[[nodiscard]] math::vec3 safeNormalize(const math::vec3& v,
                                       const math::vec3& fallback) noexcept {
    if (!isFiniteVec3Local(v)) return fallback;
    const float lenSq = glm::dot(v, v);
    if (!std::isfinite(lenSq) || lenSq <= 1.0e-12f) return fallback;
    return v * (1.0f / std::sqrt(lenSq));
}

[[nodiscard]] math::vec4 fallbackTangentForNormal(const math::vec3& n) noexcept {
    const math::vec3 axis = (std::abs(n.y) < 0.92f)
        ? math::vec3(0.0f, 1.0f, 0.0f)
        : math::vec3(1.0f, 0.0f, 0.0f);
    const math::vec3 t = safeNormalize(glm::cross(axis, n), math::vec3(1.0f, 0.0f, 0.0f));
    return math::vec4(t, 1.0f);
}

[[nodiscard]] bool hasExtendedLobes(const scene::MaterialDef& m) noexcept {
    return m.clearcoat > 0.0f ||
           m.iridescenceFactor > 0.0f ||
           m.anisotropyStrength > 0.0f ||
           m.transmission > 0.0f ||
           glm::dot(m.sheenColorFactor, m.sheenColorFactor) > 0.0f;
}

} // namespace

SceneCompiler::SceneCompiler(std::string worldId,
                             std::uint64_t masterSeed,
                             const ResolvedProc2BBudget& budget,
                             CompilerAdmissionPolicy admission)
    : m_worldId(std::move(worldId)),
      m_masterSeed(masterSeed),
      m_budget(budget),
      m_admission(std::move(admission)) {
    m_scene.sourcePath = "procedural2B://" + m_worldId;
    m_scene.sourceFormat = "PROCEDURAL";
    m_scene.preferStaticChunkReplay = true;
    m_scene.metadata["asset.generator"] = "mGFX::procedural2B";
    m_scene.metadata["proc2B.world_id"] = m_worldId;
    m_scene.metadata["proc2B.tier"] = std::string(performanceTierName(m_budget.tier));
}

void SceneCompiler::checkMeshCapacity(std::size_t vertices, std::size_t indices) const {
    if (!m_admission.strict) return;
    const auto fits = [](std::size_t used, std::size_t add, std::size_t cap) {
        return add <= cap && used <= cap - add;
    };
    if (indices % 3 != 0 || vertices > std::numeric_limits<std::uint32_t>::max() ||
        indices > std::numeric_limits<std::uint32_t>::max())
        throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "invalid mesh counts");
    if (!fits(m_cost.vertices, vertices, m_admission.maxVertices) ||
        !fits(m_cost.uniqueTriangles, indices / 3, m_admission.maxUniqueTriangles) ||
        vertices > m_admission.maxGeometryBytes / sizeof(scene::Vertex) ||
        indices > m_admission.maxGeometryBytes / sizeof(std::uint32_t))
        throw GenerationAdmissionError(AdmissionFailure::GeometryBudget, "mesh allowance exhausted");
    const auto vertexBytes = vertices * sizeof(scene::Vertex);
    const auto indexBytes = indices * sizeof(std::uint32_t);
    if (!fits(vertexBytes, indexBytes, m_admission.maxGeometryBytes) ||
        !fits(m_cost.geometryBytes, vertexBytes + indexBytes, m_admission.maxGeometryBytes))
        throw GenerationAdmissionError(AdmissionFailure::GeometryBudget, "mesh byte allowance exhausted");
}

void SceneCompiler::checkObjectCapacity(scene::MeshIndex mesh, scene::MaterialIndex material,
                                        std::size_t instances) const {
    if (!m_admission.strict) return;
    if (mesh < 0 || static_cast<std::size_t>(mesh) >= m_scene.meshes.size() ||
        material < 0 || static_cast<std::size_t>(material) >= m_scene.materials.size() || !instances)
        throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "invalid object references/count");
    if (m_scene.objects.size() >= m_admission.maxObjects)
        throw GenerationAdmissionError(AdmissionFailure::ObjectBudget, "object allowance exhausted");
    if (instances > m_admission.maxInstances || m_cost.instances > m_admission.maxInstances - instances)
        throw GenerationAdmissionError(AdmissionFailure::InstanceBudget, "instance allowance exhausted");
    const auto triangles = m_scene.meshes[mesh].indices.size() / 3u;
    if (triangles && (instances > m_budget.maxTriangles / triangles ||
        m_cost.expandedTriangles > m_budget.maxTriangles - triangles * instances))
        throw GenerationAdmissionError(AdmissionFailure::GeometryBudget, "expanded triangle allowance exhausted");
}

scene::TextureIndex SceneCompiler::addPreparedTexture(
    const std::string& debugUri,
    std::shared_ptr<const scene::TexturePayload> payload,
    scene::TextureSource::Role role,
    bool sRGB,
    scene::TextureSource::Wrap wrapU,
    scene::TextureSource::Wrap wrapV) {
    if (!payload) {
        if (m_admission.strict) throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "missing prepared texture");
        return scene::kNoTexture;
    }
    const auto validation = scene::validateTexturePayload(*payload);
    if (!validation.ok) {
        if (m_admission.strict) throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "invalid prepared texture");
        return scene::kNoTexture;
    }
    if (m_admission.strict && payload->role() != role)
        throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "prepared texture role mismatch");

    const std::size_t payloadBytes = payload->bytes().size();
    const std::string sha(payload->contentSha256());
    if (!sha.empty()) {
        for (std::size_t i = 0; i < m_scene.textures.size(); ++i) {
            const auto& existing = m_scene.textures[i];
            const auto& prior = existing.preparedPayload;
            bool matchingLayout = !m_admission.strict;
            if (m_admission.strict && prior && prior->format() == payload->format() &&
                prior->role() == payload->role() && prior->width() == payload->width() &&
                prior->height() == payload->height() && prior->mips().size() == payload->mips().size()) {
                matchingLayout = true;
                for (std::size_t m = 0; m < prior->mips().size(); ++m) {
                    const auto& a = prior->mips()[m];
                    const auto& b = payload->mips()[m];
                    if (a.level != b.level || a.width != b.width || a.height != b.height ||
                        a.offset != b.offset || a.size != b.size) { matchingLayout = false; break; }
                }
            }
            if (matchingLayout && existing.verifiedContentSha256 == sha &&
                existing.role == role &&
                existing.sRGB == sRGB &&
                existing.wrapU == wrapU &&
                existing.wrapV == wrapV) {
                return static_cast<scene::TextureIndex>(i);
            }
        }
    }

    if (payloadBytes > m_budget.maxTextureBytes ||
        m_accumulatedTextureBytes > m_budget.maxTextureBytes - payloadBytes) {
        if (m_admission.strict)
            throw GenerationAdmissionError(AdmissionFailure::TextureBudget, "prepared texture allowance exhausted");
        return scene::kNoTexture;
    }
    if (m_admission.strict && m_scene.textures.size() >=
        static_cast<std::size_t>(std::numeric_limits<scene::TextureIndex>::max()))
        throw GenerationAdmissionError(AdmissionFailure::TextureBudget, "texture index capacity exhausted");

    scene::TextureSource src{};
    src.uri = debugUri;
    src.mimeType = "application/x-mgfx-prepared";
    src.preparedPayload = std::move(payload);
    src.verifiedContentSha256 = sha;
    src.sRGB = sRGB;
    src.role = role;
    src.wrapU = wrapU;
    src.wrapV = wrapV;

    m_accumulatedTextureBytes += payloadBytes;
    m_scene.textures.push_back(std::move(src));
    return static_cast<scene::TextureIndex>(m_scene.textures.size() - 1u);
}

scene::MaterialIndex SceneCompiler::addSemanticMaterial(const SemanticMaterialSpec& spec) {
    if (m_admission.strict && (m_scene.materials.size() >= m_admission.maxMaterials ||
        m_scene.materials.size() >= static_cast<std::size_t>(std::numeric_limits<scene::MaterialIndex>::max())))
        throw GenerationAdmissionError(AdmissionFailure::MaterialBudget, "material allowance exhausted");
    if (m_admission.strict) {
        if (!isFiniteVec4Local(spec.baseColorFactor) || !isFiniteVec3Local(spec.emissiveFactor) ||
            !isFiniteVec3Local(spec.sheenColorFactor) || !std::isfinite(spec.metallicFactor) ||
            !std::isfinite(spec.roughnessFactor) || !std::isfinite(spec.emissiveStrength) ||
            !std::isfinite(spec.normalScale) || !std::isfinite(spec.occlusionStrength) ||
            !std::isfinite(spec.clearcoat) || !std::isfinite(spec.clearcoatRoughness) ||
            !std::isfinite(spec.iridescenceFactor) || !std::isfinite(spec.iridescenceIor) ||
            !std::isfinite(spec.iridescenceThicknessMin) || !std::isfinite(spec.iridescenceThicknessMax) ||
            !std::isfinite(spec.anisotropyStrength) || !std::isfinite(spec.anisotropyRotation) ||
            !std::isfinite(spec.sheenRoughnessFactor) || !std::isfinite(spec.alphaCutoff) ||
            (spec.alphaMode != scene::AlphaMode::Opaque && spec.alphaMode != scene::AlphaMode::Mask &&
             spec.alphaMode != scene::AlphaMode::Blend) ||
            static_cast<unsigned>(spec.role) > static_cast<unsigned>(SemanticMaterialRole::LivingLuminaire))
            throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "invalid semantic material");
        const scene::TextureIndex slots[] = {spec.baseColorTex, spec.metallicRoughnessTex,
            spec.normalTex, spec.occlusionTex, spec.emissiveTex};
        for (const auto index : slots)
            if (index != scene::kNoTexture &&
                (index < 0 || static_cast<std::size_t>(index) >= m_scene.textures.size()))
                throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "invalid semantic material texture");
    }
    scene::MaterialDef mat{};
    mat.name = spec.name;
    mat.sourceFormat = "PROCEDURAL";
    mat.baseColorFactor = spec.baseColorFactor;
    mat.metallicFactor = std::clamp(spec.metallicFactor, 0.0f, 1.0f);
    mat.roughnessFactor = std::clamp(spec.roughnessFactor, 0.045f, 1.0f);
    mat.emissiveFactor = glm::max(spec.emissiveFactor, math::vec3(0.0f));
    mat.emissiveStrength = std::max(0.0f, spec.emissiveStrength);
    mat.normalScale = std::max(0.0f, spec.normalScale);
    mat.occlusionStrength = std::clamp(spec.occlusionStrength, 0.0f, 1.0f);
    mat.doubleSided = spec.doubleSided;
    mat.alphaMode = spec.alphaMode;
    mat.alphaCutoff = spec.alphaCutoff;

    const bool useSelectiveUnlit =
        mat.alphaMode == scene::AlphaMode::Opaque &&
        (spec.preferOpaqueUnlit ||
         (m_budget.selectiveUnlitArchitecture &&
          (spec.role == SemanticMaterialRole::ArchitecturalBackdrop ||
           spec.role == SemanticMaterialRole::LivingLuminaire)));

    if (m_admission.strict && useSelectiveUnlit &&
        (spec.metallicRoughnessTex != scene::kNoTexture || spec.normalTex != scene::kNoTexture ||
         spec.occlusionTex != scene::kNoTexture || spec.emissiveTex != scene::kNoTexture))
        throw GenerationAdmissionError(AdmissionFailure::InvalidInput,
            "selective unlit material cannot consume requested texture slots");

    if (useSelectiveUnlit) {
        // Med Tier Class A (`TexturedUnlit` / `OpaqueUnlit`):
        // Single-fetch `baseColor` (`.rgb` = albedo * sculptural GI, `.a` = linear
        // emissive mask `[GFX-AESTHETIC 6.2]`) + `materialEmissive`. Zero normal/MRO
        // texture fetches and zero BRDF cost on mobile tiles!
        mat.unlit = true;
        mat.baseColor = spec.baseColorTex;
        mat.metallicRoughness = scene::kNoTexture;
        mat.normal = scene::kNoTexture;
        mat.occlusion = scene::kNoTexture;
        mat.emissive = scene::kNoTexture;
        ++m_texturedUnlitCount;
    } else {
        mat.unlit = false;
        mat.baseColor = spec.baseColorTex;
        mat.metallicRoughness = spec.metallicRoughnessTex;
        mat.normal = spec.normalTex;
        mat.occlusion = spec.occlusionTex;
        mat.emissive = spec.emissiveTex;
        if (mat.metallicRoughness != scene::kNoTexture) {
            mat.toksvigRoughnessBaked = true;
            if (mat.emissive == scene::kNoTexture) {
                mat.mraoAlphaEmissiveMask = true;
            }
        }

        const bool wantsExtended =
            (spec.role == SemanticMaterialRole::HeroCoatOrMetal ||
             spec.role == SemanticMaterialRole::HeroIridescent) &&
            (spec.clearcoat > 0.0f ||
             spec.iridescenceFactor > 0.0f ||
             spec.anisotropyStrength > 0.0f ||
             glm::dot(spec.sheenColorFactor, spec.sheenColorFactor) > 0.0f);

        if (m_admission.strict && wantsExtended && m_extendedPbrCount >= m_budget.maxExtendedPbrMaterials)
            throw GenerationAdmissionError(AdmissionFailure::MaterialBudget,
                "extended material allowance exhausted");

        if (wantsExtended && m_extendedPbrCount < m_budget.maxExtendedPbrMaterials) {
            mat.clearcoat = std::clamp(spec.clearcoat, 0.0f, 1.0f);
            mat.clearcoatRoughness = std::clamp(spec.clearcoatRoughness, 0.03f, 1.0f);
            mat.iridescenceFactor = std::clamp(spec.iridescenceFactor, 0.0f, 1.0f);
            mat.iridescenceIor = std::clamp(spec.iridescenceIor, 1.0f, 2.5f);
            mat.iridescenceThicknessMin = std::max(0.0f, spec.iridescenceThicknessMin);
            mat.iridescenceThicknessMax =
                std::max(mat.iridescenceThicknessMin, spec.iridescenceThicknessMax);
            mat.anisotropyStrength = std::clamp(spec.anisotropyStrength, 0.0f, 1.0f);
            mat.anisotropyRotation = spec.anisotropyRotation;
            mat.sheenColorFactor = glm::max(spec.sheenColorFactor, math::vec3(0.0f));
            mat.sheenRoughnessFactor = std::clamp(spec.sheenRoughnessFactor, 0.0f, 1.0f);
        }

        if (hasExtendedLobes(mat)) {
            ++m_extendedPbrCount;
        } else {
            ++m_corePbrCount;
        }
    }

    m_scene.materials.push_back(std::move(mat));
    return static_cast<scene::MaterialIndex>(m_scene.materials.size() - 1u);
}

void SceneCompiler::ensureValidVertexFrames(scene::MeshData& mesh, bool tryMikk) {
    if (mesh.vertices.empty()) return;

    // 1. Sanitize positions, UVs, colors, and normals; eliminate degenerate triangles.
    // Compact in place: the write cursor never passes the triangle being read.
    // Already-valid meshes need neither a second index buffer nor index writes.
    std::size_t cleanIndexCount = 0;
    for (std::size_t i = 0; i + 2u < mesh.indices.size(); i += 3u) {
        const std::uint32_t i0 = mesh.indices[i + 0u];
        const std::uint32_t i1 = mesh.indices[i + 1u];
        const std::uint32_t i2 = mesh.indices[i + 2u];
        if (i0 >= mesh.vertices.size() ||
            i1 >= mesh.vertices.size() ||
            i2 >= mesh.vertices.size()) {
            continue;
        }
        if (i0 == i1 || i1 == i2 || i2 == i0) continue;
        const math::vec3& p0 = mesh.vertices[i0].position;
        const math::vec3& p1 = mesh.vertices[i1].position;
        const math::vec3& p2 = mesh.vertices[i2].position;
        if (!isFiniteVec3Local(p0) || !isFiniteVec3Local(p1) || !isFiniteVec3Local(p2)) {
            continue;
        }
        const math::vec3 crossN = glm::cross(p1 - p0, p2 - p0);
        if (!isFiniteVec3Local(crossN) || glm::dot(crossN, crossN) <= 1.0e-14f) {
            continue;
        }
        if (cleanIndexCount != i) {
            mesh.indices[cleanIndexCount + 0u] = i0;
            mesh.indices[cleanIndexCount + 1u] = i1;
            mesh.indices[cleanIndexCount + 2u] = i2;
        }
        cleanIndexCount += 3u;
    }
    mesh.indices.resize(cleanIndexCount);

    for (auto& v : mesh.vertices) {
        if (!isFiniteVec3Local(v.position)) v.position = math::vec3(0.0f);
        if (!isFiniteVec2Local(v.uv)) v.uv = math::vec2(0.0f);
        if (!std::isfinite(v.color.x) || !std::isfinite(v.color.y) ||
            !std::isfinite(v.color.z) || !std::isfinite(v.color.w)) {
            v.color = math::vec4(1.0f);
        }
        v.normal = safeNormalize(v.normal, math::vec3(0.0f, 1.0f, 0.0f));
    }

    mesh.sourceHasNormals = true;
    mesh.sourceHasUv0 = true;
    mesh.sourceHasColors = true;
    mesh.preparedHasUv0 = true;

    // 2. Try reference MikkTSpace tangent generation if requested; otherwise or
    //    on sliver fallback, guarantee orthonormal Gram-Schmidt tangents.
    bool mikkApplied = false;
    if (tryMikk && !mesh.indices.empty()) {
        scene::MikkTangentPreparationLimits limits{};
        limits.maxArbitraryCornerFraction = 0.25;
        const auto report = scene::prepareMikkTangents(mesh, limits);
        mikkApplied = report.success;
    }

    // Always enforce strict Gram-Schmidt orthogonality (including on any
    // arbitrary-corner sliver fallbacks left by MikkTSpace) so validateScene
    // never sees a nearly-parallel N/T frame.
    for (auto& v : mesh.vertices) {
        const math::vec3 tRaw(v.tangent);
        if (isFiniteVec3Local(tRaw) && glm::dot(tRaw, tRaw) > 1.0e-8f &&
            std::isfinite(v.tangent.w) && std::abs(v.tangent.w) > 0.5f) {
            const math::vec3 ortho =
                tRaw - v.normal * glm::dot(v.normal, tRaw);
            if (glm::dot(ortho, ortho) > 1.0e-6f) {
                v.tangent = math::vec4(
                    glm::normalize(ortho), v.tangent.w >= 0.0f ? 1.0f : -1.0f);
                continue;
            }
        }
        v.tangent = fallbackTangentForNormal(v.normal);
    }
    if (!mikkApplied) {
        mesh.sourceHasTangents = true;
    }
}

scene::MeshIndex SceneCompiler::addMesh(scene::MeshData mesh,
                                        bool partitionIntoChunks,
                                        bool computeMikkTangents) {
    checkMeshCapacity(mesh.vertices.size(), mesh.indices.size());
    if (m_admission.strict) {
        for (const auto index : mesh.indices)
            if (index >= mesh.vertices.size())
                throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "mesh index outside vertex array");
        if (m_scene.meshes.size() >= static_cast<std::size_t>(std::numeric_limits<scene::MeshIndex>::max()))
            throw GenerationAdmissionError(AdmissionFailure::GeometryBudget, "mesh index capacity exhausted");
        for (const auto& vertex : mesh.vertices)
            if (!isFiniteVec3Local(vertex.position) || !isFiniteVec2Local(vertex.uv) ||
                !isFiniteVec3Local(vertex.normal) || !isFiniteVec4Local(vertex.tangent) ||
                !isFiniteVec4Local(vertex.color) || !isFiniteVec4Local(vertex.weights))
                throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "non-finite generated geometry");
    }
    ensureValidVertexFrames(mesh, computeMikkTangents);
    // Tangent preparation can split vertices. Charge the final representation.
    checkMeshCapacity(mesh.vertices.size(), mesh.indices.size());
    if (mesh.vertices.empty() || mesh.indices.empty()) {
        if (m_admission.strict)
            throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "empty generated mesh");
        return scene::kInvalidIndex;
    }

    const std::size_t currentTris = m_cost.uniqueTriangles;
    const std::size_t incomingTris = mesh.indices.size() / 3u;
    if (!m_admission.strict && currentTris + incomingTris > static_cast<std::size_t>(m_budget.maxTriangles) * 2u) {
        // Hard runaway allocation guard (2x soft budget ceiling).
        return scene::kInvalidIndex;
    }

    if (partitionIntoChunks && incomingTris > m_budget.trianglesPerMeshChunk) {
        try {
            scene::StaticMeshPartitionLimits partLimits{};
            partLimits.trianglesPerChunk = m_budget.trianglesPerMeshChunk;
            partLimits.maxTriangles = 1'000'000u;
            partLimits.maxChunks = 1024u;
            auto partitioned = scene::partitionStaticMesh(mesh, partLimits);
            mesh.indices = std::move(partitioned.indices);
            mesh.chunks = std::move(partitioned.chunks);
            mesh.preparedTriangleSourceOrdinals = std::move(partitioned.sourceTriangleOrdinals);
        } catch (const std::bad_alloc&) {
            throw;
        } catch (...) {
            if (m_admission.strict) throw;
            // Fall through to single-chunk bounds if partitioning rejects an extreme bound.
        }
    }

    if (mesh.chunks.empty()) {
        math::vec3 bmin(std::numeric_limits<float>::max());
        math::vec3 bmax(std::numeric_limits<float>::lowest());
        for (const auto& v : mesh.vertices) {
            bmin = glm::min(bmin, v.position);
            bmax = glm::max(bmax, v.position);
        }
        const math::vec3 center = 0.5f * (bmin + bmax);
        float maxRadSq = 0.0f;
        for (const auto& v : mesh.vertices) {
            const math::vec3 d = v.position - center;
            maxRadSq = std::max(maxRadSq, glm::dot(d, d));
        }
        scene::MeshChunk single{};
        single.firstIndex = 0u;
        single.indexCount = static_cast<std::uint32_t>(mesh.indices.size());
        single.bounds = math::BoundingSphere{
            center, std::max(1.0e-3f, std::sqrt(maxRadSq))};
        mesh.chunks.push_back(single);
    }

    m_cost.uniqueTriangles += mesh.indices.size() / 3u;
    m_cost.vertices += mesh.vertices.size();
    m_cost.geometryBytes += mesh.vertices.size() * sizeof(scene::Vertex) +
                            mesh.indices.size() * sizeof(std::uint32_t);
    m_scene.meshes.push_back(std::move(mesh));
    return static_cast<scene::MeshIndex>(m_scene.meshes.size() - 1u);
}

std::size_t SceneCompiler::addObject(const std::string& name,
                                     scene::MeshIndex mesh,
                                     scene::MaterialIndex material,
                                     const math::mat4& transform,
                                     bool castShadows,
                                     bool windSway) {
    checkObjectCapacity(mesh, material, 1);
    if (m_admission.strict && !isFiniteMat4Local(transform))
        throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "non-finite object transform");
    if (mesh < 0 || material < 0) return std::numeric_limits<std::size_t>::max();
    scene::SceneObject obj{};
    obj.name = name;
    obj.mesh = mesh;
    obj.material = material;
    obj.transform = transform;
    obj.castShadows = castShadows;
    obj.windSway = windSway;
    const auto copies = std::max<std::size_t>(1, obj.instanceTransforms.size());
    m_cost.instances += copies;
    if (static_cast<std::size_t>(mesh) < m_scene.meshes.size())
        m_cost.expandedTriangles += (m_scene.meshes[mesh].indices.size() / 3u) * copies;
    m_scene.objects.push_back(std::move(obj));
    return m_scene.objects.size() - 1u;
}

std::size_t SceneCompiler::addInstancedObject(
    const std::string& name,
    scene::MeshIndex mesh,
    scene::MaterialIndex material,
    std::vector<math::mat4> instanceTransforms,
    std::vector<math::vec4> instanceTints,
    bool castShadows,
    bool windSway) {
    checkObjectCapacity(mesh, material, instanceTransforms.size());
    if (m_admission.strict && !instanceTints.empty() && instanceTints.size() != instanceTransforms.size())
        throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "instance tint count mismatch");
    if (m_admission.strict) {
        for (const auto& instance : instanceTransforms)
            if (!isFiniteMat4Local(instance))
                throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "non-finite instance transform");
        for (const auto& tint : instanceTints)
            if (!isFiniteVec4Local(tint))
                throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "non-finite instance tint");
    }
    if (mesh < 0 || material < 0 || instanceTransforms.empty()) {
        return std::numeric_limits<std::size_t>::max();
    }
    scene::SceneObject obj{};
    obj.name = name;
    obj.mesh = mesh;
    obj.material = material;
    obj.transform = math::mat4(1.0f);
    obj.instanceTransforms = std::move(instanceTransforms);
    if (instanceTints.size() == obj.instanceTransforms.size()) {
        obj.instanceTints = std::move(instanceTints);
    }
    obj.castShadows = castShadows;
    obj.windSway = windSway;
    const auto copies = std::max<std::size_t>(1, obj.instanceTransforms.size());
    m_cost.instances += copies;
    if (static_cast<std::size_t>(mesh) < m_scene.meshes.size())
        m_cost.expandedTriangles += (m_scene.meshes[mesh].indices.size() / 3u) * copies;
    m_scene.objects.push_back(std::move(obj));
    return m_scene.objects.size() - 1u;
}

std::size_t SceneCompiler::addLivingObject(
    const std::string& name,
    scene::MeshIndex mesh,
    scene::MaterialIndex material,
    const LivingPhaseChannel& channel,
    const math::mat4& transform,
    std::vector<math::mat4> instanceTransforms) {
    if (m_admission.strict &&
        (!isFiniteVec3Local(channel.baseEmissive) || channel.baseEmissive.x < 0.0f ||
         channel.baseEmissive.y < 0.0f || channel.baseEmissive.z < 0.0f || !std::isfinite(channel.pulseAmplitude) ||
         channel.pulseAmplitude < 0.0f || !std::isfinite(channel.pulseFrequencyHz) ||
         channel.pulseFrequencyHz < 0.0f || !std::isfinite(channel.phaseOffsetRadians) ||
         !std::isfinite(channel.solitonSpeed) || !std::isfinite(channel.solitonWidth) ||
         channel.solitonWidth < 0.04f || channel.solitonWidth > 0.45f ||
         (channel.mode != LivingAnimationMode::ArcLengthPulse && channel.mode != LivingAnimationMode::Breathing)))
        throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "invalid living channel");
    if (m_admission.strict && !isFiniteMat4Local(transform))
        throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "non-finite living transform");
    std::size_t idx = std::numeric_limits<std::size_t>::max();
    if (!instanceTransforms.empty()) {
        idx = addInstancedObject(name, mesh, material, std::move(instanceTransforms),
                                 {}, /*castShadows=*/false, /*windSway=*/false);
    } else {
        idx = addObject(name, mesh, material, transform,
                        /*castShadows=*/false, /*windSway=*/false);
    }
    if (idx >= m_scene.objects.size()) return idx;

    auto& obj = m_scene.objects[idx];
    if (m_admission.strict) obj.transform = transform;
    obj.metadata["proc2B:living_phase"] = std::to_string(channel.phaseGroup % 4u);
    obj.metadata["proc2B:soliton_speed"] = std::to_string(channel.solitonSpeed);
    obj.metadata["proc2B:soliton_width"] = std::to_string(channel.solitonWidth);
    m_livingObjects.push_back(LivingObjectBinding{idx, channel});
    return idx;
}

void SceneCompiler::addPunctualLight(const pbr::LightDescriptor& light) {
    if (m_admission.strict &&
        ((light.kind != pbr::LightKind::Directional && light.kind != pbr::LightKind::Point &&
          light.kind != pbr::LightKind::Spot && light.kind != pbr::LightKind::AreaRect &&
          light.kind != pbr::LightKind::AreaDisk) ||
         !isFiniteVec3Local(light.positionOrDirection) || !isFiniteVec3Local(light.color) ||
         !isFiniteVec3Local(light.spotDirection) || !isFiniteVec3Local(light.rightVector) ||
         !isFiniteVec3Local(light.upVector) || !std::isfinite(light.radiance) ||
         !std::isfinite(light.innerConeRadians) || !std::isfinite(light.outerConeRadians) ||
         !std::isfinite(light.rangeMeters) || !std::isfinite(light.falloffExponent) ||
         !std::isfinite(light.width) || !std::isfinite(light.height)))
        throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "invalid light");
    if (!m_budget.emitClusteredPunctualLights) {
        if (light.kind == pbr::LightKind::Directional && m_scene.lights.empty()) {
            m_scene.lights.push_back(light);
        } else if (m_admission.strict) {
            throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "light unsupported by resolved profile");
        }
        return;
    }
    if (m_scene.lights.size() >= m_budget.maxPunctualLights) {
        if (m_admission.strict)
            throw GenerationAdmissionError(AdmissionFailure::ObjectBudget, "light allowance exhausted");
        return;
    }
    m_scene.lights.push_back(light);
}

void SceneCompiler::setAtmosphere(const pbr::Atmosphere& atmosphere) {
    m_scene.atmosphere = atmosphere;
    m_scene.atmosphereAuthored = true;
}

CompiledWorld SceneCompiler::finalize(const ISpatialKeepoutField* keepout) {
    CompiledWorld out{};
    out.validation = scene::validateScene(m_scene);

    ContentReceipt r{};
    r.worldId = m_worldId;
    r.masterSeed = m_masterSeed;
    r.tier = m_budget.tier;
    r.featureDensity = m_budget.clampedDensity;
    r.meshCount = m_scene.meshes.size();
    r.objectCount = m_scene.objects.size();
    r.textureCount = m_scene.textures.size();
    r.totalTextureBytes = m_accumulatedTextureBytes;
    r.texturedUnlitMaterials = m_texturedUnlitCount;
    r.corePbrMaterials = m_corePbrCount;
    r.extendedPbrMaterials = m_extendedPbrCount;
    r.punctualLightCount = static_cast<std::uint32_t>(m_scene.lights.size());
    r.livingObjectCount = static_cast<std::uint32_t>(m_livingObjects.size());
    r.sceneValidationPassed = !out.validation.hasErrors();
    r.validationErrorCount = out.validation.errorCount();
    r.validationWarningCount = out.validation.warningCount();

    Sha256Hasher hasher;
    hasher.updateString(m_worldId);
    hasher.updatePod(m_masterSeed);
    hasher.updatePod(m_budget.tier);
    hasher.updatePod(m_budget.clampedDensity);

    for (const auto& mesh : m_scene.meshes) {
        r.totalVertices += mesh.vertices.size();
        r.meshChunkCount += mesh.chunks.size();
        if (!mesh.vertices.empty()) {
            hasher.update(mesh.vertices.data(), mesh.vertices.size() * sizeof(scene::Vertex));
        }
        if (!mesh.indices.empty()) {
            hasher.update(mesh.indices.data(), mesh.indices.size() * sizeof(std::uint32_t));
        }
    }

    float minClearance = keepout ? std::numeric_limits<float>::max() : 0.0f;
    for (const auto& obj : m_scene.objects) {
        if (obj.mesh < 0 || static_cast<std::size_t>(obj.mesh) >= m_scene.meshes.size()) {
            continue;
        }
        const auto& mesh = m_scene.meshes[static_cast<std::size_t>(obj.mesh)];
        const std::size_t meshTris = mesh.indices.size() / 3u;
        if (!obj.instanceTransforms.empty()) {
            ++r.instancedObjectCount;
            r.totalInstances += obj.instanceTransforms.size();
            r.totalTriangles += meshTris * obj.instanceTransforms.size();
            hasher.update(obj.instanceTransforms.data(),
                          obj.instanceTransforms.size() * sizeof(math::mat4));
            if (keepout) {
                for (const auto& inst : obj.instanceTransforms) {
                    const math::vec3 pos(obj.transform * inst * math::vec4(0, 0, 0, 1));
                    minClearance = std::min(minClearance, keepout->signedClearance(pos));
                }
            }
        } else {
            ++r.totalInstances;
            r.totalTriangles += meshTris;
            hasher.updatePod(obj.transform);
        }
    }
    if (keepout && minClearance < std::numeric_limits<float>::max() * 0.5f) {
        r.minKeepoutClearanceMeters = minClearance;
    }

    for (const auto& tex : m_scene.textures) {
        hasher.updateString(tex.verifiedContentSha256);
    }

    r.contentSha256 = hasher.finalizeHex();
    if (m_admission.strict) {
        if (!r.sceneValidationPassed)
            throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "generated scene validation failed");
        ContentIdentityPolicy policy{m_worldId, m_masterSeed, m_admission.generatorVersion,
                                     m_admission.buildFingerprint, m_admission.numericPolicy, {}};
        policy.dependencies = {
            {"maxUniqueTriangles", std::to_string(m_admission.maxUniqueTriangles)},
            {"maxVertices", std::to_string(m_admission.maxVertices)},
            {"maxGeometryBytes", std::to_string(m_admission.maxGeometryBytes)},
            {"maxInstances", std::to_string(m_admission.maxInstances)},
            {"maxObjects", std::to_string(m_admission.maxObjects)},
            {"maxMaterials", std::to_string(m_admission.maxMaterials)}};
        const auto identity = computeContentIdentity(m_scene, m_livingObjects, m_budget, policy);
        if (!identity.valid)
            throw GenerationAdmissionError(AdmissionFailure::Identity, identity.diagnostic);
        r.contentSha256 = identity.sha256;
        m_scene.metadata["proc2B.content_schema"] = std::to_string(kContentIdentitySchema);
    }
    m_scene.metadata["proc2B.content_sha256"] = r.contentSha256;

    out.scene = std::move(m_scene);
    out.receipt = std::move(r);
    out.livingObjects = std::move(m_livingObjects);
    return out;
}

} // namespace mgfx::procedural2B
